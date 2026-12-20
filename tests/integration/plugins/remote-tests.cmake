# a real C plugin verifies playback remote activation and shutdown order.
add_library(musikcore_playback_remote_fixture MODULE "${CMAKE_CURRENT_LIST_DIR}/playback-remote-plugin.cpp")
add_library(musikcore_playback_remote_peer MODULE "${CMAKE_CURRENT_LIST_DIR}/playback-remote-plugin.cpp")
# the private transport host can use the peer because it calls only host tables.
add_dependencies(musikcore_remote_query_transport_test musikcore_playback_remote_peer)
target_include_directories(musikcore_playback_remote_peer PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_compile_features(musikcore_playback_remote_peer PRIVATE cxx_std_17)
target_compile_definitions(musikcore_playback_remote_peer PRIVATE MUSIKCORE_TEST_REMOTE_PEER)
target_link_libraries(musikcore_playback_remote_peer PRIVATE Threads::Threads)
musikcube_apply_plugin_abi(musikcore_playback_remote_peer)
set_target_properties(musikcore_playback_remote_peer PROPERTIES
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/playback-remote-peer"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/playback-remote-peer")
target_include_directories(musikcore_playback_remote_fixture PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_compile_features(musikcore_playback_remote_fixture PRIVATE cxx_std_17)
target_link_libraries(musikcore_playback_remote_fixture PRIVATE musikcore Threads::Threads)
musikcube_apply_plugin_abi(musikcore_playback_remote_fixture)
set_target_properties(musikcore_playback_remote_fixture PROPERTIES
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/playback-remote"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/playback-remote")
# fixtures load both from the build tree and from staged runtime/plugins.
if(MUSIKCUBE_PLUGIN_RPATH)
  set_target_properties(musikcore_playback_remote_fixture PROPERTIES
    INSTALL_RPATH "${MUSIKCUBE_PLUGIN_RPATH};$ORIGIN/../../../../../bin")
endif()
if(APPLE)
  set_target_properties(musikcore_playback_remote_fixture PROPERTIES SUFFIX ".dylib")
  set_target_properties(musikcore_playback_remote_peer PROPERTIES SUFFIX ".dylib")
endif()
add_executable(musikcore_playback_remote_lifecycle_test "${CMAKE_CURRENT_LIST_DIR}/playback-remote.cpp" host-wakeup.cpp)
target_include_directories(musikcore_playback_remote_lifecycle_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_compile_features(musikcore_playback_remote_lifecycle_test PRIVATE cxx_std_17)
# the host and the plugin that takes playback handles must share one runtime.
target_link_libraries(musikcore_playback_remote_lifecycle_test PRIVATE musikcore Threads::Threads)
if(WIN32)
  target_link_libraries(musikcore_playback_remote_lifecycle_test PRIVATE
    musikcube_windows ${windows_test_ssl} pdh psapi ws2_32 wldap32 comctl32)
endif()
add_dependencies(musikcore_playback_remote_lifecycle_test musikcore_playback_remote_fixture musikcore_playback_remote_peer
  musikcore_legacy_entry_fixture nullout)
add_dependencies(musikcube_integration_tests musikcore_playback_remote_lifecycle_test)
add_test(NAME musikcore.integration.plugins.playback_remote_lifecycle
  COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_playback_remote_lifecycle_test>"
    --stage-minimal --plugin "$<TARGET_FILE:musikcore_playback_remote_fixture>" --plugin "$<TARGET_FILE:musikcore_legacy_entry_fixture>"
    --plugin "$<TARGET_FILE:nullout>")
set_tests_properties(musikcore.integration.plugins.playback_remote_lifecycle PROPERTIES
  LABELS "integration;musikcore;plugins;contract" TIMEOUT 30)
add_test(NAME musikcore.integration.plugins.playback_remote_stop_order
  COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_playback_remote_lifecycle_test>"
    --stage-minimal --plugin "$<TARGET_FILE:musikcore_playback_remote_fixture>"
    --plugin "$<TARGET_FILE:musikcore_playback_remote_peer>" --plugin "$<TARGET_FILE:nullout>" two)
set_tests_properties(musikcore.integration.plugins.playback_remote_stop_order PROPERTIES
  LABELS "integration;musikcore;plugins;contract" TIMEOUT 30)
add_test(NAME musikcore.integration.plugins.playback_remote_reload
  COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_playback_remote_lifecycle_test>"
    --stage-minimal --plugin "$<TARGET_FILE:musikcore_playback_remote_fixture>"
    --plugin "$<TARGET_FILE:musikcore_playback_remote_peer>" --plugin "$<TARGET_FILE:nullout>" reload)
set_tests_properties(musikcore.integration.plugins.playback_remote_reload PROPERTIES
  LABELS "integration;musikcore;plugins;contract" TIMEOUT 30)
add_test(NAME musikcore.integration.plugins.playback_remote_worker_join
  COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_playback_remote_lifecycle_test>"
    --stage-minimal --plugin "$<TARGET_FILE:musikcore_playback_remote_fixture>" --plugin "$<TARGET_FILE:nullout>" worker-join)
set_tests_properties(musikcore.integration.plugins.playback_remote_worker_join PROPERTIES
  LABELS "integration;musikcore;plugins;contract" TIMEOUT 15)
if(UNIX)
  add_test(NAME musikcore.integration.plugins.playback_remote_startup_rollback
    COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_playback_remote_lifecycle_test>"
      --stage-minimal --plugin "$<TARGET_FILE:musikcore_playback_remote_fixture>"
      --plugin "$<TARGET_FILE:musikcore_playback_remote_peer>" --plugin "$<TARGET_FILE:nullout>" startup-failure)
  set_tests_properties(musikcore.integration.plugins.playback_remote_startup_rollback PROPERTIES
    LABELS "integration;musikcore;plugins;contract" TIMEOUT 30)
endif()
add_test(NAME musikcore.integration.plugins.playback_remote_factory_throws
  COMMAND "${CMAKE_COMMAND}"
    "-DNODE=${MUSIKCORE_TEST_NODE}"
    "-DRUNNER=${PROJECT_SOURCE_DIR}/tests/scripts/run-isolated-test.js"
    "-DROOT=${CMAKE_CURRENT_BINARY_DIR}/bin/isolated"
    "-DTEST_BINARY=$<TARGET_FILE:musikcore_playback_remote_lifecycle_test>"
    "-DPLUGIN=$<TARGET_FILE:musikcore_playback_remote_fixture>"
    "-DOUTPUT=$<TARGET_FILE:nullout>"
    -DMODE=throw
    -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-playback-remote-fatal.cmake")
set_tests_properties(musikcore.integration.plugins.playback_remote_factory_throws PROPERTIES
  LABELS "integration;musikcore;plugins;contract" TIMEOUT 30)
add_test(NAME musikcore.integration.plugins.playback_remote_start_throws
  COMMAND "${CMAKE_COMMAND}"
    "-DNODE=${MUSIKCORE_TEST_NODE}"
    "-DRUNNER=${PROJECT_SOURCE_DIR}/tests/scripts/run-isolated-test.js"
    "-DROOT=${CMAKE_CURRENT_BINARY_DIR}/bin/isolated"
    "-DTEST_BINARY=$<TARGET_FILE:musikcore_playback_remote_lifecycle_test>"
    "-DPLUGIN=$<TARGET_FILE:musikcore_playback_remote_fixture>"
    "-DOUTPUT=$<TARGET_FILE:nullout>"
    -DMODE=throw-start
    -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-playback-remote-fatal.cmake")
set_tests_properties(musikcore.integration.plugins.playback_remote_start_throws PROPERTIES
  LABELS "integration;musikcore;plugins;contract" TIMEOUT 30)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET mpris)
  find_program(MUSIKCORE_DBUS_RUN_SESSION dbus-run-session)
  if(MUSIKCORE_DBUS_RUN_SESSION)
    if(USE_ELOGIND)
      set(mpris_test_library "libelogind >= 239.3")
    elseif(USE_BASU)
      set(mpris_test_library basu)
    else()
      set(mpris_test_library libsystemd)
    endif()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(MUSIKCORE_TEST_SDBUS REQUIRED IMPORTED_TARGET ${mpris_test_library})
    add_library(musikcore_mpris_stall SHARED
      "${PROJECT_SOURCE_DIR}/src/plugins/mpris/mpris.cpp"
      "${PROJECT_SOURCE_DIR}/src/plugins/mpris/dbus.cpp"
      "${PROJECT_SOURCE_DIR}/src/plugins/mpris/playback.cpp"
      "${PROJECT_SOURCE_DIR}/src/plugins/mpris/plugin.cpp"
      plugins/mpris-stall.cpp)
    target_include_directories(musikcore_mpris_stall PRIVATE "${PROJECT_SOURCE_DIR}/src/plugins/mpris")
    target_compile_definitions(musikcore_mpris_stall PRIVATE "$<TARGET_PROPERTY:mpris,INTERFACE_COMPILE_DEFINITIONS>")
    target_compile_features(musikcore_mpris_stall PRIVATE cxx_std_20)
    target_link_libraries(musikcore_mpris_stall PRIVATE musikcore PkgConfig::MUSIKCORE_TEST_SDBUS Threads::Threads)
    musikcube_apply_plugin_abi(musikcore_mpris_stall)
    set_target_properties(musikcore_mpris_stall PROPERTIES
      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/mpris-stall"
      BUILD_RPATH "$<TARGET_FILE_DIR:musikcore>")
    add_executable(musikcore_mpris_test "${CMAKE_CURRENT_LIST_DIR}/mpris.cpp")
    target_include_directories(musikcore_mpris_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
    target_compile_definitions(musikcore_mpris_test PRIVATE "$<TARGET_PROPERTY:mpris,INTERFACE_COMPILE_DEFINITIONS>")
    target_compile_features(musikcore_mpris_test PRIVATE cxx_std_20)
    target_link_libraries(musikcore_mpris_test PRIVATE PkgConfig::MUSIKCORE_TEST_SDBUS ${CMAKE_DL_LIBS} Threads::Threads)
    add_dependencies(musikcore_mpris_test mpris musikcore_mpris_stall)
    add_dependencies(musikcube_integration_tests musikcore_mpris_test)
    add_test(NAME musikcore.integration.plugins.mpris
      COMMAND "${MUSIKCORE_DBUS_RUN_SESSION}" -- "$<TARGET_FILE:musikcore_mpris_test>" "$<TARGET_FILE:mpris>")
    set_tests_properties(musikcore.integration.plugins.mpris PROPERTIES
      LABELS "integration;musikcore;plugins;contract" TIMEOUT 20)
    add_test(NAME musikcore.integration.plugins.mpris_artwork_stall
      COMMAND "${CMAKE_COMMAND}" -E env "LD_LIBRARY_PATH=$<TARGET_FILE_DIR:musikcore>"
        "${MUSIKCORE_DBUS_RUN_SESSION}" -- "$<TARGET_FILE:musikcore_mpris_test>"
        "$<TARGET_FILE:musikcore_mpris_stall>" stall)
    set_tests_properties(musikcore.integration.plugins.mpris_artwork_stall PROPERTIES
      LABELS "integration;musikcore;plugins;contract" TIMEOUT 20)
    add_executable(musikcore_mpris_runtime_test "${CMAKE_CURRENT_LIST_DIR}/mpris-runtime.cpp")
    target_include_directories(musikcore_mpris_runtime_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
    target_compile_definitions(musikcore_mpris_runtime_test PRIVATE "$<TARGET_PROPERTY:mpris,INTERFACE_COMPILE_DEFINITIONS>")
    target_compile_features(musikcore_mpris_runtime_test PRIVATE cxx_std_20)
    target_link_libraries(musikcore_mpris_runtime_test PRIVATE musikcore PkgConfig::MUSIKCORE_TEST_SDBUS Threads::Threads)
    add_dependencies(musikcore_mpris_runtime_test mpris nullout ffmpegdecoder taglibreader musikcube_seed_library)
    add_dependencies(musikcube_integration_tests musikcore_mpris_runtime_test)
    add_test(NAME musikcore.integration.plugins.mpris_runtime
      COMMAND "${MUSIKCORE_DBUS_RUN_SESSION}" -- "${CMAKE_COMMAND}"
        "-DNODE=${MUSIKCORE_TEST_NODE}" "-DSEED_SCRIPT=${PROJECT_SOURCE_DIR}/tests/scripts/seed-test-library.js"
        "-DISOLATED_RUNNER=${PROJECT_SOURCE_DIR}/tests/scripts/run-isolated-test.js"
        "-DBUILD_DIR=${PROJECT_BINARY_DIR}" "-DINDEXER=$<TARGET_FILE:musikcube_seed_library>"
        "-DNULL_OUTPUT=$<TARGET_FILE:nullout>" "-DMPRIS_PLUGIN=$<TARGET_FILE:mpris>"
        "-DMPRIS_RUNTIME_TEST=$<TARGET_FILE:musikcore_mpris_runtime_test>"
        -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-indexed-library.cmake")
    set_tests_properties(musikcore.integration.plugins.mpris_runtime PROPERTIES
      LABELS "integration;musikcore;plugins;contract" TIMEOUT 90)
  endif()
endif()
