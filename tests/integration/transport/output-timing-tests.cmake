if(TARGET ffmpegdecoder)
  add_library(musikcore_copied_output MODULE plugins/copied-output.cpp)
  target_include_directories(musikcore_copied_output PRIVATE "${PROJECT_SOURCE_DIR}/include")
  target_compile_features(musikcore_copied_output PRIVATE cxx_std_20)
  target_compile_definitions(musikcore_copied_output PRIVATE MC_BUILDING_PLUGIN)
  target_link_libraries(musikcore_copied_output PRIVATE Threads::Threads)
  musikcube_restrict_exports(musikcore_copied_output mc_plugin_get_api
    ReadCopiedOutputState AdvanceCopiedOutputDevice WaitCopiedOutputBlocked)
  set_target_properties(musikcore_copied_output PROPERTIES
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON SUFFIX "${CMAKE_SHARED_LIBRARY_SUFFIX}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures")
  add_executable(musikcore_copied_output_timing_test "${CMAKE_CURRENT_LIST_DIR}/copied-output-timing.cpp")
  target_include_directories(musikcore_copied_output_timing_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/include")
  target_compile_features(musikcore_copied_output_timing_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_copied_output_timing_test PRIVATE ${core_fixture_library} Threads::Threads ${CMAKE_DL_LIBS})
  if(WIN32)
    target_link_libraries(musikcore_copied_output_timing_test PRIVATE musikcube_windows)
    add_dependencies(musikcore_copied_output_timing_test musikcube_runtime)
  endif()
  add_dependencies(musikcore_copied_output_timing_test musikcore_copied_output ffmpegdecoder)
  add_dependencies(musikcube_integration_tests musikcore_copied_output_timing_test)
  foreach(mode IN ITEMS known unknown callback)
    add_test(NAME musikcore.integration.transport.copied_output_${mode} COMMAND ${isolated_test_command}
      "$<TARGET_FILE:musikcore_copied_output_timing_test>" --stage-minimal
      --plugin "$<TARGET_FILE:musikcore_copied_output>" --plugin "$<TARGET_FILE:ffmpegdecoder>"
      "$<TARGET_FILE_NAME:musikcore_copied_output>" "${mode}" @origin)
    set_tests_properties(musikcore.integration.transport.copied_output_${mode} PROPERTIES
      LABELS "integration;musikcore;transport;audio;contract" TIMEOUT 20)
  endforeach()
endif()
