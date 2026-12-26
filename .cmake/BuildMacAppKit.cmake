cmake_minimum_required(VERSION 3.21)
if(NOT NODE OR NOT IS_DIRECTORY "${RUNTIME}" OR NOT IS_DIRECTORY "${OUTPUT}")
  message(FATAL_ERROR "AppKit needs Node.js, the staged runtime and an output directory.")
endif()
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# build against the same headers and runtime as the bundled terminal player.
set(sdk "${root}/build/appkit-sdk")
file(REMOVE_RECURSE "${sdk}")
if(CLEAN)
  file(REMOVE_RECURSE "${root}/build/appkit")
endif()
file(COPY "${root}/include/musikcore" DESTINATION "${sdk}/include")
file(COPY "${RUNTIME}/libmusikcore.dylib" "${RUNTIME}/lib" "${RUNTIME}/plugins"
  DESTINATION "${sdk}/share/musikcube")

execute_process(
  COMMAND "${NODE}" "${root}/script/build-appkit.js" --sdk "${sdk}" --standalone "${RUNTIME}"
  COMMAND_ERROR_IS_FATAL ANY)
file(REMOVE_RECURSE "${OUTPUT}/musikcube.app")
file(COPY "${root}/build/appkit/bin/musikcube.app" DESTINATION "${OUTPUT}")
