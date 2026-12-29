#include "app/main-window.h"
#include "shared/controls/slider.h"
#include "mini-backdrop.h"
#include <shellscalingapi.h>
#include <cmath>
#include "app/tray-transition.h"

namespace {
    constexpr wchar_t ClassName[] = L"MusikcubeMiniPlayer";
    constexpr UINT ArtworkFadeMs = 750;
    constexpr int TooltipWidth = 430;

    std::wstring_view IdleStatus(const PlaybackPanel& panel) {
        /* buffering can start before the transport leaves stopped. */
        if (panel.hasActiveTrack || panel.loadingTrack) {
            return {};
        }
        return panel.Title();
    }

    /* keep the native child windows in the same order as mini::Control. */
    constexpr WORD Commands[] { IDM_TRAY_RESTORE, MainWindow::Position, MainWindow::Shuffle, MainWindow::Previous,
        MainWindow::PlayPause, MainWindow::Next, MainWindow::Repeat };
    constexpr const wchar_t* Labels[] { L"show_musikcube", L"seek", L"shuffle", L"previous", L"play_pause", L"next",
        L"repeat" };

    static_assert(std::size(Commands) == mini::Count && std::size(Labels) == mini::Count);

    /* a system backdrop fills its entire window, even outside a window
    region. let the compositor clip the blur before drawing the glass. */
    HWND Backdrop(const mini::Layout& layout) {
        HWND window = CreateWindowExW(
            WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
            ClassName, nullptr, WS_POPUP, layout.origin.x, layout.origin.y, layout.size.cx, layout.size.cy, nullptr,
            nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window) {
            return nullptr;
        }

        if (mini::AttachBackdrop(window, layout)) {
            return window;
        }

        DestroyWindow(window);
        return nullptr;
    }
}

MiniPlayer::~MiniPlayer() {
    this->Shutdown();
}

void MiniPlayer::Initialize(HWND main, PlaybackPanel& panel, std::function<void()> visibilityChanged) {
    this->main = main;
    this->panel = &panel;
    this->visibilityChanged = std::move(visibilityChanged);
}

bool MiniPlayer::Create() {
    WNDCLASSW type {};
    type.lpfnWndProc = Input;
    type.hInstance = GetModuleHandleW(nullptr);
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.lpszClassName = ClassName;
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    this->popup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED, ClassName, L"musikcube", WS_POPUP,
        this->anchor.left, this->anchor.top, 1, 1, nullptr, nullptr, type.hInstance, this);
    if (!this->popup) {
        return false;
    }
    /* real buttons and a trackbar supply keyboard and accessibility semantics.
    their visuals are composed together on the layered surface. */
    for (int i = 0; i < mini::Count; ++i) {
        const bool seek = i == mini::Seek;
        this->controls[i] = CreateWindowExW(0, seek ? TRACKBAR_CLASSW : L"Button", Localize(Labels[i]).c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | (seek ? TBS_NOTICKS : BS_OWNERDRAW), 0, 0, 1, 1, this->popup,
            reinterpret_cast<HMENU>(static_cast<UINT_PTR>(Commands[i])), type.hInstance, nullptr);
        if (!this->controls[i] || (seek && !wtl::Slider::Attach(this->controls[i])) ||
            !SetWindowSubclass(this->controls[i], ChildInput, i, reinterpret_cast<DWORD_PTR>(this)))
        {
            this->Shutdown();
            return false;
        }
    }
    SendMessageW(this->Slider(), TBM_SETRANGE, FALSE, MAKELONG(0, PlaybackPanel::SeekSteps));
    this->tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0,
        0, 0, this->popup, nullptr, type.hInstance, nullptr);
    return true;
}

void MiniPlayer::Position(RECT anchor, bool acrylic) {
    const auto monitor = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info { sizeof(info) };
    GetMonitorInfoW(monitor, &info);
    UINT dpi = USER_DEFAULT_SCREEN_DPI, y = dpi;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &y);
    this->layout = mini::Layout::Place(anchor, info.rcMonitor, info.rcWork, dpi, IdleStatus(*this->panel));
    const auto& bounds = this->layout;
    if (this->backdrop) {
        DestroyWindow(this->backdrop);
    }
    this->backdrop = acrylic ? Backdrop(bounds) : nullptr;
    SetWindowPos(
        this->popup, HWND_TOPMOST, bounds.origin.x, bounds.origin.y, bounds.size.cx, bounds.size.cy, SWP_NOACTIVATE);
    this->surface.Destroy();
    this->surface.Create(bounds.size.cx, -bounds.size.cy, 32, CImage::createAlphaChannel);

    /* the tooltip rectangle changes when the taskbar moves to another monitor. */
    this->metadata.clear();
    SendMessageW(this->tips, TTM_SETMAXTIPWIDTH, 0, MulDiv(TooltipWidth, dpi, USER_DEFAULT_SCREEN_DPI));
}

