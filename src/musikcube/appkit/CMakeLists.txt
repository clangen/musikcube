cmake_minimum_required(VERSION 3.21)
project(musikcube-appkit LANGUAGES CXX OBJCXX)
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(MUSIKCORE_SDK "${root}/build/sdk" CACHE PATH "Installed macOS SDK")
set(runtime "${MUSIKCORE_SDK}/share/musikcube")
if(NOT EXISTS "${runtime}/libmusikcore.dylib" OR NOT IS_DIRECTORY "${runtime}/plugins")
    message(FATAL_ERROR "Stage the macOS SDK first or set MUSIKCORE_SDK.")
endif()

add_executable(appkit-icon-render tools/RenderIcon.mm)
set_target_properties(appkit-icon-render PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED YES)
target_compile_options(appkit-icon-render PRIVATE -fobjc-arc)
target_link_libraries(appkit-icon-render PRIVATE "-framework AppKit" "-framework CoreGraphics")
set(icon_base "${CMAKE_CURRENT_SOURCE_DIR}/resources/musikcube-crt")
set(icon_sources "${icon_base}.svg" "${icon_base}-16.svg" "${icon_base}-32.svg"
    "${icon_base}-64.svg" "${icon_base}-128.svg")
set(iconset "${CMAKE_CURRENT_BINARY_DIR}/musikcube.iconset")
set(app_icon "${CMAKE_CURRENT_BINARY_DIR}/resources/musikcube.icns")
add_custom_command(OUTPUT "${app_icon}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/resources" "${iconset}"
    COMMAND appkit-icon-render "${icon_base}" "${iconset}"
    COMMAND iconutil -c icns "${iconset}" -o "${app_icon}"
    DEPENDS appkit-icon-render ${icon_sources} "${CMAKE_CURRENT_LIST_FILE}" VERBATIM)
add_custom_target(appkit-icon DEPENDS "${app_icon}")

add_executable(musikcube-launcher Launcher.mm)
target_compile_options(musikcube-launcher PRIVATE -fobjc-arc)
target_link_libraries(musikcube-launcher PRIVATE "-framework AppKit")

include(CTest)
add_subdirectory(../shared/smart-playlists smart-playlists)
set(appkit_sources
    main.mm Sidebar.mm Browser.mm Connections.mm LibraryBar.mm Player.mm PlaylistEditor.mm SmartRuleTable.mm SmartPlaylistEditor.mm
    Docking.mm Drag.mm TrackResults.mm Extras.mm Theme.mm ControlStyle.mm Equalizer.mm Settings.mm Preferences.mm PluginSettings.mm)
add_executable(musikcube-appkit ${appkit_sources})
add_dependencies(musikcube-appkit appkit-icon)
set_target_properties(musikcube-appkit PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED YES
    BUILD_WITH_INSTALL_RPATH YES
    INSTALL_RPATH "@executable_path/musikcore;@executable_path/musikcore/lib;@executable_path/../Resources/musikcore;@executable_path/../Resources/musikcore/lib")
target_compile_options(musikcube-appkit PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
target_include_directories(musikcube-appkit PRIVATE "${MUSIKCORE_SDK}/include")
target_link_libraries(musikcube-appkit PRIVATE smart-rules "${runtime}/libmusikcore.dylib" "-framework AppKit" "-framework QuartzCore")
if(BUILD_TESTING)
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/../shared/themes" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/resources/wtl")
    add_executable(appkit-check EXCLUDE_FROM_ALL ${appkit_sources} "${root}/tests/ui/appkit/check.mm")
    add_dependencies(appkit-check appkit-icon smart-rules-test)
    set_target_properties(appkit-check PROPERTIES OBJCXX_STANDARD 17 BUILD_RPATH "${runtime};${runtime}/lib")
    target_compile_options(appkit-check PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    target_compile_definitions(appkit-check PRIVATE APPKIT_TEST)
    target_include_directories(appkit-check PRIVATE "${MUSIKCORE_SDK}/include" "${CMAKE_CURRENT_SOURCE_DIR}" "${root}/tests/unit/musikcube")
    target_link_libraries(appkit-check PRIVATE smart-rules "${runtime}/libmusikcore.dylib" "-framework AppKit" "-framework QuartzCore")
    add_custom_command(TARGET appkit-check POST_BUILD COMMAND "${CMAKE_COMMAND}" -E create_symlink
        "${runtime}" "$<TARGET_FILE_DIR:appkit-check>/musikcore")
    add_test(NAME appkit.library COMMAND python3 "${root}/tests/scripts/appkit.py" "$<TARGET_FILE:appkit-check>")
    set_tests_properties(appkit.library PROPERTIES TIMEOUT 60 LABELS "ui;appkit")
endif()
