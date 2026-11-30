# drive the console executable through a real Windows pseudoconsole for the UI test.
add_executable(musikcube_conpty_host "${PROJECT_SOURCE_DIR}/tests/ui/support/windows-conpty.cpp")
set_target_properties(musikcube_conpty_host PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/ui/bin")

add_test(NAME musikcube.ui.windows_console COMMAND "${MUSIKCORE_TEST_NODE}"
  "${PROJECT_SOURCE_DIR}/tests/ui/scenarios/windows-console.js"
  "$<TARGET_FILE:musikcube_conpty_host>" "$<TARGET_FILE:musikcube-cmd>"
  "$<TARGET_FILE:musikcube_seed_library>" "${CMAKE_BINARY_DIR}")
set_tests_properties(musikcube.ui.windows_console PROPERTIES LABELS "ui;musikcube;terminal" TIMEOUT 30)
add_dependencies(musikcube_ui_tests musikcube_conpty_host musikcube-cmd musikcube_seed_library)