void MiniPlayer::PositionControls() {
    const bool initial = !this->layout.timeWidth;
    if (initial) {
        if (this->layout.Idle() && GetFocus() == this->Slider()) {
            SetFocus(this->controls[this->display.available ? mini::Play : mini::Open]);
        }
        ShowWindow(this->Slider(), this->layout.Idle() ? SW_HIDE : SW_SHOWNA);
    }
    this->layout.MeasureTimes(this->display.elapsed, this->display.duration);

    for (int i = 0; i < mini::Count; ++i) {
        if (i == mini::Seek && this->layout.Idle()) {
            continue;
        }
        if (initial || i == mini::Seek) {
            const auto rect = this->layout.Control(i);
            SetWindowPos(this->controls[i], nullptr, rect.left, rect.top, rect.right - rect.left,
                rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    if (!this->layout.Idle()) {
        this->display.trackInset = wtl::Slider::TrackBounds(this->Slider()).left / this->layout.scale;
    }
}

void MiniPlayer::Toggle(RECT anchor, bool keyboard, bool acrylic) {
    if (this->open) {
        this->Dismiss();
        return;
    }

    this->anchor = anchor;
    if (!this->popup && !this->Create()) {
        PostMessageW(this->main, WM_COMMAND, IDM_TRAY_RESTORE, 0);
        return;
    }
    this->motion.Stop();
    this->Position(anchor, acrylic);
    if (this->surface.IsNull()) {
        PostMessageW(this->main, WM_COMMAND, IDM_TRAY_RESTORE, 0);
        return;
    }

    this->open = true;
    this->keyboardNavigation = keyboard;
    this->display.hover = this->display.pressed = -1;
    this->Update();
    this->Animate(true);
    ShowWindow(this->popup, SW_SHOW);
    SetForegroundWindow(this->popup);
    SetFocus(this->controls[this->display.available ? mini::Play : mini::Open]);
    this->visibilityChanged();
}

void MiniPlayer::ShowBackdrop() {
    SetWindowPos(this->backdrop, this->popup, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void MiniPlayer::Animate(bool show) {
    const tray::Transition transition { show, this->opacity };

    this->motion.Start(this->popup, transition.Duration(), wtl::Easing::Linear, [this, show, transition](double t) {
        this->opacity = transition.Opacity(t);

        /* the backing window cannot share the layered window's alpha.
        expose it only when the panel is stationary and fully visible. */
        if (this->backdrop) {
            if (show && t == 1) {
                this->ShowBackdrop();
            }
            else if (!show) {
                ShowWindow(this->backdrop, SW_HIDE);
            }
        }
        this->Present();
        if (!show && t == 1) {
            this->FinishDismissal();
        }
    });
}

void MiniPlayer::Dismiss(bool immediate) {
    if (!this->popup || (!this->open && !immediate)) {
        return;
    }
    const bool wasOpen = this->open;
    this->open = false;
    if (IsChild(this->popup, GetCapture())) {
        ReleaseCapture();
    }
    SendMessageW(this->tips, TTM_POP, 0, 0);
    if (immediate) {
        this->motion.Stop();
        this->opacity = 0;
        this->FinishDismissal();
    }
    else {
        this->Animate(false);
    }
    if (wasOpen) {
        this->visibilityChanged();
    }
}

void MiniPlayer::FinishDismissal() {
    ShowWindow(this->popup, SW_HIDE);
    this->surface.Destroy();

    if (this->backdrop) {
        DestroyWindow(this->backdrop);
        this->backdrop = nullptr;
    }

    /* a reversal can still use the current blend until the last visible
    frame. once hidden, keep the accepted cover for the next opening. */
    if (this->blend.Running()) {
        this->blend.Stop();
        this->art = std::move(this->to);
        this->from = {};
    }
}

void MiniPlayer::Shutdown() {
    this->motion.Stop();
    this->blend.Stop();
    this->open = false;
    if (this->backdrop) {
        DestroyWindow(this->backdrop);
        this->backdrop = nullptr;
    }
    if (this->popup) {
        DestroyWindow(this->popup);
        this->popup = nullptr;
    }
    this->surface.Destroy();
}

void MiniPlayer::SetCover(CImage* image) {
    mini::Cover next;
    if (image && !image->IsNull()) {
        Gdiplus::Bitmap bitmap(image->GetWidth(), image->GetHeight(), image->GetPitch(), PixelFormat32bppPARGB,
            static_cast<BYTE*>(image->GetBits()));
        next = mini::Cover::From(bitmap);
    }
    this->blend.Stop();
    if (!this->open || (next.pixels.empty() && this->art.pixels.empty())) {
        this->art = std::move(next);
        this->from = {};
        this->to = {};
        return;
    }

    /* a quick skip starts with the pixels on screen, including any
    unfinished blend. keep just two sources for the next transition. */
    this->from = this->art;
    this->to = std::move(next);

    this->blend.Start(this->popup, ArtworkFadeMs, wtl::Easing::Smooth, [this](double progress) {
        this->art.Blend(this->from, this->to, float(progress));
        if (progress == 1) {
            this->from = {};
            this->to = {};
        }
        this->Present();
    });
}

void MiniPlayer::RefreshTips() {
    auto text = this->display.title + L"\n" + this->display.artist + L"\n" + this->display.album;
    if (text == this->metadata || !this->tips) {
        return;
    }
    TOOLINFOW info { sizeof(info) };
    info.hwnd = this->popup;
    info.uId = 1;
    info.uFlags = TTF_SUBCLASS;
    SendMessageW(this->tips, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&info));
    this->metadata = std::move(text);
    info.lpszText = this->metadata.data();
    const auto& origin = this->layout.body;
    const float scale = this->layout.scale;
    const int bottom = this->layout.Idle() ? this->layout.idleHeader : mini::HeaderCenter + mini::CoverSize / 2;
    info.rect = { origin.x, origin.y, origin.x + long(mini::TextEnd * scale), origin.y + long(bottom * scale) };
    SendMessageW(this->tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
}

void MiniPlayer::Update() {
    if (!this->open) {
        return;
    }

    const auto& panel = *this->panel;
    auto& d = this->display;
    const bool idle = !IdleStatus(panel).empty();

    /* rebuild the outline, hit targets and acrylic together. the taskbar
    edge stays fixed when the timeline appears or disappears. */
    if (this->layout.Idle() != idle) {
        this->Position(this->anchor, this->backdrop != nullptr);
        if (this->surface.IsNull()) {
            this->Dismiss(true);
            return;
        }
        if (this->backdrop && this->opacity == 1) {
            this->ShowBackdrop();
        }
    }

    d.title = panel.Title();
    d.artist = panel.Artist();
    d.album = panel.Album();
    d.available = panel.available;
    d.playing = panel.isPlaying;
    d.repeat = panel.repeatActive;
    d.repeatOne = panel.snapshot.repeat == MC_PLAYBACK_REPEAT_TRACK;
    d.shuffle = panel.shuffleActive;

    const double duration = panel.snapshot.duration;
    d.seekable = !this->layout.Idle() && d.available && duration > 0;
    const auto slider = this->Slider();
    const bool dragging = wtl::Slider::Tracking(slider);
    d.position = !d.seekable ? 0.f
        : dragging           ? float(SendMessageW(slider, TBM_GETPOS, 0, 0)) / PlaybackPanel::SeekSteps
                             : std::clamp(float(panel.snapshot.position / duration), 0.f, 1.f);
    if (!dragging) {
        SendMessageW(slider, TBM_SETPOS, FALSE, std::lround(d.position * PlaybackPanel::SeekSteps));
    }
    const auto previousLength = d.elapsed.size();
    const auto total = d.seekable ? PlaybackPanel::Time(duration) : L"--:--";
    d.elapsed = PlaybackPanel::Time(dragging ? d.position * duration : panel.snapshot.position);

    /* a new layout has no measurements yet. after that, only a new
    duration or an extra digit on a live stream can change the row. */
    if (!this->layout.timeWidth || d.duration != total || (!d.seekable && previousLength != d.elapsed.size())) {
        d.duration = total;
        this->PositionControls();
    }

    for (int i = mini::Seek; i < mini::Count; ++i) {
        const bool enabled = i == mini::Seek ? d.seekable : d.available;
        if (bool(IsWindowEnabled(this->controls[i])) != enabled) {
            EnableWindow(this->controls[i], enabled);
        }
    }
    this->RefreshTips();
    this->Present();
}

void MiniPlayer::Present() {
    if (!this->popup || this->surface.IsNull()) {
        return;
    }
    auto& bounds = this->layout;
    POINT origin = bounds.origin, source {};
    const long travel = std::lround((1 - this->opacity) * mini::Depth * bounds.scale);
    switch (bounds.edge) {
        case mini::Edge::Bottom:
            origin.y += travel;
            break;
        case mini::Edge::Top:
            origin.y -= travel;
            break;
        case mini::Edge::Left:
            origin.x -= travel;
            break;
        case mini::Edge::Right:
            origin.x += travel;
            break;
    }
    this->display.glass = this->backdrop && IsWindowVisible(this->backdrop);
    {
        Gdiplus::Bitmap image(bounds.size.cx, bounds.size.cy, this->surface.GetPitch(), PixelFormat32bppPARGB,
            static_cast<BYTE*>(this->surface.GetBits()));
        mini::Paint(image, bounds, this->display, this->art, this->panel->miniSpectrum.Levels());
    }
    BLENDFUNCTION alpha { AC_SRC_OVER, 0, static_cast<BYTE>(std::lround(this->opacity * 255)), AC_SRC_ALPHA };
    UpdateLayeredWindow(
        this->popup, nullptr, &origin, &bounds.size, this->surface.GetDC(), &source, 0, &alpha, ULW_ALPHA);
    this->surface.ReleaseDC();
}

bool MiniPlayer::Translate(MSG& msg) {
    if (!this->open || GetAncestor(msg.hwnd, GA_ROOT) != this->popup) {
        return false;
    }
    if (msg.message == WM_KEYDOWN) {
        if (msg.wParam == VK_ESCAPE) {
            this->Dismiss();
            return true;
        }
        if (msg.wParam == VK_TAB) {
            const auto next = GetNextDlgTabItem(this->popup, GetFocus(), GetKeyState(VK_SHIFT) < 0);
            if (next) {
                this->keyboardNavigation = true;
                SetFocus(next);
            }
            return true;
        }
        if (msg.wParam == VK_RETURN && msg.hwnd != this->Slider()) {
            SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
            return true;
        }
    }
    return false;
}

LRESULT CALLBACK MiniPlayer::ChildInput(HWND child, UINT message, WPARAM w, LPARAM l, UINT_PTR index, DWORD_PTR data) {
    auto& self = *reinterpret_cast<MiniPlayer*>(data);
    auto& d = self.display;
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(child, ChildInput, index);
    }
    if (!self.open && message == WM_NCHITTEST) {
        return HTTRANSPARENT;
    }
    if (self.open) {
        bool repaint = true;

        /* tab navigation borrows the hover highlight. a click must not
        leave a highlight behind after the pointer moves away. */
        if (message == WM_SETFOCUS && self.keyboardNavigation) {
            d.hover = int(index);
        }
        else if (message == WM_LBUTTONDOWN ||
            (message == WM_MOUSEMOVE && (self.keyboardNavigation || d.hover != int(index))))
        {
            self.keyboardNavigation = false;
            TRACKMOUSEEVENT request { sizeof(request), TME_LEAVE, child, 0 };
            TrackMouseEvent(&request);
            d.hover = int(index);
            if (message == WM_LBUTTONDOWN) {
                d.pressed = int(index);
            }
        }
        else if (message == WM_MOUSELEAVE && !self.keyboardNavigation && d.hover == int(index)) {
            d.hover = -1;
        }
        else if (message == WM_KEYDOWN && w == VK_SPACE) {
            d.pressed = int(index);
        }
        else if (message == WM_CAPTURECHANGED || message == WM_LBUTTONUP || (message == WM_KEYUP && w == VK_SPACE)) {
            d.pressed = -1;
        }
        else {
            repaint = false;
        }
        if (repaint) {
            self.Present();
        }
    }
    return DefSubclassProc(child, message, w, l);
}

LRESULT CALLBACK MiniPlayer::Input(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        SetWindowLongPtrW(
            hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    }
    auto* self = reinterpret_cast<MiniPlayer*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        if (msg == WM_NCHITTEST) {
            return HTTRANSPARENT;
        }
        return DefWindowProcW(hwnd, msg, w, l);
    }
    switch (msg) {
        case WM_MOUSEMOVE:
            if (self->open && self->keyboardNavigation) {
                self->keyboardNavigation = false;
                self->display.hover = -1;
                self->Present();
            }
            break;
        case WM_ACTIVATE:
            if (LOWORD(w) == WA_INACTIVE && self->open) {
                POINT cursor {};
                GetCursorPos(&cursor);
                /* let the tray callback toggle the popup. dismissing it
                here would reopen it on the same button release. */
                if (!PtInRect(&self->anchor, cursor)) {
                    self->Dismiss();
                }
            }
            break;
        case WM_CLOSE:
            self->Dismiss();
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            self->Dismiss(true);
            return 0;
        case WM_NCHITTEST:
            return self->open ? HTCLIENT : HTTRANSPARENT;
        case WM_HSCROLL:
            if (self->open && reinterpret_cast<HWND>(l) == self->Slider()) {
                SendMessageW(self->main, WM_HSCROLL, w, l);
            }
            return 0;
        case WM_COMMAND:
            if (self->open && HIWORD(w) == BN_CLICKED && l) {
                PostMessageW(self->main, WM_COMMAND, LOWORD(w), 0);
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
