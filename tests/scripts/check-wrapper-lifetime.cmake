foreach(owner IN ITEMS context player)
  execute_process(COMMAND ${RUNNER} "${HELPER}" --expect-abort --stage-minimal "${owner}"
    RESULT_VARIABLE result ERROR_VARIABLE diagnostic TIMEOUT 10)
  if(NOT result STREQUAL "0" OR NOT diagnostic MATCHES "fatal contract violation at [^\n]+:[0-9]+: mc_${owner}_destroy"
      OR diagnostic MATCHES "fatal-test: stack unwound")
    message(FATAL_ERROR "expected fatal ${owner} teardown failure (${result})\n${diagnostic}")
  endif()
endforeach()
