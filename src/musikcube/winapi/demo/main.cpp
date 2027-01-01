#include "wtl-controls.h"
#include "layout-example.h"
#include "player-example.h"
#include "animation/animation.h"
#include "controls/icon-button.h"
#include "controls/label.h"
#include "controls/list-box.h"
#include "controls/list-view.h"
#include "controls/list-view-model.h"
#include "controls/slider.h"
#include "controls/tab-strip.h"
#include "controls/tray-icon.h"
#include "drawing/frame.h"
#include "drawing/panel.h"
#include "layout/child-layout.h"
#include "layout/docking.h"
#include "layout/floating-pane.h"
#include "layout/linear-layout.h"
#include "layout/window-placement.h"
#include "theme/theme.h"
#include <atlgdi.h>
#include <atluser.h>
#include <gdiplus.h>
#include <windowsx.h>

CAppModule _Module;

/* the table and `Play()` use the same easing functions, so the previews always
describe the motion that will run. the list stores the selection. */
class PresetModel : public wtl::ListViewModel {
public:
    PresetModel()
    : ListViewModel({ 2 }) {}

    int Count() const override { return _countof(presets); }
    wtl::Easing Curve(int row) const { return presets[row].curve; }

    std::wstring Text(int row, int column) const override {
        if (column == 0) {
            return presets[row].name;
        }
        return column == 1 ? presets[row].description : L"";
    }

private:
    struct Preset {
        const wchar_t* name;
        const wchar_t* description;
        wtl::Easing curve;
    };
    void DrawCell(const Row& row, int, RECT bounds) const override {
        const auto& colors = wtl::Theme::Current();
        const int height = bounds.bottom - bounds.top;
        InflateRect(&bounds, -height / 2, -height / 5);
        if (IsRectEmpty(&bounds)) {
            return;
        }
        constexpr int steps = 40;
        Gdiplus::PointF points[steps + 1];
        for (int i = 0; i <= steps; ++i) {
            const auto value = wtl::Animation::Progress(i, steps, Curve(row.index));
            points[i] = { bounds.left + (bounds.right - bounds.left) * i / float(steps),
                float(bounds.bottom - (bounds.bottom - bounds.top) * value) };
        }
        Gdiplus::Graphics graphics(row.dc);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Gdiplus::Color ink;
        ink.SetFromCOLORREF(row.selected ? colors.foreground : colors.accent);
        Gdiplus::Pen stroke(ink, std::max(1.5f, height / 12.f));
        graphics.DrawLines(&stroke, points, steps + 1);
    }

    static constexpr Preset presets[] {
        { L"Linear", L"Constant speed", wtl::Easing::Linear },
        { L"Smooth", L"Gentle start and finish", wtl::Easing::Smooth },
        { L"Ease out", L"Slows near the end", wtl::Easing::EaseOut },
    };
};

class Demo : public CWindowImpl<Demo> {
public:
    DECLARE_WND_CLASS_EX(L"WtlControlsDemo", CS_DBLCLKS, -1)

    void Show(int command) { this->frame.Show(command); }
    bool CancelDrag() { return this->player.CancelDrag() || this->example.CancelDrag() || this->docking.Cancel(); }

private:
    enum ControlId {
        Speed = 101,
        Presets,
        Position,
        Replay,
        Acrylic,
        Help,
        HideToTray,
        RestoreDemo,
        ExitDemo,
        ShowLayout,
        ShowPlayer
    };

    enum class Pane { Speed, Presets };
    using Tree = wtl::DockTree<Pane, Pane::Presets, 2>;
    enum WindowMessage { Moving = WM_APP + 1, Moved, ClosePane };
    enum class Handle { Tabs, Motion, Speed, None };

    int Scale(int value) const { return wtl::DisplayScale::For(this->m_hWnd).Pixels(value); }

