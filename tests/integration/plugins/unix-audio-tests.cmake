if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET ffmpegdecoder AND TARGET taglibreader)
  add_executable(musikcore_linux_output_runtime_test "${CMAKE_CURRENT_LIST_DIR}/linux-output-runtime.cpp" host-wakeup.cpp)
  target_include_directories(musikcore_linux_output_runtime_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
  target_compile_features(musikcore_linux_output_runtime_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_linux_output_runtime_test PRIVATE musikcore Threads::Threads)
  add_dependencies(musikcore_linux_output_runtime_test ffmpegdecoder taglibreader)
  foreach(output IN ITEMS alsaout pulseout pipewireout)
    if(TARGET ${output})
      add_dependencies(musikcore_linux_output_runtime_test ${output})
    endif()
  endforeach()
  add_dependencies(musikcube_integration_tests musikcore_linux_output_runtime_test)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET alsaout)
  add_executable(musikcore_alsa_output_test "${CMAKE_CURRENT_LIST_DIR}/alsa-output.cpp")
  target_include_directories(musikcore_alsa_output_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
  target_compile_features(musikcore_alsa_output_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_alsa_output_test PRIVATE ${CMAKE_DL_LIBS})
  add_library(musikcore_alsa_stall SHARED plugins/alsa-stall.cpp)
  set_target_properties(musikcore_alsa_stall PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures")
  target_include_directories(musikcore_alsa_stall PRIVATE ${VENDOR_INCLUDE_DIRECTORIES})
  target_compile_features(musikcore_alsa_stall PRIVATE cxx_std_20)
  target_link_libraries(musikcore_alsa_stall PRIVATE ${CMAKE_DL_LIBS})
  add_dependencies(musikcore_alsa_output_test musikcore_alsa_stall)
  add_dependencies(musikcore_alsa_output_test alsaout)
  add_dependencies(musikcube_integration_tests musikcore_alsa_output_test)
  add_test(NAME musikcore.integration.plugins.alsa_output
    COMMAND musikcore_alsa_output_test "$<TARGET_FILE:alsaout>")
  set_tests_properties(musikcore.integration.plugins.alsa_output PROPERTIES
    LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 20)
  add_test(NAME musikcore.integration.plugins.alsa_output_cancel
    COMMAND "${CMAKE_COMMAND}" -E env "LD_PRELOAD=$<TARGET_FILE:musikcore_alsa_stall>"
      "$<TARGET_FILE:musikcore_alsa_output_test>" "$<TARGET_FILE:alsaout>" stalled)
  set_tests_properties(musikcore.integration.plugins.alsa_output_cancel PROPERTIES
    LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 20)
  if(TARGET musikcore_linux_output_runtime_test)
    add_test(NAME musikcore.integration.plugins.alsa_output_runtime
      COMMAND "${MUSIKCORE_TEST_NODE}" "${PROJECT_SOURCE_DIR}/tests/scripts/run-isolated-test.js"
        "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures" "$<TARGET_FILE:musikcore_linux_output_runtime_test>"
        --stage --plugin "$<TARGET_FILE:alsaout>" AlsaOut null)
    set_tests_properties(musikcore.integration.plugins.alsa_output_runtime PROPERTIES
      LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 30)
  endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET pulseout)
  add_executable(musikcore_pulse_output_test "${CMAKE_CURRENT_LIST_DIR}/pulse-output.cpp")
  target_include_directories(musikcore_pulse_output_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
  target_compile_features(musikcore_pulse_output_test PRIVATE cxx_std_20)
  target_link_libraries(musikcore_pulse_output_test PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  add_dependencies(musikcube_integration_tests musikcore_pulse_output_test)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET pipewireout)
  find_program(MUSIKCORE_DBUS_RUN_SESSION dbus-run-session)
  find_program(MUSIKCORE_PIPEWIRE pipewire)
  find_program(MUSIKCORE_PIPEWIRE_PULSE pipewire-pulse)
  find_program(MUSIKCORE_WIREPLUMBER wireplumber)
  find_program(MUSIKCORE_PACTL pactl)
  find_program(MUSIKCORE_PW_DUMP pw-dump)
  find_program(MUSIKCORE_PW_CLI pw-cli)
  if(MUSIKCORE_DBUS_RUN_SESSION AND MUSIKCORE_PIPEWIRE AND MUSIKCORE_PIPEWIRE_PULSE AND
      MUSIKCORE_WIREPLUMBER AND MUSIKCORE_PACTL AND MUSIKCORE_PW_DUMP AND MUSIKCORE_PW_CLI)
    if(TARGET pulseout)
      add_library(musikcore_pulse_nowait SHARED plugins/pulse-nowait.cpp)
      set_target_properties(musikcore_pulse_nowait PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures")
      target_include_directories(musikcore_pulse_nowait PRIVATE ${VENDOR_INCLUDE_DIRECTORIES})
      target_link_libraries(musikcore_pulse_nowait PRIVATE ${CMAKE_DL_LIBS})
      add_dependencies(musikcore_pulse_output_test musikcore_pulse_nowait pulseout)
      add_test(NAME musikcore.integration.plugins.pulse_control_nowait
        COMMAND "${MUSIKCORE_DBUS_RUN_SESSION}" -- "${MUSIKCORE_TEST_NODE}"
          "${PROJECT_SOURCE_DIR}/tests/scripts/run-pipewire-output.js" "${PROJECT_BINARY_DIR}"
          "$<TARGET_FILE:musikcore_pulse_output_test>" "$<TARGET_FILE:pulseout>" ""
          "$<TARGET_FILE:musikcore_pulse_nowait>")
      set_tests_properties(musikcore.integration.plugins.pulse_control_nowait PROPERTIES
        LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 45 RESOURCE_LOCK isolated_pipewire)
    endif()

    add_executable(musikcore_pipewire_output_test "${CMAKE_CURRENT_LIST_DIR}/pipewire-output.cpp")
    target_include_directories(musikcore_pipewire_output_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
    target_compile_features(musikcore_pipewire_output_test PRIVATE cxx_std_20)
    target_link_libraries(musikcore_pipewire_output_test PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
    add_dependencies(musikcore_pipewire_output_test pipewireout)
    add_dependencies(musikcube_integration_tests musikcore_pipewire_output_test)
    add_test(NAME musikcore.integration.plugins.pipewire_output
      COMMAND "${MUSIKCORE_DBUS_RUN_SESSION}" -- "${MUSIKCORE_TEST_NODE}"
        "${PROJECT_SOURCE_DIR}/tests/scripts/run-pipewire-output.js" "${PROJECT_BINARY_DIR}"
        "$<TARGET_FILE:musikcore_pipewire_output_test>" "$<TARGET_FILE:pipewireout>")
    set_tests_properties(musikcore.integration.plugins.pipewire_output PROPERTIES
      LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 45 RESOURCE_LOCK isolated_pipewire)
    if(TARGET musikcore_linux_output_runtime_test)
      foreach(driver IN ITEMS pipewire pulse)
        if(TARGET ${driver}out)
          if(driver STREQUAL "pipewire")
            set(driver_name "PipeWire")
          else()
            set(driver_name "PulseAudio")
          endif()
          add_test(NAME musikcore.integration.plugins.${driver}_output_runtime
            COMMAND "${MUSIKCORE_DBUS_RUN_SESSION}" -- "${MUSIKCORE_TEST_NODE}"
              "${PROJECT_SOURCE_DIR}/tests/scripts/run-pipewire-output.js" "${PROJECT_BINARY_DIR}"
              "$<TARGET_FILE:musikcore_linux_output_runtime_test>" "$<TARGET_FILE:${driver}out>" "${driver_name}")
          set_tests_properties(musikcore.integration.plugins.${driver}_output_runtime PROPERTIES
            LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 45 RESOURCE_LOCK isolated_pipewire)
        endif()
      endforeach()
    endif()
  endif()
endif()

if(UNIX AND TARGET sndioout)
  add_executable(musikcore_sndio_timing_test ../unit/musikcore/sndio-timing.cpp
    "${PROJECT_SOURCE_DIR}/src/plugins/sndioout/SndioOut.cpp")
  target_include_directories(musikcore_sndio_timing_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/include")
  target_compile_features(musikcore_sndio_timing_test PRIVATE cxx_std_20)
  target_compile_definitions(musikcore_sndio_timing_test PRIVATE MUSIKCUBE_SNDIO_HAS_FLUSH=1)
  target_compile_options(musikcore_sndio_timing_test PRIVATE
    -include "${PROJECT_SOURCE_DIR}/tests/support/plugins/sndio-flush-fixture.h")
  target_link_libraries(musikcore_sndio_timing_test PRIVATE Threads::Threads)
  set_target_properties(musikcore_sndio_timing_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
  add_dependencies(musikcube_unit_tests musikcore_sndio_timing_test)
  add_test(NAME musikcore.unit.plugins.sndio_timing COMMAND musikcore_sndio_timing_test)
  set_tests_properties(musikcore.unit.plugins.sndio_timing PROPERTIES
    LABELS "unit;musikcore;plugins;audio;contract" TIMEOUT 10)

  add_executable(musikcore_sndio_no_flush_test ../unit/musikcore/sndio-no-flush.cpp
    "${PROJECT_SOURCE_DIR}/src/plugins/sndioout/SndioOut.cpp")
  target_include_directories(musikcore_sndio_no_flush_test PRIVATE "${PROJECT_SOURCE_DIR}/src/plugins")
  target_compile_features(musikcore_sndio_no_flush_test PRIVATE cxx_std_20)
  target_compile_definitions(musikcore_sndio_no_flush_test PRIVATE MUSIKCUBE_SNDIO_HAS_FLUSH=0)
  target_link_libraries(musikcore_sndio_no_flush_test PRIVATE "${LIBSNDIO}" Threads::Threads)
  set_target_properties(musikcore_sndio_no_flush_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
  add_dependencies(musikcube_unit_tests musikcore_sndio_no_flush_test)
  add_test(NAME musikcore.unit.plugins.sndio_no_flush COMMAND musikcore_sndio_no_flush_test)
  set_tests_properties(musikcore.unit.plugins.sndio_no_flush PROPERTIES
    LABELS "unit;musikcore;plugins;audio;contract" TIMEOUT 20)
  add_executable(musikcore_sndio_devices_test "${CMAKE_CURRENT_LIST_DIR}/sndio-devices.cpp")
  target_include_directories(musikcore_sndio_devices_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
  target_link_libraries(musikcore_sndio_devices_test PRIVATE ${CMAKE_DL_LIBS})
  set_target_properties(musikcore_sndio_devices_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
  add_dependencies(musikcore_sndio_devices_test sndioout)
  add_dependencies(musikcube_integration_tests musikcore_sndio_devices_test)
  add_test(NAME musikcore.integration.plugins.sndio_devices
    COMMAND musikcore_sndio_devices_test "$<TARGET_FILE:sndioout>")
  set_tests_properties(musikcore.integration.plugins.sndio_devices PROPERTIES
    LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 20)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(musikcore_sndio_device_fixture SHARED plugins/sndio-device.cpp)
    set_target_properties(musikcore_sndio_device_fixture PROPERTIES
      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/fixtures/sndio")
    add_dependencies(musikcore_sndio_devices_test musikcore_sndio_device_fixture)
    add_test(NAME musikcore.integration.plugins.sndio_output
      COMMAND musikcore_sndio_devices_test "$<TARGET_FILE:sndioout>"
        "$<TARGET_FILE:musikcore_sndio_device_fixture>")
    set_tests_properties(musikcore.integration.plugins.sndio_output PROPERTIES
      LABELS "integration;musikcore;plugins;audio;contract" TIMEOUT 20)
  endif()
endif()
