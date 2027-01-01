# each test compiles just the player sources needed for that control.
function(winapi_unit_test name)
    set(target "musikcube-winapi-${name}-test")

    add_executable(${target}
        "${unit_tests}/app/${name}.cpp"
        ${ARGN}
    )
    target_include_directories(${target} PRIVATE . .. resources)
    target_link_libraries(${target} PRIVATE wtl-shared)
    wtl_test(wtl-${name} ${target})
endfunction()

winapi_unit_test(data-refresh)
winapi_unit_test(dock-tree app/layout/dock-tree.cpp)

winapi_unit_test(dialog-layout app/dialogs/dialog-layout.cpp app/settings/localization.cpp resources/app.rc)
target_compile_definitions(musikcube-winapi-dialog-layout-test PRIVATE WINAPI_LOCALES="${CMAKE_CURRENT_SOURCE_DIR}/locales")
target_link_libraries(musikcube-winapi-dialog-layout-test PRIVATE musikcore::musikcore)
target_link_options(musikcube-winapi-dialog-layout-test PRIVATE /MANIFEST:NO)

winapi_unit_test(transport-layout shared/controls.manifest)
target_link_libraries(musikcube-winapi-transport-layout-test PRIVATE musikcore::musikcore)

winapi_unit_test(theme app/settings/theme-settings.cpp)
target_link_libraries(musikcube-winapi-theme-test PRIVATE musikcore::musikcore)

winapi_unit_test(tray app/tray.cpp app/settings/localization.cpp)
target_link_libraries(musikcube-winapi-tray-test PRIVATE musikcore::musikcore shcore)

winapi_unit_test(mini-visual app/playback/mini-visual.cpp)

# these tests only need SDK declarations. importing the DLL would conflict
# with the spectrum test's own `mc_visualizer_read_spectrum()` implementation.
get_target_property(core_headers musikcore::musikcore INTERFACE_INCLUDE_DIRECTORIES)

winapi_unit_test(spectrum app/playback/spectrum.cpp)
target_include_directories(musikcube-winapi-spectrum-test PRIVATE ${core_headers})

winapi_unit_test(track-placeholders)
target_include_directories(musikcube-winapi-track-placeholders-test PRIVATE ${core_headers})

# use the player's embedded manifest for layered child windows.
winapi_unit_test(smart-rules
    app/dialogs/smart-rule-rows.cpp
    app/dialogs/smart-rule-input.cpp
    app/dialogs/smart-rule-paint.cpp
    app/navigation/navigation.cpp
    app/settings/localization.cpp
    resources/app.rc
)

target_include_directories(musikcube-winapi-smart-rules-test PRIVATE "${root}/tests/unit/musikcube")
target_link_libraries(musikcube-winapi-smart-rules-test PRIVATE smart-rules shlwapi)
target_link_options(musikcube-winapi-smart-rules-test PRIVATE /MANIFEST:NO)

# the driver starts local servers and checks how the player restores its connections.
add_executable(musikcube-winapi-connections-test
    "${root}/tests/integration/app/winapi/connections.cpp"
    app/library/connections.cpp
    app/settings/server-store.cpp
)

target_include_directories(musikcube-winapi-connections-test PRIVATE . ..)
target_link_libraries(musikcube-winapi-connections-test PRIVATE
    wtl-shared
    musikcore::musikcore
    crypt32
)

add_test(NAME wtl-connections
    COMMAND node "${root}/tests/scripts/winapi-connections.js"
        "$<TARGET_FILE:musikcube-winapi-connections-test>" "${plugins}"
)
set_tests_properties(wtl-connections PROPERTIES TIMEOUT 60 LABELS "integration;winapi")

# standalone tests run in their own directory, separate from the player in bin/.
if(PROJECT_IS_TOP_LEVEL)
    file(GLOB sdk_dlls CONFIGURE_DEPENDS "${MUSIKCORE_SDK}/bin/*.dll")
    set(test_runtime "$<TARGET_FILE_DIR:musikcube-winapi-connections-test>")

    add_custom_target(stage-test-runtime ALL
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${test_runtime}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${sdk_dlls} "${test_runtime}"
        VERBATIM
    )
else()
    add_dependencies(musikcube-winapi-connections-test musikcube_runtime)
endif()
