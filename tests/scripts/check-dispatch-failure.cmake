include("${CMAKE_CURRENT_LIST_DIR}/check-fatal-result.cmake")
execute_process(COMMAND "${HELPER}" "${MODE}"
  RESULT_VARIABLE result ERROR_VARIABLE diagnostic TIMEOUT 10)
check_fatal_result("${result}" "${diagnostic}")
if(NOT diagnostic MATCHES "${EXPECTED}" OR diagnostic MATCHES "wrong-thread callback ran")
  message(FATAL_ERROR "unexpected dispatcher diagnostic\n${diagnostic}")
endif()
