if(APPLE)
  add_library(musikcore_test_profile SHARED support/profile-macos.c)
  set_target_properties(musikcore_test_profile PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON
    C_VISIBILITY_PRESET hidden LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
  target_compile_options(musikcore_test_profile PRIVATE -fno-builtin-memcpy -fno-builtin-memmove)
  add_dependencies(musikcube_integration_tests musikcore_test_profile)
endif()

if(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
  # Exercise the real BSD script launcher so socket-input failures and feeder
  # cleanup regressions are caught without building the full application.
  add_test(NAME musikcube.ui.terminal_driver COMMAND "${MUSIKCORE_TEST_NODE}" --test
    "${PROJECT_SOURCE_DIR}/tests/ui/driver/terminal.test.js")
  set_tests_properties(musikcube.ui.terminal_driver PROPERTIES LABELS "integration;musikcube;terminal" TIMEOUT 45)
endif()

# Driver-model tests run without launching the app or requiring native plugins.
add_test(NAME musikcube.unit.terminal_screen COMMAND "${MUSIKCORE_TEST_NODE}" --test
  "${PROJECT_SOURCE_DIR}/tests/ui/driver/screen.test.js")
set_tests_properties(musikcube.unit.terminal_screen PROPERTIES
  LABELS "unit;musikcube;terminal" TIMEOUT 20)
add_test(NAME musikcube.unit.ui_artifacts COMMAND "${MUSIKCORE_TEST_NODE}" --test
  "${PROJECT_SOURCE_DIR}/tests/ui/driver/artifacts.test.js")
set_tests_properties(musikcube.unit.ui_artifacts PROPERTIES
  LABELS "unit;musikcube;terminal" TIMEOUT 20)

set(driver_tests musikcube.unit.terminal_screen musikcube.unit.ui_artifacts)
if(TEST musikcube.ui.terminal_driver)
  list(APPEND driver_tests musikcube.ui.terminal_driver)
endif()
set_tests_properties(${driver_tests} PROPERTIES
  ENVIRONMENT "MUSIKCUBE_TEST_ARTIFACT_ROOT=${CMAKE_CURRENT_BINARY_DIR}/bin/driver")
