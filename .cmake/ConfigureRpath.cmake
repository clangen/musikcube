if(APPLE)
  set(runtime_origin "@loader_path")
elseif(CMAKE_SHARED_LIBRARY_RPATH_ORIGIN_TOKEN STREQUAL "$ORIGIN")
  set(runtime_origin "$ORIGIN")
else()
  return()
endif()

# install(FILES) copies these binaries as linked. keep their search paths
# relative in both trees so installing a signed binary never rewrites it.
set(runtime_paths "${runtime_origin};${runtime_origin}/lib")
set(plugin_paths "${runtime_origin};${runtime_origin}/..;${runtime_origin}/../lib")
set_target_properties(musikcube musikcubed musikcore PROPERTIES
  BUILD_WITH_INSTALL_RPATH YES INSTALL_RPATH "${runtime_paths}")

get_property(runtime_plugins GLOBAL PROPERTY MUSIKCUBE_RUNTIME_PLUGINS)
if(TARGET projectm_helper)
  list(APPEND runtime_plugins projectm_helper)
endif()
if(runtime_plugins)
  set_target_properties(${runtime_plugins} PROPERTIES
    BUILD_WITH_INSTALL_RPATH YES INSTALL_RPATH "${plugin_paths}")
endif()

# regular macOS builds use external @rpath dependencies directly. retain
# their library directories without embedding the build tree in our binaries.
if(APPLE AND NOT BUILD_STANDALONE)
  set_target_properties(musikcube musikcubed musikcore ${runtime_plugins} PROPERTIES
    INSTALL_RPATH_USE_LINK_PATH YES)
endif()

# the ELF test fixtures also load from the staged runtime.
if(NOT APPLE)
  set(CMAKE_INSTALL_RPATH "${runtime_paths}")
  set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)
  set(MUSIKCUBE_PLUGIN_RPATH "${plugin_paths}")
endif()
