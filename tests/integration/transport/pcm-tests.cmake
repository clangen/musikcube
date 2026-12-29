if(TARGET ffmpegdecoder)
  add_library(musikcore_pcm_capture_output MODULE pcm-capture-output.cpp)
  target_include_directories(musikcore_pcm_capture_output PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/include")
  target_compile_features(musikcore_pcm_capture_output PRIVATE cxx_std_20)
  target_compile_definitions(musikcore_pcm_capture_output PRIVATE MC_BUILDING_PLUGIN)
  target_link_libraries(musikcore_pcm_capture_output PRIVATE Threads::Threads)
  if(WIN32)
    target_link_libraries(musikcore_pcm_capture_output PRIVATE musikcube_windows ws2_32)
  endif()

  set_target_properties(musikcore_pcm_capture_output PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures")

  if(APPLE)
    set_target_properties(musikcore_pcm_capture_output PROPERTIES SUFFIX ".dylib")
  endif()

  add_executable(musikcore_playback_pcm_test "${CMAKE_CURRENT_LIST_DIR}/playback-pcm.cpp")
  target_include_directories(musikcore_playback_pcm_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}" ${VENDOR_INCLUDE_DIRECTORIES})
  target_link_libraries(musikcore_playback_pcm_test PRIVATE ${core_fixture_library} Threads::Threads ${CMAKE_DL_LIBS})
  if(WIN32)
    target_link_libraries(musikcore_playback_pcm_test PRIVATE musikcube_windows)
    add_dependencies(musikcore_playback_pcm_test musikcube_runtime)
  endif()
  add_dependencies(musikcore_playback_pcm_test musikcore_pcm_capture_output ffmpegdecoder)
  add_dependencies(musikcube_integration_tests musikcore_playback_pcm_test)

  add_custom_target(musikcube_playback_benchmark
    COMMAND "${MUSIKCORE_TEST_NODE}" "${PROJECT_SOURCE_DIR}/tests/scripts/benchmark-playback.js"
      "${PROJECT_BINARY_DIR}" "$<TARGET_FILE:musikcore_playback_pcm_test>"
      "$<TARGET_FILE:musikcore_pcm_capture_output>"
    DEPENDS musikcore_playback_pcm_test
    USES_TERMINAL VERBATIM)

  if(TARGET httpdatastream)
    add_dependencies(musikcore_playback_pcm_test httpdatastream)
    foreach(mode IN ITEMS replace_playing_gapless replace_paused_gapless)
      add_test(NAME musikcore.integration.transport.http_${mode}_pcm COMMAND "${MUSIKCORE_TEST_NODE}"
        "${PROJECT_SOURCE_DIR}/tests/scripts/http-pcm-switch.js" "${CMAKE_CURRENT_BINARY_DIR}/bin/isolated"
        "$<TARGET_FILE:musikcore_playback_pcm_test>" "$<TARGET_FILE:musikcore_pcm_capture_output>"
        "$<TARGET_FILE:httpdatastream>" "${mode}")
      set_tests_properties(musikcore.integration.transport.http_${mode}_pcm PROPERTIES
        LABELS "integration;musikcore;transport;playback" TIMEOUT 35)
    endforeach()
  endif()
  foreach(mode IN ITEMS
      replace_playing_gapless replace_paused_gapless gapless crossfade crossfade_custom crossfade_invalid crossfade_format_change
      teardown seek seek_eof seek_tail completion replace_next
      paused_crossfade paused_runtime paused_short_runtime retired_crossfade failed_next_crossfade slow_skip
      late_outgoing failed_outgoing replaced_write overlapping_write outgoing_seek
      replace_paused_crossfade replace_stopped_crossfade replace_failed_crossfade seek_paused_crossfade
      cancel_open concurrent_interrupt output_queue_failure output_callback_failure
      gapless_control_failure crossfade_control_failure blocked_control)
    add_test(NAME musikcore.integration.transport.${mode}_pcm COMMAND "${MUSIKCORE_TEST_NODE}"
      "${PROJECT_SOURCE_DIR}/tests/scripts/run-isolated-test.js" "${CMAKE_CURRENT_BINARY_DIR}/bin/isolated"
      "$<TARGET_FILE:musikcore_playback_pcm_test>" --stage
      --plugin "$<TARGET_FILE:musikcore_pcm_capture_output>" "${mode}"
      "$<TARGET_FILE_NAME:musikcore_pcm_capture_output>" @origin)
    set_tests_properties(musikcore.integration.transport.${mode}_pcm PROPERTIES
      LABELS "integration;musikcore;transport;playback" TIMEOUT 35)
  endforeach()
  set_property(TEST musikcore.integration.transport.concurrent_interrupt_pcm APPEND PROPERTY LABELS contract)
  add_dependencies(musikcore_playback_pcm_test musikcore_byte_decoder)
  foreach(mode IN ITEMS decoder_contract decoder_drain read_ahead read_ahead_sustained read_ahead_seek
      read_ahead_failure stalled_seek stalled_stop stalled_failure uri_control_failure)
    add_test(NAME musikcore.integration.transport.${mode}_pcm COMMAND ${isolated_test_command}
      "$<TARGET_FILE:musikcore_playback_pcm_test>" --stage --plugin "$<TARGET_FILE:musikcore_byte_decoder>"
      --plugin "$<TARGET_FILE:musikcore_pcm_capture_output>" ${mode}
      "$<TARGET_FILE_NAME:musikcore_pcm_capture_output>" @origin)
    set_tests_properties(musikcore.integration.transport.${mode}_pcm PROPERTIES
      LABELS "integration;musikcore;transport;playback;contract" TIMEOUT 30)
  endforeach()
  add_test(NAME musikcore.integration.plugins.partial_media_create COMMAND ${isolated_test_command}
    "$<TARGET_FILE:musikcore_playback_pcm_test>" --expect-abort --stage
    --plugin "$<TARGET_FILE:musikcore_pcm_capture_output>" partial_media_create)
  set_tests_properties(musikcore.integration.plugins.partial_media_create PROPERTIES
    LABELS "integration;musikcore;plugins;contract" TIMEOUT 30
    PASS_REGULAR_EXPRESSION "failed media factory returned an instance"
    FAIL_REGULAR_EXPRESSION "fatal-test: stack unwound;Test failed")
  set_tests_properties(musikcore.integration.transport.paused_crossfade_pcm PROPERTIES TIMEOUT 25)
endif()
