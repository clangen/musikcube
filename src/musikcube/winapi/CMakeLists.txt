cmake_minimum_required(VERSION 3.21)
project(musikcube-winapi LANGUAGES CXX RC)

get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)

if(PROJECT_IS_TOP_LEVEL)
    include("${root}/.cmake/StaticMsvcRuntime.cmake")
    option(ENABLE_PCH "Precompile C++ headers for WTL" ON)
endif()

option(MUSIKCUBE_WTL_TESTS "Build WTL tests" OFF)
option(MUSIKCUBE_WTL_SHARED_ONLY "Build the reusable WTL components without musikcore" OFF)
option(MUSIKCUBE_WTL_DEMO "Build the standalone WTL controls demo" OFF)

# both the player and the controls demo need WTL. use a local checkout when supplied.
include("${root}/.cmake/StageSource.cmake")
set(WTL_ROOT "$ENV{WTL_ROOT}" CACHE PATH "WTL checkout")

if(NOT WTL_ROOT)
    stage_source(wtl)
    set(WTL_ROOT "${wtl_SOURCE_DIR}")
endif()

if(NOT EXISTS "${WTL_ROOT}/Include/atlapp.h")
    message(FATAL_ERROR "Set WTL_ROOT to a WTL checkout")
endif()

# Keep the controls independent of the player SDK. Each target builds its
# own PCH using its own include paths and compile definitions.
function(wtl_configure_compilation target)
    if(ENABLE_PCH)
        target_precompile_headers(${target} PRIVATE ${ARGN})
    endif()
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/MP>")
    endif()
endfunction()

add_subdirectory(shared)

if(MUSIKCUBE_WTL_DEMO)
    add_executable(wtl-demo WIN32
        demo/main.cpp
        shared/controls.manifest
    )
    target_link_libraries(wtl-demo PRIVATE wtl-shared)
endif()

if(MUSIKCUBE_WTL_TESTS)
    enable_testing()
    set(unit_tests "${root}/tests/unit/musikcube/winapi")
    include(SharedTests.cmake)
endif()

if(MUSIKCUBE_WTL_SHARED_ONLY)
    return()
endif()

# a separate build consumes an installed SDK. the root build already provides
# the core, its public headers and a runnable directory for each configuration.
if(PROJECT_IS_TOP_LEVEL)
    set(MUSIKCORE_SDK "${root}/build/sdk" CACHE PATH "Installed Windows musikcore SDK")
    set(MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin"
        CACHE PATH "Windows application output directory")
    include("${root}/.cmake/RuntimeOutput.cmake")
    set(plugins "${MUSIKCORE_SDK}/bin/plugins")

    if(NOT IS_DIRECTORY "${plugins}")
        message(FATAL_ERROR "Run node script/build-and-stage-sdk.js first or set MUSIKCORE_SDK.")
    endif()

    # changing SDKs in an existing build must also change the CMake package.
    set(musikcore_DIR "${MUSIKCORE_SDK}/lib/cmake/musikcore")
    find_package(musikcore CONFIG REQUIRED NO_DEFAULT_PATH)
else()
    set(plugins "${MUSIKCUBE_PLUGIN_OUTPUT_DIRECTORY}")
endif()

add_subdirectory(../shared/smart-playlists smart-playlists)

add_executable(musikcube-winapi WIN32
    app/appearance.cpp
    app/button-icons.cpp
    app/commands.cpp

    app/dialogs/appearance.cpp
    app/dialogs/configuration.cpp
    app/dialogs/dialog-layout.cpp
    app/dialogs/dialogs.cpp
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

    app/library/data-refresh.cpp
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
    app/player-instance.cpp

    app/navigation/navigation.cpp
    app/navigation/playlist-editing.cpp
    app/navigation/sidebar.cpp

    app/playback/artwork.cpp
    app/playback/commands.cpp
    app/playback/equalizer.cpp
    app/playback/mini-backdrop.cpp
    app/playback/mini-player.cpp
    app/playback/mini-visual.cpp
    app/playback/playback-panel.cpp
    app/playback/spectrum.cpp

    app/session.cpp
    app/settings/library-list.cpp
    app/settings/local-libraries.cpp
    app/settings/localization.cpp
    app/settings/server-store.cpp
    app/settings/server.cpp
    app/settings/theme-settings.cpp
    app/taskbar.cpp
    app/tray.cpp
    app/uri.cpp

    resources/app.rc
)

target_include_directories(musikcube-winapi PRIVATE . .. resources)
wtl_configure_compilation(musikcube-winapi
    shared/wtl-controls.h
    <atlgdi.h>
    <atlimage.h>
    <musikcore/musikcore.hpp>
    <algorithm>
    <memory>
    <string>
    <vector>
)

if(MSVC)
    # C++/WinRT uses the experimental coroutine header in C++17.
    set_source_files_properties(app/playback/mini-backdrop.cpp PROPERTIES
        SKIP_PRECOMPILE_HEADERS ON
        COMPILE_DEFINITIONS _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS)
endif()

target_link_libraries(musikcube-winapi PRIVATE
    musikcore::musikcore
    smart-rules
    wtl-shared
    shlwapi
    crypt32
    shcore
    CoreMessaging
    windowscodecs
)

# app.rc embeds the compatibility manifest.
target_link_options(musikcube-winapi PRIVATE /MANIFEST:NO)

# share the runtime with both terminal executables. refresh assets even when
# no C++ sources have changed.
set(runtime "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}")
set_target_properties(musikcube-winapi PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${runtime}")

add_custom_target(winapi-assets
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/../shared/themes"
        "${runtime}/resources/wtl/themes"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/locales"
        "${runtime}/resources/wtl/locales"
    VERBATIM
)
add_dependencies(musikcube-winapi winapi-assets)

if(PROJECT_IS_TOP_LEVEL)
    add_custom_target(stage-musikcore
        COMMAND "${CMAKE_COMMAND}"
            "-DSDK=${MUSIKCORE_SDK}"
            "-DOUTPUT=${runtime}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/StageRuntime.cmake"
        VERBATIM
    )
    add_dependencies(musikcube-winapi stage-musikcore)
else()
    add_dependencies(musikcube-winapi musikcube_runtime)
endif()

if(MUSIKCUBE_WTL_TESTS)
    include(PlayerTests.cmake)
endif()
