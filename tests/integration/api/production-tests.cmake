add_executable(musikcore_wrapper_lifetime_test "${CMAKE_CURRENT_LIST_DIR}/wrapper-lifetime.cpp")
target_include_directories(musikcore_wrapper_lifetime_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_features(musikcore_wrapper_lifetime_test PRIVATE cxx_std_17)
target_link_libraries(musikcore_wrapper_lifetime_test PRIVATE musikcore Threads::Threads)
add_dependencies(musikcube_integration_tests musikcore_wrapper_lifetime_test)
add_test(NAME musikcore.integration.api.wrapper_lifetime COMMAND "${CMAKE_COMMAND}"
  "-DRUNNER=${isolated_test_command}" "-DHELPER=$<TARGET_FILE:musikcore_wrapper_lifetime_test>"
  -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-wrapper-lifetime.cmake")
set_tests_properties(musikcore.integration.api.wrapper_lifetime PROPERTIES LABELS "integration;musikcore;abi;contract")

add_executable(musikcore_example_remote
  "${PROJECT_SOURCE_DIR}/src/examples/core-remote.c")
target_link_libraries(musikcore_example_remote PRIVATE musikcore Threads::Threads)
set_target_properties(musikcore_example_remote PROPERTIES
  C_STANDARD 11 C_STANDARD_REQUIRED ON)
add_dependencies(musikcube_integration_tests musikcore_example_remote)

add_executable(musikcore_production_api_test
  "${CMAKE_CURRENT_LIST_DIR}/cpp-wrapper.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/cpp-wrapper-query.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/cpp-wrapper-playback.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/cpp-wrapper-production.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/query-support.cpp"
  fixture-library.cpp)
target_compile_definitions(musikcore_production_api_test PRIVATE MUSIKCORE_TEST_PRODUCTION_RUNTIME)
target_include_directories(musikcore_production_api_test PRIVATE
  "${PROJECT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}" ${VENDOR_INCLUDE_DIRECTORIES})
target_compile_features(musikcore_production_api_test PRIVATE cxx_std_20)
target_link_libraries(musikcore_production_api_test PRIVATE ${core_fixture_library} Threads::Threads)
if(WIN32)
  target_link_libraries(musikcore_production_api_test PRIVATE musikcube_windows ${windows_test_ssl} pdh psapi ws2_32 wldap32 comctl32)
endif()
add_dependencies(musikcube_integration_tests musikcube_seed_library musikcore_production_api_test)
set(indexed_fixture_arguments
  "-DNODE=${MUSIKCORE_TEST_NODE}"
  "-DSEED_SCRIPT=${PROJECT_SOURCE_DIR}/tests/scripts/seed-test-library.js"
  "-DISOLATED_RUNNER=${PROJECT_SOURCE_DIR}/tests/scripts/run-isolated-test.js"
  "-DBUILD_DIR=${PROJECT_BINARY_DIR}"
  "-DINDEXER=$<TARGET_FILE:musikcube_seed_library>")

set(indexed_arguments
  ${indexed_fixture_arguments}
  "-DCONSUMER_SANITIZERS=${sanitizers_flags}"
  "-DQUERY_TEST=$<TARGET_FILE:musikcore_abi_query_test>"
  "-DCPP_TEST=$<TARGET_FILE:musikcore_abi_cpp_test>"
  "-DPRODUCTION_TEST=$<TARGET_FILE:musikcore_production_api_test>"
  "-DC_EXAMPLE=$<TARGET_FILE:musikcore_example_c>"
  "-DCPP_EXAMPLE=$<TARGET_FILE:musikcore_example_cpp>"
  "-DREMOTE_TEST=$<TARGET_FILE:musikcore_remote_query_transport_test>")
set(indexed_script "${PROJECT_SOURCE_DIR}/tests/scripts/check-indexed-library.cmake")
function(add_indexed_seed fixture seconds output)
  set(seed "${PROJECT_BINARY_DIR}/tests/bin/${fixture}-$<CONFIG>.txt")
  set(test "musikcore.integration.api.${fixture}_seed")
  add_test(NAME "${test}" COMMAND "${CMAKE_COMMAND}" ${indexed_fixture_arguments}
    "-DWRITE_SEED=${seed}" "-DSEED_SECONDS=${seconds}" -P "${indexed_script}")
  set_tests_properties("${test}" PROPERTIES LABELS "integration;musikcore;api"
    FIXTURES_SETUP "${fixture}" TIMEOUT 90)
  set(${output} "-DREAD_SEED=${seed}" PARENT_SCOPE)
endfunction()

add_indexed_seed(indexed_library 1 indexed_seed)

add_executable(musikcore_library_settings_test "${CMAKE_CURRENT_LIST_DIR}/library-settings.cpp")
target_include_directories(musikcore_library_settings_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_features(musikcore_library_settings_test PRIVATE cxx_std_20)
target_link_libraries(musikcore_library_settings_test PRIVATE musikcore)
add_dependencies(musikcube_integration_tests musikcore_library_settings_test)
add_test(NAME musikcore.integration.api.library_settings COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_library_settings_test>")
set_tests_properties(musikcore.integration.api.library_settings PROPERTIES
  LABELS "integration;musikcore;api;library;contract" TIMEOUT 30)

add_executable(musikcore_smart_playlists_test "${CMAKE_CURRENT_LIST_DIR}/smart-playlists.c")
target_link_libraries(musikcore_smart_playlists_test PRIVATE musikcore musikcore_abi0_sqlite Threads::Threads)
set_target_properties(musikcore_smart_playlists_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
add_dependencies(musikcube_integration_tests musikcore_smart_playlists_test)
add_test(NAME musikcore.integration.api.smart_playlists COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_smart_playlists_test>" @origin)
set_tests_properties(musikcore.integration.api.smart_playlists PROPERTIES
  LABELS "integration;musikcore;api;library;contract" TIMEOUT 30)

add_executable(musikcore_isolated_contexts_test "${CMAKE_CURRENT_LIST_DIR}/isolated-contexts.cpp")
target_compile_features(musikcore_isolated_contexts_test PRIVATE cxx_std_17)
target_link_libraries(musikcore_isolated_contexts_test PRIVATE musikcore musikcore_abi0_sqlite Threads::Threads)
add_dependencies(musikcube_integration_tests musikcore_isolated_contexts_test)
add_test(NAME musikcore.integration.api.isolated_contexts COMMAND "${CMAKE_COMMAND}"
  ${indexed_fixture_arguments} "${indexed_seed}"
  "-DISOLATED_CONTEXTS=$<TARGET_FILE:musikcore_isolated_contexts_test>" -P "${indexed_script}")
set_tests_properties(musikcore.integration.api.isolated_contexts PROPERTIES
  LABELS "integration;musikcore;api;contract" FIXTURES_REQUIRED indexed_library TIMEOUT 30)

add_test(NAME musikcore.abi.indexed_query COMMAND "${CMAKE_COMMAND}"
  ${indexed_arguments} "${indexed_seed}" -P "${indexed_script}")
set_tests_properties(musikcore.abi.indexed_query PROPERTIES
  LABELS "integration;musikcore;api;contract" FIXTURES_REQUIRED indexed_library TIMEOUT 90)

if(CMAKE_SYSTEM_NAME STREQUAL CMAKE_HOST_SYSTEM_NAME AND
    CMAKE_SYSTEM_PROCESSOR STREQUAL CMAKE_HOST_SYSTEM_PROCESSOR)
  set(installed_plugin_args)
  if(TARGET nullout)
    list(APPEND installed_plugin_args "-DINSTALLED_TEST_PLUGIN=$<TARGET_FILE_NAME:nullout>")
    add_dependencies(musikcube_integration_tests nullout)
    if(TARGET server AND TARGET ffmpegdecoder)
      list(APPEND installed_plugin_args "-DINSTALLED_SERVER_PLUGIN=$<TARGET_FILE_NAME:server>")
      add_dependencies(musikcube_integration_tests server ffmpegdecoder)
    endif()
  endif()
  add_test(NAME musikcore.integration.api.installed_sdk COMMAND "${CMAKE_COMMAND}"
    ${indexed_arguments} "${indexed_seed}" "-DINSTALLED_SDK_SOURCE=${PROJECT_SOURCE_DIR}" "-DTEST_CONFIG=$<CONFIG>"
    ${installed_plugin_args} -P "${indexed_script}")
  set_tests_properties(musikcore.integration.api.installed_sdk PROPERTIES
    LABELS "integration;musikcore;api;packaging;contract" FIXTURES_REQUIRED indexed_library TIMEOUT 90)
endif()

# Preserve the public-only consumer and production adapter as separate
# processes while reporting each behavior independently through CTest.
foreach(mode IN ITEMS cpp production)
  if(mode STREQUAL "production")
    set(cases query search result_windows message_cleanup playback_commands
      remote_payloads browse_reads selected_backend)
    set(production ON)
  else()
    set(cases query search result_windows)
    set(production OFF)
  endif()
  foreach(case IN LISTS cases)
    set(name "musikcore.integration.api.${mode}.${case}")
    add_test(NAME "${name}" COMMAND "${CMAKE_COMMAND}" ${indexed_arguments}
      "${indexed_seed}"
      "-DWRAPPER_CASE=${case}" "-DWRAPPER_PRODUCTION=${production}" -P "${indexed_script}")
    set_tests_properties("${name}" PROPERTIES
      LABELS "integration;musikcore;api;contract"
      FIXTURES_REQUIRED indexed_library TIMEOUT 90)
  endforeach()
endforeach()
add_test(NAME musikcore.integration.api.backend_parity COMMAND "${CMAKE_COMMAND}"
  ${indexed_arguments} -DBACKEND_PARITY=ON -P "${indexed_script}")
set_tests_properties(musikcore.integration.api.backend_parity PROPERTIES
  LABELS "integration;musikcore;api;transport;contract" TIMEOUT 90)
