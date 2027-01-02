#include "theme.h"
#include "drawing/panel.h"
#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <string>
#include <algorithm>
#include <iterator>
#include <fstream>
#include <winrt/Windows.Data.Json.h>

namespace wtl { namespace Theme {
    namespace {
        Mode mode = Mode::System;
        bool effectiveDark = false;
        Palette light { RGB(214, 211, 203), RGB(25, 25, 25), RGB(194, 190, 181), RGB(255, 255, 255), RGB(244, 244, 244),
            RGB(162, 158, 149), RGB(238, 236, 230), RGB(0, 120, 215), RGB(255, 255, 255), RGB(40, 160, 255),
            RGB(20, 40, 84), RGB(20, 40, 84), RGB(255, 255, 255), RGB(224, 221, 213), RGB(234, 231, 223),
            RGB(200, 197, 190), RGB(184, 181, 173), RGB(214, 220, 215), RGB(243, 245, 243), RGB(201, 207, 202),
            RGB(228, 233, 229), RGB(186, 193, 187), RGB(204, 218, 237), RGB(37, 72, 122), RGB(53, 68, 87),
            RGB(45, 112, 181), RGB(61, 108, 158), RGB(44, 92, 146), RGB(255, 255, 255), RGB(125, 125, 125),
            RGB(255, 255, 255), RGB(162, 158, 149), RGB(20, 40, 84), RGB(255, 255, 255), RGB(25, 25, 25),
            RGB(157, 110, 0), {}, {} };
        Palette dark { RGB(20, 20, 20), RGB(201, 201, 201), RGB(31, 31, 31), RGB(31, 31, 31), RGB(38, 38, 38),
            RGB(60, 60, 60), RGB(41, 41, 41), RGB(45, 83, 118), RGB(255, 255, 255), RGB(58, 105, 146),
            RGB(130, 180, 235), RGB(41, 41, 41), RGB(201, 201, 201), RGB(41, 41, 41), RGB(60, 60, 60), RGB(82, 82, 82),
            RGB(60, 60, 60), RGB(20, 20, 20), RGB(41, 41, 41), RGB(60, 60, 60), RGB(60, 60, 60), RGB(80, 80, 80),
            RGB(49, 49, 49), RGB(146, 146, 146), RGB(48, 48, 48), RGB(83, 83, 83), RGB(70, 70, 70), RGB(83, 83, 83),
            RGB(255, 255, 255), RGB(159, 159, 159), RGB(201, 201, 201), RGB(162, 162, 162), RGB(80, 80, 80),
            RGB(179, 179, 179), RGB(181, 181, 181), RGB(181, 181, 181), {}, {}, RGB(70, 70, 70), RGB(82, 82, 82),
            RGB(159, 159, 159) };
        // Gruvbox Dark Medium colors mirror the Rust client's palette.
        Palette gruvbox { RGB(40, 40, 40), RGB(235, 219, 178), RGB(50, 48, 47), RGB(50, 48, 47), RGB(56, 53, 51),
            RGB(80, 73, 69), RGB(60, 56, 54), RGB(98, 99, 46), RGB(235, 219, 178), RGB(250, 189, 47), RGB(184, 187, 38),
            RGB(60, 56, 54), RGB(235, 219, 178), RGB(60, 56, 54), RGB(80, 73, 69), RGB(98, 99, 46), RGB(80, 73, 69),
            RGB(40, 40, 40), RGB(60, 56, 54), RGB(80, 73, 69), RGB(80, 73, 69), RGB(102, 92, 84), RGB(104, 47, 36),
            RGB(254, 128, 25), RGB(52, 67, 53), RGB(76, 104, 67), RGB(102, 79, 63), RGB(125, 89, 65), RGB(40, 40, 40),
            RGB(189, 174, 147), RGB(235, 219, 178), RGB(184, 187, 38), RGB(51, 68, 60), RGB(142, 192, 124),
            RGB(250, 189, 47), RGB(250, 189, 47), {}, {} };

