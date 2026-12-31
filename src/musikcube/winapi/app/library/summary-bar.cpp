#include "summary-bar.h"
#include "shared/theme/theme.h"
#include "app/playback/spectrum.h"
#include "app/settings/theme-settings.h"
#include "shared/drawing/panel.h"
#include "shared/drawing/rounded.h"

namespace {
    void DrawCaptionBackground(HWND window, HDC dc, RECT bounds, const wchar_t* caption, COLORREF color) {
        SIZE text {};
        if (!GetTextExtentPoint32W(dc, caption, lstrlenW(caption), &text) || !text.cx) {
            return;
        }

        /* keep the backing steady under the entire readout and fade only
        the edges. a long caption can extend past both sides of the bar. */
        const float scale = GetDpiForWindow(window) / float(USER_DEFAULT_SCREEN_DPI);
        const float center = (bounds.left + bounds.right) * 0.5f;
        const float padding = 4 * scale;
        const float feather = 96 * scale;
        const float halfWidth = text.cx * 0.5f + padding + feather;
        const float fade = feather / (2 * halfWidth);
        const BYTE opacity = wtl::Theme::IsDark() ? 136 : 196;
        Gdiplus::LinearGradientBrush background(Gdiplus::PointF(center - halfWidth, 0),
            Gdiplus::PointF(center + halfWidth, 0), wtl::Tint(color, 0), wtl::Tint(color, opacity));
        const float weights[] { 0, 1, 1, 0 };
        const float positions[] { 0, fade, 1 - fade, 1 };
        background.SetBlend(weights, positions, 4);
        Gdiplus::Graphics graphics(dc);
        graphics.FillRectangle(
            &background, center - halfWidth, float(bounds.top), 2 * halfWidth, float(bounds.bottom - bounds.top));
    }
}

void DrawSummaryBar(
    HWND window, HDC target, RECT bounds, HFONT font, const wchar_t* caption, const Spectrum* spectrum) {
    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;

    if (width <= 0 || height <= 0) {
        return;
    }

    using DrawMode = Spectrum::DrawMode;
    const auto mode = spectrum && PeakMeterColorsEnabled() ? DrawMode::Colored : DrawMode::Monochrome;

    /* match the sidebar headings even when light acrylic is enabled. */
    const bool lightMeter = mode == DrawMode::Colored && !wtl::Theme::IsDark();
    const auto& palette = wtl::Theme::Current();
    const auto background = lightMeter ? wtl::PanelBrush(palette.panel) : wtl::PanelBrush(window, palette.background);

    wtl::PaintPanel(
        window, target, bounds,
        [&](HDC dc) {
            SelectObject(dc, font);
            RECT frame = bounds;
            background.Fill(dc, frame);

            if (spectrum) {
                const bool drawn = spectrum->Draw(window, dc, frame, mode);
                if (drawn && mode == DrawMode::Colored) {
                    DrawCaptionBackground(window, dc, frame, caption, lightMeter ? palette.panel : palette.background);
                }
            }

            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, palette.foreground);
            wtl::DrawPanelText(
                window, dc, caption, -1, frame, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        },
        lightMeter);
}

namespace {
    constexpr UINT HeadingFormat = DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX;
    constexpr UINT DetailFormat = DT_CENTER | DT_WORDBREAK | DT_NOPREFIX;

    int TextHeight(HDC dc, HFONT font, int width, const std::wstring& text, UINT flags) {
        RECT bounds { 0, 0, width, 0 };
        const auto old = SelectObject(dc, font);
        DrawTextW(dc, text.c_str(), -1, &bounds, flags | DT_CALCRECT);
        SelectObject(dc, old);
        return bounds.bottom;
    }
}

void ConnectionMessage::SetFonts(HFONT regular, int headingSize, int detailSize, int spacing) {
    ClearFonts();
    connectingFont = regular;
    gap = spacing;

    LOGFONTW face {};
    wcscpy_s(face.lfFaceName, L"Segoe UI");
    face.lfHeight = -headingSize;
    face.lfWeight = FW_SEMIBOLD;
    headingFont = CreateFontIndirectW(&face);

    face.lfWeight = FW_NORMAL;
    face.lfHeight = -detailSize;
    detailFont = CreateFontIndirectW(&face);
}

void ConnectionMessage::ClearFonts() {
    DeleteObject(headingFont);
    DeleteObject(detailFont);
    connectingFont = headingFont = detailFont = nullptr;
}

int ConnectionMessage::Height(HWND window, int width) const {
    HDC dc = GetDC(window);
    int height = TextHeight(dc, TitleFont(), width, title, HeadingFormat);
    if (!detail.empty()) {
        height += gap + TextHeight(dc, detailFont, width, detail, DetailFormat);
    }
    ReleaseDC(window, dc);
    return height;
}

void ConnectionMessage::Draw(HWND window, HDC target, RECT bounds) const {
    const bool light = !wtl::Theme::IsDark();
    const auto& palette = wtl::Theme::Current();
    const auto background =
        light ? wtl::PanelBrush(GetSysColor(COLOR_3DFACE)) : wtl::PanelBrush(window, palette.background);
    wtl::PaintPanel(
        window, target, bounds,
        [&](HDC dc) {
            background.Fill(dc, bounds);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, palette.foreground);
            SelectObject(dc, TitleFont());
            RECT line = bounds;
            wtl::DrawPanelText(window, dc, title.c_str(), -1, line, HeadingFormat);
            if (!detail.empty()) {
                line.top += TextHeight(dc, TitleFont(), bounds.right - bounds.left, title, HeadingFormat) + gap;
                SetTextColor(dc, palette.mutedForeground);
                SelectObject(dc, detailFont);
                wtl::DrawPanelText(window, dc, detail.c_str(), -1, line, DetailFormat | DT_END_ELLIPSIS);
            }
        },
        light);
}
