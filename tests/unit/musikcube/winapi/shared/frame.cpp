#include "drawing/frame.h"
#include "drawing/panel.h"
#include "layout/child-layout.h"
#include "theme/theme.h"
#include <commctrl.h>
#undef NDEBUG
#include <cassert>

namespace {
    LRESULT CALLBACK WatchPaint(HWND child, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        if (message == WM_PAINT) {
            *reinterpret_cast<bool*>(data) = true;
        }
        return DefSubclassProc(child, message, w, l);
    }

    void CheckFirstPaint(wtl::Frame& host, HWND frame, HWND list) {
        // The first list paint must finish inside Show, before the message loop starts.
        bool painted = false;
        assert(SetWindowSubclass(list, WatchPaint, 1, reinterpret_cast<DWORD_PTR>(&painted)));
        ShowWindow(list, SW_SHOWNOACTIVATE);
        for (auto mode : { wtl::Theme::Mode::Light, wtl::Theme::Mode::Dark }) {
            wtl::Theme::SetMode(mode);
            painted = false;
            host.Show(SW_SHOWNOACTIVATE);
            assert(IsWindowVisible(list) && painted);
            host.Show(SW_HIDE);
            assert(!IsWindowVisible(frame));
        }
        RemoveWindowSubclass(list, WatchPaint, 1);
    }

    BYTE Alpha(HWND child) {
        BYTE value = 0;
        DWORD flags = 0;
        assert(GetLayeredWindowAttributes(child, nullptr, &value, &flags) && flags == LWA_ALPHA);
        return value;
    }

    LRESULT CALLBACK WatchList(HWND list, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        auto& prints = *reinterpret_cast<int*>(data);
        if (message == WM_PRINT) {
            assert(GetObjectType(reinterpret_cast<HDC>(w)) == OBJ_MEMDC);
            assert(!wtl::Frame::IsOpaqueLayer(list) || Alpha(list) == (prints ? 0 : 255));
            ++prints;
        }
        if (message == WM_SIZE) {
            // The very first size change must already have a complete preview.
            assert(prints && (!wtl::Frame::IsOpaqueLayer(list) || Alpha(list) == 0));
        }
        return DefSubclassProc(list, message, w, l);
    }

    LRESULT CALLBACK WatchRestore(HWND list, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR sibling) {
        // Both lists must finish painting before either one replaces the preview.
        if (message == WM_PAINT) {
            assert(Alpha(list) == 0 && Alpha(reinterpret_cast<HWND>(sibling)) == 0);
        }
        return DefSubclassProc(list, message, w, l);
    }

    void CheckBackgroundClip(HWND frame) {
        HDC screen = GetDCEx(frame, nullptr, DCX_CACHE);
        HDC preview = CreateCompatibleDC(screen);
        HRGN region = CreateRectRgn(0, 0, 400, 300);
        assert(screen && preview && region);
        for (HDC dc : { screen, preview }) {
            const int saved = SaveDC(dc);
            assert(saved);
            SelectClipRgn(dc, region);
            wtl::Frame::ExcludeLayeredChildren(frame, dc);
            assert(GetClipRgn(dc, region) == 1);
            // The list starts at (15, 30). Its pixels must survive a screen
            // erase even while the native layer has zero opacity.
            assert(PtInRegion(region, 10, 40));
            assert(bool(PtInRegion(region, 30, 40)) == (dc == preview));
            RestoreDC(dc, saved);
            SetRectRgn(region, 0, 0, 400, 300);
        }
        DeleteObject(region);
        DeleteDC(preview);
        ReleaseDC(frame, screen);
    }

