if(TARGET musikcube_cursespp_test)
  add_dependencies(musikcube_ui_tests musikcube_cursespp_test)
  add_test(NAME musikcube.ui.window_visibility COMMAND musikcube_cursespp_test)
  add_test(NAME musikcube.ui.raw_output COMMAND "${MUSIKCORE_TEST_NODE}"
    "${PROJECT_SOURCE_DIR}/tests/ui/scenarios/raw-output.js" "$<TARGET_FILE:musikcube_cursespp_test>")
  set_tests_properties(musikcube.ui.window_visibility musikcube.ui.raw_output PROPERTIES
    LABELS "ui;musikcube;cursespp;contract" TIMEOUT 10
    ENVIRONMENT "TERMINFO_DIRS=$<TARGET_FILE_DIR:musikcube>/share/terminfo:;LINES=24;COLUMNS=80")
endif()

if(TARGET musikcube-launcher)
  add_executable(musikcube_launcher_test "${PROJECT_SOURCE_DIR}/tests/ui/appkit/launcher-check.mm")
  target_compile_definitions(musikcube_launcher_test PRIVATE APPKIT_TEST)
  target_compile_options(musikcube_launcher_test PRIVATE -fobjc-arc)
  target_include_directories(musikcube_launcher_test PRIVATE "${PROJECT_SOURCE_DIR}/src/musikcube/appkit")
  target_link_libraries(musikcube_launcher_test PRIVATE appkit-test-identity "-framework AppKit")
  set_target_properties(musikcube_launcher_test PROPERTIES
    OBJCXX_STANDARD 17 RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
  add_dependencies(musikcube_ui_tests musikcube_launcher_test)
  add_test(NAME musikcube.ui.macos_launcher COMMAND musikcube_launcher_test)
  set_tests_properties(musikcube.ui.macos_launcher PROPERTIES LABELS "ui;musikcube;appkit" TIMEOUT 15)
endif()

# Keep small production UI checks in the ordinary suite; library/latency
# benchmarks remain explicit commands instead of machine-dependent assertions.
if(BUILD_TESTING AND TARGET musikcube AND TARGET ffmpegdecoder AND (TARGET taglibreader OR TARGET taglib_plugin))
  set(ui_frontend musikcube)
  set(ui_tag_reader taglibreader)
  set(ui_platform_arguments)
  if(WIN32)
    set(ui_frontend musikcube-cmd)
    set(ui_tag_reader taglib_plugin)
    set(ui_platform_arguments --conpty-host "$<TARGET_FILE:musikcube_conpty_host>")
    add_dependencies(musikcube_ui_tests musikcube_conpty_host)
  endif()
  add_dependencies(musikcube_ui_tests ${ui_frontend} musikcube_seed_library ${ui_tag_reader} ffmpegdecoder)
  foreach(plugin IN ITEMS nullout supereqdsp)
    if(TARGET ${plugin})
      add_dependencies(musikcube_ui_tests ${plugin})
    endif()
  endforeach()
  foreach(scenario IN ITEMS search queue playlists smart-playlists browse settings playback-mode library-tabs locale views)
    set(script "${scenario}")
    set(arguments)
    if(scenario STREQUAL "search")
      set(script "track-search")
      set(arguments --windows)
    endif()
    add_test(NAME musikcube.ui.${scenario} COMMAND "${MUSIKCORE_TEST_NODE}"
      "${PROJECT_SOURCE_DIR}/tests/ui/scenarios/${script}.js"
      --build-dir "${PROJECT_BINARY_DIR}" --bin-dir "$<TARGET_FILE_DIR:${ui_frontend}>"
      --tracks 1000 ${ui_platform_arguments} ${arguments})
    set_tests_properties(musikcube.ui.${scenario} PROPERTIES
      LABELS "ui;musikcube;${scenario}" TIMEOUT 90)
  endforeach()
  add_dependencies(musikcube_ui_tests musikcore_remote_query_transport_test)
  add_test(NAME musikcube.ui.playback_mode.remote COMMAND "${MUSIKCORE_TEST_NODE}"
    "${PROJECT_SOURCE_DIR}/tests/ui/scenarios/playback-mode.js"
    --build-dir "${PROJECT_BINARY_DIR}" --bin-dir "$<TARGET_FILE_DIR:${ui_frontend}>"
    --remote-player "$<TARGET_FILE:musikcore_remote_query_transport_test>" --tracks 20 ${ui_platform_arguments})
  set_tests_properties(musikcube.ui.playback_mode.remote PROPERTIES LABELS "ui;musikcube;playback;transport" TIMEOUT 90)

  add_test(NAME musikcube.ui.untitled_tracks COMMAND "${MUSIKCORE_TEST_NODE}"
    "${PROJECT_SOURCE_DIR}/tests/ui/scenarios/untitled-tracks.js"
    --build-dir "${PROJECT_BINARY_DIR}" --bin-dir "$<TARGET_FILE_DIR:${ui_frontend}>" --tracks 20 ${ui_platform_arguments})
  set_tests_properties(musikcube.ui.untitled_tracks PROPERTIES LABELS "ui;musikcube;browse;queue" TIMEOUT 60)

  if(UNIX AND TARGET musikcubed AND TARGET server)
    add_dependencies(musikcube_ui_tests musikcubed server)
    add_test(NAME musikcube.ui.local_daemon COMMAND "${MUSIKCORE_TEST_NODE}"
      "${PROJECT_SOURCE_DIR}/tests/ui/scenarios/local-daemon.js"
      --build-dir "${PROJECT_BINARY_DIR}" --bin-dir "$<TARGET_FILE_DIR:${ui_frontend}>" --tracks 20)
    set_tests_properties(musikcube.ui.local_daemon PROPERTIES LABELS "ui;musikcube;daemon" TIMEOUT 90)
  endif()

  if(UNIX)
    add_test(NAME musikcube.ui.term COMMAND "${MUSIKCORE_TEST_NODE}"
      "${PROJECT_SOURCE_DIR}/tests/ui/scenarios/term.js"
      --build-dir "${PROJECT_BINARY_DIR}" --bin-dir "$<TARGET_FILE_DIR:${ui_frontend}>" --tracks 20)
    set_tests_properties(musikcube.ui.term PROPERTIES LABELS "ui;musikcube;terminal;contract" TIMEOUT 90)
  endif()
  if(UNIX AND TARGET nullout)
    add_test(NAME musikcube.ui.visualizer COMMAND "${MUSIKCORE_TEST_NODE}"
      "${PROJECT_SOURCE_DIR}/tests/ui/scenarios/visualizer.js"
      --build-dir "${PROJECT_BINARY_DIR}" --bin-dir "$<TARGET_FILE_DIR:${ui_frontend}>" --tracks 20)
    set_tests_properties(musikcube.ui.visualizer PROPERTIES
      LABELS "ui;musikcube;visualizer" ENVIRONMENT "COLORTERM=truecolor" TIMEOUT 30)
  endif()
  if(TARGET nullout)
    add_test(NAME musikcube.ui.lyrics COMMAND "${MUSIKCORE_TEST_NODE}"
      "${PROJECT_SOURCE_DIR}/tests/ui/scenarios/lyrics.js"
      --build-dir "${PROJECT_BINARY_DIR}" --bin-dir "$<TARGET_FILE_DIR:${ui_frontend}>"
      --tracks 20 ${ui_platform_arguments})
    set_tests_properties(musikcube.ui.lyrics PROPERTIES
      LABELS "ui;musikcube;lyrics" TIMEOUT 30)
  endif()
  if(TARGET musikcore_pcm_capture_output)
    add_dependencies(musikcube_ui_tests musikcore_pcm_capture_output)
    foreach(mode IN ITEMS gapless crossfade)
      add_test(NAME musikcube.ui.transport.${mode} COMMAND "${MUSIKCORE_TEST_NODE}"
        "${PROJECT_SOURCE_DIR}/tests/ui/scenarios/transport.js"
        --build-dir "${PROJECT_BINARY_DIR}" --bin-dir "$<TARGET_FILE_DIR:${ui_frontend}>"
        --tracks 1000 --playback-mode "${mode}"
        --capture-output "$<TARGET_FILE:musikcore_pcm_capture_output>" ${ui_platform_arguments})
      set_tests_properties(musikcube.ui.transport.${mode} PROPERTIES
        LABELS "ui;musikcube;transport" TIMEOUT 90)
    endforeach()
  endif()
endif()
