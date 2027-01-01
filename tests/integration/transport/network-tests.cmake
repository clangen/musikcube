if(WIN32)
  set(http_test_backends windows)
  if(TARGET vendor::curl)
    list(APPEND http_test_backends curl)
  endif()
  foreach(backend IN LISTS http_test_backends)
    set(target musikcore_http_client_${backend}_test)
    add_executable(${target} "${CMAKE_CURRENT_LIST_DIR}/http-client.cpp"
      "${PROJECT_SOURCE_DIR}/src/musikcore/runtime/Dispatcher.cpp")
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_link_libraries(${target} PRIVATE musikcube_windows)
    if(backend STREQUAL "curl")
      target_compile_definitions(${target} PRIVATE MUSIKCORE_HTTP_TEST_CURL)
      target_link_libraries(${target} PRIVATE vendor::curl)
      set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/http-curl/$<CONFIG>")
      add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${PROJECT_SOURCE_DIR}/vendor/win64/dll/libcurl/libcurl.dll" "$<TARGET_FILE_DIR:${target}>" VERBATIM)
    else()
      target_compile_definitions(${target} PRIVATE MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
      target_link_libraries(${target} PRIVATE winhttp)
    endif()
    add_dependencies(musikcube_integration_tests ${target})
    add_test(NAME musikcore.integration.transport.http_client_${backend} COMMAND "${MUSIKCORE_TEST_NODE}"
      "${PROJECT_SOURCE_DIR}/tests/scripts/check-http-client.js" "$<TARGET_FILE:${target}>"
      "${PROJECT_SOURCE_DIR}/tests/support/tls/localhost-cert.pem"
      "${PROJECT_SOURCE_DIR}/tests/support/tls/localhost-key.pem")
    set_tests_properties(musikcore.integration.transport.http_client_${backend} PROPERTIES
      LABELS "integration;musikcore;transport;contract" TIMEOUT 20)
  endforeach()

  add_executable(musikcore_windows_websocket_tls_test
    "${CMAKE_CURRENT_LIST_DIR}/windows-websocket-tls.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/net/RawWebSocketClient.cpp")
  target_include_directories(musikcore_windows_websocket_tls_test PRIVATE "${PROJECT_SOURCE_DIR}/src/musikcore")
  target_compile_features(musikcore_windows_websocket_tls_test PRIVATE cxx_std_20)
  target_compile_definitions(musikcore_windows_websocket_tls_test PRIVATE MUSIKCORE_USE_ASIO_WINTLS)
  target_link_libraries(musikcore_windows_websocket_tls_test PRIVATE musikcube_windows Threads::Threads crypt32 secur32 ws2_32)
  add_dependencies(musikcube_integration_tests musikcore_windows_websocket_tls_test)
  add_test(NAME musikcore.integration.transport.windows_websocket_tls COMMAND "${MUSIKCORE_TEST_NODE}"
    "${PROJECT_SOURCE_DIR}/tests/scripts/check-windows-websocket-tls.js"
    "$<TARGET_FILE:musikcore_windows_websocket_tls_test>"
    "${PROJECT_SOURCE_DIR}/tests/support/tls/localhost-cert.pem"
    "${PROJECT_SOURCE_DIR}/tests/support/tls/localhost-key.pem")
  set_tests_properties(musikcore.integration.transport.windows_websocket_tls PROPERTIES
    LABELS "integration;musikcore;transport;contract" TIMEOUT 25)
endif()

if(NOT WIN32)
  add_executable(musikcore_http_client_curl_test "${CMAKE_CURRENT_LIST_DIR}/http-client.cpp"
      "${PROJECT_SOURCE_DIR}/src/musikcore/runtime/Dispatcher.cpp")
  target_include_directories(musikcore_http_client_curl_test PRIVATE "${PROJECT_SOURCE_DIR}/src" ${VENDOR_INCLUDE_DIRECTORIES})
  target_compile_features(musikcore_http_client_curl_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_http_client_curl_test PRIVATE ${MUSIKCORE_PLATFORM_LIBRARIES} Threads::Threads)
  add_dependencies(musikcube_integration_tests musikcore_http_client_curl_test)
  add_test(NAME musikcore.integration.transport.http_client_curl COMMAND "${MUSIKCORE_TEST_NODE}"
    "${PROJECT_SOURCE_DIR}/tests/scripts/check-http-client.js" "$<TARGET_FILE:musikcore_http_client_curl_test>"
    "${PROJECT_SOURCE_DIR}/tests/support/tls/localhost-cert.pem"
    "${PROJECT_SOURCE_DIR}/tests/support/tls/localhost-key.pem")
  set_tests_properties(musikcore.integration.transport.http_client_curl PROPERTIES
    LABELS "integration;musikcore;transport;contract" TIMEOUT 20)
endif()

function(add_remote_transport_test target)
  add_executable(${target} "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/remote-query-transport.cpp" fixture-library.cpp fail-new.cpp)
  target_include_directories(${target} PRIVATE
    "${PROJECT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}" ${VENDOR_INCLUDE_DIRECTORIES})
  target_link_libraries(${target} PRIVATE ${core_fixture_library} Threads::Threads)
  if(WIN32)
    target_link_libraries(${target} PRIVATE
      musikcube_windows ${windows_test_ssl} pdh psapi ws2_32 wldap32 comctl32)
  endif()
  add_dependencies(musikcube_integration_tests ${target})
endfunction()

add_remote_transport_test(musikcore_remote_query_transport_test)

# only the library tabs scenario needs the terminal frontend.
if(TARGET musikcube)
  add_remote_transport_test(musikcube_tui_libraries_test)
  target_include_directories(musikcube_tui_libraries_test PRIVATE "${PROJECT_SOURCE_DIR}/src/musikcube")
  target_sources(musikcube_tui_libraries_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src/musikcube/tui/app/util/LibraryConnections.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcube/tui/app/util/LayoutSettings.cpp")
  target_compile_definitions(musikcube_tui_libraries_test PRIVATE MUSIKCUBE_TEST_TUI_LIBRARIES)
  add_test(NAME musikcube.integration.tui.libraries COMMAND ${isolated_test_command}
    "$<TARGET_FILE:musikcube_tui_libraries_test>" --stage --tui-libraries)
  set_tests_properties(musikcube.integration.tui.libraries PROPERTIES
    LABELS "integration;musikcube;library;transport;contract" TIMEOUT 20)
endif()

add_test(NAME musikcore.abi.remote_query_transport COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_remote_query_transport_test>" --stage)
set_tests_properties(musikcore.abi.remote_query_transport PROPERTIES
  LABELS "integration;musikcore;abi;contract"
  TIMEOUT 20)
add_test(NAME musikcore.integration.transport.socket_worker COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_remote_query_transport_test>" --stage --socket-worker)
set_tests_properties(musikcore.integration.transport.socket_worker PROPERTIES
  LABELS "integration;musikcore;transport;contract" TIMEOUT 20)
add_test(NAME musikcore.integration.api.managed_remote COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_remote_query_transport_test>" --stage --managed
  "$<TARGET_FILE:musikcore_playback_remote_peer>")
set_tests_properties(musikcore.integration.api.managed_remote PROPERTIES
  LABELS "integration;musikcore;api;transport;contract" TIMEOUT 20)

add_test(NAME musikcore.integration.api.playback_mode_transport COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_remote_query_transport_test>" --stage --playback-mode)
set_tests_properties(musikcore.integration.api.playback_mode_transport PROPERTIES
  LABELS "integration;musikcore;api;transport;contract" TIMEOUT 25)

add_test(NAME musikcore.integration.api.playback_traffic COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_remote_query_transport_test>" --stage --playback-traffic)
set_tests_properties(musikcore.integration.api.playback_traffic PROPERTIES
  LABELS "integration;musikcore;api;transport;contract" TIMEOUT 20)

add_test(NAME musikcore.integration.api.isolated_remote_contexts COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_remote_query_transport_test>" --stage --isolated-contexts)
set_tests_properties(musikcore.integration.api.isolated_remote_contexts PROPERTIES
  LABELS "integration;musikcore;api;transport;contract" TIMEOUT 25)

add_test(NAME musikcore.integration.api.controller_selection COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_remote_query_transport_test>" --stage --controller-selection)
set_tests_properties(musikcore.integration.api.controller_selection PROPERTIES
  LABELS "integration;musikcore;api;transport;contract" TIMEOUT 25)

add_test(NAME musikcore.integration.api.remote_versions COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_remote_query_transport_test>" --stage --versions)
set_tests_properties(musikcore.integration.api.remote_versions PROPERTIES
  LABELS "integration;musikcore;api;transport;contract" TIMEOUT 20)

add_test(NAME musikcore.integration.api.remote_reconnect COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_remote_query_transport_test>" --stage --reconnect)
set_tests_properties(musikcore.integration.api.remote_reconnect PROPERTIES
  LABELS "integration;musikcore;api;transport;contract" TIMEOUT 20)

add_test(NAME musikcore.integration.api.shared_queue_file COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_remote_query_transport_test>" --stage --shared-queue-file)
set_tests_properties(musikcore.integration.api.shared_queue_file PROPERTIES
  LABELS "integration;musikcore;api;transport;contract" TIMEOUT 25)

add_test(NAME musikcore.integration.api.background_queue_restore COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_remote_query_transport_test>" --stage --background-queue)
set_tests_properties(musikcore.integration.api.background_queue_restore PROPERTIES
  LABELS "integration;musikcore;api;transport;contract" TIMEOUT 25)

# category paging uses the remote category protocol without client composition.
add_executable(musikcore_remote_categories_test "${CMAKE_CURRENT_LIST_DIR}/remote-categories.cpp")
target_include_directories(musikcore_remote_categories_test PRIVATE
  "${PROJECT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}" ${VENDOR_INCLUDE_DIRECTORIES})
target_link_libraries(musikcore_remote_categories_test PRIVATE ${core_fixture_library} Threads::Threads)
target_compile_features(musikcore_remote_categories_test PRIVATE cxx_std_17)
if(WIN32)
  target_link_libraries(musikcore_remote_categories_test PRIVATE
    musikcube_windows ${windows_test_ssl} pdh psapi ws2_32 wldap32 comctl32)
endif()
add_dependencies(musikcube_integration_tests musikcore_remote_categories_test)
add_test(NAME musikcore.integration.api.remote_categories COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_remote_categories_test>" --stage @origin)
set_tests_properties(musikcore.integration.api.remote_categories PROPERTIES
  LABELS "integration;musikcore;api;transport;contract" TIMEOUT 25)
