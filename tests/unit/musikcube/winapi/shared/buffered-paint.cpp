#include "drawing/panel.h"
#include "animation/bitmap-slide.h"
#include "animation/animation.h"
#include "drawing/frame.h"
#include "layout/child-layout.h"
#include "controls/sidebar.h"
#include "theme/theme.h"
#include <objidl.h>
#include <gdiplus.h>
#undef NDEBUG
#include <cassert>

namespace {
    int previews = 0;
    bool paused = false;

    void CheckBitmapSlide(HDC target) {
        // Use a nonzero origin and a different color for every source column.
        // A slide to the left must capture negative coordinates as well.
        const RECT view { 4, 5, 20, 18 };
        const auto color = [](int x) {
            return RGB(x + 32, 80, 120);
        };
        wtl::BitmapSlide slide;
        int captures = 0;
        RECT captured {};
        auto paint = [&](HDC dc, const RECT& canvas) {
            ++captures;
            captured = canvas;
            for (int x = canvas.left; x < canvas.right; ++x) {
                RECT column { x, canvas.top, x + 1, canvas.bottom };
                SetDCBrushColor(dc, color(x));
                FillRect(dc, &column, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            }
        };

        const auto frame = [&](int offset) {
            assert(slide.Offset() == offset);
            assert(slide.Paint(target, view, paint));
            for (int x = view.left; x < view.right; ++x) {
                assert(GetPixel(target, x, view.top) == color(x - offset));
                assert(GetPixel(target, x, view.bottom - 1) == color(x - offset));
            }
        };

        assert(slide.Start(8));
        frame(8);
        assert(captured.left == -4 && captured.right == view.right);

        // Travel less in the first quarter than in the second, then
        // decelerate symmetrically on the way back.
        assert(slide.Advance(wtl::Animation::Progress(25, 100, wtl::Easing::Smooth)));
        frame(7);
        assert(slide.Advance(wtl::Animation::Progress(50, 100, wtl::Easing::Smooth)));
        frame(4);
        assert(captures == 1);

        // Reverse at the midpoint, starting from the four-pixel offset.
        assert(slide.Start(-8));
        frame(-4);
        assert(captured.left == view.left && captured.right == 24);
        assert(captures == 2);
        slide.Invalidate();
        frame(-4);
        assert(slide.Advance(wtl::Animation::Progress(75, 100, wtl::Easing::Smooth)));
        frame(-1);
        assert(captures == 3);
        assert(!slide.Advance(wtl::Animation::Progress(100, 100, wtl::Easing::Smooth)));
        assert(slide.Offset() == 0);
        assert(!slide.Paint(target, view, paint));

        // A subsequent gesture must not reuse the previous slide's pixels.
        assert(slide.Start(-4));
        frame(-4);
        assert(captures == 4);
        assert(!slide.Start(4));
        assert(slide.Offset() == 0);
        assert(GetPixel(target, view.right, view.top) == RGB(10, 20, 30));
    }

    LRESULT CALLBACK ChildProc(HWND window, UINT message, WPARAM w, LPARAM l) {
        if (message == WM_SETREDRAW) {
            paused = !w;
        }

        if (message == WM_SIZE && LOWORD(l) == 40) {
            // A native control can draw here even when positioned with SWP_NOREDRAW.
            assert(paused);
        }

        if (message == WM_PRINT) {
            assert(!paused);
            assert(GetObjectType(reinterpret_cast<HDC>(w)) == OBJ_MEMDC);
            assert(l & PRF_CHILDREN);
            ++previews;
        }

        return DefWindowProcW(window, message, w, l);
    }

    void CheckResizePreview() {
        WNDCLASSW childClass {};
        childClass.lpfnWndProc = ChildProc;
        childClass.hInstance = GetModuleHandleW(nullptr);
        childClass.lpszClassName = L"ResizeTestChild";
        assert(RegisterClassW(&childClass));
        HWND host = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP | WS_CLIPCHILDREN,
            -32000, -32000, 160, 80, nullptr, nullptr, childClass.hInstance, nullptr);
        assert(host);
        auto child = [&](int left) {
            return CreateWindowW(childClass.lpszClassName, L"", WS_CHILD | WS_VISIBLE, left, 0, 20, 20, host, nullptr,
                childClass.hInstance, nullptr);
        };

        HWND moving = child(0), hiding = child(50), stationary = child(100);
        assert(moving && hiding && stationary);
        wtl::Frame frame;
        assert(frame.Attach(host));
        ShowWindow(host, SW_SHOWNOACTIVATE);
        wtl::Frame::BeginResize(host);

        wtl::ChildLayout layout(host);
        layout.Place(moving, 10, 0, 40, 20);
        layout.Place(hiding, 50, 0, 20, 20, wtl::Visibility::Invisible);
        layout.Place(stationary, 100, 0, 20, 20);
        assert(layout.Resizing());
        layout.Apply();

        // The old and new bounds need one copy. Unmoved siblings outside
        // the region must not be repainted or hidden controls re-enabled.
        RECT expected { 0, 0, 70, 20 };
        ValidateRect(host, nullptr);
        assert(previews == 1);
        assert(!paused && IsWindowVisible(moving) && !IsWindowVisible(hiding));
        wtl::Frame::EndResize(host);
        assert(!layout.Resizing());
        RECT dirty {};
        assert(GetUpdateRect(host, &dirty, FALSE) && EqualRect(&dirty, &expected));
        DestroyWindow(host);
        UnregisterClassW(childClass.lpszClassName, childClass.hInstance);
    }
}

