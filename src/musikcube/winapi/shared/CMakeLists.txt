add_library(wtl-shared STATIC
    animation/animation.cpp
    controls/activity-log.cpp
    controls/icon-button.cpp
    controls/inline-editor.cpp
    controls/label.cpp
    controls/list-box.cpp
    controls/list-view.cpp
    controls/list-view-model.cpp
    controls/pane-host.cpp
    controls/sidebar.cpp
    controls/slider.cpp
    controls/splitter.cpp
    controls/tab-pager.cpp
    controls/tab-strip.cpp
    controls/tray-icon.cpp
    drawing/frame.cpp
    drawing/control-style.cpp
    drawing/icon-cache.cpp
    drawing/panel.cpp
    layout/child-layout.cpp
    layout/dock-guide.cpp
    layout/docking.cpp
    layout/floating-pane.cpp
    layout/linear-layout.cpp
    layout/measure.cpp
    text/encoding.cpp
    text/localization.cpp
    theme/menu.cpp
    theme/theme.cpp
)

target_compile_features(wtl-shared PUBLIC cxx_std_17)
target_compile_definitions(wtl-shared PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_include_directories(wtl-shared PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${WTL_ROOT}/Include")
target_link_libraries(wtl-shared PUBLIC comctl32 dwmapi gdiplus runtimeobject shell32 uxtheme)
wtl_configure_compilation(wtl-shared
    <windows.h>
    <commctrl.h>
    <objidl.h>
    <gdiplus.h>
    <algorithm>
    <memory>
    <string>
    <vector>
)

if(MSVC)
    # C++/WinRT selects the experimental coroutine header in C++17 mode.
    set_source_files_properties(theme/theme.cpp PROPERTIES
        SKIP_PRECOMPILE_HEADERS ON
        COMPILE_DEFINITIONS _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS)
endif()
