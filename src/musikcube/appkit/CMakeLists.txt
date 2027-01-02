cmake_minimum_required(VERSION 3.21)
project(musikcube-appkit LANGUAGES CXX OBJCXX)

set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD_REQUIRED YES)

get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(themes "${CMAKE_CURRENT_SOURCE_DIR}/../shared/themes")

# the root build supplies musikcore. only a standalone configure needs an installed SDK.
if(PROJECT_IS_TOP_LEVEL)
    include(CTest)
    option(ENABLE_PCH "Precompile Objective-C++ headers for AppKit" ON)
    set(MUSIKCORE_SDK "${root}/build/sdk" CACHE PATH "Installed macOS SDK")
    set(runtime "${MUSIKCORE_SDK}/share/musikcube")

    if(NOT IS_DIRECTORY "${runtime}/plugins")
        message(FATAL_ERROR "Run node script/build-and-stage-sdk.js first or set MUSIKCORE_SDK.")
    endif()

    # changing SDKs in an existing build must also change the CMake package.
    set(musikcore_DIR "${MUSIKCORE_SDK}/lib/cmake/musikcore")
    find_package(musikcore CONFIG REQUIRED NO_DEFAULT_PATH)
else()
    # keep the icon renderer, launcher and static libraries out of bin/ and plugins/.
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endif()

add_subdirectory(../shared/smart-playlists smart-playlists)

# render each icon size from the matching artwork before iconutil assembles the icon.
add_executable(appkit-icon-render tools/RenderIcon.mm)
target_compile_options(appkit-icon-render PRIVATE -fobjc-arc)
target_link_libraries(appkit-icon-render PRIVATE "-framework AppKit" "-framework CoreGraphics")

set(icon_base "${CMAKE_CURRENT_SOURCE_DIR}/resources/musikcube-crt")
set(iconset "${CMAKE_CURRENT_BINARY_DIR}/musikcube.iconset")
set(app_icon "${CMAKE_CURRENT_BINARY_DIR}/resources/musikcube.icns")

add_custom_command(
    OUTPUT "${app_icon}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/resources" "${iconset}"
    COMMAND appkit-icon-render "${icon_base}" "${iconset}"
    COMMAND iconutil -c icns "${iconset}" -o "${app_icon}"
    DEPENDS
        appkit-icon-render
        "${CMAKE_CURRENT_LIST_FILE}"
        "${icon_base}.svg"
        "${icon_base}-16.svg"
        "${icon_base}-32.svg"
        "${icon_base}-64.svg"
        "${icon_base}-128.svg"
    VERBATIM
)

add_custom_target(appkit-icon DEPENDS "${app_icon}")

# the combined app launches a chooser before starting either player.
add_executable(musikcube-launcher Launcher.mm)
# the launcher only needs AppKit. it is copied into the bundle without an install-time rpath fixup.
set_target_properties(musikcube-launcher PROPERTIES SKIP_BUILD_RPATH YES)
target_compile_options(musikcube-launcher PRIVATE -fobjc-arc)
target_link_libraries(musikcube-launcher PRIVATE "-framework AppKit")

# the UI test driver builds the same views with its own entry point.
set(appkit_sources
    main.mm
    Browser.mm
    LibraryTabs.mm
    LibraryEditor.mm
    LocalLibraries.mm
    RemoteLibraries.mm
    LibraryBar.mm
    Sidebar.mm
    TrackResults.mm

    Player.mm
    MenuBar.mm
    MenuBarPlayer.mm
    PlaylistEditor.mm
    SmartPlaylistEditor.mm
    SmartRuleTable.mm
    Equalizer.mm

    Docking.mm
    Drag.mm
    Extras.mm
    Theme.mm
    ControlStyle.mm

    Settings.mm
    Preferences.mm
    PluginSettings.mm
)

function(configure_appkit_player target)
    add_dependencies(${target} appkit-icon)
    target_compile_options(${target} PRIVATE -fobjc-arc)
    target_include_directories(${target} PRIVATE "${root}/src/musikcube")

    if(ENABLE_PCH)
        target_precompile_headers(${target} PRIVATE
            <AppKit/AppKit.h>
            <musikcore/musikcore.hpp>
        )
    endif()

    target_link_libraries(${target} PRIVATE
        musikcore::musikcore
        smart-rules
        "-framework AppKit"
        "-framework QuartzCore"
    )
endfunction()

add_executable(musikcube-appkit ${appkit_sources})
configure_appkit_player(musikcube-appkit)

set(bundle_runtime "@executable_path/../Resources/musikcore")
set(bundle_rpath "${bundle_runtime};${bundle_runtime}/lib")

if(PROJECT_IS_TOP_LEVEL)
    # the SDK script stages both a console executable and a self-contained bundle.
    set_target_properties(musikcube-appkit PROPERTIES
        BUILD_WITH_INSTALL_RPATH YES
        INSTALL_RPATH "@executable_path/musikcore;@executable_path/musikcore/lib;${bundle_rpath}"
    )
