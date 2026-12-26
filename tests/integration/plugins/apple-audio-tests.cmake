# native hardware coverage also drives the public URI player through the
# existing decoder. the isolated runner protects user libraries/settings.
if(APPLE AND TARGET coreaudioout AND TARGET ffmpegdecoder)
  set(player_source "${PROJECT_SOURCE_DIR}/src/musikcore/audio/Player.cpp")
  add_executable(musikcore_coreaudio_output_test "${CMAKE_CURRENT_LIST_DIR}/coreaudio-output.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/coreaudio-timeout.cpp" host-wakeup.cpp)
  # Only this diagnostic can inspect the internal player and ring counters.
  set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/coreaudio-timeout.cpp" APPEND PROPERTY COMPILE_OPTIONS -fno-access-control)
  # Keep the wait call sites identifiable in optimized CI builds.
  set_property(SOURCE "${player_source}" TARGET_DIRECTORY musikcore_objects APPEND PROPERTY COMPILE_OPTIONS -gline-tables-only)
  target_compile_definitions(musikcore_coreaudio_output_test PRIVATE
    CORE_AUDIO_SAMPLE_SCRIPT="${CMAKE_CURRENT_LIST_DIR}/coreaudio-sample.py"
    CORE_AUDIO_PLAYER_SOURCE="${player_source}"
    CORE_AUDIO_TEST_BINARY="$<TARGET_FILE:musikcore_coreaudio_output_test>")
  add_custom_command(TARGET musikcore_coreaudio_output_test POST_BUILD
    COMMAND dsymutil "$<TARGET_FILE:musikcore_coreaudio_output_test>" VERBATIM)
  target_include_directories(musikcore_coreaudio_output_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/include")
  target_compile_features(musikcore_coreaudio_output_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_coreaudio_output_test PRIVATE ${core_fixture_library} Threads::Threads ${CMAKE_DL_LIBS})
  add_dependencies(musikcore_coreaudio_output_test coreaudioout ffmpegdecoder)
  add_dependencies(musikcube_integration_tests musikcore_coreaudio_output_test)
  add_test(NAME musikcore.integration.plugins.coreaudio_output COMMAND ${isolated_test_command}
    "$<TARGET_FILE:musikcore_coreaudio_output_test>" "$<TARGET_FILE:coreaudioout>" "$<TARGET_FILE:ffmpegdecoder>")
  set_tests_properties(musikcore.integration.plugins.coreaudio_output PROPERTIES
    LABELS "integration;musikcore;plugins;audio;hardware;contract" SKIP_RETURN_CODE 77 TIMEOUT 30)
endif()


if(APPLE AND TARGET coreaudioout)
  add_executable(musikcore_coreaudio_render_test
    ../unit/musikcore/coreaudio-render.cpp
    "${PROJECT_SOURCE_DIR}/src/plugins/coreaudioout/CoreAudioOut.cpp"
    "${PROJECT_SOURCE_DIR}/src/plugins/coreaudioout/MacOSAudioPlatform.cpp")
  target_include_directories(musikcore_coreaudio_render_test PRIVATE "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/src")
  target_compile_features(musikcore_coreaudio_render_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_coreaudio_render_test PRIVATE
    ${CORE_AUDIO_LIBRARY} ${AUDIO_TOOLBOX_LIBRARY} ${CORE_FOUNDATION_LIBRARY} Threads::Threads)
  add_dependencies(musikcube_unit_tests musikcore_coreaudio_render_test)
  add_test(NAME musikcore.unit.plugins.coreaudio_render COMMAND musikcore_coreaudio_render_test)
  set_tests_properties(musikcore.unit.plugins.coreaudio_render PROPERTIES
    LABELS "unit;musikcore;plugins;audio;contract" TIMEOUT 10)
endif()

if(APPLE AND TARGET portaudioout)
  add_executable(musikcore_portaudio_failure_test
    ../unit/musikcore/portaudio-output.cpp "${PROJECT_SOURCE_DIR}/src/plugins/portaudioout/PortAudioOut.cpp")
  target_include_directories(musikcore_portaudio_failure_test PRIVATE
    "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/src" "${PORTAUDIO_INCLUDE_DIR}")
  target_compile_features(musikcore_portaudio_failure_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_portaudio_failure_test PRIVATE Threads::Threads)
  add_dependencies(musikcube_unit_tests musikcore_portaudio_failure_test)
  add_test(NAME musikcore.unit.plugins.portaudio_failure COMMAND musikcore_portaudio_failure_test)
  set_tests_properties(musikcore.unit.plugins.portaudio_failure PROPERTIES
    LABELS "unit;musikcore;plugins;audio;contract" TIMEOUT 10)

  add_executable(musikcore_portaudio_output_test "${CMAKE_CURRENT_LIST_DIR}/portaudio-output.cpp")
  target_include_directories(musikcore_portaudio_output_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
  target_compile_features(musikcore_portaudio_output_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_portaudio_output_test PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  add_dependencies(musikcore_portaudio_output_test portaudioout)
  add_dependencies(musikcube_integration_tests musikcore_portaudio_output_test)
  add_test(NAME musikcore.integration.plugins.portaudio_output
    COMMAND musikcore_portaudio_output_test "$<TARGET_FILE:portaudioout>")
  set_tests_properties(musikcore.integration.plugins.portaudio_output PROPERTIES
    LABELS "integration;musikcore;plugins;audio;hardware;contract" SKIP_RETURN_CODE 77 TIMEOUT 30)
endif()

if(APPLE AND TARGET macosmediakeys)
  find_library(MACOS_MEDIA_KEYS_APPKIT AppKit REQUIRED)
  add_executable(musikcore_macos_media_keys_test "${CMAKE_CURRENT_LIST_DIR}/macos-media-keys.mm")
  target_include_directories(musikcore_macos_media_keys_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
  target_compile_features(musikcore_macos_media_keys_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_macos_media_keys_test PRIVATE ${MACOS_MEDIA_KEYS_APPKIT} ${CMAKE_DL_LIBS})
  add_dependencies(musikcore_macos_media_keys_test macosmediakeys)
  add_dependencies(musikcube_integration_tests musikcore_macos_media_keys_test)
  add_test(NAME musikcore.integration.plugins.macos_media_keys
    COMMAND "$<TARGET_FILE:musikcore_macos_media_keys_test>" "$<TARGET_FILE:macosmediakeys>")
  set_tests_properties(musikcore.integration.plugins.macos_media_keys PROPERTIES
    LABELS "integration;musikcore;plugins;contract" SKIP_RETURN_CODE 77 TIMEOUT 30)
endif()
