if(UNIX AND NOT BUILD_STANDALONE AND NOT CMAKE_CROSSCOMPILING)
  add_test(NAME musikcube.integration.plugins.custom_prefixes
    COMMAND "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_LIST_DIR}/prefixes"
      -B "${CMAKE_CURRENT_BINARY_DIR}/plugin-prefixes"
      "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DSOURCE=${PROJECT_SOURCE_DIR}")
  set_tests_properties(musikcube.integration.plugins.custom_prefixes PROPERTIES
    LABELS "integration;musikcube;plugins;build" TIMEOUT 60)
endif()

# exercise the real virtual-URI providers when their optional codec libraries are installed.
if(TARGET taglibreader OR TARGET taglib_plugin OR TARGET ffmpegdecoder OR TARGET gmedecoder OR TARGET openmptdecoder OR TARGET libopenmptdecoder)
  add_executable(musikcore_codec_providers_test "${PROJECT_SOURCE_DIR}/tests/integration/plugins/codec-providers.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/io/LocalFileSource.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/plugin/AudioScratchBuffers.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/plugin/PluginRegistry.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/plugin/PluginModule.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/plugin/PluginDispatch.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/runtime/Dispatcher.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/common/version.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/api-impl/common/error.cpp")
  target_include_directories(musikcore_codec_providers_test PRIVATE "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/src"
  "${PROJECT_SOURCE_DIR}/src/3rdparty/include")
  target_compile_features(musikcore_codec_providers_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_codec_providers_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
  add_dependencies(musikcube_integration_tests musikcore_codec_providers_test)
  foreach(provider IN ITEMS taglibreader taglib_plugin ffmpegdecoder gmedecoder openmptdecoder libopenmptdecoder)
    if(TARGET ${provider})
      if(provider STREQUAL taglibreader OR provider STREQUAL taglib_plugin)
        set(family taglib)
        set(scenario taglib_metadata)
      elseif(provider STREQUAL ffmpegdecoder)
        set(family ffmpeg)
        set(scenario ffmpeg_resample)
      elseif(provider STREQUAL gmedecoder)
        set(scenario subsong_gme)
        set(family gme)
      else()
        set(openmpt_order_fixture ${provider})
        set(family openmpt)
        set(scenario subsong_openmpt)
      endif()
      add_dependencies(musikcore_codec_providers_test ${provider})
      add_test(NAME musikcore.integration.plugins.${scenario}
        COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_codec_providers_test>" --stage-minimal
        --plugin "$<TARGET_FILE:${provider}>" @origin "${family}")
      set_tests_properties(musikcore.integration.plugins.${scenario} PROPERTIES
        LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 20)
    endif()
  endforeach()

  # Generate real ASF streams without requiring an ASF muxer in the shipped decoder.
  if(TARGET ffmpegdecoder)
    find_program(MUSIKCORE_TEST_FFMPEG ffmpeg)
    if(MUSIKCORE_TEST_FFMPEG)
      foreach(codec IN ITEMS wmav1 wmav2)
        set(test "musikcore.integration.plugins.${codec}")
        add_test(NAME ${test}_seed COMMAND "${MUSIKCORE_TEST_FFMPEG}" -nostdin -v error -y
          -f lavfi -i sine=frequency=440:sample_rate=44100:duration=1 -ac 2 -c:a ${codec}
          "${CMAKE_CURRENT_BINARY_DIR}/${codec}.wma")
        add_test(NAME ${test} COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_codec_providers_test>"
          --stage-minimal --plugin "$<TARGET_FILE:ffmpegdecoder>" "${CMAKE_CURRENT_BINARY_DIR}" "${codec}.wma")
        set_tests_properties(${test}_seed PROPERTIES FIXTURES_SETUP ${codec})
        set_tests_properties(${test} PROPERTIES FIXTURES_REQUIRED ${codec})
        set_tests_properties(${test}_seed ${test} PROPERTIES LABELS "integration;musikcore;plugins;audio" TIMEOUT 20)
      endforeach()
    endif()
  endif()

  # only the bundled builds control GME's debug output.
  if(TARGET gmedecoder AND (BUILD_STANDALONE OR WIN32))
    set_tests_properties(musikcore.integration.plugins.subsong_gme PROPERTIES
      FAIL_REGULAR_EXPRESSION "write_unmapped")
  endif()

  # the video-only MP4 should be skipped without printing to the terminal.
  if(UNIX AND BUILD_STANDALONE AND TARGET taglibreader)
    set_tests_properties(musikcore.integration.plugins.taglib_metadata PROPERTIES
      FAIL_REGULAR_EXPRESSION "TagLib:")
  endif()

  if(TARGET ffmpegdecoder AND TARGET stockencoders)
    add_dependencies(musikcore_codec_providers_test stockencoders)
    foreach(format IN ITEMS flac opus ogg aac mp3)
      add_test(NAME musikcore.integration.plugins.streaming_seek.${format}
        COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_codec_providers_test>" --stage-minimal
        --plugin "$<TARGET_FILE:ffmpegdecoder>" --plugin "$<TARGET_FILE:stockencoders>" @origin "streaming.${format}")
      set_tests_properties(musikcore.integration.plugins.streaming_seek.${format} PROPERTIES
        LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 20)
    endforeach()
  endif()
  if(TARGET gmedecoder AND openmpt_order_fixture)
    add_test(NAME musikcore.integration.plugins.media_provider_order
      COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_codec_providers_test>" --stage-minimal
      --plugin "$<TARGET_FILE:gmedecoder>" --plugin "$<TARGET_FILE:${openmpt_order_fixture}>"
      --provider-order "$<TARGET_FILE_NAME:gmedecoder>" "$<TARGET_FILE_NAME:${openmpt_order_fixture}>")
    set_tests_properties(musikcore.integration.plugins.media_provider_order PROPERTIES
      LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 20)
  endif()
endif()

# exercise the real nested sources through the runtime when their optional libraries are installed.
add_library(musikcore_indexer_gate MODULE "${CMAKE_CURRENT_LIST_DIR}/indexer-gate-plugin.cpp")
target_include_directories(musikcore_indexer_gate PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_compile_features(musikcore_indexer_gate PRIVATE cxx_std_20)
target_link_libraries(musikcore_indexer_gate PRIVATE Threads::Threads)
musikcube_apply_plugin_abi(musikcore_indexer_gate)
set_target_properties(musikcore_indexer_gate PROPERTIES
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/indexer-gate"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/indexer-gate")
if(APPLE)
  set_target_properties(musikcore_indexer_gate PROPERTIES SUFFIX ".dylib")
endif()
add_executable(musikcore_indexer_gate_test "${CMAKE_CURRENT_LIST_DIR}/indexer-gate.cpp" host-wakeup.cpp)
target_include_directories(musikcore_indexer_gate_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
  "${sqlite_SOURCE_DIR}/sqlite")
target_link_libraries(musikcore_indexer_gate_test PRIVATE ${core_fixture_library} Threads::Threads)
target_compile_features(musikcore_indexer_gate_test PRIVATE cxx_std_20)
if(WIN32)
  target_link_libraries(musikcore_indexer_gate_test PRIVATE
    musikcube_windows ${windows_test_ssl} pdh psapi ws2_32 wldap32 comctl32)
endif()
add_dependencies(musikcore_indexer_gate_test musikcore_indexer_gate musikcore_runtime_tag)
add_dependencies(musikcube_integration_tests musikcore_indexer_gate_test)
foreach(mode IN ITEMS cancel fail database ignore metadata-rescan playlist playlist-validation validation-fail validation-cancel)
  add_test(NAME musikcore.integration.plugins.indexer_${mode}
    COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_indexer_gate_test>" --stage
    --plugin "$<TARGET_FILE:musikcore_indexer_gate>" "${mode}")
  set_tests_properties(musikcore.integration.plugins.indexer_${mode} PROPERTIES
    LABELS "integration;musikcore;plugins;indexer;contract" TIMEOUT 30)
endforeach()

add_test(NAME musikcore.integration.plugins.indexer_cache-rollback
  COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_indexer_gate_test>" --stage
  --plugin "$<TARGET_FILE:musikcore_indexer_gate>" --plugin "$<TARGET_FILE:musikcore_runtime_tag>" cache-rollback)
set_tests_properties(musikcore.integration.plugins.indexer_cache-rollback PROPERTIES
  LABELS "integration;musikcore;plugins;indexer;contract" TIMEOUT 30)

# a source that fails to initialize must stop before a scan can remove its tracks.
add_test(NAME musikcore.integration.plugins.indexer_create-fail
  COMMAND "${CMAKE_COMMAND}"
    "-DNODE=${MUSIKCORE_TEST_NODE}"
    "-DRUNNER=${PROJECT_SOURCE_DIR}/tests/scripts/run-isolated-test.js"
    "-DROOT=${CMAKE_CURRENT_BINARY_DIR}/bin/isolated"
    "-DTEST_BINARY=$<TARGET_FILE:musikcore_indexer_gate_test>"
    "-DPLUGIN=$<TARGET_FILE:musikcore_indexer_gate>"
    -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-indexer-source-fatal.cmake")
set_tests_properties(musikcore.integration.plugins.indexer_create-fail PROPERTIES
  LABELS "integration;musikcore;plugins;indexer;contract" TIMEOUT 30)

foreach(mode IN ITEMS label-empty label-invalid label-long)
  add_test(NAME musikcore.integration.plugins.indexer_${mode}
    COMMAND "${CMAKE_COMMAND}"
      "-DNODE=${MUSIKCORE_TEST_NODE}"
      "-DRUNNER=${PROJECT_SOURCE_DIR}/tests/scripts/run-isolated-test.js"
      "-DROOT=${CMAKE_CURRENT_BINARY_DIR}/bin/isolated"
      "-DTEST_BINARY=$<TARGET_FILE:musikcore_indexer_gate_test>"
      "-DPLUGIN=$<TARGET_FILE:musikcore_indexer_gate>"
      "-DMODE=${mode}"
      -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-indexer-source-fatal.cmake")
  set_tests_properties(musikcore.integration.plugins.indexer_${mode} PROPERTIES
    LABELS "integration;musikcore;plugins;indexer;contract" TIMEOUT 30)
endforeach()

if(TARGET gmedecoder OR TARGET openmptdecoder OR TARGET libopenmptdecoder)
  add_executable(musikcore_indexer_providers_test
    "${CMAKE_CURRENT_LIST_DIR}/indexer-providers.cpp" host-wakeup.cpp)
  target_include_directories(musikcore_indexer_providers_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${sqlite_SOURCE_DIR}/sqlite")
  target_link_libraries(musikcore_indexer_providers_test PRIVATE ${core_fixture_library} Threads::Threads)
  target_compile_features(musikcore_indexer_providers_test PRIVATE cxx_std_20)
  if(WIN32)
    target_link_libraries(musikcore_indexer_providers_test PRIVATE
      musikcube_windows ${windows_test_ssl} pdh psapi ws2_32 wldap32 comctl32)
  endif()
  add_dependencies(musikcube_integration_tests musikcore_indexer_providers_test)
  foreach(provider IN ITEMS gme openmpt)
    set(indexer_target ${provider}decoder)
    if(provider STREQUAL "openmpt" AND TARGET libopenmptdecoder)
      set(indexer_target libopenmptdecoder)
    endif()
    if(TARGET ${indexer_target})
      add_dependencies(musikcore_indexer_providers_test ${indexer_target})
      add_test(NAME musikcore.integration.plugins.indexer_${provider}
        COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_indexer_providers_test>" --stage
        --plugin "$<TARGET_FILE:${indexer_target}>" @origin "${provider}")
      set_tests_properties(musikcore.integration.plugins.indexer_${provider} PROPERTIES
        LABELS "integration;musikcore;plugins;indexer;contract" TIMEOUT 60)
    endif()
  endforeach()
endif()
