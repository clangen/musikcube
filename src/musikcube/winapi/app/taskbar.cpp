#include "app/main-window.h"

LRESULT MainWindow::OnTaskbarCreated(UINT, WPARAM, LPARAM, BOOL&) {
    this->taskbar.Release();
    if (SUCCEEDED(this->taskbar.CoCreateInstance(CLSID_TaskbarList)) && SUCCEEDED(this->taskbar->HrInit())) {
        this->UpdateTaskbar(true);
    }
    else {
        this->taskbar.Release();
    }
    return 0;
}

void MainWindow::UpdateTaskbar(bool install) {
    if (!this->taskbar) {
        return;
    }

    /* Explorer sends THBN_CLICKED through the existing command handlers. */
    const bool playing = this->transport.isPlaying;
    const WORD commands[] { Previous, PlayPause, Next };
    const wchar_t* labels[] { L"previous", playing ? L"pause" : L"play", L"next" };
    const mini::Control controls[] { mini::Previous, mini::Play, mini::Next };
    const auto ink = TaskbarInk();
    THUMBBUTTON buttons[std::size(commands)] {};
    const int size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForWindow(this->m_hWnd));

    for (size_t i = 0; i < std::size(buttons); ++i) {
        auto& button = buttons[i];
        button.dwMask = THB_ICON | THB_TOOLTIP | THB_FLAGS;
        button.iId = commands[i];
        button.hIcon = mini::TransportIcon(controls[i], playing, ink, size);
        button.dwFlags = this->transport.available ? THBF_ENABLED : THBF_DISABLED;
        wcsncpy_s(button.szTip, Localize(labels[i]).c_str(), _TRUNCATE);
    }

    /* restoring a hidden window can bring back an existing toolbar. */
    if (!install || FAILED(this->taskbar->ThumbBarAddButtons(this->m_hWnd, std::size(buttons), buttons))) {
        this->taskbar->ThumbBarUpdateButtons(this->m_hWnd, std::size(buttons), buttons);
    }

    /* Explorer copies the icons during the toolbar call. */
    for (auto& button : buttons) {
        if (button.hIcon) {
            DestroyIcon(button.hIcon);
        }
    }
    DwmInvalidateIconicBitmaps(this->m_hWnd);
}

LRESULT MainWindow::OnThumbnail(UINT, WPARAM, LPARAM l, BOOL&) {
    /* Explorer supplies maximum pixel dimensions for the current taskbar. */
    const int width = HIWORD(l), height = LOWORD(l);
    CImage bitmap;
    if (width > 0 && height > 0 && bitmap.Create(width, -height, 32, CImage::createAlphaChannel)) {
        {
            Gdiplus::Bitmap image(
                width, height, bitmap.GetPitch(), PixelFormat32bppPARGB, static_cast<BYTE*>(bitmap.GetBits()));
            mini::Display display;
            display.title = this->transport.Title();
            display.artist = this->transport.Artist();
            display.album = this->transport.Album();
            const auto& levels = this->transport.miniSpectrum.Levels();
            mini::PaintThumbnail(image, display, this->mini.Artwork(), levels);
        }
        if (SUCCEEDED(DwmSetIconicThumbnail(this->m_hWnd, bitmap, 0)) && this->transport.isPlaying &&
            this->IsWindowVisible())
        {
            const bool starting = this->thumbnail == Thumbnail::Idle;
            this->thumbnail = Thumbnail::Ready;
            if (starting) {
                this->SyncMeters();
            }
        }
    }
    return 0;
}
