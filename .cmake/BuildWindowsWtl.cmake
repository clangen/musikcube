cmake_minimum_required(VERSION 3.21)

include("${CMAKE_CURRENT_LIST_DIR}/StageVendorSources.cmake")
file(READ "${CMAKE_CURRENT_LIST_DIR}/../.github/actions/test-bindings/revision" revision)
string(STRIP "${revision}" revision)
stage_source(bindings git https://github.com/clangen/musikcore-bindings.git "${revision}")

find_package(Git REQUIRED)
execute_process(
  COMMAND "${GIT_EXECUTABLE}" -C "${bindings_SOURCE_DIR}" submodule update --init -- cpp/wtl/build-deps/wtl
  COMMAND_ERROR_IS_FATAL ANY)

set(source "${bindings_SOURCE_DIR}/cpp/wtl")
get_filename_component(build "${CMAKE_CURRENT_LIST_DIR}/../build/windows-wtl/${revision}" ABSOLUTE)

# the client requires an SDK with plugins. keep them out of the standalone SDK archive.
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

# share the terminal application's runtime and plugin selection, including optional backends.
file(COPY "${build}/Release/musikcube-wtl.exe" DESTINATION "${APP_DIR}")
file(COPY "${source}/themes" "${source}/locales" DESTINATION "${APP_DIR}/resources/wtl")
