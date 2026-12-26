add_executable(musikcore_abi_library_switch_test integration/app/library-switch.cpp integration/api/query-support.cpp)
target_include_directories(musikcore_abi_library_switch_test PRIVATE "${PROJECT_SOURCE_DIR}/src/musikcube/tui")
target_link_libraries(musikcore_abi_library_switch_test PRIVATE
  musikcore_cpp_abi0 musikcore_abi0_sqlite Threads::Threads)
set_target_properties(musikcore_abi_library_switch_test PROPERTIES
  CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${MUSIKCORE_ABI0_OUTPUT_DIR}"
)
add_test(NAME musikcore.abi.library_switch COMMAND "${MUSIKCORE_TEST_NODE}" "${isolated_test}"
  "${isolated_root}" "$<TARGET_FILE:musikcore_abi_library_switch_test>" @origin @destination)
set_tests_properties(musikcore.abi.library_switch PROPERTIES LABELS "integration;musikcube;api;contract" TIMEOUT 20)
add_dependencies(musikcube_integration_tests musikcore_abi_library_switch_test)
