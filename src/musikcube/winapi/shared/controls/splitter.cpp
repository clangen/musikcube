#include "splitter.h"
#include "drawing/frame.h"
#include "drawing/panel.h"
#include "layout/display-scale.h"
#include "theme/theme.h"
#include <algorithm>
#include <cmath>
#include <commctrl.h>
#include <utility>
#include <windowsx.h>

namespace wtl {
    Splitter::Splitter()
    : Splitter(Direction::Columns, Sizing::External, 0) {
    }

    Splitter::Splitter(Direction direction, Sizing sizing, double initial)
    : direction(direction)
    , sizing(sizing)
    , preferred(initial) {
    }

    Splitter Splitter::Fixed(Direction direction, int logicalPixels) {
        return Splitter(direction, Sizing::Fixed, std::max(0, logicalPixels));
    }

    Splitter Splitter::Proportional(Direction direction, double fraction) {
        const double share = std::isfinite(fraction) ? std::clamp(fraction, 0.0, 1.0) : 0.5;
        return Splitter(direction, Sizing::Proportional, share);
    }

    Splitter::~Splitter() {
        if (this->window) {
            DestroyWindow(this->window);
        }
    }

    bool Splitter::Create(HWND parent, const wchar_t* name, std::function<void()> arrange) {
        if (this->sizing == Sizing::External || !arrange || !Attach(parent, name)) {
            return false;
        }
        this->arrange = std::move(arrange);
        return true;
    }

    bool Splitter::CreateGrip(
        HWND parent, const wchar_t* name, std::function<void(POINT)> beginDrag, std::function<void(int)> step) {
        if (this->sizing != Sizing::External || !beginDrag || !step || !Attach(parent, name)) {
            return false;
        }
        this->beginDrag = std::move(beginDrag);
        this->step = std::move(step);
        return true;
    }

    void Splitter::SetStyle(Style style) {
        if (this->style != style) {
            this->style = style;
            if (this->window) {
                InvalidateRect(this->window, nullptr, FALSE);
            }
        }
    }

    void Splitter::SetDirection(Direction direction) {
        if (this->direction != direction) {
            this->direction = direction;
            if (this->window) {
                InvalidateRect(this->window, nullptr, FALSE);
            }
        }
    }

    bool Splitter::Attach(HWND parent, const wchar_t* name) {
        if (this->window || GetWindowThreadProcessId(parent, nullptr) != GetCurrentThreadId()) {
            return false;
        }

        HWND grip = CreateWindowW(L"STATIC", name, WS_CHILD | WS_VISIBLE | WS_TABSTOP | SS_NOTIFY, 0, 0, 0, 0, parent,
            nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!grip) {
            return false;
        }
        if (!SetWindowSubclass(grip, Input, 1, reinterpret_cast<DWORD_PTR>(this))) {
            DestroyWindow(grip);
            return false;
        }

        this->window = grip;
        return true;
    }

    int Splitter::Position(int available, int minimumBefore, int minimumAfter) {
        available = std::max(0, available);
        this->minimum = std::clamp(minimumBefore, 0, available);
        this->maximum = std::max(this->minimum, available - std::max(0, minimumAfter));

        /* keep the preferred position when the host gets too small. the
        original split returns as soon as there is room for it again. */
        const int span = this->maximum - this->minimum;
        const int target = this->sizing == Sizing::Fixed
            ? DisplayScale::For(this->window).Pixels(static_cast<int>(this->preferred))
            : this->minimum + static_cast<int>(std::lround(this->preferred * span));
        this->current = std::clamp(target, this->minimum, this->maximum);
        return this->current;
    }

    void Splitter::Move(int position) {
        const int next = std::clamp(position, this->minimum, this->maximum);
        if (next == this->current) {
            return;
        }

        if (this->sizing == Sizing::Fixed) {
            this->preferred = DisplayScale::For(this->window).Logical(next);
        }
        else {
            this->preferred = static_cast<double>(next - this->minimum) / (this->maximum - this->minimum);
        }
        this->arrange();
    }

    int Splitter::Coordinate(LPARAM position) const {
        return this->direction == Direction::Columns ? GET_X_LPARAM(position) : GET_Y_LPARAM(position);
    }

    bool Splitter::CancelDrag() {
        if (!this->dragging) {
            return false;
        }
        this->preferred = this->original;
        ReleaseCapture();
        return true;
    }

