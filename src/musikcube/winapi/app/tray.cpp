#include "tray.h"
#include "app/settings/localization.h"
#include "resources/resources.h"
#include <musikcore/settings.hpp>
#include <gdiplus.h>
#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>
#include "app/tray-transition.h"

namespace api = musik::core::api;

COLORREF TaskbarInk() {
    HIGHCONTRASTW contrast { sizeof(contrast) };
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON))
    {
        return GetSysColor(COLOR_WINDOWTEXT);
    }
    DWORD light = 0, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)",
        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light ? RGB(18, 18, 18) : RGB(255, 255, 255);
}

namespace {
    constexpr auto CloseKey = "WtlCloseToTray";

    HICON TrayMark(UINT dpi) {
        using namespace Gdiplus;
        constexpr float glyphCenter = 7, inkExtent = 11;
        const int side = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
        Bitmap image(side, side, PixelFormat32bppPARGB);
        {
            Graphics g(&image);
            g.Clear(Color::Transparent);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            /* the 14-unit prompt and note, with less padding for small taskbars. */
            g.TranslateTransform(side / 2.f, side / 2.f);
            g.ScaleTransform(side / inkExtent, side / inkExtent);
            g.TranslateTransform(-glyphCenter, -glyphCenter);

            Color color;
            color.SetFromCOLORREF(TaskbarInk());
            SolidBrush ink(color);
            const PointF prompt[] { { 2, 4.5f }, { 5.5f, 6.5f }, { 5.5f, 7.5f }, { 2, 9.5f }, { 2, 8 }, { 4, 7 },
                { 2, 6 } };
            g.FillPolygon(&ink, prompt, std::size(prompt));

            GraphicsPath note;
            note.AddLine(7.f, 4.f, 12.f, 2.5f);
            note.AddBezier(12.f, 8.f, 12.f, 9.4f, 9.f, 9.6f, 9.f, 8.2f);
            note.AddBezier(9.f, 8.2f, 9.f, 7.4f, 9.667f, 7.f, 11.f, 7.f);
            note.AddLine(11.f, 4.5f, 8.f, 5.3f);
            note.AddBezier(8.f, 10.f, 8.f, 11.5f, 5.f, 11.6f, 5.f, 10.2f);
            note.AddBezier(5.f, 10.2f, 5.f, 9.4f, 5.667f, 9.f, 7.f, 9.f);
            note.CloseFigure();
            g.FillPath(&ink, &note);
        }
        HICON result = nullptr;
        image.GetHICON(&result);
        return result;
    }
}

PlayerTray::~PlayerTray() {
    this->Remove();
}

void PlayerTray::Initialize(HWND window) {
    this->owner = window;
    try {
        if (api::Settings(MC_SETTINGS_APPLICATION).GetBool(CloseKey) && !this->Install()) {
            PostMessageW(window, WM_COMMAND, IDM_TRAY_RESTORE, 0);
        }
    }
    catch (const api::Error&) {
        /* leave the full player accessible without a settings store. */
    }
}

bool PlayerTray::Install() {
    if (this->CloseToTray()) {
        return true;
    }
    if (!this->menu.IsMenu()) {
        if (!this->menu.CreatePopupMenu() ||
            !this->menu.AppendMenu(MF_STRING, IDM_TRAY_RESTORE, Localize(L"show_musikcube").c_str()) ||
            !this->menu.AppendMenu(MF_SEPARATOR) ||
            !this->menu.AppendMenu(MF_STRING, IDM_EXIT, Localize(L"quit").c_str()))
        {
            if (this->menu.IsMenu()) {
                this->menu.DestroyMenu();
            }
            return false;
        }
    }
    this->RefreshIcon();
    if (!this->icon.Show(this->owner, this->mark, L"musikcube",
            { IDM_TRAY_TOGGLE, IDM_TRAY_RESTORE, IDM_TRAY_DISMISS, IDM_TRAY_REFRESH }, this->menu))
    {
        return false;
    }
    this->RefreshIcon();
    return true;
}

void PlayerTray::RefreshIcon() {
    UINT dpi = GetDpiForWindow(this->owner);
    if (this->icon.Installed()) {
        const auto bounds = this->Bounds();
        UINT x, y;
        if (SUCCEEDED(GetDpiForMonitor(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &x, &y)))
        {
            dpi = x;
        }
    }
    if (auto next = TrayMark(dpi)) {
        if (!this->icon.Installed() || this->icon.SetIcon(next)) {
            std::swap(this->mark, next);
        }
        if (next) {
            DestroyIcon(next);
        }
    }
}

bool PlayerTray::SetEnabled(bool enabled) {
    if (enabled) {
        if (!this->Install()) {
            return false;
        }
    }
    else {
        this->Restore();
        this->icon.Remove();
    }
    try {
        api::Settings settings(MC_SETTINGS_APPLICATION);
        settings.SetBool(CloseKey, enabled);
        return settings.Save() == MC_OK;
    }
    catch (const api::Error&) {
        return false;
    }
}

void PlayerTray::Remove() {
    this->fade.Stop();
    this->icon.Remove();
    if (this->mark) {
        DestroyIcon(this->mark);
        this->mark = nullptr;
    }
}

void PlayerTray::Hide() {
    if (this->CloseToTray()) {
        ShowOwnedPopups(this->owner, FALSE);
        this->Fade(false);
    }
}

void PlayerTray::Restore() {
    if (!IsWindowVisible(this->owner) || this->fade.Running()) {
        this->Fade(true);
    }
    if (IsIconic(this->owner)) {
        ShowWindow(this->owner, SW_RESTORE);
    }
    ShowOwnedPopups(this->owner, TRUE);

    SetForegroundWindow(this->owner);
}

void PlayerTray::Fade(bool show) {
    const auto window = this->owner;
    const tray::Transition transition { show, this->opacity };
    /* keep the frame layered only during the fade. removing the style
    afterwards lets DWM resume normal acrylic composition. */
    const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    SetWindowLongPtrW(window, GWL_EXSTYLE, style | WS_EX_LAYERED);
    this->fade.Start(window, transition.Duration(), wtl::Easing::Linear, [this, window, transition, show](double t) {
        this->opacity = transition.Opacity(t);
        SetLayeredWindowAttributes(window, 0, static_cast<BYTE>(std::lround(this->opacity * 255)), LWA_ALPHA);
        if (t == 1) {
            if (!show) {
                ShowWindow(window, SW_HIDE);
            }
            SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) & ~WS_EX_LAYERED);
            RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
        }
    });
    if (show) {
        ShowWindow(window, SW_SHOWNA);
    }
}
