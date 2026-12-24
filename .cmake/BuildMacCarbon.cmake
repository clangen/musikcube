cmake_minimum_required(VERSION 3.21)
if(NOT NODE OR NOT IS_DIRECTORY "${RUNTIME}" OR NOT IS_DIRECTORY "${OUTPUT}")
  message(FATAL_ERROR "Carbon needs Node.js, the staged runtime and an output directory.")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/StageBindings.cmake")

# use the headers and audited runtime from this build. the app needs neither terminal executable.
set(sdk "${bindings_SOURCE_DIR}/build/sdk")
set(bundle "musikcube.app")
set(app "${bindings_SOURCE_DIR}/bin/${bundle}")
file(REMOVE_RECURSE "${sdk}" "${app}")
if(CLEAN)
  file(REMOVE_RECURSE "${bindings_SOURCE_DIR}/build/carbon")
endif()
file(COPY "${CMAKE_CURRENT_LIST_DIR}/../include/musikcore" DESTINATION "${sdk}/include")
file(COPY "${RUNTIME}/libmusikcore.dylib" "${RUNTIME}/lib" "${RUNTIME}/plugins"
  DESTINATION "${sdk}/share/musikcube")

execute_process(
  COMMAND "${NODE}" "${bindings_SOURCE_DIR}/cpp/script/build.js" --sdk "${sdk}"
  COMMAND_ERROR_IS_FATAL ANY)
file(REMOVE_RECURSE "${OUTPUT}/${bundle}")
file(COPY "${app}" DESTINATION "${OUTPUT}")
