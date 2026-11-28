function(musikcore_add_consumer_api target remote_session_source)
  set(ffi "${PROJECT_SOURCE_DIR}/src/musikcore/ffi")
  set(sources
    "${ffi}/common/version.cpp"
    "${ffi}/common/string.cpp"
    "${ffi}/common/error.cpp"
    "${ffi}/common/subscriptions.cpp"
    "${ffi}/plugin_abi/PluginRegistry.cpp"
    "${ffi}/plugin_abi/Plugin.cpp"
    "${ffi}/consumer/context.cpp"
    "${ffi}/consumer/library.cpp"
    "${ffi}/consumer/library-track-reads.cpp"
    "${ffi}/consumer/library-categories.cpp"
    "${remote_session_source}"
    "${ffi}/consumer/playback.cpp"
    "${ffi}/consumer/player.cpp"
    "${ffi}/consumer/media.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/library/query/TrackReadQueries.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/library/query/TrackReadBackend.cpp"
  )
  if(target STREQUAL "musikcore" OR target STREQUAL "musikcore_objects")
    list(APPEND sources
      "${ffi}/consumer/library-view.cpp"
      "${ffi}/consumer/ordered-track-reader.cpp"
      "${ffi}/consumer/library-operations.cpp"
      "${ffi}/consumer/remote-track-reads.cpp"
      "${ffi}/consumer/managed-query-submit.cpp"
      "${ffi}/consumer/library-thumbnail.cpp"
      "${ffi}/plugin_abi/AudioScratchBuffers.cpp")
  else()
    list(APPEND sources "${ffi}/consumer/audio-abi-only.cpp")
  endif()
  target_sources(${target} PRIVATE ${sources})
  # Native plugin discovery uses std::filesystem; consumer headers retain their
  # independently tested language requirements.
  target_compile_features(${target} PRIVATE cxx_std_17)
  set_source_files_properties(${sources} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
  target_include_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/include")
  target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src/3rdparty/include/sqlite")
  target_link_libraries(${target} PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

  get_target_property(kind ${target} TYPE)
  if(kind STREQUAL "SHARED_LIBRARY" OR target STREQUAL "musikcore_objects")
    target_compile_definitions(${target} PRIVATE MC_BUILDING_SHARED INTERFACE MC_USING_SHARED)
    # Hide C++ implementation symbols at compile time.
    if(CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
      set_property(SOURCE ${sources} APPEND PROPERTY COMPILE_OPTIONS
        -fvisibility=hidden -fvisibility-inlines-hidden)
    endif()
  endif()
endfunction()
