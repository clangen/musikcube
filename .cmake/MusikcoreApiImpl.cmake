function(musikcore_add_api_impl target remote_session_source)
  set(core "${PROJECT_SOURCE_DIR}/src/musikcore")
  set(sources
    "${core}/api-impl/common/version.cpp"
    "${core}/api-impl/common/string.cpp"
    "${core}/api-impl/common/error.cpp"
    "${core}/api-impl/common/subscriptions.cpp"
    "${core}/api-impl/plugin/PluginRegistry.cpp"
    "${core}/api-impl/plugin/PluginModule.cpp"
    "${core}/api-impl/sdk/context.cpp"
    "${core}/api-impl/sdk/dispatch.cpp"
    "${core}/api-impl/sdk/indexer.cpp"
    "${core}/api-impl/sdk/equalizer-events.cpp"
    "${core}/api-impl/sdk/playlist-events.cpp"
    "${core}/api-impl/sdk/library-context.cpp"
    "${core}/api-impl/sdk/playback-context.cpp"
    "${core}/api-impl/sdk/library.cpp"
    "${core}/api-impl/sdk/library-track-reads.cpp"
    "${core}/api-impl/sdk/library-categories.cpp"
    "${remote_session_source}"
    "${core}/api-impl/sdk/playback.cpp"
    "${core}/api-impl/sdk/player.cpp"
    "${core}/api-impl/sdk/media.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/library/query/TrackReadQueries.cpp"
    "${PROJECT_SOURCE_DIR}/src/musikcore/library/query/SqliteTrackReader.cpp"
  )
  if(target STREQUAL "musikcore" OR target STREQUAL "musikcore_objects")
    list(APPEND sources
      "${core}/api-impl/library/ConfiguredLibraries.cpp"
      "${core}/api-impl/library/PluginLibraryBackend.cpp"
      "${core}/library/Library.cpp"
      "${core}/api-impl/sdk/library-handles.cpp"
      "${core}/api-impl/sdk/library-operations.cpp"
      "${core}/api-impl/sdk/library-playlist-backend.cpp"
      "${core}/api-impl/sdk/remote-track-reads.cpp"
      "${core}/api-impl/sdk/managed-query-submit.cpp"
      "${core}/api-impl/sdk/library-thumbnail.cpp"
      "${core}/api-impl/plugin/AudioScratchBuffers.cpp")
  else()
    list(APPEND sources "${PROJECT_SOURCE_DIR}/tests/support/abi0/runtime-stubs.cpp")
  endif()
  target_sources(${target} PRIVATE ${sources})
  # Native plugin discovery uses std::filesystem; consumer headers retain their
  # independently tested language requirements.
  target_compile_features(${target} PRIVATE cxx_std_17)
  set_source_files_properties(${sources} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
  target_include_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/include")
  target_include_directories(${target} PRIVATE "${sqlite_SOURCE_DIR}/sqlite")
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
