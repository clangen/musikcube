cmake_minimum_required(VERSION 3.21)
project(musikcube_wtl LANGUAGES CXX RC)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(unit_tests "${root}/tests/unit/musikcube/winapi")
set(MUSIKCORE_SDK "${root}/build/sdk" CACHE PATH "Installed musikcore SDK")
set(WTL_ROOT "$ENV{WTL_ROOT}" CACHE PATH "WTL checkout")
option(MUSIKCUBE_WTL_TESTS "Build WTL tests" OFF)
option(MUSIKCUBE_WTL_SHARED_ONLY "Build the reusable WTL components without musikcore" OFF)
option(MUSIKCUBE_WTL_DEMO "Build the standalone WTL controls demo" OFF)

include("${root}/.cmake/StageSource.cmake")
if(NOT WTL_ROOT)
    stage_source(wtl git https://github.com/Win32-WTL/WTL.git
        065ef5597383c1231bd4892cf8e94331b29bdb97)
    set(WTL_ROOT "${wtl_SOURCE_DIR}")
endif()
if(NOT EXISTS "${WTL_ROOT}/Include/atlapp.h")
    message(FATAL_ERROR "Set WTL_ROOT to a WTL checkout")
endif()
add_subdirectory(shared)

if(MUSIKCUBE_WTL_DEMO)
    add_executable(wtl-demo WIN32 demo/main.cpp shared/controls.manifest)
    target_link_libraries(wtl-demo PRIVATE wtl-shared)
endif()

