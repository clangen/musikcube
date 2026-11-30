# exercise URI resources through the actual shared C boundary without catalogs.
# reuse the C registry host to exercise the production HTTP source directly.
# decoder prebuffering otherwise hides the point at which a byte read blocks.
if(TARGET httpdatastream)
  target_sources(musikcore_decoder_stream_test PRIVATE "${PROJECT_SOURCE_DIR}/tests/integration/plugins/http-read.cpp")
  target_include_directories(musikcore_decoder_stream_test PRIVATE "${PROJECT_SOURCE_DIR}/src/3rdparty/asio/asio/include")
  target_compile_definitions(musikcore_decoder_stream_test PRIVATE MUSIKCORE_TEST_HTTP_SOURCE ASIO_STANDALONE)
  add_dependencies(musikcore_decoder_stream_test httpdatastream)
  add_test(NAME musikcore.integration.plugins.progressive_http_read
    COMMAND musikcore_decoder_stream_test --progressive-http "$<TARGET_FILE:httpdatastream>")
  add_test(NAME musikcore.integration.plugins.shared_http_cache
    COMMAND "${MUSIKCORE_TEST_NODE}" "${PROJECT_SOURCE_DIR}/tests/scripts/check-http-cache.js"
      "$<TARGET_FILE:musikcore_decoder_stream_test>" "$<TARGET_FILE:httpdatastream>")
  set_tests_properties(musikcore.integration.plugins.progressive_http_read musikcore.integration.plugins.shared_http_cache PROPERTIES
    LABELS "integration;musikcore;plugins;contract" TIMEOUT 20)
endif()

if(TARGET nullout AND TARGET ffmpegdecoder)
  foreach(language IN ITEMS c cpp)
    add_executable(musikcore_example_player_${language} "${PROJECT_SOURCE_DIR}/src/examples/core-player.${language}" host-wakeup.cpp)
    target_include_directories(musikcore_example_player_${language} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(musikcore_example_player_${language} PRIVATE musikcore Threads::Threads)
    add_dependencies(musikcube_integration_tests musikcore_example_player_${language})
  endforeach()
endif()

if(TARGET musikcore_pcm_capture_output)
  add_executable(musikcore_uri_player_test ../integration/musikcore/uri-player.cpp host-wakeup.cpp)
  target_compile_features(musikcore_uri_player_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_uri_player_test PRIVATE musikcore Threads::Threads)
  add_dependencies(musikcore_uri_player_test musikcore_pcm_capture_output ffmpegdecoder)
  add_dependencies(musikcube_integration_tests musikcore_uri_player_test)
  set(uri_http)
  if(TARGET httpdatastream)
    add_dependencies(musikcore_uri_player_test httpdatastream)
    set(uri_http "$<TARGET_FILE:httpdatastream>")
  endif()
  add_test(NAME musikcore.integration.api.uri_player COMMAND "${MUSIKCORE_TEST_NODE}"
    "${PROJECT_SOURCE_DIR}/tests/scripts/check-uri-player.js" "${CMAKE_CURRENT_BINARY_DIR}/bin/isolated"
    "$<TARGET_FILE:musikcore_uri_player_test>" "$<TARGET_FILE:musikcore_pcm_capture_output>" ${uri_http})
  set_tests_properties(musikcore.integration.api.uri_player PROPERTIES
    LABELS "integration;musikcore;playback;contract" TIMEOUT 40)
endif()
