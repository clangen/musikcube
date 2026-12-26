#include "panel.h"
#include "rounded.h"
#include "theme/theme.h"
#include <algorithm>

namespace wtl {
    PanelBrush::PanelBrush(HWND window, COLORREF color, COLORREF base)
    : color(color) {
        if (!HasBackdrop(window)) {
            return;
        }

        if (base == CLR_INVALID) {
            base = color;
        }
        constexpr int opacity = 128;
        // Brighten all three channels equally to keep the light theme's hue.
        // Stop before the brightest channel clips in the premultiplied buffer.
        const int brightest = std::max({ GetRValue(base), GetGValue(base), GetBValue(base) });
        const int lift = Theme::IsDark() ? 0 : std::min(15, opacity - brightest * opacity / 255);

        // Both colors get the same contribution from the desktop. Apply the
        // theme's color difference after premultiplying the panel background.
        auto channel = [=](int value, int background) -> BYTE {
            const int tinted = background * opacity / 255 + lift;
            return static_cast<BYTE>(std::clamp(tinted + value - background, 0, opacity));
        };
        tint = { channel(GetBValue(color), GetBValue(base)), channel(GetGValue(color), GetGValue(base)),
            channel(GetRValue(color), GetRValue(base)), opacity };
    }

    void PanelBrush::Fill(HDC dc, const RECT& bounds) const {
        if (!tint.rgbReserved) {
            SetDCBrushColor(dc, color);
            FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            return;
        }
        BITMAPINFO info {};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = info.bmiHeader.biHeight = 1;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        StretchDIBits(dc, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, 0, 0, 1, 1,
            &tint, &info, DIB_RGB_COLORS, SRCCOPY);
    }

    void FillPanel(HWND window, HDC dc, const RECT& bounds, COLORREF background) {
        PanelBrush(window, background).Fill(dc, bounds);
    }

    void DrawPanelHighlight(HWND window, HDC dc, RECT bounds, PanelHighlight highlight, bool focused, double opacity) {
        const auto& colors = Theme::Current();
        auto color = colors.foreground;
        int alpha = 38;
        constexpr float radius = 9;
        const float scale = GetDpiForWindow(window) / float(USER_DEFAULT_SCREEN_DPI);
        float border = focused ? scale : 0;
        if (highlight == PanelHighlight::Hover) {
            alpha = 26;
        }
        else if (highlight == PanelHighlight::Pressed && !Theme::IsDark()) {
            border = 1;
        }
        else if (highlight == PanelHighlight::SidebarHover) {
            color = Theme::IsDark() ? RGB(255, 255, 255) : RGB(0, 0, 0);
            alpha = 10;
        }
        else if (highlight == PanelHighlight::AcceptedSearch) {
            color = Theme::IsDark() ? colors.mutedForeground : colors.surface;
            alpha = 128;
        }
        else if (highlight == PanelHighlight::Selection) {
            const bool dark = Theme::IsDark();
            color = dark ? colors.accent : RGB(255, 255, 255);
            alpha = dark ? 76 : 230;
        }
        const auto fill = Tint(color, static_cast<BYTE>(alpha * opacity + 0.5));
        Gdiplus::Graphics graphics(dc);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        RoundedBox(graphics, bounds, radius * scale, fill, Tint(focused ? colors.accent : colors.border), border);
    }

    void DrawPanelText(HWND window, HDC dc, const wchar_t* text, int length, RECT bounds, UINT format) {
        if (HasBackdrop(window)) {
            // Start with premultiplied pixels. Windows blends the glyphs into
            // this tint and preserves the coverage of each antialiased edge.
            HTHEME theme = OpenThemeData(window, L"WINDOW");
            if (theme) {
                DTTOPTS options { sizeof(options) };
                options.dwFlags = DTT_COMPOSITED | DTT_TEXTCOLOR;
                options.crText = GetTextColor(dc);
                const auto result = DrawThemeTextEx(theme, dc, 0, 0, text, length, format, &bounds, &options);
                CloseThemeData(theme);
                if (SUCCEEDED(result)) {
                    return;
                }
            }
        }
        DrawTextW(dc, text, length, &bounds, format);
    }

    void FinishPanel(HPAINTBUFFER handle, RECT bounds) {
        RGBQUAD* pixels = nullptr;
        int stride = 0;
        if (FAILED(GetBufferedPaintBits(handle, &pixels, &stride))) {
            BufferedPaintSetAlpha(handle, nullptr, 255);
            return;
        }

        GdiFlush();
        for (int y = 0; y < bounds.bottom - bounds.top; ++y) {
            auto row = pixels + y * stride;
            for (int x = 0; x < bounds.right - bounds.left; ++x) {
                auto& pixel = row[x];
                // GDI fills clear alpha. Leave composited text alone.
                if (pixel.rgbReserved == 0) {
                    pixel.rgbReserved = 255;
                }
            }
        }
    }
}
