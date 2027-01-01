add_executable(musikcore_abi0_c_test integration/api/shared.c)
target_link_libraries(musikcore_abi0_c_test PRIVATE musikcore_abi0)
set_target_properties(musikcore_abi0_c_test PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS OFF
  LINKER_LANGUAGE C
  RUNTIME_OUTPUT_DIRECTORY "${MUSIKCORE_ABI0_OUTPUT_DIR}"
)
add_test(NAME musikcore.abi.shared_c COMMAND musikcore_abi0_c_test)
set_tests_properties(musikcore.abi.shared_c PROPERTIES LABELS "integration;musikcore;abi;contract")

if(UNIX)
  add_test(NAME musikcore.abi.exports COMMAND "${CMAKE_COMMAND}"
    "-DNM=${CMAKE_NM}"
    "-DAPPLE=${APPLE}"
    "-DLIBRARY=$<TARGET_FILE:musikcore_abi0>"
    "-DALLOWLIST=${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/exports.txt"
    -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-exports.cmake")
  set_tests_properties(musikcore.abi.exports PROPERTIES LABELS "integration;musikcore;abi;contract")
elseif(MSVC)
  add_test(NAME musikcore.abi.exports COMMAND "${CMAKE_COMMAND}"
    "-DLINKER=${CMAKE_LINKER}" "-DLIBRARY=$<TARGET_FILE:musikcore_abi0>"
    "-DALLOWLIST=${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/exports.txt"
    -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-windows-core-dll.cmake")
  set_tests_properties(musikcore.abi.exports PROPERTIES LABELS "integration;musikcore;abi;contract")
endif()

add_executable(musikcore_abi_dispatch_test
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/common/subscriptions.cpp"
  integration/api/dispatch.cpp
  integration/api/context-allocation.cpp
  unit/musikcore/api-impl/sdk/library-handles.cpp
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/sdk/context.cpp"
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/sdk/dispatch.cpp"
  "${PROJECT_SOURCE_DIR}/src/musikcore/runtime/Dispatcher.cpp"
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/sdk/equalizer-events.cpp"
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/sdk/playlist-events.cpp"
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/sdk/library-context.cpp"
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/sdk/playback-context.cpp"
  support/abi0/runtime-stubs.cpp
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/common/error.cpp"
)
target_compile_definitions(musikcore_abi_dispatch_test PRIVATE MUSIKCORE_ABI_TEST_WITHOUT_MANAGED_SERVICES)
target_include_directories(musikcore_abi_dispatch_test PRIVATE
  "${PROJECT_SOURCE_DIR}/include"
  "${PROJECT_SOURCE_DIR}/src"
  "${PROJECT_SOURCE_DIR}/src/3rdparty/include"
  "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/sdk"
)
target_link_libraries(musikcore_abi_dispatch_test PRIVATE Threads::Threads)
if(MSVC)
  # The allocation fault sweep must avoid MSVC's debug-only iterator proxy
  # allocations in noexcept container constructors.
  target_compile_definitions(musikcore_abi_dispatch_test PRIVATE _ITERATOR_DEBUG_LEVEL=0)
endif()
set_target_properties(musikcore_abi_dispatch_test PROPERTIES
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin"
)
add_test(NAME musikcore.abi.dispatch COMMAND musikcore_abi_dispatch_test)
set_tests_properties(musikcore.abi.dispatch PROPERTIES LABELS "integration;musikcore;abi;contract" TIMEOUT 20)
add_test(NAME musikcore.abi.interrupted_shutdown COMMAND "${CMAKE_COMMAND}"
  "-DHELPER=$<TARGET_FILE:musikcore_abi_dispatch_test>"
  "-DMODE=--interrupted-shutdown" "-DEXPECTED=dispatcher service shutdown interrupted"
  -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-dispatch-failure.cmake")
set_tests_properties(musikcore.abi.interrupted_shutdown PROPERTIES LABELS "integration;musikcore;abi;contract" TIMEOUT 20)

add_executable(musikcore_abi_query_test integration/api/query.c integration/api/query-support.cpp)
target_link_libraries(musikcore_abi_query_test PRIVATE musikcore_abi0 musikcore_abi0_sqlite Threads::Threads)
set_target_properties(musikcore_abi_query_test PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS OFF
  CXX_STANDARD 11
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${MUSIKCORE_ABI0_OUTPUT_DIR}"
)

add_test(NAME musikcore.abi.query COMMAND "${MUSIKCORE_TEST_NODE}" "${isolated_test}"
  "${isolated_root}" "$<TARGET_FILE:musikcore_abi_query_test>" @origin)
set_tests_properties(musikcore.abi.query PROPERTIES LABELS "integration;musikcore;abi;contract" TIMEOUT 20)

add_executable(musikcore_abi_arguments_test integration/api/arguments.c)
target_link_libraries(musikcore_abi_arguments_test PRIVATE musikcore_abi0)
set_target_properties(musikcore_abi_arguments_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON
  C_EXTENSIONS OFF LINKER_LANGUAGE C RUNTIME_OUTPUT_DIRECTORY "${MUSIKCORE_ABI0_OUTPUT_DIR}")
add_dependencies(musikcube_integration_tests musikcore_abi_arguments_test)
add_test(NAME musikcore.abi.arguments COMMAND musikcore_abi_arguments_test)
set_tests_properties(musikcore.abi.arguments PROPERTIES LABELS "integration;musikcore;abi;contract" TIMEOUT 20)

add_executable(musikcore_result_contracts_test integration/api/result-contracts.cpp support/host-wakeup.cpp support/fail-new.cpp)
target_include_directories(musikcore_result_contracts_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/support")
target_link_libraries(musikcore_result_contracts_test PRIVATE musikcore_cpp_abi0 musikcore_abi0_sqlite Threads::Threads)
set_target_properties(musikcore_result_contracts_test PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
  RUNTIME_OUTPUT_DIRECTORY "${MUSIKCORE_ABI0_OUTPUT_DIR}")
add_dependencies(musikcube_integration_tests musikcore_result_contracts_test)
add_test(NAME musikcore.abi.result_contracts COMMAND "${MUSIKCORE_TEST_NODE}" "${isolated_test}"
  "${isolated_root}" "$<TARGET_FILE:musikcore_result_contracts_test>" @origin)
set_tests_properties(musikcore.abi.result_contracts PROPERTIES LABELS "integration;musikcore;abi;contract" TIMEOUT 20)

add_executable(musikcore_abi_cpp_test
  integration/api/cpp-wrapper.cpp integration/api/cpp-wrapper-query.cpp integration/api/query-support.cpp)
target_link_libraries(musikcore_abi_cpp_test PRIVATE musikcore_cpp_abi0 Threads::Threads)
set_target_properties(musikcore_abi_cpp_test PROPERTIES
  CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${MUSIKCORE_ABI0_OUTPUT_DIR}"
)
add_dependencies(musikcube_integration_tests musikcore_abi_cpp_test)

foreach(language IN ITEMS c cpp)
  add_executable(musikcore_example_queue_${language}
    "${PROJECT_SOURCE_DIR}/src/examples/core-queue.${language}")
  target_link_libraries(musikcore_example_queue_${language} PRIVATE musikcore Threads::Threads)
  set_target_properties(musikcore_example_queue_${language} PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED ON CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
  add_dependencies(musikcube_integration_tests musikcore_example_queue_${language})

  add_executable(musikcore_example_${language}
    "${PROJECT_SOURCE_DIR}/src/examples/core-query.${language}")
  target_link_libraries(musikcore_example_${language} PRIVATE musikcore_cpp_abi0 Threads::Threads)
  set_target_properties(musikcore_example_${language} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    RUNTIME_OUTPUT_DIRECTORY "${MUSIKCORE_ABI0_OUTPUT_DIR}")
  add_dependencies(musikcube_integration_tests musikcore_example_${language})
endforeach()

add_executable(musikcore_library_scope_test integration/api/library-scope.cpp)
target_link_libraries(musikcore_library_scope_test PRIVATE musikcore_cpp_abi0 musikcore_abi0_sqlite Threads::Threads)
target_compile_features(musikcore_library_scope_test PRIVATE cxx_std_17)
set_target_properties(musikcore_library_scope_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${MUSIKCORE_ABI0_OUTPUT_DIR}")
add_dependencies(musikcube_integration_tests musikcore_library_scope_test)
add_test(NAME musikcore.integration.api.library_scope COMMAND musikcore_library_scope_test "${CMAKE_CURRENT_BINARY_DIR}/bin/scope-fixtures")
set_tests_properties(musikcore.integration.api.library_scope PROPERTIES LABELS "integration;musikcore;library;contract" TIMEOUT 15)

add_dependencies(musikcube_integration_tests musikcore_abi0_c_test musikcore_abi_dispatch_test musikcore_abi_query_test)

add_executable(musikcore_list_completion_test
  unit/musikcore/api-impl/sdk/list-completion.cpp support/fail-new.cpp)
target_include_directories(musikcore_list_completion_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
if(MSVC)
  # Fault the result copy, skipping the debug iterator proxy allocated by the empty vector.
  target_compile_definitions(musikcore_list_completion_test PRIVATE _ITERATOR_DEBUG_LEVEL=0)
endif()
set_target_properties(musikcore_list_completion_test PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
  RUNTIME_OUTPUT_DIRECTORY "${MUSIKCORE_ABI0_OUTPUT_DIR}")
add_dependencies(musikcube_unit_tests musikcore_list_completion_test)
add_test(NAME musikcore.unit.list_completion COMMAND musikcore_list_completion_test)
set_tests_properties(musikcore.unit.list_completion PROPERTIES LABELS "unit;musikcore;abi;contract")
