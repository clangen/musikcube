# during `cmake --install`, populate the selected prefix with the Unix applications, SDK, plugins and runtime data.
#
# Unix install layout under CMAKE_INSTALL_PREFIX:
#   bin/                       shell launchers for musikcube and musikcubed
#   share/musikcube/           both executables and the musikcore shared library
#     plugins/                 plugin libraries, projectM presets in projectM/, and the macOS projectM helper when built
#     themes/, locales/        theme and translation files
#     lib/, share/             bundled libraries and data for standalone builds
#   ${CMAKE_INSTALL_INCLUDEDIR}/musikcore/   public C and C++ headers
#   ${CMAKE_INSTALL_LIBDIR}/cmake/musikcore/ CMake package and version files
#   share/applications/ and share/icons/hicolor/ hold the Linux desktop entry and icons.

if (${BUILD_STANDALONE} MATCHES "true")
  install(DIRECTORY "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}/lib/"
    DESTINATION share/musikcube/lib COMPONENT musikcoreSDK OPTIONAL)
  install(DIRECTORY "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}/share/"
    DESTINATION share/musikcube/share OPTIONAL)
endif()

# Use the production targets for both SDK installs and standalone archives.
get_property(runtime_plugins GLOBAL PROPERTY MUSIKCUBE_RUNTIME_PLUGINS)
set(plugin_manifest "")
foreach(plugin IN LISTS runtime_plugins)
  string(APPEND plugin_manifest "plugins/$<TARGET_FILE_NAME:${plugin}>\n")
  install(FILES "$<TARGET_FILE:${plugin}>"
    DESTINATION share/musikcube/plugins COMPONENT musikcorePlugins)
endforeach()
if(TARGET projectm_helper)
  string(APPEND plugin_manifest "plugins/$<TARGET_FILE_NAME:projectm_helper>\n")
endif()
file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/CMakeFiles/runtime-plugins-$<CONFIG>.txt" CONTENT "${plugin_manifest}")

# stage resources beside the selected runtime, including out-of-tree test builds.
set(asset_outputs)
foreach(kind IN ITEMS themes locales)
  file(GLOB assets CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/musikcube/tui/data/${kind}/*.json")
  set(destination "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}/${kind}")
  foreach(asset IN LISTS assets)
    get_filename_component(name "${asset}" NAME)
    add_custom_command(OUTPUT "${destination}/${name}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${destination}"
      COMMAND "${CMAKE_COMMAND}" -E copy "${asset}" "${destination}/${name}"
      DEPENDS "${asset}" VERBATIM)
    list(APPEND asset_outputs "${destination}/${name}")
  endforeach()
  install(FILES ${assets} DESTINATION share/musikcube/${kind})
endforeach()
add_custom_target(musikcube_assets DEPENDS ${asset_outputs})
add_dependencies(musikcube musikcube_assets)
add_dependencies(musikcubed musikcube_assets)

if(APPLE)
  # install(FILES) copies these binaries as linked. use the final search paths
  # in both trees so installation never has to rewrite a signed binary.
  set_target_properties(musikcube musikcubed musikcore PROPERTIES
    BUILD_WITH_INSTALL_RPATH YES
    INSTALL_RPATH "@loader_path;@loader_path/lib")
  if(TARGET projectm_helper)
    list(APPEND runtime_plugins projectm_helper)
  endif()
  if(runtime_plugins)
    set_target_properties(${runtime_plugins} PROPERTIES
      BUILD_WITH_INSTALL_RPATH YES
      INSTALL_RPATH "@loader_path;@loader_path/..;@loader_path/../lib")
  endif()
endif()

# linux desktop shortcuts
if (CMAKE_SYSTEM_NAME MATCHES "Linux")
  file(GLOB linux_share_applications "src/musikcube/tui/data/linux/share/applications/musikcube.desktop")
  install(FILES ${linux_share_applications} DESTINATION share/applications/)
  file(GLOB linux_share_icons_48 "src/musikcube/tui/data/linux/share/icons/hicolor/48x48/apps/*")
  install(FILES ${linux_share_icons_48} DESTINATION share/icons/hicolor/48x48/apps/)
  file(GLOB linux_share_icons_64 "src/musikcube/tui/data/linux/share/icons/hicolor/64x64/apps/*")
  install(FILES ${linux_share_icons_64} DESTINATION share/icons/hicolor/64x64/apps/)
  file(GLOB linux_share_icons_128 "src/musikcube/tui/data/linux/share/icons/hicolor/128x128/apps/*")
  install(FILES ${linux_share_icons_128} DESTINATION share/icons/hicolor/128x128/apps/)
endif()

# Application SDK uses the same shared runtime as the installed frontend.
set(MUSIKCORE_INSTALL_RUNTIME_DIR share/musikcube)
include("${CMAKE_CURRENT_LIST_DIR}/InstallMusikcoreSdk.cmake")

# executable and shell script for musikcube
install(
  FILES "$<TARGET_FILE:musikcube>"
  DESTINATION share/musikcube
  PERMISSIONS
    OWNER_EXECUTE OWNER_READ OWNER_WRITE
    GROUP_EXECUTE GROUP_READ GROUP_WRITE
    WORLD_EXECUTE WORLD_READ)

install(
  FILES "${CMAKE_CURRENT_BINARY_DIR}/src/musikcube/tui/musikcube"
  DESTINATION bin/
  PERMISSIONS
    OWNER_EXECUTE OWNER_READ OWNER_WRITE
    GROUP_EXECUTE GROUP_READ GROUP_WRITE
    WORLD_EXECUTE WORLD_READ)

# executable and shell script for daemon
install(
  FILES "$<TARGET_FILE:musikcubed>"
  DESTINATION share/musikcube
  PERMISSIONS
    OWNER_EXECUTE OWNER_READ OWNER_WRITE
    GROUP_EXECUTE GROUP_READ GROUP_WRITE
    WORLD_EXECUTE WORLD_READ)

install(
  FILES "${CMAKE_CURRENT_BINARY_DIR}/src/musikcubed/musikcubed"
  DESTINATION bin/
  PERMISSIONS
    OWNER_EXECUTE OWNER_READ OWNER_WRITE
    GROUP_EXECUTE GROUP_READ GROUP_WRITE
    WORLD_EXECUTE WORLD_READ)