    void CheckCachedResize(wtl::Frame& host, HWND frame, HWND list) {
        const bool layered = wtl::Frame::IsOpaqueLayer(list);
        HWND heading = CreateWindowW(L"STATIC", L"Title", WS_CHILD | WS_VISIBLE, 15, 20, 160, 24, frame, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        assert(heading);
        ShowWindow(frame, SW_SHOWNOACTIVATE);
        int commits = 0;
        int prints = 0;
        int headingPrints = 0;
        auto arrange = [&]() {
            RECT client {};
            GetClientRect(frame, &client);
            wtl::ChildLayout layout(frame);
            layout.Place(heading, 15, 20, client.right - 30, 24);
            layout.Place(list, 15, 70, client.right - 30, 120);
            layout.Apply();
        };
        host.CacheWindowResize(
            [&]() {
                assert(!wtl::ChildLayout(frame).Resizing());
                ++commits;
                arrange();
            },
            { heading });
        assert(SetWindowSubclass(heading, WatchList, 1, reinterpret_cast<DWORD_PTR>(&headingPrints)));
        assert(SetWindowSubclass(list, WatchList, 1, reinterpret_cast<DWORD_PTR>(&prints)));
        for (UINT end : { WM_EXITSIZEMOVE, WM_CANCELMODE }) {
            RECT before {}, after {};
            GetWindowRect(list, &before);
            prints = commits = headingPrints = 0;
            SendMessageW(frame, WM_ENTERSIZEMOVE, 0, 0);
            const int finalWidth = end == WM_CANCELMODE ? 340 : 420;
            int steps = 0;
            for (int width : { 450, 360, 420, finalWidth }) {
                assert(SetWindowPos(frame, nullptr, 0, 0, width, 280, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
                arrange();
                ++steps;
                GetWindowRect(heading, &after);
                assert(after.right - after.left == width - 30 && headingPrints == steps + 1);
                GetWindowRect(list, &after);
                assert(EqualRect(&before, &after));
                assert(!commits && prints == 1);
                assert(!layered || Alpha(list) == 0);
            }
            SendMessageW(frame, end, 0, 0);
            GetWindowRect(list, &after);
            assert(commits == 1 && prints == 2 && IsWindowVisible(list));
            assert(!layered || Alpha(list) == 255);
            assert(after.right - after.left == finalWidth - 30);
        }
        RemoveWindowSubclass(list, WatchList, 1);
        host.CacheWindowResize({});
        DestroyWindow(heading);
        ShowWindow(frame, SW_HIDE);
    }

    void CheckLayeredResize(wtl::Frame& host, HWND frame, HWND list) {
        SetWindowLongPtrW(list, GWL_EXSTYLE, GetWindowLongPtrW(list, GWL_EXSTYLE) | WS_EX_LAYERED);
        assert(SetLayeredWindowAttributes(list, 0, 255, LWA_ALPHA));
        ShowWindow(list, SW_SHOWNOACTIVATE);
        ShowWindow(frame, SW_SHOWNOACTIVATE);
        int prints = 0;
        assert(SetWindowSubclass(list, WatchList, 1, reinterpret_cast<DWORD_PTR>(&prints)));
        for (bool resizeFrame : { true, false }) {
            prints = 0;
            SendMessageW(frame, WM_ENTERSIZEMOVE, 0, 0);
            if (resizeFrame) {
                // Prepare once at the old client size, before the first WM_SIZE.
                // Further position changes must not repeat the handoff.
                assert(prints == 0 && Alpha(list) == 255);
                SetWindowPos(frame, nullptr, 0, 0, 380, 280, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                SetWindowPos(frame, nullptr, 0, 0, 370, 280, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                assert(prints == 1);
            }
            // Splitters start the same preview without changing the frame size.
            const int steps = resizeFrame ? 3 : 1;
            for (int i = 0; i < steps; ++i) {
                wtl::ChildLayout layout(frame);
                layout.Place(list, 15, 30, 180 + 10 * i, 60);
                assert(layout.Resizing());
                layout.Apply();
                assert(prints == i + 2 && Alpha(list) == 0);
                CheckBackgroundClip(frame);
            }
            SendMessageW(frame, resizeFrame ? WM_EXITSIZEMOVE : WM_CANCELMODE, 0, 0);
            assert(!wtl::ChildLayout(frame).Resizing() && IsWindowVisible(list) && Alpha(list) == 255);
            CheckBackgroundClip(frame);
        }
        // A dock drop changes the list bounds without entering a resize
        // loop. Both the old and new frames need a preview, and the list
        // must be visible again as soon as the layout completes.
        prints = 0;
        wtl::ChildLayout drop(frame);
        drop.Place(list, 60, 24, 245, 120);
        assert(!drop.Resizing());
        drop.Apply();
        assert(prints == 2 && Alpha(list) == 255);

        // A view switch changes the columns before it moves the track list.
        // Keep both the old list and the incoming category pane behind the
        // same preview until the new layout has finished painting.
        HWND pane = CreateWindowW(WC_LISTVIEWW, L"", WS_CHILD | LVS_REPORT, 0, 0, 160, 32, frame, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        assert(pane);
        wtl::Frame::Opaque(pane);
        prints = 0;
        {
            wtl::Frame::ScopedUpdate update(host);
            assert(prints == 1 && Alpha(list) == 0 && Alpha(pane) == 0);
            wtl::ChildLayout layout(frame);
            assert(!layout.Resizing());
            layout.Place(pane, 15, 5, 240, 60, wtl::Visibility::Visible);
            layout.Place(list, 15, 70, 240, 120);
            layout.Apply();
            assert(prints == 2 && Alpha(list) == 0 && Alpha(pane) == 0);
            assert(SetWindowSubclass(list, WatchRestore, 1, reinterpret_cast<DWORD_PTR>(pane)));
            assert(SetWindowSubclass(pane, WatchRestore, 1, reinterpret_cast<DWORD_PTR>(list)));
        }
        assert(IsWindowVisible(pane) && Alpha(pane) == 255 && Alpha(list) == 255);
        RemoveWindowSubclass(list, WatchRestore, 1);
        RemoveWindowSubclass(pane, WatchRestore, 1);
        DestroyWindow(pane);
        RemoveWindowSubclass(list, WatchList, 1);
        ShowWindow(frame, SW_HIDE);
    }
}

int main() {
    wtl::Theme::Initialize(wtl::Theme::Mode::Dark);
    wtl::Frame acrylic;
    const auto instance = GetModuleHandleW(nullptr);
    HWND frame = CreateWindowW(
        L"STATIC", L"", WS_POPUP | WS_CLIPCHILDREN, -32000, -32000, 400, 300, nullptr, nullptr, instance, nullptr);
    INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_LISTVIEW_CLASSES };
    assert(InitCommonControlsEx(&controls));
    HWND list =
        CreateWindowW(WC_LISTVIEWW, L"", WS_CHILD | LVS_REPORT, 0, 0, 160, 32, frame, nullptr, instance, nullptr);
    assert(frame && list);
    assert(acrylic.Attach(frame));
    wtl::Frame::Opaque(list);
    acrylic.SetAcrylic(true);
    assert(wtl::HasBackdrop(frame) == acrylic.AcrylicActive());
    assert(!wtl::HasBackdrop(list));
    assert(!wtl::HasBackdrop(ListView_GetHeader(list)));
    assert(bool(GetWindowLongPtrW(list, GWL_EXSTYLE) & WS_EX_LAYERED) == acrylic.AcrylicActive());
    acrylic.SetAcrylic(false);
    assert(!wtl::HasBackdrop(list) && !(GetWindowLongPtrW(list, GWL_EXSTYLE) & WS_EX_LAYERED));
    CheckFirstPaint(acrylic, frame, list);
    CheckCachedResize(acrylic, frame, list);

    // Exercise the real panel buffer even when the test desktop disables
    // transparency. Inspect the same pixels that WM_PRINT sends to a preview.
    assert(SetPropW(frame, wtl::BackdropProperty, frame));
    CheckLayeredResize(acrylic, frame, list);
    CheckCachedResize(acrylic, frame, list);
    constexpr int width = 160;
    constexpr int height = 32;
    RECT bounds { 0, 0, width, height };
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* data = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
    assert(bitmap && data);
    auto previous = SelectObject(dc, bitmap);
    auto pixels = static_cast<RGBQUAD*>(data);
    const auto& palette = wtl::Theme::Current();
    wtl::PaintPanel(frame, dc, bounds, [&](HDC buffer) {
        wtl::FillPanel(frame, buffer, bounds, palette.tabStrip);
        SetPixelV(buffer, 1, 0, palette.tabSurface);
        // A solid shape and the background can have exactly the same RGB value.
        SetPixelV(buffer, 2, 0, palette.tabStrip);
    });
    GdiFlush();
    assert(pixels[0].rgbReserved > 0 && pixels[0].rgbReserved < 255);
    assert(pixels[1].rgbReserved == 255 && pixels[2].rgbReserved == 255);

    HFONT font = CreateFontW(-18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Tahoma");
    assert(font);
    for (const auto* label : { L"123:45", L"0:01" }) {
        wtl::PaintPanel(frame, dc, bounds, [&](HDC buffer) {
            wtl::FillPanel(frame, buffer, bounds, palette.background);
            // Simulate a spectrum under the caption. The bars and gaps must
            // have the same alpha before the glyphs are composited.
            const wtl::PanelBrush bars(frame, palette.graphBackground, palette.background);
            for (int x = 0; x < width; x += 10) {
                bars.Fill(buffer, { x, 0, x + 8, height });
            }
            SelectObject(buffer, font);
            SetTextColor(buffer, palette.foreground);
            SetBkMode(buffer, TRANSPARENT);
            wtl::DrawPanelText(frame, buffer, label, -1, bounds, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
        });
        GdiFlush();
        const auto& bar = pixels[0];
        const auto& gap = pixels[8];
        assert(bar.rgbReserved == gap.rgbReserved);
        assert(bar.rgbRed - gap.rgbRed == GetRValue(palette.graphBackground) - GetRValue(palette.background));
        assert(bar.rgbGreen - gap.rgbGreen == GetGValue(palette.graphBackground) - GetGValue(palette.background));
        assert(bar.rgbBlue - gap.rgbBlue == GetBValue(palette.graphBackground) - GetBValue(palette.background));
        int edges = 0;
        int ink = 0;
        for (int i = 0; i < width * height; ++i) {
            const auto alpha = pixels[i].rgbReserved;
            assert(alpha >= 128);
            assert(pixels[i].rgbRed <= alpha && pixels[i].rgbGreen <= alpha && pixels[i].rgbBlue <= alpha);
            if (alpha > 128 && alpha < 255) {
                ++edges;
            }
            if (alpha > 128) {
                ++ink;
                assert(i % width >= width / 2);
            }
        }
        assert(ink > 0);
        if (IsThemeActive()) {
            assert(edges > 0);
        }
    }
    DeleteObject(font);

    // Light acrylic keeps the original tint, transparency and spectrum contrast.
    const auto opacity = pixels[8].rgbReserved;
    wtl::Theme::SetMode(wtl::Theme::Mode::Light);
    const auto& light = wtl::Theme::Current();
    wtl::PaintPanel(frame, dc, bounds, [&](HDC buffer) {
        wtl::FillPanel(frame, buffer, bounds, light.background);
        wtl::PanelBrush(frame, light.graphBackground, light.background).Fill(buffer, { 0, 0, 4, height });
    });
    GdiFlush();
    const auto& background = pixels[8];
    assert(background.rgbReserved == opacity && pixels[0].rgbReserved == opacity);
    const int lift = background.rgbRed - GetRValue(light.background) * opacity / 255;
    assert(lift > 0);
    assert(background.rgbGreen - GetGValue(light.background) * opacity / 255 == lift);
    assert(background.rgbBlue - GetBValue(light.background) * opacity / 255 == lift);
    assert(pixels[0].rgbRed - background.rgbRed == GetRValue(light.graphBackground) - GetRValue(light.background));

    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
    RemovePropW(frame, wtl::BackdropProperty);
    DestroyWindow(frame);
}