    void ApplyTheme(int index) {
        using namespace wtl::Theme;
        const Mode modes[] { Mode::Dark, Mode::Light, Mode::System };
        SetMode(modes[index]);
        this->themes.SetItems({ { L"Dark" }, { L"Light" }, { L"System" } }, index);
        ApplyCaption(this->m_hWnd);
        ApplyNativeControls(this->m_hWnd);
        if (this->floating.window) {
            ApplyCaption(this->floating.window);
            ApplyNativeControls(this->floating.window);
            ::RedrawWindow(this->floating.window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
        this->table.ApplyTheme(this->presets);
        this->example.RefreshTheme();
        UpdateBackdrop();
    }

    void UpdateBackdrop() {
        this->frame.SetAcrylic(this->useAcrylic);
        this->player.RefreshTheme(this->frame.AcrylicActive());
        this->acrylic.SetWindowText(this->frame.AcrylicActive() ? L"Acrylic on" : L"Acrylic off");
        this->acrylic.EnableWindow(this->frame.AcrylicAvailable());
    }

    void SetMetrics() {
        CFont next;
        next.CreateFontW(-Scale(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        for (HWND child = ::GetWindow(this->m_hWnd, GW_CHILD); child; child = ::GetWindow(child, GW_HWNDNEXT)) {
            CWindow(child).SetFont(next, FALSE);
        }
        if (this->floating.window) {
            this->speed.SetFont(next, FALSE);
        }
        if (this->font) {
            this->font.DeleteObject();
        }
        this->font.Attach(next.Detach());
        this->speed.SetItemHeight(0, Scale(34));
        this->tabs.SetItemSize(Scale(70), Scale(30));
        this->themes.SetMetrics(100, Scale(33));
    }

    LRESULT CreateControls(UINT, WPARAM, LPARAM, BOOL&) {
        const auto paintTabs = [this](HDC dc, RECT) {
            const RECT bounds = TabBar().Bounds(!this->tabsBottom);
            wtl::PaintPanel(this->m_hWnd, dc, bounds, [&](HDC buffer) {
                this->themes.PaintBackground(buffer, bounds);
            });
        };
        if (!this->frame.Attach(this->m_hWnd, paintTabs)) {
            return -1;
        }
        this->tree.Move(Pane::Speed, Pane::Presets, wtl::DockEdge::Left, { 140, 0 });
        constexpr DWORD child = WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS;
        constexpr DWORD input = child | WS_TABSTOP;
        this->tabs.Create(this->m_hWnd, rcDefault, nullptr, input | TCS_FIXEDWIDTH | WS_CLIPCHILDREN);
        this->themes.Attach(this->tabs, {},
            [this](int index) {
                ApplyTheme(index);
            },
            {}, {});
        this->layoutButton.Create(this->m_hWnd, rcDefault, L"Layout...", input | BS_PUSHBUTTON, 0, ShowLayout);
        wtl::Frame::Opaque(this->layoutButton);
        this->playerButton.Create(this->m_hWnd, rcDefault, L"Player...", input | BS_PUSHBUTTON, 0, ShowPlayer);
        wtl::Frame::Opaque(this->playerButton);
        this->acrylic.Create(this->m_hWnd, rcDefault, L"Acrylic", input | BS_PUSHBUTTON, 0, Acrylic);
        wtl::Frame::Opaque(this->acrylic);
        this->help.Create(this->m_hWnd, rcDefault, L"Help", input | BS_OWNERDRAW | BS_ICON, 0, Help);
        this->help.SetIcon(LoadIcon(nullptr, IDI_INFORMATION));
        wtl::IconButton::Attach(this->help, wtl::IconButton::Surface::TabStrip);

        this->caption.Create(this->m_hWnd, rcDefault, L"\u22ee  Speed", child | SS_CENTERIMAGE);
        wtl::Label::Attach(this->caption);
        this->speed.Create(this->m_hWnd, rcDefault, nullptr,
            input | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS, 0, Speed);
        wtl::ListBox::Attach(this->speed);
        for (auto name : { L"Slow", L"Normal", L"Fast" }) {
            this->speed.AddString(name);
        }
        this->speed.SetCurSel(1);

        this->presets.Create(this->m_hWnd, rcDefault, nullptr,
            input | LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL | LVS_SHOWSELALWAYS, 0, Presets);
        this->presets.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT);
        this->presets.InsertColumn(0, L"Animation", LVCFMT_LEFT, Scale(106));
        this->presets.InsertColumn(1, L"Motion", LVCFMT_LEFT, Scale(280));
        this->presets.InsertColumn(2, L"Curve", LVCFMT_LEFT, Scale(112));
        this->table.Attach(this->presets);
        this->table.FillColumn(1);
        if (!this->model.Refresh(this->presets)) {
            return -1;
        }
        this->presets.SetItemState(1, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);

        this->hint.Create(this->m_hWnd, rcDefault,
            L"Drag Speed to dock or float it. Drag here or beside the tabs to switch edges.", child | SS_CENTERIMAGE);
        this->percent.Create(this->m_hWnd, rcDefault, L"0%", child | SS_CENTERIMAGE | SS_RIGHT);
        wtl::Label::Attach(this->hint);
        wtl::Label::Attach(this->percent);
        this->slider.Create(this->m_hWnd, rcDefault, nullptr, input | TBS_NOTICKS, 0, Position);
        this->slider.SetRange(0, 100);
        wtl::Slider::Attach(this->slider);
        this->replay.Create(this->m_hWnd, rcDefault, L"Replay", input | BS_PUSHBUTTON, 0, Replay);
        wtl::Frame::Opaque(this->replay);
        this->hide.Create(this->m_hWnd, rcDefault, L"Hide to tray", input | BS_PUSHBUTTON, 0, HideToTray);
        wtl::Frame::Opaque(this->hide);
        this->trayMenu.CreatePopupMenu();
        this->trayMenu.AppendMenu(MF_STRING, RestoreDemo, L"&Restore motion demo");
        this->trayMenu.AppendMenu(MF_STRING, ExitDemo, L"&Exit");
        SetMetrics();
        ApplyTheme(0);
        return 0;
    }

    wtl::DockBar TabBar() {
        RECT client {};
        GetClientRect(&client);
        return { client, Scale(38) };
    }

    wtl::DockBar MotionBar() { return { TabBar().Remaining(!this->tabsBottom), Scale(78) }; }

    void ArrangePanes(Tree& panes) {
        const auto area = MotionBar().Remaining(this->controlsTop);
        const auto dpi = wtl::DisplayScale::For(this->m_hWnd);
        RECT body { dpi.Logical(area.left), dpi.Logical(area.top), dpi.Logical(area.right), dpi.Logical(area.bottom) };
        InflateRect(&body, -12, -12);
        panes.Arrange(body, {}, { 110, 76 });
    }

    void Layout() {
        if (!this->replay.IsWindow()) {
            return;
        }
        const auto strip = TabBar().Bounds(!this->tabsBottom);
        const auto bounds = MotionBar().Bounds(this->controlsTop);
        const int y = bounds.top, gap = Scale(12);
        wtl::ChildLayout layout(this->m_hWnd);
        using Box = wtl::LinearLayout;
        RECT tabArea {};
        const auto center = Box::Alignment::Center;
        auto toolbar = Box::Row(Scale(8),
            {
                Box::Region(tabArea).Flex(),
                Box::Text(this->layoutButton).Padding(Scale(10), 0).Height(Scale(24)).Align(center),
                Box::Text(this->playerButton).Padding(Scale(10), 0).Height(Scale(24)).Align(center),
                Box::Control(this->acrylic).Width(Scale(90)).Height(Scale(24)).Align(center),
                Box::Control(this->help).Width(Scale(26)).Height(Scale(26)).Align(center),
            });
        toolbar.Arrange(layout, { 0, strip.top, strip.right - gap, strip.bottom });
        this->themes.Arrange(layout, nullptr, tabArea, this->tabsBottom);

        ArrangePanes(this->tree);
        const auto side = this->tree.Bounds(Pane::Speed);
        const auto main = this->tree.Bounds(Pane::Presets);
        layout.Place(this->caption, Scale(side.left), Scale(side.top), Scale(side.right) - Scale(side.left), Scale(32),
            this->floating.window ? wtl::Visibility::Gone : wtl::Visibility::Visible);
        layout.Place(this->speed, Scale(side.left), Scale(side.top + 32), Scale(side.right) - Scale(side.left),
            Scale(side.bottom) - Scale(side.top + 32));
        layout.Place(this->presets, Scale(main.left), Scale(main.top), Scale(main.right) - Scale(main.left),
            Scale(main.bottom) - Scale(main.top));
        layout.Place(this->hint, gap, y, bounds.right - 2 * gap, Scale(28));
        auto playback = Box::Row(gap,
            {
                Box::Text(this->replay).Padding(Scale(18), 0),
                Box::Control(this->slider).Flex(),
                Box::Control(this->percent).Width(Scale(48)),
                Box::Text(this->hide).Padding(Scale(14), 0),
            });
        playback.Arrange(layout, { gap, y + Scale(33), bounds.right - gap, y + Scale(64) });
        layout.Apply();
    }

    void Readout() { this->percent.SetWindowText((std::to_wstring(this->slider.GetPos()) + L"%").c_str()); }

    LRESULT Play(WORD, WORD, HWND, BOOL&) {
        const UINT duration[] { 3000, 1200, 400 };
        int row = this->presets.GetNextItem(-1, LVNI_SELECTED);
        if (row >= 0 && this->speed.GetCurSel() >= 0) {
            this->animation.Start(
                this->slider, duration[this->speed.GetCurSel()], this->model.Curve(row), [this](double progress) {
                    this->slider.SetPos(static_cast<int>(progress * 100));
                    Readout();
                });
        }
        return 0;
    }

    LRESULT Draw(UINT, WPARAM, LPARAM l, BOOL&) {
        const auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(l);
        if (item.hwndItem == this->help) {
            wtl::IconButton::Draw(item, Scale(16));
        }
        else if (item.hwndItem == this->speed && item.itemID != UINT(-1)) {
            const auto& colors = wtl::Theme::Current();
            const bool selected = item.itemState & ODS_SELECTED;
            RECT r = item.rcItem;
            if (selected) {
                SetDCBrushColor(item.hDC, colors.selection);
                FillRect(item.hDC, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            }
            else {
                wtl::FillPanel(this->speed, item.hDC, r, colors.background);
            }
            SetBkMode(item.hDC, TRANSPARENT);
            SetTextColor(item.hDC, selected ? colors.selectionText : colors.foreground);
            wchar_t text[32] {};
            this->speed.GetText(item.itemID, text);
            r.left += Scale(12);
            wtl::DrawPanelText(this->speed, item.hDC, text, -1, r, DT_VCENTER | DT_SINGLELINE);
        }
        return TRUE;
    }


    Handle HandleAt(POINT p) {
        const auto tabsArea = TabBar().Bounds(!this->tabsBottom);
        const auto motionArea = MotionBar().Bounds(this->controlsTop);
        if (PtInRect(&tabsArea, p)) {
            return Handle::Tabs;
        }
        if (PtInRect(&motionArea, p)) {
            return Handle::Motion;
        }
        if (this->floating.window) {
            return Handle::None;
        }
        RECT heading {};
        this->caption.GetWindowRect(&heading);
        ClientToScreen(&p);
        return PtInRect(&heading, p) ? Handle::Speed : Handle::None;
    }

    LRESULT Cursor(UINT, WPARAM child, LPARAM, BOOL& handled) {
        POINT p {};
        GetCursorPos(&p);
        ScreenToClient(&p);
        if (HWND(child) == this->m_hWnd) {
            if (wtl::Docking::SplitterCursor(this->m_hWnd, p, this->tree)) {
                return TRUE;
            }
        }
        handled = FALSE;
        return 0;
    }

    void FloatSpeed(POINT point) {
        this->floating.movingMessage = Moving;
        this->floating.movedMessage = Moved;
        this->floating.closeMessage = ClosePane;
        this->floating.font = [this]() -> HFONT {
            return this->font;
        };
        if (this->floating.Create(this->m_hWnd, point, L"Speed", { this->speed })) {
            this->tree.Remove(Pane::Speed);
            Layout();
            this->floating.RefreshLayout();
            this->floating.frame.Show(SW_SHOWNOACTIVATE);
        }
    }

    wtl::Docking::Preview SpeedPreview() {
        const auto r = this->tree.Bounds(Pane::Speed);
        const SIZE size =
            this->floating.window ? this->floating.ContentSize() : SIZE { r.right - r.left, r.bottom - r.top };
        return wtl::Docking::Pane(
            L"Speed", this->tree, Pane::Speed, size,
            [this](Tree& next) {
                ArrangePanes(next);
            },
            [this](Tree next) {
                if (this->floating.window) {
                    this->floating.Detach();
                }
                this->tree = std::move(next);
                Layout();
            });
    }

    LRESULT FloatingMessage(UINT message, WPARAM, LPARAM l, BOOL&) {
        if (!this->floating.window) {
            return 0;
        }
        if (message == Moving) {
            this->docking.TrackFloating(this->m_hWnd, { GET_X_LPARAM(l), GET_Y_LPARAM(l) }, SpeedPreview());
        }
        else if (message == Moved) {
            this->docking.FinishFloating();
        }
        else {
            this->docking.Cancel();
            this->tree.Move(Pane::Speed, Pane::Presets, wtl::DockEdge::Left, this->floating.ContentSize());
            this->floating.Detach();
            Layout();
        }
        return 0;
    }

    LRESULT Drag(UINT, WPARAM, LPARAM l, BOOL&) {
        const POINT p { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        switch (HandleAt(p)) {
            case Handle::Tabs:
                this->docking.Begin(this->m_hWnd, p, wtl::Docking::Bar(L"Themes", TabBar(), [this](bool top) {
                    this->tabsBottom = !top;
                    Layout();
                }));
                break;
            case Handle::Motion:
                this->docking.Begin(this->m_hWnd, p, wtl::Docking::Bar(L"Animation", MotionBar(), [this](bool top) {
                    this->controlsTop = top;
                    Layout();
                }));
                break;
            case Handle::Speed:
                this->docking.Begin(this->m_hWnd, p, SpeedPreview(), [this](POINT outside) {
                    FloatSpeed(outside);
                });
                break;
            case Handle::None:
                this->docking.BeginResize(this->m_hWnd, p, this->tree, [this] {
                    Layout();
                });
                break;
        }
        return 0;
    }

    LRESULT Toggle(WORD, WORD, HWND, BOOL&) {
        this->useAcrylic = !this->useAcrylic;
        UpdateBackdrop();
        return 0;
    }

    LRESULT OnTray(WORD, WORD id, HWND, BOOL&) {
        if (id == HideToTray) {
            if (this->tray.Show(this->m_hWnd, LoadIcon(nullptr, IDI_APPLICATION), L"WTL motion demo", { RestoreDemo },
                    this->trayMenu))
            {
                ::ShowOwnedPopups(this->m_hWnd, FALSE);
                ShowWindow(SW_HIDE);
            }
            else {
                MessageBox(L"Windows could not add the notification icon.", L"Motion demo", MB_ICONWARNING);
            }
        }
        else if (id == RestoreDemo) {
            this->tray.Remove();
            ShowWindow(SW_SHOW);
            ::ShowOwnedPopups(this->m_hWnd, TRUE);
            ::SetForegroundWindow(this->m_hWnd);
        }
        else {
            PostMessage(WM_CLOSE);
        }
        return 0;
    }

    LRESULT OnPresets(int, LPNMHDR notification, BOOL& handled) { return this->model.Notify(*notification, handled); }

    LRESULT OpenLayout(WORD, WORD id, HWND, BOOL&) {
        if (id == ShowPlayer) {
            this->player.Open(this->m_hWnd, this->frame.AcrylicActive());
        }
        else {
            this->example.Open(this->m_hWnd);
        }
        return 0;
    }

    LRESULT ShowHelp(WORD, WORD, HWND, BOOL&) {
        MessageBox(
            L"Choose a speed and an animation, then press Replay.\n\n"
            L"Open Layout to see how nested rows and columns resize.\n\n"
            L"Open Player to try a music library with sample data and silent controls.\n\n"
            L"Drag Speed to an edge of the table. Drag the divider to resize it.\n"
            L"Drag Speed outside the window to float it. Drag its title back to dock it.\n"
            L"Drag the empty part of the tab strip or the Replay bar to the top or bottom.\n"
            L"Press Esc to cancel a drop.\n\n"
            L"Hide to tray puts the demo in the notification area. Click its icon to restore it "
            L"or right-click for Restore and Exit.",
            L"Motion demo", MB_OK);
        return 0;
    }

    LRESULT DrawPosition(int, LPNMHDR header, BOOL&) {
        return wtl::Slider::Draw(*reinterpret_cast<NMCUSTOMDRAW*>(header));
    }

    LRESULT OnWindow(UINT message, WPARAM, LPARAM value, BOOL&) {
        switch (message) {
            case WM_HSCROLL:
                if (reinterpret_cast<HWND>(value) == this->slider) {
                    this->animation.Stop();
                    Readout();
                }
                break;
            case WM_SIZE:
                Layout();
                break;
            case WM_GETMINMAXINFO:
                reinterpret_cast<MINMAXINFO*>(value)->ptMinTrackSize = { Scale(540), Scale(340) };
                break;
            case WM_DPICHANGED:
                SetMetrics();
                wtl::ApplyDpiBounds(this->m_hWnd, value);
                break;
            case WM_DESTROY:
                PostQuitMessage(0);
                break;
        }
        return 0;
    }

    wtl::Frame frame;
    LayoutExample example;
    PlayerExample player;
    wtl::TabStrip themes;
    wtl::ListView table;
    PresetModel model;
    CMenu trayMenu;
    wtl::TrayIcon tray;
    Tree tree;
    wtl::Docking docking;
    wtl::FloatingPane floating;
    wtl::Animation animation;
    CTabCtrl tabs;
    CListBox speed;
    CListViewCtrl presets;
    CTrackBarCtrl slider;
    CButton replay;
    CButton acrylic;
    CButton help;
    CButton hide;
    CButton layoutButton;
    CButton playerButton;
    CStatic hint;
    CStatic percent;
    CStatic caption;
    CFont font;
    bool tabsBottom = false;
    bool controlsTop = false;
    bool useAcrylic = true;

    // clang-format off
    BEGIN_MSG_MAP(Demo)
        MESSAGE_HANDLER(WM_CREATE, CreateControls)
        MESSAGE_HANDLER(Moving, FloatingMessage)
        MESSAGE_HANDLER(Moved, FloatingMessage)
        MESSAGE_HANDLER(ClosePane, FloatingMessage)
        MESSAGE_HANDLER(WM_DRAWITEM, Draw)
        MESSAGE_HANDLER(WM_LBUTTONDOWN, Drag)
        MESSAGE_HANDLER(WM_SETCURSOR, Cursor)
        COMMAND_ID_HANDLER(Replay, Play)
        COMMAND_HANDLER(Speed, LBN_SELCHANGE, Play)
        COMMAND_ID_HANDLER(Acrylic, Toggle)
        COMMAND_ID_HANDLER(Help, ShowHelp)
        COMMAND_ID_HANDLER(ShowLayout, OpenLayout)
        COMMAND_ID_HANDLER(ShowPlayer, OpenLayout)
        COMMAND_ID_HANDLER(HideToTray, OnTray)
        COMMAND_ID_HANDLER(RestoreDemo, OnTray)
        COMMAND_ID_HANDLER(ExitDemo, OnTray)
        NOTIFY_ID_HANDLER(Presets, OnPresets)
        NOTIFY_HANDLER(Position, NM_CUSTOMDRAW, DrawPosition)
        MESSAGE_HANDLER(WM_HSCROLL, OnWindow)
        MESSAGE_HANDLER(WM_SIZE, OnWindow)
        MESSAGE_HANDLER(WM_GETMINMAXINFO, OnWindow)
        MESSAGE_HANDLER(WM_DPICHANGED, OnWindow)
        MESSAGE_HANDLER(WM_DESTROY, OnWindow)
    END_MSG_MAP()
    // clang-format on
};

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &input, nullptr);
    INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_WIN95_CLASSES };
    InitCommonControlsEx(&controls);
    _Module.Init(nullptr, instance);
    wtl::Theme::Initialize(wtl::Theme::Mode::Dark);
    Demo demo;
    if (!demo.Create(nullptr, CWindow::rcDefault, L"WTL motion demo", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN)) {
        return 1;
    }
    wtl::SizeInitialWindow(demo, { 680, 356 });
    wtl::CenterWindowInWorkArea(demo);
    demo.Show(show);
    MSG msg {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE && demo.CancelDrag()) {
            continue;
        }
        HWND host = GetAncestor(msg.hwnd, GA_ROOT);
        if (!host || !IsDialogMessageW(host, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    _Module.Term();
    Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    return 0;
}
