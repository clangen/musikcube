#pragma once
#include "shared/wtl-controls.h"
#include "shared/controls/tray-icon.h"
#include "shared/animation/animation.h"
#include <atluser.h>

COLORREF TaskbarInk();

class PlayerTray {
public:
    explicit PlayerTray(wtl::TrayIcon::Notify notify = Shell_NotifyIconW)
    : icon(notify) {}
    ~PlayerTray();
    void Initialize(HWND window);
    bool CloseToTray() const { return this->icon.Installed(); }
    bool SetEnabled(bool enabled);
    void RefreshIcon();
    RECT Bounds() const { return this->icon.Bounds(); }
    void Hide();
    void Restore();
    void Remove();

private:
    bool Install();
    void Fade(bool show);
    HWND owner = nullptr;
    CMenu menu;
    HICON mark = nullptr;
    wtl::TrayIcon icon;
    wtl::Animation fade;
    double opacity = 1;
};
