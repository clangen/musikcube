stage_source(pdcurses git https://github.com/clangen/PDCurses.git
  57fba3be99399fa8ba18cf9384050fddabc4bf67)

# MSVC links the staged vendor .lib files and places runnable targets in a
# configuration-specific directory. component directories create the targets.

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
  message(FATAL_ERROR "Use cmake --preset windows-x64-msvc to generate into a separate build directory.")
endif()

# the vendor binaries are built for the x64 MSVC toolchain.
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
    (CMAKE_VS_PLATFORM_NAME AND NOT CMAKE_VS_PLATFORM_NAME STREQUAL "x64"))
  message(FATAL_ERROR "Configure the Windows build with the MSVC x64 toolchain.")
endif()

# keep runnable programs and DLLs together per configuration. import and static
# libraries stay in the build tree.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# migrate the previous default in existing build trees.
if(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY STREQUAL "${PROJECT_SOURCE_DIR}/bin64")
  unset(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY CACHE)
endif()
set(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_SOURCE_DIR}/bin" CACHE PATH
  "Production runtime directory; test builds can select a private directory under their build root")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>")
set(MUSIKCUBE_PLUGIN_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/plugins")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/$<CONFIG>")

# Release packaging uses whole-program optimization by default.
if(NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE)
  cmake_policy(SET CMP0069 NEW)
  include(CheckIPOSupported)
  check_ipo_supported(LANGUAGES C CXX)
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
endif()

set(windows_vendor "${PROJECT_SOURCE_DIR}/vendor")
set(windows_vendor_lib "${windows_vendor}/win64/lib")
set(windows_assets "${PROJECT_SOURCE_DIR}/src/musikcube/tui/data")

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

set(LIBZ vendor::zlib)
set(GME vendor::gme)
set(LIBOPENMPT vendor::openmpt)
set(LIBTAG vendor::taglib)
set(LIBMICROHTTPD vendor::microhttpd)

if(NOT MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
  set(LIBCURL vendor::curl)
endif()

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
  "${PROJECT_SOURCE_DIR}/src/3rdparty/win32_include"
  "${wintls_SOURCE_DIR}/include"
  "${asio_SOURCE_DIR}/asio/include")

target_compile_definitions(musikcube_windows INTERFACE
  WIN32 UNICODE _UNICODE _SCL_SECURE_NO_WARNINGS
  BOOST_DATE_TIME_NO_LIB BOOST_REGEX_NO_LIB ASIO_STANDALONE
  _WEBSOCKETPP_CPP11_TYPE_TRAITS_ _WEBSOCKETPP_CPP11_RANDOM_DEVICE_)
target_compile_options(musikcube_windows INTERFACE
  "$<$<COMPILE_LANGUAGE:C,CXX>:/bigobj;/MP>"
  "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Oi;/Gy>")
target_link_options(musikcube_windows INTERFACE "$<$<CONFIG:Release>:/OPT:REF;/OPT:ICF>")

# select the core's system and network libraries before creating its targets.
set(MUSIKCORE_PLATFORM_LIBRARIES musikcube_windows shell32 ws2_32 wldap32 crypt32 secur32 ${LIBCURL})

if(NOT MUSIKCORE_USE_ASIO_WINTLS)
  list(APPEND MUSIKCORE_PLATFORM_LIBRARIES vendor::ssl vendor::crypto)
endif()

# mirror the source tree in Visual Studio so headers appear alongside implementation files.
function(windows_project_sources target)
  if(NOT CMAKE_GENERATOR MATCHES "^Visual Studio")
    return()
  endif()

  file(GLOB_RECURSE headers CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp")
  target_sources(${target} PRIVATE ${headers})

  get_target_property(sources ${target} SOURCES)
  list(FILTER sources EXCLUDE REGEX "^\\$<")
  source_group(TREE "${PROJECT_SOURCE_DIR}" FILES ${sources})
endfunction()

# open the GUI frontend as the default startup project in Visual Studio.
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT musikcube)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
