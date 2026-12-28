# the Windows frontends and SDK consumers use the same built musikcore.dll.
# both layouts put plugins/ beside that DLL. the build prepares a runnable
# frontend directory, while installation collects the SDK under a chosen prefix.

# stage runtime dependencies for both frontends and the SDK demo. LAME and OpenMPT
# are linked statically, so omit their DLLs from the runtime.
file(GLOB windows_dlls CONFIGURE_DEPENDS "${windows_vendor}/win64/dll/*/*.dll")
list(FILTER windows_dlls EXCLUDE REGEX "/(lame|libopenmpt)/")

set(windows_excluded_dlls "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/libmp3lame.DLL"
  "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/openmpt.dll"
  "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/libssl-3-x64.dll"
  "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/libcrypto-3-x64.dll")

# remove the previous ABI from existing build trees when upgrading FFmpeg.
foreach(dll avcodec-musikcube-62 avformat-musikcube-62 avutil-musikcube-60 swresample-musikcube-6)
  list(APPEND windows_excluded_dlls "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${dll}.dll"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/plugins/${dll}.dll")
endforeach()

set(windows_core_dlls)

if(MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
  list(FILTER windows_dlls EXCLUDE REGEX "/libcurl/[^/]+[.]dll$")
  list(APPEND windows_excluded_dlls "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/libcurl.dll")
else()
  list(APPEND windows_core_dlls "${windows_vendor}/win64/dll/libcurl/libcurl.dll")
endif()

if(MUSIKCORE_USE_ASIO_WINTLS)
  list(FILTER windows_dlls EXCLUDE REGEX "/openssl/[^/]+[.]dll$")
  list(APPEND windows_excluded_dlls "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/libssl-4-x64.dll"
    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/libcrypto-4-x64.dll")
else()
  list(APPEND windows_core_dlls
    "${windows_vendor}/win64/dll/openssl/libcrypto-4-x64.dll"
    "${windows_vendor}/win64/dll/openssl/libssl-4-x64.dll")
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

# run a frontend from the build tree (for example, with F5 in Visual Studio).
# the linker places the executables and musikcore.dll in bin/<config>/ by
# default. this target copies vendor DLLs there, FFmpeg DLLs into plugins/, and
# TUI assets into resources/tui/. the plugin targets build directly
# into plugins/ and projectM stages its presets in plugins/projectM/.
add_custom_target(musikcube_runtime
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/plugins"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${windows_ffmpeg_dlls}
          "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/plugins"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
          "${windows_assets}/themes" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/resources/tui/themes"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
          "${windows_assets}/locales" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/resources/tui/locales"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
          "${windows_assets}/fonts" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/resources/tui/fonts"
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

# use `cmake --install` to supply another application with the SDK. it copies
# the built DLL into <prefix>/bin/ and the plugin component uses bin/plugins/.
# the SDK adds public headers under CMAKE_INSTALL_INCLUDEDIR/musikcore/, the
# import library under CMAKE_INSTALL_LIBDIR, and CMake package files under
# CMAKE_INSTALL_LIBDIR/cmake/musikcore/. the frontends and their UI assets stay
# in the build tree. register these rules after the production targets exist.
function(musikcube_install_windows_runtime)
  set(MUSIKCORE_INSTALL_RUNTIME_DIR bin)
  include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/InstallMusikcoreSdk.cmake")

  if(windows_core_dlls)
    install(FILES ${windows_core_dlls} DESTINATION bin COMPONENT musikcoreSDK)
  endif()

  # assign the remaining vendor DLLs to the plugin package so the SDK and plugins
  # can be installed separately.
  set(windows_plugin_dlls ${windows_dlls})
  list(REMOVE_ITEM windows_plugin_dlls ${windows_core_dlls})
  install(FILES ${windows_plugin_dlls} DESTINATION bin COMPONENT musikcorePlugins)
  install(FILES ${windows_ffmpeg_dlls} DESTINATION bin/plugins COMPONENT musikcorePlugins)
endfunction()