        void LoadTheme(
            Palette& palette, const std::filesystem::path& directory, std::initializer_list<ColorKey> aliases) {
            static constexpr ColorKey colors[] {
                { L"background", &Palette::background },
                { L"foreground", &Palette::foreground },
                { L"panel", &Palette::panel },
                { L"surface", &Palette::surface },
                { L"surfaceAlt", &Palette::surfaceAlt },
                { L"border", &Palette::border },
                { L"hover", &Palette::hover },
                { L"selection", &Palette::selection },
                { L"selectionText", &Palette::selectionText },
                { L"activeRow", &Palette::activeRow },
                { L"accent", &Palette::accent },
                { L"heading", &Palette::heading },
                { L"headingText", &Palette::headingText },
                { L"control", &Palette::control },
                { L"controlHover", &Palette::controlHover },
                { L"controlPressed", &Palette::controlPressed },
                { L"graphBackground", &Palette::graphBackground },
                { L"tabStrip", &Palette::tabStrip },
                { L"tabSurface", &Palette::tabSurface },
                { L"tabEdge", &Palette::tabEdge },
                { L"tabHover", &Palette::tabHover },
                { L"tabOutline", &Palette::tabOutline },
                { L"dropTarget", &Palette::dropTarget },
                { L"dropBorder", &Palette::dropBorder },
                { L"dockTarget", &Palette::dockTarget },
                { L"dockActive", &Palette::dockActive },
                { L"dockHover", &Palette::dockHover },
                { L"dockPressed", &Palette::dockPressed },
                { L"activeRowText", &Palette::activeRowText },
                { L"mutedForeground", &Palette::mutedForeground },
                { L"dockText", &Palette::dockText },
                { L"sidebarSelectionBorder", &Palette::sidebarSelectionBorder },
                { L"sectionHeading", &Palette::sectionHeading },
                { L"listHeader", &Palette::listHeader },
                { L"listHeaderHover", &Palette::listHeaderHover },
                { L"listHeaderSeparator", &Palette::listHeaderSeparator },
                { L"filterText", &Palette::filterText },
                { L"checkmark", &Palette::checkmark },
                { L"searchHighlight", &Palette::searchHighlight },
            };

            palette.icons = directory / L"icons";
            std::ifstream input(directory / L"theme.json", std::ios::binary);

            if (!input) {
                return;
            }

            try {
                using namespace winrt::Windows::Data::Json;
                const std::string contents(std::istreambuf_iterator<char>(input), {});
                JsonObject definition { nullptr };

                if (!JsonObject::TryParse(winrt::to_hstring(contents), definition)) {
                    return;
                }

                const auto iconPath = [&](const wchar_t* key) {
                    const std::filesystem::path relative(definition.GetNamedString(key, L"").c_str());

                    if (relative.empty() || relative.has_root_path() ||
                        std::find(relative.begin(), relative.end(), std::filesystem::path(L"..")) != relative.end())
                    {
                        return std::filesystem::path {};
                    }

                    return directory / relative;
                };

                if (auto icons = iconPath(L"icons"); !icons.empty()) {
                    palette.icons = std::move(icons);
                }

                const auto suffix = definition.GetNamedString(L"selectedTabIconSuffix", L"");

                if (std::wstring_view(suffix).find_first_not_of(L"-_abcdefghijklmnopqrstuvwxyz0123456789") ==
                    std::wstring_view::npos)
                {
                    palette.selectedTabIconSuffix = suffix.c_str();
                }

                const auto values = definition.GetNamedObject(L"colors", nullptr);

                if (!values) {
                    return;
                }

                const auto loadColors = [&](const auto& keys) {
                    for (const auto& [name, member] : keys) {
                        const auto value = values.GetNamedString(name, L"");

                        if (value.size() == 7 && value[0] == L'#' &&
                            std::wstring_view(value).find_first_not_of(L"0123456789abcdefABCDEF", 1) ==
                                std::wstring_view::npos)
                        {
                            const auto rgb = std::wcstoul(value.c_str() + 1, nullptr, 16);
                            palette.*member = RGB(rgb >> 16, rgb >> 8, rgb);
                        }
                    }
                };

                loadColors(colors);
                loadColors(aliases);
            }
            catch (const winrt::hresult_error&) {
                // Keep the built-in defaults if the theme file cannot be read.
            }
        }

        bool IsEmbeddedPushButton(HWND button) {
            const auto type = GetWindowLongPtrW(button, GWL_STYLE) & BS_TYPEMASK;
            constexpr LONG_PTR embedded = WS_CHILD | DS_CONTROL;
            return (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) &&
                (GetWindowLongPtrW(GetParent(button), GWL_STYLE) & embedded) == embedded;
        }

