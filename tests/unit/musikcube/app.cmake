# This application helper is header-only and needs no running core context.
add_executable(musikcube_async_callback_scope_test unit/musikcube/async-callback-scope.cpp)
target_include_directories(musikcube_async_callback_scope_test PRIVATE
  "${PROJECT_SOURCE_DIR}/src/musikcube" "${PROJECT_SOURCE_DIR}/include")
set_target_properties(musikcube_async_callback_scope_test PROPERTIES
  CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcube_async_callback_scope_test)
add_test(NAME musikcube.unit.async_callback_scope COMMAND musikcube_async_callback_scope_test)
set_tests_properties(musikcube.unit.async_callback_scope PROPERTIES LABELS "unit;musikcube;app" TIMEOUT 10)

add_executable(musikcube_transport_format_test unit/musikcube/transport-format.cpp)
target_include_directories(musikcube_transport_format_test PRIVATE
  "${PROJECT_SOURCE_DIR}/src/musikcube" "${PROJECT_SOURCE_DIR}/include")
set_target_properties(musikcube_transport_format_test PROPERTIES
  CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
add_dependencies(musikcube_unit_tests musikcube_transport_format_test)
add_test(NAME musikcube.unit.transport_format COMMAND musikcube_transport_format_test)
set_tests_properties(musikcube.unit.transport_format PROPERTIES LABELS "unit;musikcube;transport" TIMEOUT 10)
