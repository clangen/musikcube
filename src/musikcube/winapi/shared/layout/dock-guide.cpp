#include "docking.h"
#include "display-scale.h"
#include "theme/theme.h"
#include "drawing/rounded.h"

namespace wtl {
    namespace {
        using namespace Gdiplus;
        // The first four arrows target the current pane, the last four the frame.
        constexpr int Root = 4;
        constexpr int TargetSize = 27;

        void Arrow(Graphics& g, RECT r, DockEdge edge, bool active, float scale) {
            const auto& colors = Theme::Current();
            const auto accent = colors.accent;
            const bool light = 3 * GetRValue(accent) + 6 * GetGValue(accent) + GetBValue(accent) > 1400;
            const auto ink = active ? (light ? Color::Black : Color::White) : Tint(colors.headingText);
            RoundedBox(g, r, 6 * scale, Tint(active ? accent : colors.heading), Tint(accent), 1.5f * scale);

            const float x = (r.right + r.left) / 2.f, y = (r.bottom + r.top) / 2.f;
            const float step = (r.right - r.left) * .19f;
            float dx = 0, dy = 0;
            switch (edge) {
                case DockEdge::Left:
                    dx = -step;
                    break;
                case DockEdge::Right:
                    dx = step;
                    break;
                case DockEdge::Top:
                    dy = -step;
                    break;
                case DockEdge::Bottom:
                    dy = step;
                    break;
            }
            const PointF points[] { { x + dx, y + dy }, { x - dx + dy, y - dy + dx }, { x - dx - dy, y - dy - dx } };
            SolidBrush brush(ink);
            g.FillPolygon(&brush, points, 3);
        }