if(MUSIKCUBE_WTL_TESTS)
    enable_testing()

    function(wtl_test name)
        add_test(NAME ${name} COMMAND ${ARGN})
        set_tests_properties(${name} PROPERTIES LABELS "unit;winapi")
    endfunction()

    foreach(test IN ITEMS display-scale tab-strip list-position activity-log child-layout linear-layout
            buffered-paint frame labels dock-guide list-view list-view-model splitter animation menu)
        add_executable(wtl-${test}-test "${unit_tests}/shared/${test}.cpp" shared/controls.manifest)
        target_link_libraries(wtl-${test}-test PRIVATE wtl-shared)
        wtl_test(wtl-${test} wtl-${test}-test)
    endforeach()

    # use the same standalone executable on developer machines and CI runners.
    stage_source(clang_format archive
        https://files.pythonhosted.org/packages/86/07/e5a31c0865e1e10d591c4e511e0db79873c0cf48bb62c3934543295b6f5a/clang_format-22.1.3-py2.py3-none-win_amd64.whl
        426453233bea583775542da9b859de6e088bf32b4f393527fc5b05bbc7d33ae3)
    set(clang_format "${clang_format_SOURCE_DIR}/clang_format/data/bin/clang-format.exe")
    execute_process(COMMAND "${clang_format}" --version COMMAND_ERROR_IS_FATAL ANY)

    file(GLOB_RECURSE format_sources CONFIGURE_DEPENDS shared/*.cpp shared/*.h "${unit_tests}/shared/*.cpp" demo/*.cpp demo/*.h)
    if(NOT MUSIKCUBE_WTL_SHARED_ONLY)
        file(GLOB_RECURSE app_sources CONFIGURE_DEPENDS app/*.cpp app/*.h "${unit_tests}/app/*.cpp"
            "${root}/tests/integration/app/winapi/*.cpp")
        list(APPEND format_sources ${app_sources})
    endif()
    wtl_test(wtl-format "${clang_format}" --dry-run --Werror ${format_sources})

    add_executable(wtl-shared-dock-test "${unit_tests}/shared/dock-tree.cpp")
    target_link_libraries(wtl-shared-dock-test PRIVATE wtl-shared)
    wtl_test(wtl-shared-dock-tree wtl-shared-dock-test)
endif()

if(MUSIKCUBE_WTL_SHARED_ONLY)
    return()
endif()

if(NOT EXISTS "${MUSIKCORE_SDK}/include/musikcore/musikcore.hpp"
    OR NOT EXISTS "${MUSIKCORE_SDK}/lib/musikcore.lib"
    OR NOT EXISTS "${MUSIKCORE_SDK}/bin/musikcore.dll"
    OR NOT IS_DIRECTORY "${MUSIKCORE_SDK}/bin/plugins")
    message(FATAL_ERROR "Set MUSIKCORE_SDK to an installed Windows musikcore SDK")
endif()

add_subdirectory(../shared/smart-playlists smart-playlists)
add_executable(musikcube-wtl WIN32
    app/appearance.cpp
    app/button-icons.cpp
    app/commands.cpp
    app/dialogs/configuration.cpp
    app/dialogs/dialogs.cpp
    app/dialogs/folders.cpp
    app/dialogs/server-settings.cpp
    app/dialogs/smart-playlist.cpp
    app/dialogs/smart-rule-rows.cpp
    app/dialogs/smart-rule-input.cpp
    app/dialogs/smart-rule-paint.cpp
    app/layout/dock-tree.cpp
    app/layout/docking.cpp
    app/layout/frame-layout.cpp
    app/layout/gestures.cpp
    app/layout/panes.cpp
    app/layout/resize.cpp
    app/library/category-browser.cpp
    app/library/category-events.cpp
    app/library/category-filter.cpp
    app/library/category-pages.cpp
    app/library/category-refresh.cpp
    app/library/collection.cpp
    app/library/connections.cpp
    app/library/library-tabs.cpp
    app/library/drag-drop.cpp
    app/library/list-events.cpp
    app/library/list-models.cpp
    app/library/result-summary.cpp
    app/library/results.cpp
    app/library/summary-bar.cpp
    app/library/track-list.cpp
    app/library/track-selection.cpp
    app/library/track-sort.cpp
    app/main-window.cpp
    app/main.cpp
    app/navigation/navigation.cpp
    app/navigation/playlist-editing.cpp
    app/navigation/sidebar.cpp
    app/playback/artwork.cpp
    app/playback/commands.cpp
    app/playback/equalizer.cpp
    app/playback/playback-panel.cpp
    app/playback/spectrum.cpp
    app/session.cpp
    app/settings/localization.cpp
    app/settings/server-store.cpp
    app/settings/server.cpp
    app/settings/theme-settings.cpp
    app/uri.cpp
    resources/app.rc
)
target_include_directories(musikcube-wtl PRIVATE . resources "${MUSIKCORE_SDK}/include")
target_link_libraries(musikcube-wtl PRIVATE smart-rules wtl-shared "${MUSIKCORE_SDK}/lib/musikcore.lib"
    shlwapi crypt32 windowscodecs)
target_link_options(musikcube-wtl PRIVATE /MANIFEST:NO)

set(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY "${root}/bin" CACHE PATH "Windows application output directory")
set(runtime "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>")
set_target_properties(musikcube-wtl PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${runtime}")
add_custom_target(stage-musikcore
    COMMAND "${CMAKE_COMMAND}" "-DSDK=${MUSIKCORE_SDK}" "-DOUTPUT=${runtime}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/StageRuntime.cmake"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/../shared/themes" "${runtime}/resources/wtl/themes"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/locales" "${runtime}/resources/wtl/locales"
    VERBATIM)
add_dependencies(musikcube-wtl stage-musikcore)

if(MUSIKCUBE_WTL_TESTS)
    add_executable(musikcube-wtl-dock-test "${unit_tests}/app/dock-tree.cpp" app/layout/dock-tree.cpp)
    target_include_directories(musikcube-wtl-dock-test PRIVATE .)
    target_link_libraries(musikcube-wtl-dock-test PRIVATE wtl-shared)
    wtl_test(wtl-dock-tree musikcube-wtl-dock-test)

    add_executable(musikcube-wtl-transport-test "${unit_tests}/app/transport-layout.cpp" shared/controls.manifest)
    target_include_directories(musikcube-wtl-transport-test PRIVATE . resources "${MUSIKCORE_SDK}/include")
    target_link_libraries(musikcube-wtl-transport-test PRIVATE wtl-shared "${MUSIKCORE_SDK}/lib/musikcore.lib")
    wtl_test(wtl-transport-layout musikcube-wtl-transport-test)

    add_executable(musikcube-wtl-spectrum-test "${unit_tests}/app/spectrum.cpp" app/playback/spectrum.cpp)
    target_include_directories(musikcube-wtl-spectrum-test PRIVATE . "${MUSIKCORE_SDK}/include")
    target_link_libraries(musikcube-wtl-spectrum-test PRIVATE wtl-shared)
    wtl_test(wtl-spectrum musikcube-wtl-spectrum-test)

    # Use the app's Windows compatibility manifest for layered child windows.
    add_executable(musikcube-wtl-placeholders-test "${unit_tests}/app/track-placeholders.cpp")
    target_include_directories(musikcube-wtl-placeholders-test PRIVATE . "${MUSIKCORE_SDK}/include")
    target_link_libraries(musikcube-wtl-placeholders-test PRIVATE wtl-shared)
    wtl_test(wtl-track-placeholders musikcube-wtl-placeholders-test)

    add_executable(musikcube-wtl-connections-test "${root}/tests/integration/app/winapi/connections.cpp"
        app/library/connections.cpp app/settings/server-store.cpp)
    target_include_directories(musikcube-wtl-connections-test PRIVATE . "${CMAKE_CURRENT_SOURCE_DIR}/.." "${MUSIKCORE_SDK}/include")
    target_link_libraries(musikcube-wtl-connections-test PRIVATE wtl-shared "${MUSIKCORE_SDK}/lib/musikcore.lib" crypt32)
    add_test(NAME wtl-connections COMMAND node "${root}/tests/scripts/winapi-connections.js"
        "$<TARGET_FILE:musikcube-wtl-connections-test>" "${MUSIKCORE_SDK}/bin/plugins")
    set_tests_properties(wtl-connections PROPERTIES TIMEOUT 60 LABELS "integration;winapi")

    add_executable(musikcube-wtl-smart-rules-test "${unit_tests}/app/smart-rules.cpp"
        app/dialogs/smart-rule-rows.cpp app/dialogs/smart-rule-input.cpp app/dialogs/smart-rule-paint.cpp
        app/navigation/navigation.cpp app/settings/localization.cpp resources/app.rc)
    target_include_directories(musikcube-wtl-smart-rules-test PRIVATE . resources "${root}/tests/unit/musikcube" "${MUSIKCORE_SDK}/include")
    target_link_libraries(musikcube-wtl-smart-rules-test PRIVATE smart-rules wtl-shared "${MUSIKCORE_SDK}/lib/musikcore.lib" shlwapi)
    target_link_options(musikcube-wtl-smart-rules-test PRIVATE /MANIFEST:NO)
    wtl_test(wtl-smart-rules musikcube-wtl-smart-rules-test)

    add_executable(musikcube-wtl-theme-test "${unit_tests}/app/theme.cpp" app/settings/theme-settings.cpp)
    target_include_directories(musikcube-wtl-theme-test PRIVATE . "${MUSIKCORE_SDK}/include")
    target_link_libraries(musikcube-wtl-theme-test PRIVATE wtl-shared "${MUSIKCORE_SDK}/lib/musikcore.lib")
    wtl_test(wtl-theme musikcube-wtl-theme-test)

    # tests run against the installed SDK, independent of the local player build.
    file(GLOB sdk_dlls CONFIGURE_DEPENDS "${MUSIKCORE_SDK}/bin/*.dll")
    add_custom_target(stage-test-runtime ALL
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:musikcube-wtl-connections-test>"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${sdk_dlls} "$<TARGET_FILE_DIR:musikcube-wtl-connections-test>"
        VERBATIM)
endif()
