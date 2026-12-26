#include "docking.h"
#include "../drawing/frame.h"
#include <cstdlib>
#include <utility>
#include <commctrl.h>
#include <windowsx.h>

namespace wtl {
    Docking::Preview Docking::Bar(std::wstring title, DockBar bar, std::function<void(bool)> apply, int zoomPercent) {
        return [=, title = std::move(title)](HWND host, DockGuide& guide, POINT point) -> Drop {
            if (auto top = guide.ShowBar(host, point, title, bar.area, bar.height, zoomPercent)) {
                return [apply, top] {
                    apply(*top);
                };
            }
            return {};
        };
    }

    bool Docking::Capture(HWND host) {
        Cancel();
        if (!SetWindowSubclass(host, Input, 0, reinterpret_cast<DWORD_PTR>(this))) {
            return false;
        }
        frame = host;
        SetCapture(host);
        if (GetCapture() != host) {
            Cancel();
            return false;
        }
        return true;
    }

    void Docking::Begin(HWND host, POINT pointer, Preview next, Float outside) {
        if (next && Capture(host)) {
            origin = pointer;
            preview = std::move(next);
            floatOutside = std::move(outside);
        }
    }

    void Docking::StartResize(ResizeAxis axis, Resize move) {
        resize = std::move(move);
        SetCursor(LoadCursor(nullptr, axis == ResizeAxis::Horizontal ? IDC_SIZEWE : IDC_SIZENS));
        Frame::BeginResize(frame);
    }

    void Docking::Move(POINT pointer) {
        if (resize) {
            last = pointer;
            resize(pointer);
            return;
        }
        if (!started) {
            const UINT dpi = GetDpiForWindow(frame);
            const int dx = std::max(1, GetSystemMetricsForDpi(SM_CXDRAG, dpi) / 2);
            const int dy = std::max(1, GetSystemMetricsForDpi(SM_CYDRAG, dpi) / 2);
            if (std::abs(pointer.x - origin.x) < dx && std::abs(pointer.y - origin.y) < dy) {
                return;
            }
            started = true;
        }
        last = pointer;
        RECT client {};
        GetClientRect(frame, &client);
        if (PtInRect(&client, pointer)) {
            drop = preview(frame, guide, pointer);
        }
        else {
            guide.Hide();
            drop = {};
            if (floatOutside) {
                drop = [callback = floatOutside, pointer] {
                    callback(pointer);
                };
            }
        }
        SetCursor(LoadCursor(nullptr, IDC_ARROW));
    }

    bool Docking::Cancel() {
        const auto host = frame;
        frame = nullptr;
        started = false;
        preview = {};
        floatOutside = {};
        drop = {};
        guide.Hide();
        if (host) {
            auto layout = std::exchange(finishResize, {});
            if (auto restore = std::exchange(resize, {}); restore && layout) {
                restore(std::nullopt);
            }
            RemoveWindowSubclass(host, Input, 0);
            if (GetCapture() == host) {
                ReleaseCapture();
            }
            if (layout) {
                Frame::EndResize(host);
                if (IsWindow(host)) {
                    layout();
                }
            }
        }
        return host != nullptr;
    }

    void Docking::TrackFloating(HWND host, POINT point, const Preview& next) {
        drop = next(host, guide, point);
    }

    void Docking::FinishFloating() {
        auto commit = std::move(drop);
        Cancel();
        if (commit) {
            commit();
        }
    }

    LRESULT CALLBACK Docking::Input(HWND host, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        auto& self = *reinterpret_cast<Docking*>(data);
        if (message == WM_MOUSEMOVE) {
            self.Move({ GET_X_LPARAM(l), GET_Y_LPARAM(l) });
            return 0;
        }
        if (message == WM_LBUTTONUP) {
            const POINT point { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
            if ((self.resize || self.started) && (point.x != self.last.x || point.y != self.last.y)) {
                self.Move(point);
            }
            // Release capture before the callback reparents or destroys controls.
            auto commit = std::move(self.drop);
            self.resize = {};
            self.Cancel();
            if (commit) {
                commit();
            }
            return 0;
        }
        if (message == WM_CAPTURECHANGED || message == WM_CANCELMODE || message == WM_NCDESTROY ||
            (message == WM_KEYDOWN && w == VK_ESCAPE))
        {
            if (message == WM_NCDESTROY) {
                self.finishResize = {};
            }
            self.Cancel();
        }
        return DefSubclassProc(host, message, w, l);
    }
}
