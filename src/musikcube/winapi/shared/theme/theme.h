#pragma once
#include <windows.h>
#include <filesystem>
#include <string>
#include <utility>
#include <initializer_list>

namespace wtl { namespace Theme {
    enum class Mode { System, Light, Dark, GruvboxDarkMedium };

    struct Palette {
        COLORREF background, foreground, panel, surface, surfaceAlt, border, hover;
        COLORREF selection, selectionText, activeRow, accent, heading, headingText;
        COLORREF control, controlHover, controlPressed, graphBackground;
        COLORREF tabStrip, tabSurface, tabEdge, tabHover, tabOutline;
        COLORREF dropTarget, dropBorder, dockTarget, dockActive, dockHover, dockPressed, activeRowText, mutedForeground,
            dockText;
        COLORREF sidebarSelectionBorder;
        COLORREF sectionHeading, filterText, checkmark, searchHighlight;
        std::filesystem::path icons;
        std::wstring selectedTabIconSuffix;
        COLORREF listHeader = panel;
        COLORREF listHeaderHover = hover;
        COLORREF listHeaderSeparator = border;
    };

    // Applications can map existing theme keys onto the shared palette.
    // Aliases are read during initialization and never retained.
    using ColorKey = std::pair<const wchar_t*, COLORREF Palette::*>;
    void Initialize(Mode initial = Mode::System, const std::filesystem::path& directory = {},
        std::initializer_list<ColorKey> aliases = {});
    Mode GetMode();
    void Refresh();
    void SetMode(Mode mode);
    bool IsDark();
    const Palette& Current();
    COLORREF SearchHighlight();
    const std::filesystem::path& FallbackIcons();
    void ApplyCaption(HWND window);
    void ApplyNativeControl(HWND control);
    void ApplyNativeControls(HWND parent);
}}
