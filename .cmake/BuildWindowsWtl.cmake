cmake_minimum_required(VERSION 3.21)

include("${CMAKE_CURRENT_LIST_DIR}/StageBindings.cmake")

find_package(Git REQUIRED)
execute_process(
  COMMAND "${GIT_EXECUTABLE}" -C "${bindings_SOURCE_DIR}" submodule update --init -- cpp/wtl/build-deps/wtl
  COMMAND_ERROR_IS_FATAL ANY)

set(source "${bindings_SOURCE_DIR}/cpp/wtl")
get_filename_component(build "${CMAKE_CURRENT_LIST_DIR}/../build/windows-wtl/${revision}" ABSOLUTE)

# install into a fresh prefix so disabled plugins cannot survive an incremental build.
# the application needs both components. the standalone SDK archive omits plugins.
file(REMOVE_RECURSE "${build}/sdk")
foreach(component IN ITEMS musikcoreSDK musikcorePlugins)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --install "${CORE_BUILD}" --config Release
      --prefix "${build}/sdk" --component "${component}"
    OUTPUT_QUIET
    COMMAND_ERROR_IS_FATAL ANY)
endforeach()

execute_process(
  COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${build}" -A x64
    "-DMUSIKCORE_SDK=${build}/sdk" "-DWTL_ROOT=${source}/build-deps/wtl"
  COMMAND_ERROR_IS_FATAL ANY)
if(CLEAN)
  set(clean_option --clean-first)
endif()
execute_process(
  COMMAND "${CMAKE_COMMAND}" --build "${build}" --config Release --target musikcube-wtl --parallel ${clean_option}
  COMMAND_ERROR_IS_FATAL ANY)

# start the combined package with the complete terminal distribution.
file(COPY "${build}/sdk/bin/" DESTINATION "${APP_DIR}")
file(COPY "${APP_DIR}/" DESTINATION "${WTL_DIR}")
file(COPY "${build}/Release/musikcube-wtl.exe" DESTINATION "${WTL_DIR}")
file(COPY "${source}/themes" "${source}/locales" DESTINATION "${WTL_DIR}/resources/wtl")