        LRESULT CALLBACK DialogButton(HWND button, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
            const bool custom = IsDark() || HasBackdrop(button) || IsEmbeddedPushButton(button);
            if (!custom && message == WM_UPDATEUISTATE) {
                w = MAKEWPARAM(UIS_SET, HIWORD(w) | UISF_HIDEFOCUS);
            }

            if (message == WM_MOUSEMOVE) {
                TRACKMOUSEEVENT tracking { sizeof(tracking), TME_LEAVE, button, 0 };
                TrackMouseEvent(&tracking);

                if (custom) {
                    InvalidateRect(button, nullptr, FALSE);
                }
            }

            if (message == WM_MOUSELEAVE && custom) {
                InvalidateRect(button, nullptr, FALSE);
            }

            if (custom && message == WM_ERASEBKGND) {
                return 1;
            }

            if (custom && (message == WM_PAINT || message == WM_PRINTCLIENT)) {
                PAINTSTRUCT paint {};
                HDC output = message == WM_PAINT ? BeginPaint(button, &paint) : reinterpret_cast<HDC>(w);
                RECT bounds {};
                GetClientRect(button, &bounds);
                PaintPanel(button, output, bounds, [&](HDC dc) {
                    const auto& palette = Current();
                    const auto style = GetWindowLongPtrW(button, GWL_STYLE) & BS_TYPEMASK;
                    const bool check = style == BS_CHECKBOX || style == BS_AUTOCHECKBOX || style == BS_3STATE ||
                        style == BS_AUTO3STATE;
                    const bool radio = style == BS_RADIOBUTTON || style == BS_AUTORADIOBUTTON;
                    const bool group = style == BS_GROUPBOX;
                    POINT cursor {};
                    GetCursorPos(&cursor);
                    ScreenToClient(button, &cursor);
                    const bool hot = IsWindowEnabled(button) && PtInRect(&bounds, cursor);
                    const bool pressed = (SendMessageW(button, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0;
                    HBRUSH brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
                    if (check || radio || group) {
                        FillPanel(button, dc, bounds, palette.background);
                    }
                    else {
                        SetDCBrushColor(dc,
                            pressed   ? palette.controlPressed
                                : hot ? palette.controlHover
                                      : palette.control);
                        FillRect(dc, &bounds, brush);
                    }
                    SetBkMode(dc, TRANSPARENT);
                    SetTextColor(dc, IsWindowEnabled(button) ? palette.foreground : palette.mutedForeground);
                    auto font = reinterpret_cast<HFONT>(SendMessageW(button, WM_GETFONT, 0, 0));

                    if (font) {
                        SelectObject(dc, font);
                    }

                    wchar_t label[512] {};
                    GetWindowTextW(button, label, static_cast<int>(std::size(label)));
                    RECT text = bounds;

                    if (check || radio) {
                        const int size = MulDiv(13, GetDpiForWindow(button), USER_DEFAULT_SCREEN_DPI);
                        const int y = (bounds.bottom - bounds.top - size) / 2;
                        RECT mark { bounds.left, y, bounds.left + size, y + size };
                        SetDCBrushColor(dc, palette.surface);
                        FillRect(dc, &mark, brush);
                        SetDCBrushColor(dc, palette.border);
                        FrameRect(dc, &mark, brush);

                        const auto state = SendMessageW(button, BM_GETCHECK, 0, 0);
                        if (state != BST_UNCHECKED) {
                            if (state == BST_INDETERMINATE) {
                                RECT dash = mark;
                                InflateRect(&dash, -size / 5, -size * 2 / 5);
                                SetDCBrushColor(
                                    dc, IsWindowEnabled(button) ? palette.checkmark : palette.mutedForeground);
                                FillRect(dc, &dash, brush);
                            }
                            else if (radio) {
                                RECT dot = mark;
                                InflateRect(&dot, -size / 3, -size / 3);
                                SetDCBrushColor(dc, palette.foreground);
                                FillRect(dc, &dot, brush);
                            }
                            else {
                                Gdiplus::Graphics graphics(dc);
                                graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                                const auto color =
                                    !IsWindowEnabled(button) ? palette.mutedForeground : palette.checkmark;
                                Gdiplus::Pen pen(Gdiplus::Color(GetRValue(color), GetGValue(color), GetBValue(color)),
                                    std::max(1.0f, size / 7.0f));
                                pen.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
                                pen.SetLineJoin(Gdiplus::LineJoinRound);
                                const Gdiplus::PointF points[] {
                                    { mark.left + size * 0.23f, y + size * 0.51f },
                                    { mark.left + size * 0.43f, y + size * 0.70f },
                                    { mark.left + size * 0.77f, y + size * 0.31f },
                                };

                                graphics.DrawLines(&pen, points, static_cast<INT>(std::size(points)));
                            }
                        }

                        text.left += size + MulDiv(4, GetDpiForWindow(button), USER_DEFAULT_SCREEN_DPI);
                    }
                    else if (!group) {
                        SetDCBrushColor(dc, palette.border);
                        FrameRect(dc, &bounds, brush);
                    }

                    if (check || radio || group) {
                        DrawPanelText(button, dc, label, -1, text, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
                    }
                    else {
                        DrawTextW(dc, label, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
                    }
                    if (GetFocus() == button && !(SendMessageW(button, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
                        RECT focus = bounds;
                        InflateRect(&focus, -2, -2);
                        SetDCBrushColor(dc, palette.accent);
                        FrameRect(dc, &focus, brush);
                    }
                });

                if (message == WM_PAINT) {
                    EndPaint(button, &paint);
                }

                return 0;
            }

            if (message == WM_NCDESTROY) {
                RemoveWindowSubclass(button, DialogButton, 1);
            }

            LRESULT result = DefSubclassProc(button, message, w, l);

            if (custom &&
                (message == BM_SETCHECK || message == BM_SETSTATE || message == WM_ENABLE || message == WM_SETTEXT ||
                    message == WM_SETFOCUS || message == WM_KILLFOCUS))
            {
                InvalidateRect(button, nullptr, FALSE);
            }

            return result;
        }

        LRESULT CALLBACK FramedEdit(HWND edit, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
            if (message == WM_NCDESTROY) {
                RemoveWindowSubclass(edit, FramedEdit, 1);
            }

            if (message == WM_NCPAINT && IsDark() && !(GetWindowLongPtrW(edit, GWL_STYLE) & (WS_VSCROLL | WS_HSCROLL)))
            {
                RECT outer {}, inner {};
                GetWindowRect(edit, &outer);
                GetClientRect(edit, &inner);
                MapWindowPoints(edit, nullptr, reinterpret_cast<POINT*>(&inner), 2);
                OffsetRect(&inner, -outer.left, -outer.top);
                RECT frame { 0, 0, outer.right - outer.left, outer.bottom - outer.top };

                if (HDC dc = GetWindowDC(edit)) {
                    ExcludeClipRect(dc, inner.left, inner.top, inner.right, inner.bottom);
                    const auto& palette = Current();
                    auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
                    SetDCBrushColor(dc, palette.surface);
                    FillRect(dc, &frame, brush);
                    SetDCBrushColor(dc, GetFocus() == edit ? palette.accent : palette.border);
                    FrameRect(dc, &frame, brush);
                    ReleaseDC(edit, dc);
                    return 0;
                }
            }

            const auto result = DefSubclassProc(edit, message, w, l);

            if (IsDark() && (message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_ENABLE)) {
                RedrawWindow(edit, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
            }

            return result;
        }

        LRESULT CALLBACK DialogCombo(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
            const bool custom = IsDark() || HasBackdrop(window);
            const auto type = GetWindowLongPtrW(window, GWL_STYLE) & 0x3;

            if (message == WM_MOUSEMOVE) {
                TRACKMOUSEEVENT tracking { sizeof(tracking), TME_LEAVE, window, 0 };
                TrackMouseEvent(&tracking);

                if (custom) {
                    InvalidateRect(window, nullptr, FALSE);
                }
            }

            if (message == WM_MOUSELEAVE && custom) {
                InvalidateRect(window, nullptr, FALSE);
            }

            if (custom && type == CBS_DROPDOWNLIST && message == WM_ERASEBKGND) {
                return 1;
            }

            if (custom && type == CBS_DROPDOWNLIST && (message == WM_PAINT || message == WM_PRINTCLIENT)) {
                PAINTSTRUCT paint {};
                HDC output = message == WM_PAINT ? BeginPaint(window, &paint) : reinterpret_cast<HDC>(w);
                RECT bounds {};
                GetClientRect(window, &bounds);
                PaintOpaque(window, output, bounds, [&](HDC dc) {
                    const auto& palette = Current();
                    HBRUSH brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
                    SetDCBrushColor(dc, palette.surface);
                    FillRect(dc, &bounds, brush);
                    SetDCBrushColor(dc, palette.border);
                    FrameRect(dc, &bounds, brush);
                    auto font = reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0));

                    if (font) {
                        SelectObject(dc, font);
                    }

                    SetBkMode(dc, TRANSPARENT);
                    SetTextColor(dc, IsWindowEnabled(window) ? palette.foreground : palette.mutedForeground);
                    wchar_t label[1024] {};
                    GetWindowTextW(window, label, static_cast<int>(std::size(label)));
                    const int buttonWidth = MulDiv(18, GetDpiForWindow(window), USER_DEFAULT_SCREEN_DPI);
                    RECT text = bounds;
                    text.left += MulDiv(5, GetDpiForWindow(window), USER_DEFAULT_SCREEN_DPI);
                    text.right -= buttonWidth;
                    DrawTextW(dc, label, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
                    const int x = bounds.right - buttonWidth / 2;
                    const int y = (bounds.top + bounds.bottom) / 2;
                    POINT arrow[] { { x - 3, y - 1 }, { x + 3, y - 1 }, { x, y + 2 } };
                    SelectObject(dc, GetStockObject(NULL_PEN));
                    SelectObject(dc, brush);
                    SetDCBrushColor(dc, palette.foreground);
                    Polygon(dc, arrow, 3);

                    if (GetFocus() == window && !(SendMessageW(window, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
                        RECT focus = bounds;
                        InflateRect(&focus, -2, -2);
                        focus.right -= buttonWidth;
                        DrawFocusRect(dc, &focus);
                    }
                });

                if (message == WM_PAINT) {
                    EndPaint(window, &paint);
                }

                return 0;
            }

            if (message == WM_NCDESTROY) {
                RemoveWindowSubclass(window, DialogCombo, 1);
            }

            LRESULT result = DefSubclassProc(window, message, w, l);

            if (custom &&
                (message == CB_SETCURSEL || message == WM_ENABLE || message == WM_SETTEXT || message == WM_SETFOCUS ||
                    message == WM_KILLFOCUS || message == WM_KEYUP || message == WM_LBUTTONUP ||
                    message == WM_MOUSEWHEEL))
            {
                InvalidateRect(window, nullptr, FALSE);
            }

            return result;
        }

        BOOL CALLBACK ThemeDialogChild(HWND child, LPARAM) {
            wchar_t name[64] {};
            GetClassNameW(child, name, static_cast<int>(std::size(name)));

            if (_wcsicmp(name, L"ComboBox") == 0) {
                SetWindowSubclass(child, DialogCombo, 1, 0);
            }

            if (_wcsicmp(name, L"Button") == 0) {
                SetWindowSubclass(child, DialogButton, 1, 0);

                if (!IsDark()) {
                    SendMessageW(child, WM_UPDATEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
                }
            }

            ApplyNativeControl(child);

            return TRUE;
        }

        LRESULT CALLBACK DialogTheme(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
            if (message == WM_ERASEBKGND && HasBackdrop(window)) {
                RECT bounds {};
                GetClientRect(window, &bounds);
                FillPanel(window, reinterpret_cast<HDC>(w), bounds, Current().background);
                return TRUE;
            }
            if (message == WM_SHOWWINDOW && w) {
                EnumChildWindows(window, ThemeDialogChild, 0);
            }

            if (IsDark() &&
                (message == WM_CTLCOLORDLG || message == WM_CTLCOLORSTATIC || message == WM_CTLCOLOREDIT ||
                    message == WM_CTLCOLORLISTBOX || message == WM_CTLCOLORBTN))
            {
                HDC dc = reinterpret_cast<HDC>(w);
                const auto& palette = Current();
                COLORREF background = (message == WM_CTLCOLOREDIT || message == WM_CTLCOLORLISTBOX)
                    ? palette.surface
                    : palette.background;
                SetTextColor(dc, palette.foreground);
                SetBkColor(dc, background);
                SetDCBrushColor(dc, background);

                return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }

            if (message == WM_NCDESTROY) {
                RemoveWindowSubclass(window, DialogTheme, 1);
            }

            return DefSubclassProc(window, message, w, l);
        }

        bool SystemDark() {
            DWORD lightTheme = 1;
            DWORD bytes = sizeof(lightTheme);
            RegGetValueW(HKEY_CURRENT_USER, LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)",
                L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &lightTheme, &bytes);
            return lightTheme == 0;
        }
    }

    void Initialize(Mode initial, const std::filesystem::path& directory, std::initializer_list<ColorKey> aliases) {
        if (!directory.empty()) {
            LoadTheme(light, directory / L"light", aliases);
            LoadTheme(dark, directory / L"dark", aliases);
            LoadTheme(gruvbox, directory / L"gruvbox", aliases);
        }

        mode = initial;
        Refresh();
    }

    Mode GetMode() {
        return mode;
    }

    void SetMode(Mode value) {
        mode = value;
        Refresh();
    }

    void Refresh() {
        HIGHCONTRASTW contrast { sizeof(contrast) };
        bool highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
            (contrast.dwFlags & HCF_HIGHCONTRASTON);
        effectiveDark = !highContrast &&
            (mode == Mode::Dark || mode == Mode::GruvboxDarkMedium || (mode == Mode::System && SystemDark()));
    }

    bool IsDark() {
        return effectiveDark;
    }

    COLORREF SearchHighlight() {
        return Current().searchHighlight;
    }

    const std::filesystem::path& FallbackIcons() {
        return light.icons;
    }

    const Palette& Current() {
        if (!IsDark()) {
            return light;
        }

        return mode == Mode::GruvboxDarkMedium ? gruvbox : dark;
    }

    void ApplyNativeControl(HWND control) {
        wchar_t name[64] {};

        if (!GetClassNameW(control, name, static_cast<int>(std::size(name)))) {
            return;
        }

        const auto exStyle = GetWindowLongPtrW(control, GWL_EXSTYLE);
        const auto style = GetWindowLongPtrW(control, GWL_STYLE);
        const bool framedEdit = _wcsicmp(name, L"Edit") == 0 && ((exStyle & WS_EX_CLIENTEDGE) || (style & WS_BORDER));

        if (framedEdit) {
            SetWindowSubclass(control, FramedEdit, 1, 0);
        }

        // Use the same push button styling inside a frame as in a dialog.
        // Owner-drawn toolbar buttons handle their own painting.
        if (_wcsicmp(name, L"Button") == 0 && (style & BS_TYPEMASK) == BS_PUSHBUTTON) {
            SetWindowSubclass(control, DialogButton, 1, 0);
        }

        const bool scrollable = (GetWindowLongPtrW(control, GWL_STYLE) & WS_VSCROLL) != 0;

        if (scrollable || _wcsicmp(name, L"ListBox") == 0 || _wcsicmp(name, L"Edit") == 0 ||
            _wcsicmp(name, L"ComboBox") == 0 || _wcsicmp(name, L"Button") == 0 || _wcsicmp(name, L"ScrollBar") == 0 ||
            _wcsicmp(name, WC_LISTVIEWW) == 0 || _wcsicmp(name, WC_HEADERW) == 0)
        {
            const wchar_t* nativeTheme = IsDark() ? (framedEdit ? L"" : L"DarkMode_Explorer") : nullptr;
            SetWindowTheme(control, nativeTheme, nullptr);
            RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        }
    }

    void ApplyNativeControls(HWND parent) {
        EnumChildWindows(
            parent,
            [](HWND child, LPARAM) -> BOOL {
                ApplyNativeControl(child);

                return TRUE;
            },
            0);
    }

    void ApplyCaption(HWND window) {
        wchar_t name[32] {};
        GetClassNameW(window, name, static_cast<int>(std::size(name)));

        if (wcscmp(name, L"#32770") == 0) {
            SetWindowSubclass(window, DialogTheme, 1, 0);
            EnumChildWindows(window, ThemeDialogChild, 0);
        }

        BOOL darkMode = IsDark();

        if (FAILED(DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode)))) {
            DwmSetWindowAttribute(window, 19, &darkMode, sizeof(darkMode));
        }
    }
}}
