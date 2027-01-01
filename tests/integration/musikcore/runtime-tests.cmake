# Keep runtime hardening coverage native on macOS and Linux, without devices.
add_executable(musikcore_runtime_hardening_test
  "${CMAKE_CURRENT_LIST_DIR}/runtime-hardening.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/runtime-hardening-context.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/runtime-hardening-database.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/runtime-hardening-plugins.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/runtime-hardening-indexer.cpp"
  host-wakeup.cpp)
target_include_directories(musikcore_runtime_hardening_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
  "${sqlite_SOURCE_DIR}/sqlite" ${VENDOR_INCLUDE_DIRECTORIES})
target_link_libraries(musikcore_runtime_hardening_test PRIVATE ${core_fixture_library} Threads::Threads)
if(WIN32)
  target_link_libraries(musikcore_runtime_hardening_test PRIVATE musikcube_windows ${windows_test_ssl} pdh psapi ws2_32 wldap32 comctl32)
endif()
add_dependencies(musikcube_integration_tests musikcore_runtime_hardening_test)
if(TARGET server)
  add_executable(musikcore_server_fields_test ../unit/musikcore/server-fields.cpp
    "${PROJECT_SOURCE_DIR}/src/plugins/server/WebSocketJson.cpp")
  target_include_directories(musikcore_server_fields_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src" ${VENDOR_INCLUDE_DIRECTORIES})
  target_link_libraries(musikcore_server_fields_test PRIVATE musikcore)
  target_compile_features(musikcore_server_fields_test PRIVATE cxx_std_20)
  add_dependencies(musikcube_unit_tests musikcore_server_fields_test)
  add_test(NAME musikcore.unit.plugins.server_fields COMMAND musikcore_server_fields_test)
  set_tests_properties(musikcore.unit.plugins.server_fields PROPERTIES LABELS "unit;musikcore;plugins;server;contract")

  target_sources(musikcore_runtime_hardening_test PRIVATE
    ../integration/plugins/server-transcode.cpp
    "${PROJECT_SOURCE_DIR}/src/plugins/server/ServerMedia.cpp"
    "${PROJECT_SOURCE_DIR}/src/plugins/server/BlockingTranscoder.cpp"
    "${PROJECT_SOURCE_DIR}/src/plugins/server/TranscodingAudioDataStream.cpp")
  target_compile_definitions(musikcore_runtime_hardening_test PRIVATE TEST_SERVER_TRANSCODE)
  add_dependencies(musikcore_runtime_hardening_test musikcore_byte_decoder)

  # load the server with the same shared runtime that owns its application handles.
  add_executable(musikcore_server_playback_test ../integration/plugins/server-playback.cpp)
  target_link_libraries(musikcore_server_playback_test PRIVATE musikcore ${CMAKE_DL_LIBS})
  target_compile_features(musikcore_server_playback_test PRIVATE cxx_std_17)
  add_dependencies(musikcore_server_playback_test server)
  add_dependencies(musikcube_integration_tests musikcore_server_playback_test)
  add_test(NAME musikcore.integration.server.playback_service COMMAND ${isolated_test_command}
    "$<TARGET_FILE:musikcore_server_playback_test>" "$<TARGET_FILE:server>")
  set_tests_properties(musikcore.integration.server.playback_service PROPERTIES
    LABELS "integration;server;plugins;contract" TIMEOUT 30)
  set(server_encoder_fixture)
  if(TARGET stockencoders)
    target_compile_definitions(musikcore_runtime_hardening_test PRIVATE TEST_SERVER_STOCK_ENCODER)
    add_dependencies(musikcore_runtime_hardening_test stockencoders)
    set(server_encoder_fixture --plugin "$<TARGET_FILE:stockencoders>")
  endif()
  add_test(NAME musikcore.integration.server.transcode_body COMMAND ${isolated_test_command}
    "$<TARGET_FILE:musikcore_runtime_hardening_test>" --stage --plugin "$<TARGET_FILE:musikcore_byte_decoder>" ${server_encoder_fixture} server_transcode)
  set_tests_properties(musikcore.integration.server.transcode_body PROPERTIES LABELS "integration;server;audio;contract" TIMEOUT 30)
endif()
foreach(case IN ITEMS services plugin_directory registry startup owner write_transactions read_isolation independent_library_workers locked_read_shutdown database_failure)
  add_test(NAME musikcore.integration.runtime.${case} COMMAND ${isolated_test_command}
    "$<TARGET_FILE:musikcore_runtime_hardening_test>" --stage ${case})
  set_tests_properties(musikcore.integration.runtime.${case} PROPERTIES
    LABELS "integration;musikcore;runtime;contract" TIMEOUT 30)
endforeach()

foreach(mode IN ITEMS indexer_cancel indexer_delivery indexer_progress_failure)
  add_test(NAME musikcore.integration.runtime.${mode} COMMAND ${isolated_test_command}
    "$<TARGET_FILE:musikcore_runtime_hardening_test>" --stage ${mode})
  set_tests_properties(musikcore.integration.runtime.${mode} PROPERTIES
    LABELS "integration;musikcore;runtime;indexer;contract" TIMEOUT 30)
endforeach()

foreach(mode IN ITEMS indexer_start_failure indexer_finish_failure)
  add_test(NAME musikcore.integration.runtime.${mode} COMMAND ${isolated_test_command}
    "$<TARGET_FILE:musikcore_runtime_hardening_test>" --expect-abort --stage ${mode})
  set_tests_properties(musikcore.integration.runtime.${mode} PROPERTIES
    LABELS "integration;musikcore;runtime;indexer;contract" TIMEOUT 30
    PASS_REGULAR_EXPRESSION "could not deliver required indexer event"
    FAIL_REGULAR_EXPRESSION "Test failed")
endforeach()

add_library(musikcore_runtime_indexer MODULE "${CMAKE_CURRENT_LIST_DIR}/runtime-indexer-plugin.cpp")
target_include_directories(musikcore_runtime_indexer PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/include")
target_compile_definitions(musikcore_runtime_indexer PRIVATE MC_BUILDING_PLUGIN)
set_target_properties(musikcore_runtime_indexer PROPERTIES
  ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/runtime-indexer"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/runtime-indexer"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/runtime-indexer")
if(APPLE)
  set_target_properties(musikcore_runtime_indexer PROPERTIES SUFFIX ".dylib")
endif()
add_dependencies(musikcore_runtime_hardening_test musikcore_runtime_indexer)
add_test(NAME musikcore.integration.runtime.indexer_provider_cancel COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_runtime_hardening_test>" --stage --plugin "$<TARGET_FILE:musikcore_runtime_indexer>"
  indexer_provider_cancel)
set_tests_properties(musikcore.integration.runtime.indexer_provider_cancel PROPERTIES
  LABELS "integration;musikcore;runtime;indexer;contract" TIMEOUT 30)

add_library(musikcore_runtime_tag MODULE "${CMAKE_CURRENT_LIST_DIR}/runtime-tag-plugin.cpp")
target_include_directories(musikcore_runtime_tag PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_compile_definitions(musikcore_runtime_tag PRIVATE MC_BUILDING_PLUGIN)
set_target_properties(musikcore_runtime_tag PROPERTIES
  ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/runtime-tag"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/runtime-tag"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/runtime-tag")
if(APPLE)
  set_target_properties(musikcore_runtime_tag PROPERTIES SUFFIX ".dylib")
endif()
add_dependencies(musikcore_runtime_hardening_test musikcore_runtime_tag)
foreach(mode IN ITEMS parallel_file_scan serial_file_scan)
  add_test(NAME musikcore.integration.runtime.${mode} COMMAND ${isolated_test_command}
    "$<TARGET_FILE:musikcore_runtime_hardening_test>" --stage --plugin "$<TARGET_FILE:musikcore_runtime_tag>" ${mode})
  set_tests_properties(musikcore.integration.runtime.${mode} PROPERTIES
    LABELS "integration;musikcore;runtime;indexer;contract" TIMEOUT 30)
endforeach()

# separate processes are essential: a static migration flag cannot survive them.
set(migration_media)
if(TARGET ffmpegdecoder AND (TARGET taglibreader OR TARGET taglib_plugin))
  add_dependencies(musikcore_runtime_hardening_test musikcube_seed_library ffmpegdecoder)
  if(TARGET taglibreader)
    set(runtime_tag_reader taglibreader)
  else()
    set(runtime_tag_reader taglib_plugin)
  endif()
  add_dependencies(musikcore_runtime_hardening_test ${runtime_tag_reader})
  list(APPEND migration_media "$<TARGET_FILE:musikcube_seed_library>" "${PROJECT_BINARY_DIR}")
endif()
add_test(NAME musikcore.integration.runtime.migration_scan COMMAND "${MUSIKCORE_TEST_NODE}"
  "${PROJECT_SOURCE_DIR}/tests/scripts/check-migration-scan.js" "${CMAKE_CURRENT_BINARY_DIR}/bin/isolated"
  "$<TARGET_FILE:musikcore_runtime_hardening_test>" ${migration_media})
set_tests_properties(musikcore.integration.runtime.migration_scan PROPERTIES
  LABELS "integration;musikcore;runtime;indexer;contract" TIMEOUT 45)

# a headless provider makes cache retirement testable without platform UI plugins.
add_library(musikcore_runtime_visualizer MODULE "${CMAKE_CURRENT_LIST_DIR}/runtime-visualizer-plugin.cpp")
target_compile_definitions(musikcore_runtime_visualizer PRIVATE MC_BUILDING_PLUGIN)
target_include_directories(musikcore_runtime_visualizer PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/include")
set_target_properties(musikcore_runtime_visualizer PROPERTIES
  ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/runtime-visualizer"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/runtime-visualizer"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/runtime-visualizer")
if(APPLE)
  set_target_properties(musikcore_runtime_visualizer PROPERTIES SUFFIX ".dylib")
endif()
add_dependencies(musikcore_runtime_hardening_test musikcore_runtime_visualizer)
add_test(NAME musikcore.integration.runtime.visualizer_session COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_runtime_hardening_test>" --stage
  --plugin "$<TARGET_FILE:musikcore_runtime_visualizer>" visualizer_session)
set_tests_properties(musikcore.integration.runtime.visualizer_session PROPERTIES
  LABELS "integration;musikcore;runtime;visualizer;contract" TIMEOUT 30)

# Old entry points must not be called during C plugin discovery.
add_library(musikcore_legacy_entry_fixture MODULE plugins/legacy-entry-sentinel.cpp)
target_include_directories(musikcore_legacy_entry_fixture PRIVATE "${PROJECT_SOURCE_DIR}/include")
set_target_properties(musikcore_legacy_entry_fixture PROPERTIES
  ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/legacy-entry"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/legacy-entry"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/legacy-entry")
if(APPLE)
  set_target_properties(musikcore_legacy_entry_fixture PROPERTIES SUFFIX ".dylib")
endif()
add_dependencies(musikcore_runtime_hardening_test musikcore_legacy_entry_fixture)

set(stream_sdk_plugins)
foreach(provider IN ITEMS gmedecoder openmptdecoder)
  set(target "${provider}")
  if(provider STREQUAL "openmptdecoder" AND TARGET libopenmptdecoder)
    set(target libopenmptdecoder)
  endif()
  if(TARGET ${target})
    list(APPEND stream_sdk_plugins --plugin "$<TARGET_FILE:${target}>")
    target_compile_definitions(musikcore_runtime_hardening_test PRIVATE TEST_STREAM_${provider})
    add_dependencies(musikcore_runtime_hardening_test ${target})
  endif()
endforeach()
add_test(NAME musikcore.integration.runtime.stream_sdk_contract COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_runtime_hardening_test>" --stage
  --plugin "$<TARGET_FILE:musikcore_legacy_entry_fixture>" ${stream_sdk_plugins} stream_sdk_contract)
set_tests_properties(musikcore.integration.runtime.stream_sdk_contract PROPERTIES
  LABELS "integration;musikcore;plugin;runtime;contract" TIMEOUT 30)

add_test(NAME musikcore.integration.runtime.caches COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_runtime_hardening_test>" --stage caches)
set_tests_properties(musikcore.integration.runtime.caches PROPERTIES
  LABELS "integration;musikcore;runtime;contract" TIMEOUT 30)

if(UNIX AND TARGET musikcubed)
  add_dependencies(musikcube_integration_tests musikcubed)
  add_test(NAME musikcubed.integration.lifecycle COMMAND "${MUSIKCORE_TEST_NODE}"
    "${PROJECT_SOURCE_DIR}/tests/scripts/check-daemon.js" "${CMAKE_CURRENT_BINARY_DIR}/bin/isolated"
    "$<TARGET_FILE:musikcubed>" "$<TARGET_FILE:musikcore_indexer_gate>")
  set_tests_properties(musikcubed.integration.lifecycle PROPERTIES
    LABELS "integration;musikcubed;runtime;contract" TIMEOUT 20)
endif()

# offline startup must not contact a saved remote before the host opts in.
add_executable(musikcore_runtime_local_startup_test "${CMAKE_CURRENT_LIST_DIR}/runtime-local-startup.cpp")
target_include_directories(musikcore_runtime_local_startup_test PRIVATE
  "${PROJECT_SOURCE_DIR}/src" ${VENDOR_INCLUDE_DIRECTORIES})
target_link_libraries(musikcore_runtime_local_startup_test PRIVATE ${core_fixture_library} Threads::Threads)
target_compile_features(musikcore_runtime_local_startup_test PRIVATE cxx_std_17)
if(WIN32)
  target_link_libraries(musikcore_runtime_local_startup_test PRIVATE
    musikcube_windows ${windows_test_ssl} pdh psapi ws2_32 wldap32 comctl32)
endif()
add_dependencies(musikcube_integration_tests musikcore_runtime_local_startup_test)
add_test(NAME musikcore.integration.runtime.local_startup COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_runtime_local_startup_test>" --stage)
set_tests_properties(musikcore.integration.runtime.local_startup PROPERTIES
  LABELS "integration;musikcore;runtime;transport;contract" TIMEOUT 25)