        // A click-through popup sits above both ordinary and layered native
        // controls. The panes underneath never need to erase the highlight.
        template<typename Paint> void Draw(HWND& window, HWND owner, POINT position, SIZE size, Paint paint) {
            if (size.cx <= 0 || size.cy <= 0) {
                return;
            }
            if (!window) {
                window = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW,
                    L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
                if (!window) {
                    return;
                }
                SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&window));
            }
            HDC dc = CreateCompatibleDC(nullptr);
            if (!dc) {
                return;
            }
            BITMAPINFO info {};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = size.cx;
            info.bmiHeader.biHeight = -size.cy;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            void* pixels = nullptr;
            if (HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0)) {
                {
                    Bitmap surface(size.cx, size.cy, size.cx * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(pixels));
                    Graphics g(&surface);
                    g.Clear(Color(0, 0, 0, 0));
                    g.SetSmoothingMode(SmoothingModeAntiAlias);
                    paint(g);
                }
                const auto old = SelectObject(dc, bitmap);
                POINT origin {};
                BLENDFUNCTION blend { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
                if (UpdateLayeredWindow(window, nullptr, &position, &size, dc, &origin, 0, &blend, ULW_ALPHA)) {
                    SetWindowPos(
                        window, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                }
                SelectObject(dc, old);
                DeleteObject(bitmap);
            }
            DeleteDC(dc);
        }

        RECT Square(int x, int y, int width) {
            return { x - width / 2, y - width / 2, x - width / 2 + width, y - width / 2 + width };
        }

        int PlaceTargets(
            std::array<RECT, 8>& arrows, const DisplayScale& scale, RECT client, RECT pane, POINT pointer, bool bar) {
            const int size = scale.Pixels(TargetSize), gap = scale.Pixels(2);
            const int margin = scale.Pixels(8) + size / 2;
            if (!bar) {
                arrows[4] = Square(margin, client.bottom / 2, size);
                arrows[5] = Square(client.right - margin, client.bottom / 2, size);
            }
            arrows[6] = Square(client.right / 2, margin, size);
            arrows[7] = Square(client.right / 2, client.bottom - margin, size);

            for (int i = Root; i < 8; ++i) {
                if (PtInRect(&arrows[i], pointer)) {
                    return i;
                }
            }

            const int extent = std::min(pane.right - pane.left, pane.bottom - pane.top);
            const int inner = std::min(size, (extent - 2 * gap) / 3);
            if (inner >= scale.Pixels(16)) {
                const int x = (pane.left + pane.right) / 2, y = (pane.top + pane.bottom) / 2;
                const int step = inner + gap;
                arrows[0] = Square(x - step, y, inner);
                arrows[1] = Square(x + step, y, inner);
                arrows[2] = Square(x, y - step, inner);
                arrows[3] = Square(x, y + step, inner);
                for (int i = 0; i < Root; ++i) {
                    if (PtInRect(&arrows[i], pointer)) {
                        return i;
                    }
                }
            }
            return -1;
        }
    }

    void DockGuide::Show(HWND frame, POINT pointer, std::wstring_view title, RECT pane, std::optional<DockEdge> edge,
        const Preview& preview, int zoomPercent) {
        Targets targets;
        GetClientRect(frame, &targets.client);
        if (!PtInRect(&targets.client, pointer)) {
            Hide();
            return;
        }

        targets.active =
            PlaceTargets(targets.arrows, DisplayScale::For(frame, zoomPercent), targets.client, pane, pointer, false);
        if (targets.active < 0 && edge && PtInRect(&pane, pointer)) {
            targets.active = static_cast<int>(*edge);
        }
        if (targets.active >= 0 && preview) {
            targets.bounds = preview(static_cast<DockEdge>(targets.active % Root), targets.active >= Root);
            if (IsRectEmpty(&targets.bounds)) {
                targets.active = -1;
            }
        }
        Present(frame, pointer, title, targets, zoomPercent);
    }

    std::optional<bool> DockGuide::ShowBar(
        HWND frame, POINT pointer, std::wstring_view title, RECT area, int height, int zoomPercent) {
        Targets targets;
        GetClientRect(frame, &targets.client);
        if (!PtInRect(&targets.client, pointer) || !IntersectRect(&area, &area, &targets.client) || height <= 0) {
            Hide();
            return std::nullopt;
        }
        const auto scale = DisplayScale::For(frame, zoomPercent);
        targets.active = PlaceTargets(targets.arrows, scale, targets.client, {}, pointer, true);
        const int zone = std::min<int>(targets.client.bottom / 3, scale.Pixels(96));
        if (targets.active < 0) {
            if (pointer.y < zone) {
                targets.active = 6;
            }
            else if (pointer.y >= targets.client.bottom - zone) {
                targets.active = 7;
            }
        }
        std::optional<bool> top;
        if (targets.active >= 0) {
            top = targets.active == 6;
            targets.bounds = DockBar { area, height }.Bounds(*top);
        }
        Present(frame, pointer, title, targets, zoomPercent);
        return top;
    }

    void DockGuide::Present(
        HWND frame, POINT pointer, std::wstring_view title, const Targets& targets, int zoomPercent) {
        if (overlay && GetWindow(overlay, GW_OWNER) != frame) {
            Hide();
        }
        const auto scale = DisplayScale::For(frame, zoomPercent);
        const float unit = scale.Pixels(100) / 100.f;
        const auto& colors = Theme::Current();
        const auto client = targets.client;
        POINT origin {};
        ClientToScreen(frame, &origin);

        const auto sameRect = [](const RECT& a, const RECT& b) {
            return EqualRect(&a, &b);
        };

        // Only the small badge moves between targets. Keep the large overlay
        // intact unless the target, window dimensions or preview changed.
        if (!overlay || last.active != targets.active || !EqualRect(&client, &last.client) ||
            !EqualRect(&targets.bounds, &last.bounds) ||
            !std::equal(targets.arrows.begin(), targets.arrows.end(), last.arrows.begin(), sameRect))
        {
            Draw(overlay, frame, origin, { client.right, client.bottom }, [&](Gdiplus::Graphics& g) {
                if (!IsRectEmpty(&targets.bounds)) {
                    RoundedBox(g, targets.bounds, 6 * unit, Tint(colors.accent, 59), Tint(colors.accent), 2 * unit);
                }
                for (int i = 0; i < 8; ++i) {
                    if (!IsRectEmpty(&targets.arrows[i])) {
                        Arrow(g, targets.arrows[i], static_cast<DockEdge>(i % Root), i == targets.active, unit);
                    }
                }
            });
            last = targets;
        }

        const int width = scale.Pixels(90), height = scale.Pixels(26);
        const int dx = scale.Pixels(12), dy = scale.Pixels(16);
        const int x = pointer.x + (pointer.x + dx + width <= client.right ? dx : -width - dx);
        int y = pointer.y + (pointer.y + dy + height <= client.bottom ? dy : -height - dy);
        // Leave the compass visible while crossing from one arrow to another.
        for (const RECT& arrow : targets.arrows) {
            RECT badge { x, y, x + width, y + height }, overlap {};
            if (IntersectRect(&overlap, &badge, &arrow)) {
                const int below = arrow.bottom + scale.Pixels(4);
                y = below + height <= client.bottom ? below : arrow.top - height - scale.Pixels(4);
            }
        }
        origin.x += x;
        origin.y += y;
        if (!label || caption != title) {
            caption = title;
            Draw(label, frame, origin, { width, height }, [&](Gdiplus::Graphics& g) {
                RoundedBox(
                    g, { 0, 0, width, height }, 6 * unit, Tint(colors.heading), Tint(colors.accent), 1.5f * unit);
                Gdiplus::Font font(L"Segoe UI", 12 * unit, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
                Gdiplus::StringFormat format;
                format.SetAlignment(Gdiplus::StringAlignmentCenter);
                format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
                format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
                format.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
                Gdiplus::SolidBrush ink(Tint(colors.headingText));
                g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
                g.DrawString(
                    caption.c_str(), -1, &font, Gdiplus::RectF(0, 0, float(width), float(height)), &format, &ink);
            });
        }
        else {
            SetWindowPos(label, HWND_TOP, origin.x, origin.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }

    void DockGuide::Hide() {
        for (HWND* window : { &label, &overlay }) {
            if (*window && GetWindowLongPtrW(*window, GWLP_USERDATA) == reinterpret_cast<LONG_PTR>(window)) {
                DestroyWindow(*window);
            }
            *window = nullptr;
        }
    }
}
