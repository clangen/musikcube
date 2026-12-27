if(WIN32)
  if(TARGET asioout)
    add_executable(musikcore_asio_output_test "${CMAKE_CURRENT_LIST_DIR}/asio-output.cpp")
    target_include_directories(musikcore_asio_output_test PRIVATE "${PROJECT_SOURCE_DIR}/include"
      "${PROJECT_SOURCE_DIR}/tests/support")
    target_compile_features(musikcore_asio_output_test PRIVATE cxx_std_20)
    add_dependencies(musikcore_asio_output_test asioout)
    add_dependencies(musikcube_integration_tests musikcore_asio_output_test)
    add_test(NAME musikcore.integration.plugins.asio_output
      COMMAND musikcore_asio_output_test "$<TARGET_FILE:asioout>")
    set_tests_properties(musikcore.integration.plugins.asio_output PROPERTIES
      LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 20)
  endif()
  add_executable(musikcore_cdda_plugin_test "${CMAKE_CURRENT_LIST_DIR}/cdda-plugin.cpp")
  target_include_directories(musikcore_cdda_plugin_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
  target_compile_features(musikcore_cdda_plugin_test PRIVATE cxx_std_20)
  add_dependencies(musikcore_cdda_plugin_test cddadecoder)
  add_dependencies(musikcube_integration_tests musikcore_cdda_plugin_test)
  add_test(NAME musikcore.integration.plugins.cdda_plugin
    COMMAND musikcore_cdda_plugin_test "$<TARGET_FILE:cddadecoder>")
  set_tests_properties(musikcore.integration.plugins.cdda_plugin PROPERTIES
    LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 20)
  add_executable(musikcore_cdda_stream_test "${CMAKE_CURRENT_LIST_DIR}/cdda-stream.cpp"
    ../../src/plugins/cddadecoder/CddaStream.cpp ../../src/plugins/cddadecoder/CddaPcmDecoder.cpp
    ../../src/plugins/cddadecoder/CddaMetadata.cpp)
  target_include_directories(musikcore_cdda_stream_test PRIVATE "${PROJECT_SOURCE_DIR}/include"
    "${PROJECT_SOURCE_DIR}/src/3rdparty/include")
  target_compile_features(musikcore_cdda_stream_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_cdda_stream_test PRIVATE musikcube_windows bcrypt)
  if(NOT MUSIKCORE_USE_WINDOWS_HTTP_CLIENT)
    target_link_libraries(musikcore_cdda_stream_test PRIVATE vendor::curl)
  endif()
  add_dependencies(musikcube_integration_tests musikcore_cdda_stream_test)
  add_test(NAME musikcore.integration.plugins.cdda_stream COMMAND musikcore_cdda_stream_test)
  set_tests_properties(musikcore.integration.plugins.cdda_stream PROPERTIES
    LABELS "integration;musikcore;plugins;audio" TIMEOUT 20)
  add_executable(musikcore_directsound_ring_test ../unit/musikcore/directsound-ring.cpp
    ../../src/plugins/directsoundout/DirectSoundDevices.cpp)
  target_include_directories(musikcore_directsound_ring_test PRIVATE "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/src")
  target_compile_features(musikcore_directsound_ring_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_directsound_ring_test PRIVATE dsound dxguid ole32)
  add_dependencies(musikcube_unit_tests musikcore_directsound_ring_test)
  add_test(NAME musikcore.unit.plugins.directsound_ring COMMAND musikcore_directsound_ring_test)
  set_tests_properties(musikcore.unit.plugins.directsound_ring PROPERTIES
    LABELS "unit;musikcore;plugins;audio" TIMEOUT 20)
  add_executable(musikcore_directsound_output_test
    "${CMAKE_CURRENT_LIST_DIR}/directsound-output.cpp"
    ../../src/plugins/directsoundout/DirectSoundOutput.cpp
    ../../src/plugins/directsoundout/DirectSoundDevices.cpp)
  target_compile_definitions(musikcore_directsound_output_test PRIVATE MUSIKCUBE_TEST_OUTPUT_WAIT)
  target_link_libraries(musikcore_directsound_output_test PRIVATE musikcube_windows dsound dxguid)
  target_include_directories(musikcore_directsound_output_test PRIVATE "${PROJECT_SOURCE_DIR}/include"
    "${PROJECT_SOURCE_DIR}/src/plugins/directsoundout" "${PROJECT_SOURCE_DIR}/tests/support")
  target_compile_features(musikcore_directsound_output_test PRIVATE cxx_std_20)
  add_dependencies(musikcore_directsound_output_test directsoundout)
  add_dependencies(musikcube_integration_tests musikcore_directsound_output_test)
  add_test(NAME musikcore.integration.plugins.directsound_output
    COMMAND musikcore_directsound_output_test "$<TARGET_FILE:directsoundout>")
  set_tests_properties(musikcore.integration.plugins.directsound_output PROPERTIES
    LABELS "integration;musikcore;plugins;audio;hardware;contract" SKIP_RETURN_CODE 77 TIMEOUT 20)
  add_executable(musikcore_wasapi_output_test
    "${CMAKE_CURRENT_LIST_DIR}/wasapi-output.cpp"
    ../../src/plugins/wasapiout/WasapiOutput.cpp
    ../../src/plugins/wasapiout/WasapiSharedRenderer.cpp
    ../../src/plugins/wasapiout/WasapiExclusiveRenderer.cpp
    ../../src/plugins/wasapiout/WasapiExclusiveFormat.cpp
    ../../src/plugins/wasapiout/WasapiDevices.cpp)
  target_compile_definitions(musikcore_wasapi_output_test PRIVATE MUSIKCUBE_TEST_OUTPUT_WAIT)
  target_link_libraries(musikcore_wasapi_output_test PRIVATE musikcube_windows winmm)
  target_include_directories(musikcore_wasapi_output_test PRIVATE "${PROJECT_SOURCE_DIR}/include"
    "${PROJECT_SOURCE_DIR}/src/plugins/wasapiout" "${PROJECT_SOURCE_DIR}/tests/support")
  target_compile_features(musikcore_wasapi_output_test PRIVATE cxx_std_20)
  add_dependencies(musikcore_wasapi_output_test wasapiout)
  add_dependencies(musikcube_integration_tests musikcore_wasapi_output_test)
  add_test(NAME musikcore.integration.plugins.wasapi_output
    COMMAND musikcore_wasapi_output_test "$<TARGET_FILE:wasapiout>")
  set_tests_properties(musikcore.integration.plugins.wasapi_output PROPERTIES
    LABELS "integration;musikcore;plugins;audio;hardware;contract" SKIP_RETURN_CODE 77 TIMEOUT 20)
  set(windows_plugin_fixtures)
  foreach(provider IN ITEMS nullout directsoundout wasapiout win32gdivis win32globalhotkeys cddadecoder)
    add_dependencies(musikcore_runtime_hardening_test ${provider})
    list(APPEND windows_plugin_fixtures --plugin "$<TARGET_FILE:${provider}>")
  endforeach()
  add_test(NAME musikcore.integration.runtime.windows_plugins COMMAND ${isolated_test_command}
    "$<TARGET_FILE:musikcore_runtime_hardening_test>" --stage ${windows_plugin_fixtures} windows_plugins)
  set_tests_properties(musikcore.integration.runtime.windows_plugins PROPERTIES
    LABELS "integration;musikcore;plugin;runtime;contract" TIMEOUT 30)
endif()