int main() {
    CheckResizePreview();
    HDC screen = GetDC(nullptr);
    assert(screen);
    HDC target = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, 64, 24);
    assert(target && bitmap);
    HGDIOBJ previous = SelectObject(target, bitmap);
    RECT whole { 0, 0, 32, 24 };
    SetDCBrushColor(target, RGB(10, 20, 30));
    FillRect(target, &whole, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));

    // The painter uses owner-draw coordinates and must respect the caller's clip.
    int saved = SaveDC(target);
    IntersectClipRect(target, 8, 8, 16, 14);
    RECT item { 4, 5, 20, 18 };
    wtl::PaintBuffered(target, item, [&](HDC dc) {
        SetDCBrushColor(dc, RGB(100, 110, 120));
        FillRect(dc, &item, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));

        // Advancing to a second line must not shift the final buffer copy.
        item.top = 11;
        SetDCBrushColor(dc, RGB(140, 150, 160));
        FillRect(dc, &item, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    });
    RestoreDC(target, saved);
    assert(GetPixel(target, 9, 9) == RGB(100, 110, 120));
    assert(GetPixel(target, 9, 12) == RGB(140, 150, 160));
    assert(GetPixel(target, 5, 6) == RGB(10, 20, 30));
    assert(GetPixel(target, 21, 19) == RGB(10, 20, 30));

    CheckBitmapSlide(target);

    using State = wtl::SidebarButtonState;
    using Chevron = wtl::SidebarChevron;
    using Action = wtl::SidebarAction;
    // A drag target has a solid themed border even when the row has keyboard focus.
    DRAWITEMSTRUCT row {};
    row.hwndItem =
        CreateWindowW(L"LISTBOX", L"", WS_POPUP, 0, 0, 32, 24, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    assert(row.hwndItem);
    row.hDC = target;
    row.rcItem = whole;
    row.itemState = ODS_FOCUS;
    assert(wtl::DrawSidebarItem(row, false, nullptr, nullptr, wtl::SidebarMetrics(16), true, true, {}, State::None));
    for (int x = whole.left; x < whole.right; ++x) {
        assert(GetPixel(target, x, whole.top) == wtl::Theme::Current().dropBorder);
    }

    // The heading keeps its plus visible, with more contrast on hover and press.
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token {};
    assert(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    wtl::Theme::Initialize(wtl::Theme::Mode::Dark);
    row.itemState = 0;
    row.rcItem = { 0, 2, 32, 24 };
    const auto& palette = wtl::Theme::Current();
    auto headingCircle = [&](State state) {
        assert(wtl::DrawSidebarItem(
            row, true, nullptr, nullptr, wtl::SidebarMetrics(16), false, false, { Chevron::None, Action::Add }, state));
        assert(GetPixel(target, 7, 4) == palette.panel);
        const auto fill = GetPixel(target, 10, 12);
        assert(GetPixel(target, 16, 7) == fill && GetRValue(GetPixel(target, 16, 12)) > GetRValue(fill));
        return fill;
    };
    const auto addResting = headingCircle(State::None);
    const auto addHot = headingCircle(State::ActionHover);
    const auto hotPlus = GetPixel(target, 16, 12);
    assert(GetRValue(headingCircle(State::ActionPressed)) > GetRValue(addHot));

    // A closed branch points right. An expanded read-only branch points down.
    auto branch = [&](wtl::SidebarActions action, bool hovered) {
        assert(wtl::DrawSidebarItem(
            row, true, nullptr, nullptr, wtl::SidebarMetrics(16), false, hovered, action, State::None));
    };
    branch({ Chevron::Collapsed }, false);
    const auto restingCircle = GetPixel(target, 10, 12);
    assert(restingCircle == addResting);
    const auto muted = GetPixel(target, 14, 9);
    assert(GetRValue(restingCircle) > GetRValue(palette.panel) && GetPixel(target, 7, 4) == palette.panel);
    assert(muted != restingCircle && GetPixel(target, 12, 11) == restingCircle);
    branch({ Chevron::Collapsed }, true);
    assert(GetRValue(GetPixel(target, 14, 9)) > GetRValue(muted));
    assert(wtl::DrawSidebarItem(row, true, nullptr, nullptr, wtl::SidebarMetrics(16), false, true,
        { Chevron::Collapsed }, State::ChevronHover));
    const auto hotCircle = GetPixel(target, 10, 12);
    assert(hotCircle == addHot);
    assert(GetRValue(hotCircle) > GetRValue(restingCircle) && GetPixel(target, 7, 4) == palette.panel);
    branch({ Chevron::Expanded }, false);
    assert(GetPixel(target, 12, 11) != restingCircle && GetPixel(target, 14, 9) == restingCircle);
    const auto down = GetPixel(target, 12, 11);
    branch({ Chevron::None, Action::AddOnHover }, true);
    const auto plus = GetPixel(target, 16, 12);
    assert(GetPixel(target, 10, 12) == restingCircle);
    assert(plus != palette.panel && plus != palette.foreground);
    branch({ Chevron::None, Action::AddOnHover }, false);
    assert(GetPixel(target, 11, 12) == palette.panel && GetPixel(target, 12, 11) == palette.panel);

    // Hover reveals the plus without moving the chevron. The two buttons
    // have separate hot regions even when the row itself is highlighted.
    row.rcItem.right = 64;
    const auto paired = wtl::SidebarActions { Chevron::Expanded, Action::AddOnHover };
    const wtl::SidebarButtons buttons(row.hwndItem, row.rcItem, 16, paired);
    assert(PtInRect(&buttons.action, { 26, 13 }) && PtInRect(&buttons.chevron, { 48, 13 }));
    assert(buttons.action.right == buttons.chevron.left && buttons.textRight <= buttons.action.left);
    const auto closed = wtl::SidebarActions { Chevron::Collapsed, Action::AddOnHover };
    const wtl::SidebarButtons closedButtons(row.hwndItem, row.rcItem, 16, closed);
    assert(EqualRect(&buttons.action, &closedButtons.action) && EqualRect(&buttons.chevron, &closedButtons.chevron));
    assert(buttons.textRight == closedButtons.textRight);
    branch(closed, false);
    assert(GetPixel(target, 46, 9) == muted && GetPixel(target, 26, 12) == palette.panel);
    branch(closed, true);
    assert(GetPixel(target, 46, 9) != restingCircle && GetPixel(target, 26, 12) == plus);
    branch(paired, false);
    assert(GetPixel(target, 44, 11) == down && GetPixel(target, 26, 12) == palette.panel);
    branch(paired, true);
    const auto hotDown = GetPixel(target, 44, 11);
    assert(hotDown != restingCircle && GetPixel(target, 26, 12) == plus);
    assert(wtl::DrawSidebarItem(
        row, true, nullptr, nullptr, wtl::SidebarMetrics(16), false, true, paired, State::ActionHover));
    assert(GetPixel(target, 26, 12) == hotPlus && GetPixel(target, 20, 12) == hotCircle);
    assert(GetPixel(target, 44, 11) == hotDown && GetPixel(target, 42, 12) == restingCircle);
    assert(wtl::DrawSidebarItem(
        row, true, nullptr, nullptr, wtl::SidebarMetrics(16), false, true, paired, State::ChevronHover));
    assert(GetPixel(target, 42, 12) == hotCircle && GetPixel(target, 20, 12) == restingCircle);
    wtl::Theme::SetMode(wtl::Theme::Mode::Light);
    branch(paired, false);
    const auto lightCircle = GetPixel(target, 42, 12);
    assert(GetRValue(lightCircle) < GetRValue(wtl::Theme::Current().panel));
    branch(paired, true);
    assert(GetPixel(target, 20, 12) == lightCircle && GetPixel(target, 42, 12) == lightCircle);
    wtl::Theme::SetMode(wtl::Theme::Mode::Dark);
    row.rcItem.right = 32;

    assert(wtl::DrawSidebarItem(row, false, nullptr, nullptr, wtl::SidebarMetrics(16), false, true, {}, State::None,
        wtl::SidebarContent::SearchEditor));
    assert(GetPixel(target, 4, row.rcItem.top) == wtl::Theme::SearchHighlight());

    // Both the plus and its circle let the acrylic backdrop show through.
    assert(SUCCEEDED(BufferedPaintInit()));
    assert(SetPropW(row.hwndItem, wtl::BackdropProperty, row.hwndItem));
    BP_PAINTPARAMS params { sizeof(params), BPPF_NOCLIP | BPPF_ERASE };
    auto buffer = BeginBufferedPaint(target, &whole, BPBF_TOPDOWNDIB, &params, &row.hDC);
    assert(buffer && row.hDC);
    assert(wtl::DrawSidebarItem(row, true, nullptr, nullptr, wtl::SidebarMetrics(16), false, false,
        { Chevron::None, Action::Add }, State::ActionHover));
    wtl::FinishPanel(buffer, whole);
    RGBQUAD* pixels = nullptr;
    int stride = 0;
    assert(SUCCEEDED(GetBufferedPaintBits(buffer, &pixels, &stride)));
    const auto background = pixels[row.rcItem.top * stride].rgbReserved;
    assert(background > 0 && background < 255);
    const wtl::SidebarButtons acrylic(row.hwndItem, row.rcItem, 16, { Chevron::None, Action::Add });
    const auto center = (acrylic.action.left + acrylic.action.right) / 2;
    const auto circle = pixels[12 * stride + center - 6].rgbReserved;
    const auto cross = pixels[12 * stride + center].rgbReserved;
    assert(background < circle && circle < cross && cross < 255);
    bool blendedEdge = false;
    for (int y = row.rcItem.top; y < row.rcItem.bottom; ++y) {
        for (int x = 0; x < row.rcItem.right; ++x) {
            const auto& pixel = pixels[y * stride + x];
            assert(pixel.rgbReserved >= background);
            if (pixel.rgbReserved > background && pixel.rgbReserved < circle) {
                blendedEdge = true;
            }
        }
    }
    assert(blendedEdge);
    EndBufferedPaint(buffer, FALSE);

    // Acrylic leaves a clear margin around the pill even on hover.
    for (bool hovered : { false, true }) {
        buffer = BeginBufferedPaint(target, &whole, BPBF_TOPDOWNDIB, &params, &row.hDC);
        assert(buffer && row.hDC);
        assert(wtl::DrawSidebarItem(row, false, nullptr, nullptr, wtl::SidebarMetrics(16), false, hovered, {},
            State::None, wtl::SidebarContent::SearchEditor));
        wtl::FinishPanel(buffer, whole);
        assert(SUCCEEDED(GetBufferedPaintBits(buffer, &pixels, &stride)));
        for (int x : { 2, 29 }) {
            assert(pixels[12 * stride + x].rgbReserved == background);
        }
        for (int x : { 8, 23 }) {
            const auto& pixel = pixels[12 * stride + x];
            assert(pixel.rgbReserved == 255);
            assert(RGB(pixel.rgbRed, pixel.rgbGreen, pixel.rgbBlue) == palette.background);
        }
        assert(pixels[row.rcItem.top * stride + 16].rgbReserved == background);
        EndBufferedPaint(buffer, FALSE);
    }
    BufferedPaintUnInit();
    Gdiplus::GdiplusShutdown(token);
    DestroyWindow(row.hwndItem);

    SelectObject(target, previous);
    DeleteObject(bitmap);
    DeleteDC(target);
    ReleaseDC(nullptr, screen);
}
