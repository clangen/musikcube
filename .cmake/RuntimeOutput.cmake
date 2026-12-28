# a plain `cmake .` needs a configuration even with Makefiles or Ninja.
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build configuration" FORCE)
endif()

# migrate the previous Windows default in existing build trees.
if(WIN32 AND MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY STREQUAL "${PROJECT_SOURCE_DIR}/bin64")
  unset(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY CACHE)
endif()
set(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_SOURCE_DIR}/bin" CACHE PATH
  "Root for Windows builds or exact output path for private Unix builds")

# keep the base path in the cache so reconfiguring never adds a second suffix.
# private Unix builds supply the exact directory used by SDK and test scripts.
if(WIN32 OR MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY STREQUAL "${PROJECT_SOURCE_DIR}/bin")
  set(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY
    "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}/$<LOWER_CASE:$<CONFIG>>")
elseif(CMAKE_CONFIGURATION_TYPES)
  # a generator expression prevents CMake from adding its own configuration suffix.
  set(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY "$<1:${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}>")
endif()

set(MUSIKCUBE_PLUGIN_OUTPUT_DIRECTORY "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}/plugins")
