#include "frame.h"
#include "panel.h"
#include "layout/child-layout.h"
#include "theme/theme.h"
#include <algorithm>
#include <commctrl.h>
#include <dwmapi.h>

namespace wtl {

    namespace {
        bool TransparencyAllowed() {
            HIGHCONTRASTW contrast { sizeof(contrast) };
            if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) ||
                (contrast.dwFlags & HCF_HIGHCONTRASTON))
            {
                return false;
            }

            DWORD transparency = 0;
            DWORD size = sizeof(transparency);
            return RegGetValueW(HKEY_CURRENT_USER, LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)",
                       L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &transparency, &size) == ERROR_SUCCESS &&
                transparency;
        }

        constexpr UINT FirstPaint = RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW;
        constexpr wchar_t OpaqueControl[] = L"wtl.Frame.Opaque";

        void UpdateSurface(HWND child) {
            const auto style = GetWindowLongPtrW(child, GWL_EXSTYLE);
            const bool active = GetPropW(GetAncestor(child, GA_ROOT), BackdropProperty) != nullptr;
            if (active && !(style & WS_EX_LAYERED)) {
                SetWindowLongPtrW(child, GWL_EXSTYLE, style | WS_EX_LAYERED);
                if (!SetLayeredWindowAttributes(child, 0, 255, LWA_ALPHA)) {
                    SetWindowLongPtrW(child, GWL_EXSTYLE, style);
                }
            }
            else if (!active && (style & WS_EX_LAYERED)) {
                SetWindowLongPtrW(child, GWL_EXSTYLE, style & ~WS_EX_LAYERED);
            }
        }

        LRESULT CALLBACK NativeInput(HWND child, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
            if (message == WM_WINDOWPOSCHANGED) {
                // A pane can move between a floating host and the main frame.
                UpdateSurface(child);
            }
            if (message == WM_NCDESTROY) {
                RemovePropW(child, OpaqueControl);
                RemoveWindowSubclass(child, NativeInput, id);
            }
            return DefSubclassProc(child, message, w, l);
        }
    }

    Frame::Frame() = default;

    Frame::~Frame() {
        Detach();
    }

    bool Frame::Attach(HWND host, std::function<void(HDC, RECT)> painter) {
        if (window || Find(host) || !SetWindowSubclass(host, Input, 0, reinterpret_cast<DWORD_PTR>(this))) {
            return false;
        }
        window = host;
        background = std::move(painter);
        initialized = SUCCEEDED(BufferedPaintInit());
        return true;
    }

    Frame* Frame::Find(HWND host) {
        DWORD_PTR data = 0;
        return GetWindowSubclass(host, Input, 0, &data) ? reinterpret_cast<Frame*>(data) : nullptr;
    }

    void Frame::Detach() {
        if (!window) {
            return;
        }
        this->relayout = {};
        EndResize(window);
        if (active) {
            SetAcrylic(false);
        }
        RemoveWindowSubclass(window, Input, 0);
        window = nullptr;
        if (initialized) {
            BufferedPaintUnInit();
        }
    }

    void Frame::Show(int command) {
        if (!window) {
            return;
        }
        if (command == SW_HIDE) {
            ShowWindow(window, command);
            return;
        }
        // Hold back the first frame until the native children have painted.
        BOOL cloak = TRUE;
        const bool cloaked = SUCCEEDED(DwmSetWindowAttribute(window, DWMWA_CLOAK, &cloak, sizeof(cloak)));
        ShowWindow(window, command);
        RedrawWindow(window, nullptr, nullptr, FirstPaint);
        if (cloaked) {
            if (active) {
                // Borders, headers and contents live on independent surfaces.
                for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
                    if (IsOpaqueLayer(child) && IsWindowVisible(child)) {
                        RedrawWindow(child, nullptr, nullptr, FirstPaint);
                    }
                }
                GdiFlush();
                DwmFlush();
            }
            cloak = FALSE;
            DwmSetWindowAttribute(window, DWMWA_CLOAK, &cloak, sizeof(cloak));
        }
    }

    void Frame::SetAcrylic(bool requested) {
        if (!window) {
            return;
        }
        if (this->snapshot) {
            EndResize(this->window);
        }
        ChildLayout::FinishPreview(window, preview);
        const bool allowed = initialized && TransparencyAllowed();
        const auto type = requested && allowed ? DWMSBT_TRANSIENTWINDOW : DWMSBT_AUTO;
        available = SUCCEEDED(DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &type, sizeof(type))) && allowed;

        // A single sheet covers the entire client area, independent of docking,
        // splitters and resize previews. Only native controls need an opaque layer.
        const MARGINS full { -1, -1, -1, -1 };
        if (requested && available && SUCCEEDED(DwmExtendFrameIntoClientArea(window, &full)) &&
            SetPropW(window, wtl::BackdropProperty, reinterpret_cast<HANDLE>(this)))
        {
            active = true;
        }
        else {
            RemovePropW(window, BackdropProperty);
            if (active || type == DWMSBT_TRANSIENTWINDOW) {
                const MARGINS none {};
                DwmExtendFrameIntoClientArea(window, &none);
                const auto reset = DWMSBT_AUTO;
                DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &reset, sizeof(reset));
            }
            active = false;
        }

        EnumChildWindows(
            window,
            [](HWND child, LPARAM) -> BOOL {
                if (GetPropW(child, OpaqueControl)) {
                    UpdateSurface(child);
                }
                return TRUE;
            },
            0);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    void Frame::ExcludeLayeredChildren(HWND frame, HDC dc) {
        // Windows can erase behind a layered list while the resize preview takes
        // over or hands it back. Keep those pixels intact on screen. The preview
        // bitmap itself needs the complete background before it draws the lists.
        if (GetObjectType(dc) != OBJ_DC) {
            return;
        }
        for (HWND child = GetWindow(frame, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            if (!IsOpaqueLayer(child) || !IsWindowVisible(child)) {
                continue;
            }
            RECT bounds {};
            GetWindowRect(child, &bounds);
            MapWindowPoints(nullptr, frame, reinterpret_cast<POINT*>(&bounds), 2);
            ExcludeClipRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom);
        }
    }

    void Frame::Opaque(HWND child) {
        if (!child || GetPropW(child, OpaqueControl) || (GetWindowLongPtrW(child, GWL_EXSTYLE) & WS_EX_LAYERED)) {
            return;
        }
        if (!SetWindowSubclass(child, NativeInput, 0, 0)) {
            return;
        }
        if (!SetPropW(child, OpaqueControl, child)) {
            RemoveWindowSubclass(child, NativeInput, 0);
            return;
        }
        UpdateSurface(child);
    }

    bool Frame::IsOpaqueLayer(HWND child) {
        return GetPropW(child, OpaqueControl) && (GetWindowLongPtrW(child, GWL_EXSTYLE) & WS_EX_LAYERED);
    }

    void Frame::CacheWindowResize(std::function<void()> relayout, std::vector<HWND> live) {
        this->relayout = std::move(relayout);
        this->liveControls = std::move(live);
    }

    bool Frame::LiveDuringResize(HWND child) const {
        return std::find(this->liveControls.begin(), this->liveControls.end(), child) != this->liveControls.end();
    }

    void Frame::BeginResize(HWND host) {
        if (auto frame = Find(host)) {
            frame->resizing = true;
        }
    }

    void Frame::EndResize(HWND host) {
        if (auto frame = Find(host); frame && frame->resizing) {
            frame->resizing = false;
            if (frame->snapshot) {
                frame->snapshot.reset();
                if (frame->relayout) {
                    frame->relayout();
                }
            }
            ChildLayout::FinishPreview(host, frame->preview);
        }
    }

    Frame::ScopedUpdate::ScopedUpdate(Frame& frame) {
        if (!frame.window || frame.resizing || !IsRectEmpty(&frame.preview) || !IsWindowVisible(frame.window)) {
            return;
        }
        if (HasBackdrop(frame.window)) {
            ChildLayout::BeginPreview(frame.window, frame.preview);
        }
        else {
            // Solid windows retain their old pixels. Only the incoming
            // layout needs to be painted into a single buffer.
            GetClientRect(frame.window, &frame.preview);
        }
        if (!IsRectEmpty(&frame.preview)) {
            owner = &frame;
        }
    }

    Frame::ScopedUpdate::~ScopedUpdate() {
        if (owner) {
            ChildLayout::FinishPreview(owner->window, owner->preview);
        }
    }

    RECT* Frame::Preview(HWND host) {
        auto frame = Find(host);
        return frame && (frame->resizing || !IsRectEmpty(&frame->preview)) ? &frame->preview : nullptr;
    }

    LRESULT CALLBACK Frame::Input(HWND host, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        auto& self = *reinterpret_cast<Frame*>(data);
        if (message == WM_ENTERSIZEMOVE) {
            BeginResize(host);
        }
        if (message == WM_WINDOWPOSCHANGING && self.resizing && IsRectEmpty(&self.preview) &&
            !(reinterpret_cast<WINDOWPOS*>(l)->flags & SWP_NOSIZE))
        {
            // WM_SIZE arrives too late to protect the first frame.
            auto capture = self.relayout ? std::make_unique<PaintBuffer>() : nullptr;
            if (ChildLayout::BeginPreview(host, self.preview, capture.get())) {
                self.snapshot = std::move(capture);
            }
            else if (capture) {
                EndResize(host);
            }
        }
        if (message == WM_EXITSIZEMOVE || message == WM_CANCELMODE || (message == WM_DPICHANGED && self.snapshot)) {
            EndResize(host);
        }
        if (message == WM_ERASEBKGND) {
            auto dc = reinterpret_cast<HDC>(w);
            const int saved = SaveDC(dc);
            if (saved && self.active) {
                ExcludeLayeredChildren(host, dc);
            }
            RECT bounds {};
            GetClientRect(host, &bounds);
            FillPanel(host, dc, bounds, Theme::Current().background);
            if (self.background) {
                self.background(dc, bounds);
            }
            if (saved) {
                RestoreDC(dc, saved);
            }
            return TRUE;
        }
        if (message == WM_NCDESTROY) {
            self.Detach();
        }
        return DefSubclassProc(host, message, w, l);
    }
}
