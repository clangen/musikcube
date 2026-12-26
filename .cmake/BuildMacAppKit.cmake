cmake_minimum_required(VERSION 3.21)
if(NOT NODE OR NOT IS_DIRECTORY "${RUNTIME}" OR NOT IS_DIRECTORY "${OUTPUT}")
  message(FATAL_ERROR "AppKit needs Node.js, the staged runtime and an output directory.")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/StageBindings.cmake")

# use the headers and audited runtime from this build. only the launcher bundle needs the full distribution.
set(sdk "${bindings_SOURCE_DIR}/build/sdk")
file(REMOVE_RECURSE "${sdk}")
if(CLEAN)
  file(REMOVE_RECURSE "${bindings_SOURCE_DIR}/build/appkit")
endif()
file(COPY "${CMAKE_CURRENT_LIST_DIR}/../include/musikcore" DESTINATION "${sdk}/include")
file(COPY "${RUNTIME}/libmusikcore.dylib" "${RUNTIME}/lib" "${RUNTIME}/plugins"
  DESTINATION "${sdk}/share/musikcube")

execute_process(
  COMMAND "${NODE}" "${bindings_SOURCE_DIR}/cpp/script/build.js" --sdk "${sdk}" --standalone "${RUNTIME}"
  COMMAND_ERROR_IS_FATAL ANY)
foreach(bundle IN ITEMS musikcube.app launcher/musikcube.app)
  get_filename_component(destination "${OUTPUT}/${bundle}" DIRECTORY)
  file(REMOVE_RECURSE "${OUTPUT}/${bundle}")
  file(COPY "${bindings_SOURCE_DIR}/bin/${bundle}" DESTINATION "${destination}")
endforeach()