else()
    add_dependencies(musikcube-appkit musikcube musikcube-launcher)
    # the development bundle loads the same core as the terminal player.
    # installation switches to the private runtime in the distribution bundle.
    set_target_properties(musikcube-appkit PROPERTIES
        MACOSX_BUNDLE YES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist"
        OUTPUT_NAME musikcube
        RUNTIME_OUTPUT_DIRECTORY "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}"
        BUILD_RPATH "@executable_path/../../..;@executable_path/../../../lib"
        INSTALL_RPATH "${bundle_rpath}"
    )

    # refresh the signature when the launcher, artwork, themes or property list change.
    file(GLOB_RECURSE theme_files CONFIGURE_DEPENDS "${themes}/*")
    set_property(TARGET musikcube-appkit APPEND PROPERTY LINK_DEPENDS
        "$<TARGET_FILE:musikcube-launcher>"
        "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist"
        "${app_icon}"
        ${theme_files}
    )

    set(resources "$<TARGET_BUNDLE_DIR:musikcube-appkit>/Contents/Resources")
    add_custom_command(TARGET musikcube-appkit POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:musikcube-launcher>"
            "$<TARGET_FILE_DIR:musikcube-appkit>/musikcube-launcher"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${resources}/musikcore" "${resources}/themes"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${themes}" "${resources}/themes"
        COMMAND "${CMAKE_COMMAND}" -E copy "${app_icon}" "${resources}/musikcube.icns"
        COMMAND codesign --force --sign - "$<TARGET_FILE:musikcube-appkit>"
        COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:musikcube-appkit>"
        COMMAND codesign --verify --deep --strict "$<TARGET_BUNDLE_DIR:musikcube-appkit>"
        VERBATIM
    )

    install(TARGETS musikcube-appkit BUNDLE DESTINATION . COMPONENT appkit EXCLUDE_FROM_ALL)
endif()

# both UI drivers run outside an app bundle. embed their test identity in the executable.
if(BUILD_TESTING)
    set(test_plist "${root}/tests/ui/appkit/Info.plist")
    add_library(appkit-test-identity INTERFACE)
    target_link_options(appkit-test-identity INTERFACE "LINKER:-sectcreate,__TEXT,__info_plist,${test_plist}")
    set_property(TARGET appkit-test-identity PROPERTY INTERFACE_LINK_DEPENDS "${test_plist}")
endif()

# the interactive SDK checks need a logged-in desktop and an isolated plugin directory.
if(PROJECT_IS_TOP_LEVEL AND BUILD_TESTING)
    file(COPY "${themes}" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/resources/wtl")

    add_executable(appkit-check EXCLUDE_FROM_ALL
        ${appkit_sources}
        "${root}/tests/ui/appkit/check.mm"
    )
    configure_appkit_player(appkit-check)
    target_link_libraries(appkit-check PRIVATE appkit-test-identity)
    add_executable(appkit-refresh-test EXCLUDE_FROM_ALL
        "${root}/tests/unit/musikcube/appkit/data-refresh.cpp"
    )
    target_compile_features(appkit-refresh-test PRIVATE cxx_std_17)
    target_include_directories(appkit-refresh-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME appkit.data_refresh COMMAND appkit-refresh-test)
    set_tests_properties(appkit.data_refresh PROPERTIES LABELS "unit;appkit")
    add_dependencies(appkit-check smart-rules-test appkit-refresh-test)

    set_target_properties(appkit-check PROPERTIES BUILD_RPATH "${runtime};${runtime}/lib")
    target_compile_definitions(appkit-check PRIVATE APPKIT_TEST)
    target_include_directories(appkit-check PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${root}/tests/unit/musikcube"
    )

    add_custom_command(TARGET appkit-check POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E create_symlink "${runtime}" "$<TARGET_FILE_DIR:appkit-check>/musikcore"
        VERBATIM
    )

    add_test(NAME appkit.library
        COMMAND python3 "${root}/tests/scripts/appkit.py" "$<TARGET_FILE:appkit-check>"
    )
    add_test(NAME appkit.scan
        COMMAND python3 "${root}/tests/scripts/appkit.py" "$<TARGET_FILE:appkit-check>" --scan-batches
    )
    set_tests_properties(appkit.library appkit.scan PROPERTIES TIMEOUT 60 LABELS "ui;appkit")
    if(EXISTS "${runtime}/musikcubed")
        find_program(node_executable node)
        if(node_executable)
            add_test(NAME appkit.local_daemon
                COMMAND "${node_executable}" "${root}/tests/scripts/check-gui-daemon.js"
                    "$<TARGET_FILE:appkit-check>" "${runtime}/musikcubed"
            )
            set_tests_properties(appkit.local_daemon PROPERTIES TIMEOUT 60 LABELS "ui;appkit;daemon")
        endif()
    endif()
endif()
