# the Windows build shares the core and TUI sources with Unix. its dependency and
# runtime layout is different: MSVC links vendored .lib files, and the DLLs those
# libraries require must be staged where the executable or plugin can load them.
# Windows also ships two PDCurses frontends, one windowed and one for the console.
# the top-level build includes this file to define those targets and their SDK
# install rules before returning from the Windows branch.

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
  message(FATAL_ERROR "Use cmake --preset windows-x64 to generate into a separate build directory.")
endif()

# the vendor binaries are built for the x64 MSVC toolchain.
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
    (CMAKE_VS_PLATFORM_NAME AND NOT CMAKE_VS_PLATFORM_NAME STREQUAL "x64"))
  message(FATAL_ERROR "Configure the Windows build with the MSVC x64 toolchain.")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/WindowsSources.cmake")

# keep runnable programs and DLLs together per configuration. import and static
# libraries stay in the build tree.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_SOURCE_DIR}/bin64" CACHE PATH
  "Production runtime directory; test builds can select a private directory under their build root")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/$<CONFIG>")

# check toolchain support before enabling whole-program optimization for release builds.
cmake_policy(SET CMP0069 NEW)
include(CheckIPOSupported)
check_ipo_supported(LANGUAGES C CXX)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)

set(windows_vendor "${PROJECT_SOURCE_DIR}/vendor")
set(windows_vendor_lib "${windows_vendor}/win64/lib")
set(windows_assets "${PROJECT_SOURCE_DIR}/src/musikcube/data")

# some vendor packages ship a separate Debug library. record both filenames on
# one target and catch incomplete vendor builds during configuration.
function(windows_vendor_library name release)
  add_library(vendor::${name} UNKNOWN IMPORTED)
  if(ARGC GREATER 2)
    set_target_properties(vendor::${name} PROPERTIES
      IMPORTED_LOCATION "${windows_vendor_lib}/${release}.lib"
      IMPORTED_LOCATION_DEBUG "${windows_vendor_lib}/${ARGV2}.lib")
    set(files "${release}.lib" "${ARGV2}.lib")
  else()
    set_target_properties(vendor::${name} PROPERTIES
      IMPORTED_LOCATION "${windows_vendor_lib}/${release}.lib")
    set(files "${release}.lib")
  endif()
  foreach(file IN LISTS files)
    if(NOT EXISTS "${windows_vendor_lib}/${file}")
      message(FATAL_ERROR "Missing ${file}. Run node script/build-vendor-libraries.js first.")
    endif()
  endforeach()
endfunction()

# use native HTTP and TLS by default. expose curl to tests as well when its
# optional library and DLL are both available.
option(MUSIKCORE_USE_ASIO_WINTLS "Use Windows TLS for the WebSocket client" ON)
option(MUSIKCORE_USE_WINDOWS_HTTP_CLIENT "Use the Windows HTTP client" ON)
if(NOT MUSIKCORE_USE_WINDOWS_HTTP_CLIENT OR
    (EXISTS "${windows_vendor_lib}/libcurl.lib" AND EXISTS "${windows_vendor}/win64/dll/libcurl/libcurl.dll"))
  windows_vendor_library(curl libcurl)
endif()
if(NOT MUSIKCORE_USE_ASIO_WINTLS)
  windows_vendor_library(ssl libssl)
  windows_vendor_library(crypto libcrypto)
endif()

# register the codec, metadata and server dependencies by their MSVC library names.
windows_vendor_library(lame libmp3lame libmp3lameD)
windows_vendor_library(mpghip libmpghip libmpghipD)
windows_vendor_library(openmpt libopenmpt libopenmptD)
windows_vendor_library(mpg123 mpg123 mpg123D)
windows_vendor_library(ogg ogg oggD)
windows_vendor_library(vorbis vorbis vorbisD)
windows_vendor_library(vorbisfile vorbisfile vorbisfileD)
windows_vendor_library(gme gme gmeD)
windows_vendor_library(taglib tag tagD)
windows_vendor_library(zlib zlibstatic zlibstaticd)
windows_vendor_library(microhttpd libmicrohttpd libmicrohttpdD)
foreach(component avcodec avformat avutil swresample)
  windows_vendor_library(${component} ${component}-musikcube)
endforeach()
set(windows_ffmpeg vendor::avcodec vendor::avformat vendor::avutil vendor::swresample)

# targets link this interface to share the selected network backends, Windows
# headers and MSVC options.
add_library(musikcube_windows INTERFACE)
if(MUSIKCORE_USE_ASIO_WINTLS)
  target_compile_definitions(musikcube_windows INTERFACE MUSIKCORE_USE_ASIO_WINTLS)
