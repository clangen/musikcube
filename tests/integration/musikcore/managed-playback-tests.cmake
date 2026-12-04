if(TARGET nullout AND TARGET ffmpegdecoder AND (TARGET taglibreader OR TARGET taglib_plugin))
  add_executable(musikcore_plugin_playback_test "${CMAKE_CURRENT_LIST_DIR}/plugin-playback.cpp")
  target_include_directories(musikcore_plugin_playback_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}" ${VENDOR_INCLUDE_DIRECTORIES})
  target_link_libraries(musikcore_plugin_playback_test PRIVATE ${core_fixture_library} Threads::Threads)
  if(WIN32)
    target_link_libraries(musikcore_plugin_playback_test PRIVATE musikcube_windows)
  endif()
  add_dependencies(musikcore_plugin_playback_test nullout musikcube_seed_library)
  add_dependencies(musikcube_integration_tests musikcore_plugin_playback_test)
  add_test(NAME musikcore.integration.plugin.playback_reload COMMAND "${CMAKE_COMMAND}"
    ${indexed_fixture_arguments} "${indexed_seed}" "-DPLUGIN_PLAYBACK_TEST=$<TARGET_FILE:musikcore_plugin_playback_test>"
    "-DNULL_OUTPUT=$<TARGET_FILE:nullout>" -P "${indexed_script}")
  set_tests_properties(musikcore.integration.plugin.playback_reload PROPERTIES
    LABELS "integration;musikcore;plugin;playback" FIXTURES_REQUIRED indexed_catalog TIMEOUT 30)

  # use the shipping null device's pacing, locks and timing implementation.
  # the test build also signals the harness when a paced write returns.
  add_library(musikcore_observed_nullout SHARED
    "${PROJECT_SOURCE_DIR}/src/plugins/nullout/plugin.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/observed-null-output.cpp")
  target_compile_features(musikcore_observed_nullout PRIVATE cxx_std_17)
  target_compile_definitions(musikcore_observed_nullout PRIVATE MC_BUILDING_PLUGIN MUSIKCORE_TEST_OBSERVE_NULL_WRITES)
  target_include_directories(musikcore_observed_nullout PRIVATE "${PROJECT_SOURCE_DIR}/include")
  target_link_libraries(musikcore_observed_nullout PRIVATE Threads::Threads)
  set_target_properties(musikcore_observed_nullout PROPERTIES OUTPUT_NAME nullout
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/observed-nullout"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/observed-nullout"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/observed-nullout")

  add_executable(musikcore_managed_runtime_test "${CMAKE_CURRENT_LIST_DIR}/managed-runtime.cpp")
  target_link_libraries(musikcore_managed_runtime_test PRIVATE musikcore Threads::Threads ${CMAKE_DL_LIBS})
  target_compile_features(musikcore_managed_runtime_test PRIVATE cxx_std_20)
  if(WIN32)
    target_link_libraries(musikcore_managed_runtime_test PRIVATE musikcube_windows ws2_32)
    target_compile_definitions(musikcore_managed_runtime_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  endif()
  add_dependencies(musikcore_managed_runtime_test musikcore_observed_nullout musikcube_seed_library)
  add_dependencies(musikcube_integration_tests musikcore_managed_runtime_test)
  set(managed_runtime_plugins)
  if(TARGET supereqdsp)
    add_dependencies(musikcore_managed_runtime_test supereqdsp)
    list(APPEND managed_runtime_plugins "-DEQUALIZER_PLUGIN=$<TARGET_FILE:supereqdsp>")
  endif()
  if(TARGET server)
    add_dependencies(musikcore_managed_runtime_test server)
    list(APPEND managed_runtime_plugins "-DSERVER_PLUGIN=$<TARGET_FILE:server>")
  endif()
  add_test(NAME musikcore.integration.api.managed_runtime COMMAND "${CMAKE_COMMAND}"
    ${indexed_fixture_arguments} "${indexed_seed}" "-DMANAGED_RUNTIME_TEST=$<TARGET_FILE:musikcore_managed_runtime_test>"
    ${managed_runtime_plugins}
    "-DNULL_OUTPUT=$<TARGET_FILE:musikcore_observed_nullout>" -P "${indexed_script}")
  set_tests_properties(musikcore.integration.api.managed_runtime PROPERTIES
    LABELS "integration;musikcore;runtime;contract" FIXTURES_REQUIRED indexed_catalog TIMEOUT 30)
  add_test(NAME musikcore.integration.api.playback_without_indexer COMMAND "${CMAKE_COMMAND}"
    ${indexed_fixture_arguments} "${indexed_seed}" "-DMANAGED_RUNTIME_TEST=$<TARGET_FILE:musikcore_managed_runtime_test>"
    ${managed_runtime_plugins} -DPLAYBACK_ONLY=ON
    "-DNULL_OUTPUT=$<TARGET_FILE:musikcore_observed_nullout>" -P "${indexed_script}")
  set_tests_properties(musikcore.integration.api.playback_without_indexer PROPERTIES
    LABELS "integration;musikcore;runtime;playback;contract" FIXTURES_REQUIRED indexed_catalog TIMEOUT 30)
  if(TARGET server AND TARGET httpdatastream)
    add_indexed_seed(indexed_remote_catalog 4 indexed_remote_seed)
    add_dependencies(musikcore_managed_runtime_test httpdatastream)
    add_test(NAME musikcore.integration.api.remote_audio COMMAND "${CMAKE_COMMAND}"
      ${indexed_fixture_arguments} "${indexed_remote_seed}" "-DMANAGED_RUNTIME_TEST=$<TARGET_FILE:musikcore_managed_runtime_test>"
      "-DSERVER_PLUGIN=$<TARGET_FILE:server>" "-DHTTP_DATASTREAM_PLUGIN=$<TARGET_FILE:httpdatastream>"
      "-DNULL_OUTPUT=$<TARGET_FILE:musikcore_observed_nullout>" -P "${indexed_script}")
    set_tests_properties(musikcore.integration.api.remote_audio PROPERTIES
      LABELS "integration;musikcore;transport;playback;contract" FIXTURES_REQUIRED indexed_remote_catalog TIMEOUT 30)
    if(TARGET stockencoders)
      add_dependencies(musikcore_managed_runtime_test stockencoders)
      foreach(mode IN ITEMS mp3 flac mp3_sync mp3_range_fallback mp3_no_cache)
        set(format "${mode}")
        set(sync OFF)
        set(range_fallback OFF)
        set(no_cache OFF)
        if(mode STREQUAL "mp3_sync")
          set(format mp3)
          set(sync ON)
        elseif(mode STREQUAL "mp3_range_fallback")
          set(format mp3)
          set(range_fallback ON)
        elseif(mode STREQUAL "mp3_no_cache")
          set(format mp3)
          set(no_cache ON)
        endif()
        add_test(NAME musikcore.integration.api.remote_transcode.${mode} COMMAND "${CMAKE_COMMAND}"
          ${indexed_fixture_arguments} "${indexed_remote_seed}" "-DMANAGED_RUNTIME_TEST=$<TARGET_FILE:musikcore_managed_runtime_test>"
          "-DSERVER_PLUGIN=$<TARGET_FILE:server>" "-DHTTP_DATASTREAM_PLUGIN=$<TARGET_FILE:httpdatastream>"
          "-DNULL_OUTPUT=$<TARGET_FILE:musikcore_observed_nullout>" "-DENCODER_PLUGIN=$<TARGET_FILE:stockencoders>"
          "-DTRANSCODE_FORMAT=${format}" "-DSYNCHRONOUS_TRANSCODE=${sync}"
          "-DRANGE_FALLBACK=${range_fallback}" "-DNO_TRANSCODE_CACHE=${no_cache}" -P "${indexed_script}")
        set_tests_properties(musikcore.integration.api.remote_transcode.${mode} PROPERTIES
          LABELS "integration;musikcore;transport;playback;contract" FIXTURES_REQUIRED indexed_remote_catalog TIMEOUT 30)
      endforeach()
    endif()
  endif()
endif()
