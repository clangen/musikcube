# exercise provider discovery through the shared public application boundary.
add_executable(musikcore_provider_runtime_test "${CMAKE_CURRENT_LIST_DIR}/runtime.cpp" host-wakeup.cpp)
target_include_directories(musikcore_provider_runtime_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(musikcore_provider_runtime_test PRIVATE musikcore Threads::Threads)
target_compile_features(musikcore_provider_runtime_test PRIVATE cxx_std_17)
add_dependencies(musikcube_integration_tests musikcore_provider_runtime_test musikcore_provider_valid)
add_test(NAME musikcore.integration.plugins.runtime COMMAND ${isolated_test_command}
  "$<TARGET_FILE:musikcore_provider_runtime_test>" --stage-minimal --plugin "$<TARGET_FILE:musikcore_provider_valid>"
  --plugin "$<TARGET_FILE:musikcore_provider_incompatible>" --plugin "$<TARGET_FILE:musikcore_provider_init_fail>")
set_tests_properties(musikcore.integration.plugins.runtime PROPERTIES
  LABELS "integration;musikcore;plugins;runtime;contract" TIMEOUT 45)
set(installed_decoder_arguments)
if(TARGET musikcore_playback_pcm_test AND TARGET musikcore_pcm_capture_output)
  list(APPEND installed_decoder_arguments
    "-DNODE=${MUSIKCORE_TEST_NODE}"
    "-DDECODER_HOST=$<TARGET_FILE:musikcore_playback_pcm_test>"
    "-DCAPTURE_OUTPUT=$<TARGET_FILE:musikcore_pcm_capture_output>")
endif()
add_test(NAME musikcore.integration.plugins.installed COMMAND "${CMAKE_COMMAND}"
  "-DBUILD_DIR=${PROJECT_BINARY_DIR}" "-DSOURCE=${PROJECT_SOURCE_DIR}" "-DTEST_CONFIG=$<CONFIG>"
  "-DHOST=$<TARGET_FILE:musikcore_plugin_registry_test>" "-DNM=${CMAKE_NM}"
  "-DLINKER=${CMAKE_LINKER}" "-DNO_ENTRY=$<TARGET_FILE:musikcore_provider_no_entry>"
  "-DEXPECT_SYSTEM_TLS=${MUSIKCORE_USE_ASIO_WINTLS}"
  "-DEXPECT_SYSTEM_HTTP=${MUSIKCORE_USE_WINDOWS_HTTP_CLIENT}"
  "-DTEST_GENERATOR=${CMAKE_GENERATOR}" "-DTEST_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
  "-DOUTPUT_HOST=$<TARGET_FILE:musikcore_null_output_test>"
  "-DCONSUMER_SANITIZERS=${sanitizers_flags}"
  ${installed_decoder_arguments}
  -P "${PROJECT_SOURCE_DIR}/tests/scripts/check-installed-provider.cmake")
set_tests_properties(musikcore.integration.plugins.installed PROPERTIES
  LABELS "integration;musikcore;plugins;packaging;contract" TIMEOUT 90)

# Exercise the actual production DLL through its sole C entry, without compiling
# its implementation into the host or linking it against musikcore.
if(TARGET nullout)
  musikcore_add_null_output_contract_test()

endif()

if((CMAKE_SYSTEM_NAME STREQUAL "Linux" OR APPLE OR WIN32) AND TARGET projectm)
  add_executable(musikcore_projectm_test "${CMAKE_CURRENT_LIST_DIR}/projectm.cpp")
  target_include_directories(musikcore_projectm_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
  target_link_libraries(musikcore_projectm_test PRIVATE ${CMAKE_DL_LIBS})
  target_compile_features(musikcore_projectm_test PRIVATE cxx_std_20)
  set_target_properties(musikcore_projectm_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
  add_dependencies(musikcore_projectm_test projectm)
  add_dependencies(musikcube_integration_tests musikcore_projectm_test)
  add_test(NAME musikcore.integration.plugins.projectm
    COMMAND musikcore_projectm_test "$<TARGET_FILE:projectm>")
  set_tests_properties(musikcore.integration.plugins.projectm PROPERTIES
    LABELS "integration;musikcore;plugins;visualizer" TIMEOUT 30)
  if(NOT APPLE)
    set_tests_properties(musikcore.integration.plugins.projectm PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy")
  endif()
endif()

add_executable(musikcore_plugin_settings_test "${CMAKE_CURRENT_LIST_DIR}/plugin-settings.cpp")
target_include_directories(musikcore_plugin_settings_test PRIVATE "${PROJECT_SOURCE_DIR}/src" ${VENDOR_INCLUDE_DIRECTORIES})
target_compile_features(musikcore_plugin_settings_test PRIVATE cxx_std_20)
target_link_libraries(musikcore_plugin_settings_test PRIVATE ${core_fixture_library} Threads::Threads)
if(WIN32)
  target_link_libraries(musikcore_plugin_settings_test PRIVATE musikcube_windows ${windows_test_ssl} pdh psapi ws2_32 wldap32 comctl32)
endif()
add_dependencies(musikcube_integration_tests musikcore_plugin_settings_test)
add_test(NAME musikcore.integration.plugins.settings
  COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_plugin_settings_test>")
set_tests_properties(musikcore.integration.plugins.settings PROPERTIES
  LABELS "integration;musikcore;plugins;settings;contract" TIMEOUT 20)

foreach(profile IN ITEMS legacy current broken invalid devices)
  add_test(NAME musikcore.integration.plugins.upgrade.${profile}
    COMMAND ${isolated_test_command} "$<TARGET_FILE:musikcore_plugin_settings_test>" ${profile})
  set_tests_properties(musikcore.integration.plugins.upgrade.${profile} PROPERTIES
    LABELS "integration;musikcore;plugins;settings;contract" TIMEOUT 20)
endforeach()
