# the parent configure exercised a working library. shadow one required
# header to reproduce an older library without installing another compiler.
file(REMOVE_RECURSE "${BUILD}")
file(MAKE_DIRECTORY "${BUILD}/include")
file(WRITE "${BUILD}/include/source_location" "#error missing C++20 source_location\n")
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${SOURCE}" -B "${BUILD}"
  "-DCMAKE_REQUIRED_INCLUDES=${BUILD}/include" -DMUSIKCORE_ABI_ONLY=ON -DBUILD_TESTING=OFF
  RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(status EQUAL 0 OR NOT "${error}" MATCHES "musikcube requires C[+][+]20")
  message(FATAL_ERROR "Expected an early C++20 diagnostic.\n${output}\n${error}")
endif()