endif()
if(MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
  target_compile_definitions(musikcube_windows INTERFACE MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
  target_link_libraries(musikcube_windows INTERFACE winhttp)
endif()
target_include_directories(musikcube_windows INTERFACE
  "${PROJECT_SOURCE_DIR}/include"
  "${windows_vendor}/include"
  "${PROJECT_SOURCE_DIR}/src"
  "${PROJECT_SOURCE_DIR}/src/3rdparty/include"
  "${PROJECT_SOURCE_DIR}/src/3rdparty/asio-wintls/include"
  "${PROJECT_SOURCE_DIR}/src/3rdparty/win32_include"
  "${PROJECT_SOURCE_DIR}/src/3rdparty/asio/asio/include")
target_compile_definitions(musikcube_windows INTERFACE
  WIN32 UNICODE _UNICODE _SCL_SECURE_NO_WARNINGS
  BOOST_DATE_TIME_NO_LIB BOOST_REGEX_NO_LIB ASIO_STANDALONE
  _WEBSOCKETPP_CPP11_TYPE_TRAITS_ _WEBSOCKETPP_CPP11_RANDOM_DEVICE_)
target_compile_options(musikcube_windows INTERFACE
  "$<$<COMPILE_LANGUAGE:C,CXX>:/bigobj;/MP>"
  "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Oi;/Gy>")
target_link_options(musikcube_windows INTERFACE "$<$<CONFIG:Release>:/OPT:REF;/OPT:ICF>")

# split the bundled sources by consumer. PDCurses is compiled twice below,
# and the frontends compile wcwidth in their shared runtime.
set(pdcurses_sources ${windows_thirdparty_sources})
list(FILTER pdcurses_sources INCLUDE REGEX "/pdcurses/")
list(FILTER windows_thirdparty_sources EXCLUDE REGEX "/pdcurses/|/wcwidth\\.c$")

add_library(musikcube_thirdparty STATIC ${windows_thirdparty_sources})
target_link_libraries(musikcube_thirdparty PRIVATE musikcube_windows)
target_include_directories(musikcube_thirdparty PRIVATE src/3rdparty/include/sqlite)
target_compile_definitions(musikcube_thirdparty PRIVATE SQLITE_THREADSAFE _CRT_SECURE_NO_DEPRECATE)
set_source_files_properties(src/3rdparty/src/sqlean/unicode/extension.c
  PROPERTIES COMPILE_DEFINITIONS SQLITE_CORE)

# both frontends use wide-character PDCurses. the backend selection is compiled
# into the library, so each frontend needs its own build.
add_library(pdcurses_gui STATIC ${pdcurses_sources})
add_library(pdcurses_console STATIC ${pdcurses_sources})
foreach(target pdcurses_gui pdcurses_console)
  target_link_libraries(${target} PRIVATE musikcube_windows)
  target_compile_definitions(${target} PRIVATE PDC_DISABLE_MULTIBYTE PDC_FORCE_UTF8 PDC_WIDE)
endforeach()
target_compile_definitions(pdcurses_gui PRIVATE PDCURSES_WINGUI)
target_compile_definitions(pdcurses_console PRIVATE PDCURSES_WINCON)

# compile the core implementation once. the public DLL and private test library
# both link these objects.
add_library(musikcore_objects OBJECT ${musikcore_sources})
target_compile_features(musikcore_objects PRIVATE cxx_std_20)
musikcore_add_api_impl(musikcore_objects "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/sdk/remote-session.cpp")
target_include_directories(musikcore_objects PRIVATE src/musikcore)
target_link_libraries(musikcore_objects PRIVATE musikcube_windows)
target_compile_definitions(musikcore_objects PRIVATE _CRT_SECURE_NO_DEPRECATE)
musikcube_precompile_headers(musikcore_objects src/musikcore/pch.hpp)

# select the core link dependencies for the configured HTTP and TLS backends.
set(windows_core_libraries musikcube_thirdparty Threads::Threads
  shell32 ws2_32 wldap32 crypt32 secur32)
if(NOT MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
  list(APPEND windows_core_libraries vendor::curl)
endif()
if(NOT MUSIKCORE_USE_ASIO_WINTLS)
  list(APPEND windows_core_libraries vendor::ssl vendor::crypto)
endif()

# export the public C entry points from the DLL. consumers import them via MC_USING_SHARED.
add_library(musikcore SHARED $<TARGET_OBJECTS:musikcore_objects>)
set_target_properties(musikcore PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS OFF)
target_include_directories(musikcore PUBLIC "${PROJECT_SOURCE_DIR}/include")
target_compile_definitions(musikcore INTERFACE MC_USING_SHARED)
target_link_libraries(musikcore PRIVATE ${windows_core_libraries})

if(BUILD_TESTING)
  # private implementation fixtures use the same objects as the DLL.
  add_library(musikcore_internal STATIC $<TARGET_OBJECTS:musikcore_objects>)
  # fixtures include private engine headers that require C++20 threads.
  target_compile_features(musikcore_internal INTERFACE cxx_std_20)
  target_include_directories(musikcore_internal PUBLIC "${PROJECT_SOURCE_DIR}/include")
  target_link_libraries(musikcore_internal PRIVATE ${windows_core_libraries})
endif()

# stage runtime dependencies for both frontends and the SDK demo. LAME and OpenMPT
# are linked statically, so omit their DLLs from the runtime.
file(GLOB windows_dlls CONFIGURE_DEPENDS "${windows_vendor}/win64/dll/*/*.dll")
list(FILTER windows_dlls EXCLUDE REGEX "/(lame|libopenmpt)/")
set(windows_excluded_dlls "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/libmp3lame.DLL"
  "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/openmpt.dll")
if(MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
  list(FILTER windows_dlls EXCLUDE REGEX "/libcurl/[^/]+[.]dll$")
  list(APPEND windows_excluded_dlls "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/libcurl.dll")
endif()
if(MUSIKCORE_USE_ASIO_WINTLS)
  list(FILTER windows_dlls EXCLUDE REGEX "/openssl/[^/]+[.]dll$")
  list(APPEND windows_excluded_dlls "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/libssl-3-x64.dll"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/libcrypto-3-x64.dll")
endif()

# FFmpeg DLLs live beside the plugins that load them. remove stale copies from
# the executable directory when rebuilding an existing runtime.
file(GLOB windows_ffmpeg_dlls CONFIGURE_DEPENDS "${windows_vendor}/win64/dll/ffmpeg/*.dll")
list(REMOVE_ITEM windows_dlls ${windows_ffmpeg_dlls})
foreach(dll IN LISTS windows_ffmpeg_dlls)
  get_filename_component(name "${dll}" NAME)
  list(APPEND windows_excluded_dlls "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${name}")
endforeach()
if(NOT windows_ffmpeg_dlls)
  message(FATAL_ERROR "Missing Windows vendor DLLs. Run node script/build-vendor-libraries.js first.")
endif()

# assemble the runnable directory with plugins, themes, translations and fonts.
add_custom_target(musikcube_runtime
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/plugins"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${windows_ffmpeg_dlls}
          "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/plugins"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
          "${windows_assets}/themes" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/themes"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
          "${windows_assets}/locales" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/locales"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
          "${windows_assets}/fonts" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fonts"
  DEPENDS ${windows_dlls} ${windows_ffmpeg_dlls}
  VERBATIM)
if(windows_dlls)
  add_custom_command(TARGET musikcube_runtime POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${windows_dlls} "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}" VERBATIM)
endif()
if(windows_excluded_dlls)
  add_custom_command(TARGET musikcube_runtime PRE_BUILD
    COMMAND "${CMAKE_COMMAND}" -E rm -f ${windows_excluded_dlls} VERBATIM)
endif()

# mirror the source tree in Visual Studio so headers appear alongside implementation files.
function(windows_project_sources target directory)
  file(GLOB_RECURSE headers CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/${directory}/*.h"
    "${PROJECT_SOURCE_DIR}/${directory}/*.hpp")
  target_sources(${target} PRIVATE ${headers})
  get_target_property(sources ${target} SOURCES)
  source_group(TREE "${PROJECT_SOURCE_DIR}/src" FILES ${sources})
endfunction()

# build each plugin into the runnable plugins directory. sample plugins are
# available to developers and omitted from the installed plugin component.
function(windows_plugin target)
  cmake_parse_arguments(PLUGIN "SAMPLE" "DIRECTORY" "" ${ARGN})
  if(NOT PLUGIN_DIRECTORY)
    set(PLUGIN_DIRECTORY "${target}")
  endif()
  list(TRANSFORM PLUGIN_UNPARSED_ARGUMENTS PREPEND "src/plugins/${PLUGIN_DIRECTORY}/")
  add_library(${target} MODULE ${PLUGIN_UNPARSED_ARGUMENTS})
  musikcube_configure_c_plugin(${target})
  target_compile_features(${target} PRIVATE cxx_std_20)
  windows_project_sources(${target} "src/plugins/${PLUGIN_DIRECTORY}")
  target_link_libraries(${target} PRIVATE musikcube_windows)
  set_target_properties(${target} PROPERTIES
    FOLDER plugins
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/plugins"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/plugins")
  add_dependencies(musikcube_runtime ${target})
  if(NOT PLUGIN_SAMPLE)
    install(TARGETS ${target} RUNTIME DESTINATION bin/plugins COMPONENT musikcorePlugins
      LIBRARY DESTINATION bin/plugins COMPONENT musikcorePlugins)
  endif()
endfunction()

# declare the Windows plugin sources and their individual link dependencies.
windows_plugin(cddadecoder CddaStream.cpp CddaPcmDecoder.cpp CddaIndexer.cpp CddaMetadata.cpp
  CddaMediaMonitor.cpp plugin.cpp)
target_link_libraries(cddadecoder PRIVATE bcrypt)
if(NOT MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
  target_link_libraries(cddadecoder PRIVATE vendor::curl)
endif()

windows_plugin(directsoundout DirectSoundOutput.cpp DirectSoundDevices.cpp plugin.cpp)
target_link_libraries(directsoundout PRIVATE dsound dxguid)

windows_plugin(ffmpegdecoder FfmpegDecoder.cpp plugin.cpp)
target_link_libraries(ffmpegdecoder PRIVATE ${windows_ffmpeg})

windows_plugin(gmedecoder GmeDecoder.cpp plugin.cpp IndexerPlugin.cpp GmeIndexerSource.cpp)
target_link_libraries(gmedecoder PRIVATE vendor::gme vendor::zlib)
target_compile_definitions(gmedecoder PRIVATE NOMINMAX)

windows_plugin(httpdatastream HttpDataStream.cpp httpdatastream_plugin.cpp LruDiskCache.cpp)
target_link_libraries(httpdatastream PRIVATE shlwapi)
if(NOT MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
  target_link_libraries(httpdatastream PRIVATE vendor::curl)
endif()

windows_plugin(libopenmptdecoder OpenMptDecoder.cpp plugin.cpp Utility.cpp IndexerPlugin.cpp OpenMptIndexerSource.cpp)
target_link_libraries(libopenmptdecoder PRIVATE vendor::openmpt vendor::mpg123 vendor::vorbisfile
  vendor::vorbis vendor::ogg vendor::zlib shlwapi)

windows_plugin(nullout plugin.cpp)
target_link_libraries(nullout PRIVATE Threads::Threads)

# the visualizer normally uses vendored projectM. a patched installation can
# supply replacement headers and the Release library.
windows_vendor_library(projectm projectM-4 projectM-4D)
set(MUSIKCUBE_PROJECTM_ROOT "" CACHE PATH "Optional patched projectM installation")
if(MUSIKCUBE_PROJECTM_ROOT)
  if(NOT EXISTS "${MUSIKCUBE_PROJECTM_ROOT}/lib/libprojectM-4.lib" OR
     NOT EXISTS "${MUSIKCUBE_PROJECTM_ROOT}/include/projectM-4/projectM.h")
    message(FATAL_ERROR "MUSIKCUBE_PROJECTM_ROOT must contain the projectM library and headers")
  endif()
  set_target_properties(vendor::projectm PROPERTIES
    IMPORTED_LOCATION_RELEASE "${MUSIKCUBE_PROJECTM_ROOT}/lib/libprojectM-4.lib")
endif()
windows_vendor_library(projectm_eval projectM-eval projectM-evalD)
windows_vendor_library(projectm_eel projectM-eel projectM-eelD)
windows_vendor_library(glew glew32 glew32D)
windows_vendor_library(sdl2 SDL2 SDL2D)
set(projectm_imgui "${windows_vendor}/include/projectm-imgui")
set(projectm_presets "${windows_vendor}/share/projectM")
if(NOT EXISTS "${projectm_imgui}/imgui.cpp" OR NOT EXISTS "${projectm_presets}/README.md")
  message(FATAL_ERROR "Missing projectM assets. Run node script/build-vendor-libraries.js first.")
endif()

# compile the ImGui SDL and OpenGL backends into the visualizer plugin.
windows_plugin(projectm plugin.cpp linux.cpp)
target_sources(projectm PRIVATE
  "${projectm_imgui}/imgui.cpp" "${projectm_imgui}/imgui_draw.cpp"
  "${projectm_imgui}/imgui_tables.cpp" "${projectm_imgui}/imgui_widgets.cpp"
  "${projectm_imgui}/backends/imgui_impl_sdl2.cpp" "${projectm_imgui}/backends/imgui_impl_opengl3.cpp")
target_compile_definitions(projectm PRIVATE PROJECTM_STATIC_DEFINE GLEW_STATIC NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_include_directories(projectm PRIVATE "${projectm_imgui}" "${windows_vendor}/include/SDL2")
if(MUSIKCUBE_PROJECTM_ROOT)
  target_include_directories(projectm BEFORE PRIVATE "${MUSIKCUBE_PROJECTM_ROOT}/include")
endif()
target_link_libraries(projectm PRIVATE vendor::projectm vendor::projectm_eval vendor::projectm_eel vendor::glew vendor::sdl2
  opengl32 imm32 version winmm setupapi)

# ship presets beside the visualizer in both the build tree and the installation.
add_custom_command(TARGET projectm POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E remove_directory "$<TARGET_FILE_DIR:projectm>/projectM"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
  "${projectm_presets}" "$<TARGET_FILE_DIR:projectm>/projectM")
install(DIRECTORY "${projectm_presets}/" DESTINATION bin/plugins/projectM COMPONENT musikcorePlugins)

windows_plugin(server BlockingTranscoder.cpp HttpServer.cpp main.cpp ServerControls.cpp ServerMedia.cpp Snapshots.cpp
  Transcoder.cpp TranscodingAudioDataStream.cpp Util.cpp WebSocketServer.cpp)
target_compile_definitions(server PRIVATE MHD_W32LIB BUILDING_MHD_LIB)
target_include_directories(server PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(server PRIVATE musikcore vendor::zlib vendor::microhttpd ws2_32)

windows_plugin(stockencoders FfmpegEncoder.cpp LameEncoder.cpp main.cpp)
target_link_libraries(stockencoders PRIVATE vendor::lame vendor::mpghip ${windows_ffmpeg})

windows_plugin(supereqdsp SuperEqDsp.cpp supereqdsp_plugin.cpp supereq/Equ.cpp supereq/Fftsg_fl.c)

windows_plugin(taglib_plugin taglib_plugin.cpp TaglibMetadataReader.cpp)
target_compile_definitions(taglib_plugin PRIVATE TAGLIB_STATIC)
target_compile_options(taglib_plugin PRIVATE "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:CXX>>:/EHa>")
target_link_libraries(taglib_plugin PRIVATE vendor::taglib vendor::zlib)

windows_plugin(wasapiout WasapiOutput.cpp WasapiDevices.cpp plugin.cpp)
target_link_libraries(wasapiout PRIVATE winmm)

windows_plugin(win32gdivis SAMPLE GdiVis.cpp MemoryDC.cpp)
target_compile_definitions(win32gdivis PRIVATE "$<$<CONFIG:Debug>:DEBUG>")
target_link_libraries(win32gdivis PRIVATE shlwapi)

windows_plugin(win32globalhotkeys win32globalhotkeys_plugin.cpp)
target_link_libraries(win32globalhotkeys PRIVATE winmm)

# apply plugin-specific MSVC definitions, security checks and subsystem flags.
foreach(target ffmpegdecoder libopenmptdecoder server stockencoders)
  target_compile_definitions(${target} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
endforeach()

foreach(target server stockencoders)
  target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/sdl>")
endforeach()

foreach(target directsoundout gmedecoder nullout supereqdsp taglib_plugin
    wasapiout win32gdivis win32globalhotkeys)
  target_link_options(${target} PRIVATE /SUBSYSTEM:WINDOWS)
endforeach()

# share the message queue and character-width code between the two frontends.
add_library(musikcube_ui_runtime OBJECT
  src/musikcore/common/runtime/Message.cpp src/musikcore/common/runtime/MessageQueue.cpp src/3rdparty/src/wcwidth.c)
target_link_libraries(musikcube_ui_runtime PRIVATE musikcube_windows)

# build the same application sources with the matching Windows subsystem and
# PDCurses backend for each executable.
set(windows_app_sources ${musikcube_sources} src/musikcube/cursespp/Win32Util.cpp
  src/musikcube/musikcube.rc src/musikcube/win32api.manifest)
add_executable(musikcube WIN32 ${windows_app_sources})
add_executable(musikcube-cmd ${windows_app_sources})
target_compile_definitions(musikcube PRIVATE PDCURSES_WINGUI)
target_compile_definitions(musikcube-cmd PRIVATE PDCURSES_WINCON)
target_link_libraries(musikcube PRIVATE pdcurses_gui)
target_link_libraries(musikcube-cmd PRIVATE pdcurses_console)
foreach(target musikcube musikcube-cmd)
  target_compile_features(${target} PRIVATE cxx_std_20)
  windows_project_sources(${target} src/musikcube)
  target_include_directories(${target} PRIVATE src/musikcube src/musikcube/cursespp)
  musikcube_precompile_headers(${target} src/musikcube/stdafx.h)
  target_link_libraries(${target} PRIVATE musikcube_windows musikcore musikcube_ui_runtime
    dwmapi windowsapp pdh psapi ws2_32 wldap32 comctl32 winmm)
  if(NOT MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
    target_link_libraries(${target} PRIVATE vendor::curl)
  endif()
  add_dependencies(${target} musikcube_runtime)
endforeach()

if(BUILD_TESTING)

  # inspect the built DLL and both frontends for public exports and expected network dependencies.
  add_test(NAME musikcube.integration.windows_core_dll COMMAND "${CMAKE_COMMAND}"
    "-DLINKER=${CMAKE_LINKER}" "-DLIBRARY=$<TARGET_FILE:musikcore>"
    "-DGUI=$<TARGET_FILE:musikcube>" "-DCONSOLE=$<TARGET_FILE:musikcube-cmd>"
    "-DEXPECT_SYSTEM_TLS=${MUSIKCORE_USE_ASIO_WINTLS}"
    "-DEXPECT_SYSTEM_HTTP=${MUSIKCORE_USE_WINDOWS_HTTP_CLIENT}"
    "-DALLOWLIST=${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/exports.txt"
    -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-windows-core-dll.cmake")
  set_tests_properties(musikcube.integration.windows_core_dll PROPERTIES
    LABELS "integration;musikcube;abi;contract")
  add_dependencies(musikcube_tests musikcube musikcube-cmd)

  # drive the console executable through a real Windows pseudoconsole for the UI test.
  add_executable(musikcube_conpty_host tests/ui/support/windows-conpty.cpp)
  set_target_properties(musikcube_conpty_host PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/ui/bin")
  add_test(NAME musikcube.ui.windows_console COMMAND "${MUSIKCORE_TEST_NODE}"
    "${PROJECT_SOURCE_DIR}/tests/ui/scenarios/windows-console.js"
    "$<TARGET_FILE:musikcube_conpty_host>" "$<TARGET_FILE:musikcube-cmd>"
    "$<TARGET_FILE:musikcube_seed_library>" "${CMAKE_BINARY_DIR}")
  set_tests_properties(musikcube.ui.windows_console PROPERTIES LABELS "ui;musikcube;terminal" TIMEOUT 30)
  add_dependencies(musikcube_ui_tests musikcube_conpty_host musikcube-cmd musikcube_seed_library)
  add_dependencies(musikcube_tests musikcube_ui_tests)
endif()

windows_project_sources(musikcore_objects src/musikcore)

# install the public SDK and the network DLLs required by its chosen backends.
set(MUSIKCORE_INSTALL_RUNTIME_DIR bin)
include("${CMAKE_CURRENT_LIST_DIR}/InstallMusikcoreSdk.cmake")
set(windows_core_dlls)
if(NOT MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
  list(APPEND windows_core_dlls "${windows_vendor}/win64/dll/libcurl/libcurl.dll")
endif()
if(NOT MUSIKCORE_USE_ASIO_WINTLS)
  list(APPEND windows_core_dlls
    "${windows_vendor}/win64/dll/openssl/libcrypto-3-x64.dll"
    "${windows_vendor}/win64/dll/openssl/libssl-3-x64.dll")
endif()
if(windows_core_dlls)
  install(FILES ${windows_core_dlls} DESTINATION bin COMPONENT musikcoreSDK)
endif()

# assign the remaining vendor DLLs to the plugin package so the SDK and plugins
# can be installed separately.
set(windows_plugin_dlls ${windows_dlls})
list(REMOVE_ITEM windows_plugin_dlls ${windows_core_dlls})
install(FILES ${windows_plugin_dlls} DESTINATION bin COMPONENT musikcorePlugins)
install(FILES ${windows_ffmpeg_dlls} DESTINATION bin/plugins COMPONENT musikcorePlugins)

# open the GUI frontend as the default startup project in Visual Studio.
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT musikcube)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