    void Splitter::Paint(HDC output) {
        RECT bounds {};
        GetClientRect(this->window, &bounds);
        const auto& colors = Theme::Current();
        if (this->style == Style::Plain) {
            /* a single fill needs no intermediate paint buffer. */
            const bool focused =
                GetFocus() == this->window && !(SendMessageW(this->window, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
            FillPanel(this->window, output, bounds, focused ? colors.accent : colors.background);
            return;
        }

        PaintPanel(this->window, output, bounds, [&](HDC dc) {
            FillPanel(this->window, dc, bounds, colors.background);

            const auto scale = DisplayScale::For(this->window);
            const bool columns = this->direction == Direction::Columns;
            const int x = std::max(0L, (bounds.right - scale.Pixels(columns ? 3 : 36)) / 2);
            const int y = std::max(0L, (bounds.bottom - scale.Pixels(columns ? 36 : 3)) / 2);
            RECT grip { x, y, bounds.right - x, bounds.bottom - y };
            const bool active = this->dragging || GetFocus() == this->window;
            FillPanel(this->window, dc, grip, active ? colors.accent : colors.mutedForeground);
        });
    }

    LRESULT CALLBACK Splitter::Input(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR context) {
        auto& self = *reinterpret_cast<Splitter*>(context);
        const bool columns = self.direction == Direction::Columns;
        switch (message) {
            case WM_SETCURSOR:
                SetCursor(LoadCursor(nullptr, columns ? IDC_SIZEWE : IDC_SIZENS));
                return TRUE;
            case WM_GETDLGCODE:
                return DLGC_WANTARROWS;
            case WM_KEYDOWN:
                if (w == VK_ESCAPE && self.CancelDrag()) {
                    return 0;
                }
                if (w == (columns ? VK_LEFT : VK_UP) || w == (columns ? VK_RIGHT : VK_DOWN)) {
                    const int delta = (w == VK_LEFT || w == VK_UP) ? -8 : 8;
                    if (self.step) {
                        self.step(delta);
                    }
                    else {
                        self.Move(self.current + DisplayScale::For(window).Pixels(delta));
                    }
                    return 0;
                }
                break;
            case WM_LBUTTONDOWN:
                if (self.style == Style::Grip) {
                    SetFocus(window);
                }
                if (self.beginDrag) {
                    POINT point { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
                    MapWindowPoints(window, GetParent(window), &point, 1);
                    self.beginDrag(point);
                    return 0;
                }
                SetCapture(window);
                if (GetCapture() == window) {
                    self.grabOffset = self.Coordinate(l);
                    self.original = self.preferred;
                    self.dragging = true;
                    Frame::BeginResize(GetParent(window));
                }
                return 0;
            case WM_MOUSEMOVE:
            case WM_LBUTTONUP:
                /* mouse coordinates follow the grip as it moves. preserving
                the initial grab offset avoids a jump on the first move. */
                if (self.dragging) {
                    self.Move(self.current + self.Coordinate(l) - self.grabOffset);
                    if (message == WM_LBUTTONUP && GetCapture() == window) {
                        ReleaseCapture();
                    }
                }
                return 0;
            case WM_CANCELMODE:
                self.CancelDrag();
                return 0;
            case WM_CAPTURECHANGED:
                if (self.dragging) {
                    self.dragging = false;
                    Frame::EndResize(GetParent(window));
                    self.arrange();
                }
                return 0;
            case WM_SETFOCUS:
            case WM_KILLFOCUS:
            case WM_UPDATEUISTATE:
                InvalidateRect(window, nullptr, FALSE);
                break;
            case WM_ERASEBKGND:
                return 1;
            case WM_PRINTCLIENT:
                self.Paint(reinterpret_cast<HDC>(w));
                return 0;
            case WM_PAINT: {
                PAINTSTRUCT paint {};
                self.Paint(BeginPaint(window, &paint));
                EndPaint(window, &paint);
                return 0;
            }
            case WM_NCDESTROY:
                RemoveWindowSubclass(window, Input, 1);
                self.window = nullptr;
                self.arrange = {};
                self.beginDrag = {};
                self.step = {};
                self.dragging = false;
                break;
        }
        return DefSubclassProc(window, message, w, l);
    }
}
