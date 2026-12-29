#pragma once
#include "mini-visual.h"
#include "shared/animation/animation.h"
#include <atlimage.h>
#include <functional>

class PlaybackPanel;

class MiniPlayer {
public:
    ~MiniPlayer();
    void Initialize(HWND main, PlaybackPanel& panel, std::function<void()> visibilityChanged);
    void Toggle(RECT anchor, bool keyboard, bool acrylic);
    void Dismiss(bool immediate = false);
    void Shutdown();
    void Update();
    void SetCover(CImage* image);
    bool Translate(MSG& msg);
    bool Visible() const { return this->open; }
    HWND Slider() const { return this->controls[mini::Seek]; }
    const mini::Cover& Artwork() const { return this->blend.Running() ? this->to : this->art; }

private:
    static LRESULT CALLBACK Input(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK ChildInput(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    bool Create();
    void Position(RECT anchor, bool acrylic);
    void PositionControls();
    void ShowBackdrop();
    void Animate(bool show);
    void FinishDismissal();
    void Present();
    void RefreshTips();

    HWND main = nullptr, popup = nullptr, backdrop = nullptr, tips = nullptr;
    HWND controls[mini::Count] {};
    PlaybackPanel* panel = nullptr;
    std::function<void()> visibilityChanged;
    mini::Layout layout;
    mini::Display display;
    mini::Cover art, from, to;
    wtl::Animation motion, blend;
    CImage surface;
    std::wstring metadata;
    RECT anchor {};
    double opacity = 0;
    bool open = false;
    bool keyboardNavigation = false;
};
