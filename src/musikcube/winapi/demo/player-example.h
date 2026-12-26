#pragma once

#include "wtl-controls.h"
#include "controls/label.h"
#include "controls/list-view.h"
#include "controls/slider.h"
#include "drawing/frame.h"
#include "layout/dock-splitters.h"
#include "layout/linear-layout.h"
#include "layout/window-placement.h"
#include "sample-library.h"
#include <atlgdi.h>
#include <windowsx.h>

class PlayerExample : public CWindowImpl<PlayerExample> {
public:
    DECLARE_WND_CLASS_EX(L"WtlPlayerExample", 0, -1)

    void Open(HWND owner, bool acrylic) {
        if (IsWindow()) {
            ShowWindow(IsIconic() ? SW_RESTORE : SW_SHOW);
            SetForegroundWindow(this->m_hWnd);
            return;
        }

        if (Create(owner, rcDefault, L"Player layout  \u2014  silent preview", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN)) {
            wtl::SizeInitialWindow(this->m_hWnd, { 960, 590 });
            wtl::CenterWindowInWorkArea(this->m_hWnd, owner);
            RefreshTheme(acrylic);
            this->frame.Show(SW_SHOW);
        }
    }

    bool CancelDrag() { return this->docking.Cancel(); }

    void RefreshTheme(bool acrylic) {
        if (!IsWindow()) {
            return;
        }

        wtl::Theme::ApplyCaption(this->m_hWnd);
        wtl::Theme::ApplyNativeControls(this->m_hWnd);
        for (const auto& list : this->lists) {
            wtl::ListView::ApplyTheme(list.window);
        }
        this->frame.SetAcrylic(acrylic);
        RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }

private:
    using Box = wtl::LinearLayout;
    using Track = SampleLibrary::Track;

    enum Pane { Sources, Genres, Artists, Albums, Tracks, PaneCount };
    enum ControlId {
        Search = 201,
        Reset,
        Flip,
        Seek,
        Volume,
        FirstPane,
        ResetLayout = FirstPane + PaneCount,
        FirstAction = 220
    };
    enum Action { Previous, Play, Stop, Next, Back, Forward, Mute, Favorite, ActionCount };
    enum TimerId { Preview = 1 };

    /* the track list stays in the tree as a permanent drop target.
    these ratios only describe the initial layout. */
    class Tree : public wtl::DockTree<Pane, Tracks, PaneCount> {
    public:
        Tree() {
            auto categories =
                Split(true, RatioScale / 3, Leaf(Genres), Split(true, EqualShare, Leaf(Artists), Leaf(Albums)));
            auto content = Split(false, 36 * RatioScale / 100, std::move(categories), Leaf(Tracks));
            this->root = Split(true, RatioScale / 5, Leaf(Sources), std::move(content));
        }
    };

    struct List {
        CStatic caption;
        const wchar_t* name = nullptr;
        CListViewCtrl window;
        wtl::ListView view;
    };

    static constexpr DWORD Input = WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS;
    static constexpr int Inset = 10;
    static constexpr int SearchLimit = 160;

    int Scale(int value) const { return wtl::DisplayScale::For(this->m_hWnd).Pixels(value); }

    Box ButtonRow(Action first) {
        std::vector<Box> buttons;
        for (int i = first; i < first + 4; ++i) {
            buttons.push_back(Box::Control(this->buttons[i]).Flex());
        }
        return Box::Row(Scale(3), std::move(buttons));
    }

    Box Transport() {
        const int gap = Scale(6);
        auto grid = Box::Column(Scale(3), { ButtonRow(Previous).Flex(), ButtonRow(Back).Flex() });
        grid.Width(Scale(188));

        auto details = Box::Column(0,
            {
                Box::Control(this->title).Flex(),
                Box::Control(this->credits).Flex(),
            });

        auto information = Box::Row(gap,
            {
                details.Flex(),
                Box::Text(this->volumeLabel),
                Box::Control(this->volume).Width(Scale(96)).Height(Scale(22)).Align(Box::Alignment::Center),
                Box::Control(this->percent).Width(Scale(43)),
            });

        auto timeline = Box::Row(gap,
            {
                Box::Control(this->elapsed).Width(Scale(42)),
                Box::Control(this->seek).Flex(),
                Box::Control(this->duration).Width(Scale(42)),
            });

        auto controls = Box::Column(0, { information.Flex(), timeline.Height(Scale(24)) });
        controls.Flex();

        /* keep the button grid at its own width as the sidebar moves. */
        auto cover = Box::Control(this->art).Width(Scale(66));
        if (this->flipped) {
            return Box::Row(Scale(10), { cover, controls, grid });
        }
        return Box::Row(Scale(10), { grid, cover, controls });
    }

    wtl::DockBar TransportBar() const {
        RECT client {};
        GetClientRect(&client);
        InflateRect(&client, -Scale(Inset), -Scale(Inset));
        return { client, Scale(66) };
    }

    /* the preview and the live tree need identical bounds and limits.
    keep the tree in logical units until we place the child windows. */
    void ArrangePanes(Tree& tree) const {
        const auto scale = wtl::DisplayScale::For(this->m_hWnd);
        const RECT& area = this->libraryBounds;
        tree.Arrange({ scale.Logical(area.left), scale.Logical(area.top), scale.Logical(area.right),
                         scale.Logical(area.bottom) },
            {}, { 115, 80 });
    }

    void PlacePanes(wtl::ChildLayout& batch) {
        ArrangePanes(this->tree);
        const auto pixels = [this](RECT r) {
            return RECT { Scale(r.left), Scale(r.top), Scale(r.right), Scale(r.bottom) };
        };
        for (int i = Sources; i < Tracks; ++i) {
            auto& list = this->lists[i];
            auto pane = Box::Column(0,
                {
                    Box::Control(list.caption).Height(Scale(26)),
                    Box::Control(list.window).Flex(),
                });
            pane.Arrange(batch, pixels(this->tree.Bounds(static_cast<Pane>(i))));
        }

        const RECT tracks = pixels(this->tree.Bounds(Tracks));
        auto& table = this->lists[Tracks];
        Box::Control(table.window).Arrange(batch, tracks);
        if (!batch.Resizing()) {
            const int scroll = GetSystemMetricsForDpi(SM_CXVSCROLL, GetDpiForWindow(this->m_hWnd));
            table.view.FitColumns(tracks.right - tracks.left - scroll - 2);
        }

        this->dividers.Arrange(batch);
    }

    void Arrange() {
        if (!this->seek.IsWindow() || IsIconic()) {
            return;
        }

        const int gap = Scale(8);
        auto toolbar = Box::Row(gap,
            {
                Box::Text(this->heading).Padding(Scale(6), 0),
                Box::Control(this->search).Width(Scale(120), INT_MAX).Flex(),
                Box::Text(this->reset).Padding(Scale(12), Scale(6)),
                Box::Text(this->flip).Padding(Scale(12), Scale(6)),
                Box::Text(this->resetLayout).Padding(Scale(12), Scale(6)),
            });

        const auto bar = TransportBar();
        auto body = bar.Remaining(this->transportTop);
        if (this->transportTop) {
            body.top += gap;
        }
        else {
            body.bottom -= gap;
        }

        auto page = Box::Column(gap,
            {
                toolbar,
                Box::Region(this->libraryBounds).Flex(),
                Box::Text(this->summary),
            });

        /* the outer boxes reserve the library rectangle. the tree
        partitions it and each pane lays out its own controls. */
        wtl::ChildLayout batch(this->m_hWnd);
        Transport().Arrange(batch, bar.Bounds(this->transportTop));
        page.Arrange(batch, body);
        PlacePanes(batch);
        batch.Apply();
    }

    void SetMetrics() {
        const auto font = [&](CFont& target, const wchar_t* face, int size, int weight) {
            CFont next;
            next.CreateFontW(-Scale(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
            target.Attach(next.Detach());
        };
        font(this->normal, L"Segoe UI", 15, FW_NORMAL);
        font(this->bold, L"Segoe UI", 16, FW_SEMIBOLD);
        font(this->symbols, L"Segoe MDL2 Assets", 16, FW_NORMAL);
        font(this->note, L"Segoe MDL2 Assets", 29, FW_NORMAL);

        for (HWND child = ::GetWindow(this->m_hWnd, GW_CHILD); child; child = ::GetWindow(child, GW_HWNDNEXT)) {
            CWindow(child).SetFont(this->normal, FALSE);
        }
        for (int i = Sources; i < Tracks; ++i) {
            this->lists[i].caption.SetFont(this->bold);
        }
        this->heading.SetFont(this->bold);
        this->title.SetFont(this->bold);
        for (int i = 0; i < ActionCount; ++i) {
            if (i != Back && i != Forward) {
                this->buttons[i].SetFont(this->symbols);
            }
        }

        auto& tracks = this->lists[Tracks].window;
        tracks.SetColumnWidth(SampleLibrary::Number, Scale(42));
        tracks.SetColumnWidth(SampleLibrary::Artist, Scale(130));
        tracks.SetColumnWidth(SampleLibrary::Album, Scale(130));
        tracks.SetColumnWidth(SampleLibrary::Time, Scale(65));
        this->search.SetMargins(Scale(6), Scale(6));
    }

    void CreateList(Pane pane, const wchar_t* heading, std::vector<std::wstring> options) {
        auto& list = this->lists[pane];
        const DWORD flags = Input | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS;
        list.window.Create(this->m_hWnd, rcDefault, nullptr,
            flags | (pane == Tracks ? LVS_OWNERDATA : LVS_NOCOLUMNHEADER), 0, FirstPane + pane);
        list.window.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT);
        list.window.InsertColumn(0, heading, LVCFMT_LEFT, Scale(120));

        if (pane == Tracks) {
            list.window.InsertColumn(SampleLibrary::Title, L"Title", LVCFMT_LEFT, Scale(180));
            list.window.InsertColumn(SampleLibrary::Artist, L"Artist", LVCFMT_LEFT, Scale(130));
            list.window.InsertColumn(SampleLibrary::Album, L"Album", LVCFMT_LEFT, Scale(130));
            list.window.InsertColumn(SampleLibrary::Time, L"Time", LVCFMT_RIGHT, Scale(65));
        }
        else {
            list.name = heading;
            const auto caption = std::wstring(L"\u22ee  ") + heading;
            list.caption.Create(this->m_hWnd, rcDefault, caption.c_str(),
                WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE | SS_NOPREFIX | SS_ENDELLIPSIS);
            wtl::Label::Attach(list.caption);

            for (const auto& text : options) {
                list.window.InsertItem(list.window.GetItemCount(), text.c_str());
            }
            list.window.SetItemState(0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        }

        list.view.Attach(list.window);
        if (pane != Tracks) {
            list.view.FillColumn(0);
        }
    }

    void CreateControls() {
        const auto label = [&](CStatic& control, const wchar_t* text, DWORD align = SS_LEFT) {
            control.Create(this->m_hWnd, rcDefault, text,
                WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE | SS_NOPREFIX | SS_ENDELLIPSIS | align);
            wtl::Label::Attach(control);
        };
        const auto button = [&](CButton& control, int id, const wchar_t* text) {
            control.Create(this->m_hWnd, rcDefault, text, Input | BS_PUSHBUTTON, 0, id);
            wtl::Frame::Opaque(control);
        };

        label(this->heading, L"Music library");
        this->search.Create(this->m_hWnd, rcDefault, nullptr, Input | WS_BORDER | ES_AUTOHSCROLL, 0, Search);
        this->search.SendMessage(EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search tracks, artists or albums"));
        this->search.SetLimitText(SearchLimit);
        wtl::Frame::Opaque(this->search);
        button(this->reset, Reset, L"Clear filters");
        button(this->flip, Flip, L"Flip controls");
        button(this->resetLayout, ResetLayout, L"Reset layout");

        CreateList(Sources, L"Sources", { L"All tracks", L"Favorites", L"Under 3 minutes", L"5 minutes or more" });
        const auto category = [&](Pane pane, const wchar_t* heading, const wchar_t* Track::* field) {
            auto values = this->library.Values(field);
            values.insert(values.begin(), L"All");
            CreateList(pane, heading, std::move(values));
        };
        category(Genres, L"Genre", &Track::genre);
        category(Artists, L"Artist", &Track::artist);
        category(Albums, L"Album", &Track::album);
        CreateList(Tracks, L"#", {});
        label(this->summary, L" ");

        const wchar_t* captions[] = { L"\uE892", L"\uE768", L"\uE71A", L"\uE893", L"-10s", L"+10s", L"\uE767",
            L"\uE734" };
        for (int i = 0; i < ActionCount; ++i) {
            button(this->buttons[i], FirstAction + i, captions[i]);
        }

        this->art.Create(this->m_hWnd, rcDefault, nullptr, WS_VISIBLE | WS_CHILD);
        wtl::Label::Attach(this->art, [this](HWND, HDC dc, RECT bounds) {
            const auto& colors = wtl::Theme::Current();
            SetDCBrushColor(dc, colors.selection);
            FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            SelectObject(dc, this->note);
            SetTextColor(dc, colors.selectionText);
            SetBkMode(dc, TRANSPARENT);
            DrawTextW(dc, L"\uE8D6", -1, &bounds, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        });

        label(this->title, L"");
        label(this->credits, L"");
        label(this->volumeLabel, L"Vol");
        label(this->percent, L"", SS_RIGHT);
        label(this->elapsed, L"");
        label(this->duration, L"", SS_RIGHT);
        this->seek.Create(this->m_hWnd, rcDefault, nullptr, Input | TBS_NOTICKS, 0, Seek);
        this->volume.Create(this->m_hWnd, rcDefault, nullptr, Input | TBS_NOTICKS, 0, Volume);
        wtl::Slider::Attach(this->seek);
        wtl::Slider::Attach(this->volume);
        this->volume.SetRange(0, 100);
        this->volume.SetPos(65);
        SetMetrics();
    }

    int Selected(Pane pane) const { return this->lists[pane].window.GetNextItem(-1, LVNI_SELECTED); }

    void Select(int row) {
        auto& tracks = this->lists[Tracks].window;
        tracks.SetItemState(row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);

        /* an empty viewport can scroll past the first row during creation. */
        if (tracks.GetCountPerPage() > 0) {
            tracks.EnsureVisible(row, FALSE);
        }
    }

    void Filter() {
        if (this->updating) {
            return;
        }

        /* the list may ask for the old selection while its count changes.
        wait until the new rows are in place before updating the preview. */
        this->updating = true;
        const auto selection = [&](Pane pane) -> std::wstring {
            wchar_t value[100] {};
            const int row = Selected(pane);
            if (row > 0) {
                this->lists[pane].window.GetItemText(row, 0, value, _countof(value));
            }
            return value;
        };

        wchar_t query[SearchLimit + 1] {};
        this->search.GetWindowText(query, _countof(query));
        this->library.Filter(static_cast<SampleLibrary::Source>(std::max(0, Selected(Sources))), selection(Genres),
            selection(Artists), selection(Albums), query);

        const int count = this->library.Count();
        this->library.Refresh(this->lists[Tracks].window);
        if (count) {
            Select(0);
        }

        const std::wstring summary = count ? std::to_wstring(count) + (count == 1 ? L" track" : L" tracks")
                                           : L"No matching tracks. Clear filters to see the full library.";
        this->summary.SetWindowText(summary.c_str());
        this->updating = false;
        PreviewSelection();
    }

    void SetPlaying(bool active) {
        if (active) {
            SetTimer(Preview, 1000);
        }
        else {
            KillTimer(Preview);
        }
        this->playing = active;
        this->buttons[Play].SetWindowText(active ? L"\uE769" : L"\uE768");
    }

    void PreviewSelection() {
        const int row = Selected(Tracks);
        const bool available = row >= 0 && row < this->library.Count();
        SetPlaying(false);
        for (int i = 0; i < ActionCount; ++i) {
            this->buttons[i].EnableWindow(available || i == Mute);
        }
        this->seek.EnableWindow(available);
        this->seek.SetPos(0);
        this->elapsed.SetWindowText(L"0:00");
        if (!available) {
            this->title.SetWindowText(L"No track selected");
            this->credits.SetWindowText(L"");
            this->duration.SetWindowText(L"0:00");
            this->buttons[Favorite].SetWindowText(L"\uE734");
            return;
        }

        const auto& track = this->library.At(row);
        this->title.SetWindowText(track.title);
        this->credits.SetWindowText((std::wstring(track.artist) + L"  \u00b7  " + track.album).c_str());
        this->duration.SetWindowText(SampleLibrary::Clock(track.seconds).c_str());
        this->seek.SetRange(0, track.seconds);
        this->buttons[Favorite].SetWindowText(track.favorite ? L"\uE735" : L"\uE734");
    }

    void UpdateReadouts() {
        this->elapsed.SetWindowText(SampleLibrary::Clock(this->seek.GetPos()).c_str());
        this->percent.SetWindowText((std::to_wstring(this->volume.GetPos()) + L"%").c_str());
        this->buttons[Mute].SetWindowText(this->volume.GetPos() ? L"\uE767" : L"\uE74F");
    }

    LRESULT Command(WORD, WORD id, HWND, BOOL&) {
        if (this->updating) {
            return 0;
        }
        const int row = Selected(Tracks);
        switch (id) {
            case Search:
                Filter();
                break;
            case Reset:
                this->updating = true;
                this->search.SetWindowText(L"");
                for (int i = Sources; i < Tracks; ++i) {
                    auto& list = this->lists[i].window;
                    list.SetItemState(0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                    list.EnsureVisible(0, FALSE);
                }
                this->updating = false;
                Filter();
                break;
            case ResetLayout: {
                CancelDrag();
                wtl::Frame::ScopedUpdate update(this->frame);
                this->tree = Tree {};
                this->transportTop = false;
                Arrange();
                break;
            }
            case Flip:
                this->flipped = !this->flipped;
                Arrange();
                break;
            case FirstAction + Play:
                SetPlaying(!this->playing);
                break;
            case FirstAction + Stop:
                SetPlaying(false);
                this->seek.SetPos(0);
                break;
            case FirstAction + Previous:
            case FirstAction + Next:
                if (this->library.Count()) {
                    const int count = this->library.Count();
                    const int step = id == FirstAction + Next ? 1 : -1;
                    Select((row + step + count) % count);
                }
                break;
            case FirstAction + Back:
            case FirstAction + Forward:
                this->seek.SetPos(this->seek.GetPos() + (id == FirstAction + Back ? -10 : 10));
                break;
            case FirstAction + Mute:
                if (this->volume.GetPos()) {
                    this->lastVolume = this->volume.GetPos();
                    this->volume.SetPos(0);
                }
                else {
                    this->volume.SetPos(this->lastVolume);
                }
                break;
            case FirstAction + Favorite:
                if (row >= 0) {
                    auto& track = this->library.At(row);
                    track.favorite = !track.favorite;
                    if (Selected(Sources) == static_cast<int>(SampleLibrary::Source::Favorites)) {
                        Filter();
                    }
                    else {
                        this->buttons[Favorite].SetWindowText(track.favorite ? L"\uE735" : L"\uE734");
                    }
                }
                break;
        }
        UpdateReadouts();
        return 0;
    }

    LRESULT Notify(int id, LPNMHDR header, BOOL& handled) {
        if (id == Seek || id == Volume) {
            if (header->code == NM_CUSTOMDRAW) {
                return wtl::Slider::Draw(*reinterpret_cast<NMCUSTOMDRAW*>(header));
            }
        }
        else if (header->code == LVN_ITEMCHANGED && !this->updating) {
            const auto& change = *reinterpret_cast<NMLISTVIEW*>(header);
            if ((change.uOldState ^ change.uNewState) & LVIS_SELECTED) {
                if (id == FirstPane + Tracks) {
                    PreviewSelection();
                }
                else if (change.uNewState & LVIS_SELECTED) {
                    Filter();
                }
            }
        }
        else if (id == FirstPane + Tracks) {
            return this->library.Notify(*header, handled);
        }
        handled = FALSE;
        return 0;
    }

    /* static captions pass mouse input to the parent. keep the lists
    and the transport buttons free for their usual interactions. */
    HWND HandleAt(POINT point) const {
        ClientToScreen(&point);
        const auto hit = [&](HWND window) {
            RECT bounds {};
            return ::GetWindowRect(window, &bounds) && PtInRect(&bounds, point);
        };
        for (int i = Sources; i < Tracks; ++i) {
            if (hit(this->lists[i].caption)) {
                return this->lists[i].caption;
            }
        }
        if (hit(this->art) || hit(this->title) || hit(this->credits)) {
            return this->art;
        }
        return nullptr;
    }

    LRESULT Cursor(UINT, WPARAM, LPARAM, BOOL& handled) {
        POINT point {};
        GetCursorPos(&point);
        ScreenToClient(&point);
        if (HandleAt(point)) {
            SetCursor(LoadCursor(nullptr, IDC_SIZEALL));
            return TRUE;
        }
        handled = FALSE;
        return 0;
    }

    LRESULT Drag(UINT, WPARAM, LPARAM l, BOOL&) {
        const POINT point { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        const auto handle = HandleAt(point);
        if (!handle) {
            return 0;
        }
        if (handle == this->art) {
            this->docking.Begin(this->m_hWnd, point, wtl::Docking::Bar(L"Transport", TransportBar(), [this](bool top) {
                wtl::Frame::ScopedUpdate update(this->frame);
                this->transportTop = top;
                Arrange();
            }));
            return 0;
        }

        for (int i = Sources; i < Tracks; ++i) {
            if (handle != this->lists[i].caption) {
                continue;
            }
            const auto pane = static_cast<Pane>(i);
            const auto bounds = this->tree.Bounds(pane);
            const SIZE size { bounds.right - bounds.left, bounds.bottom - bounds.top };
            auto preview = wtl::Docking::Pane(
                this->lists[i].name, this->tree, pane, size,
                [this](Tree& proposal) {
                    ArrangePanes(proposal);
                },
                [this](Tree next) {
                    wtl::Frame::ScopedUpdate update(this->frame);
                    this->tree = std::move(next);
                    Arrange();
                });
            this->docking.Begin(this->m_hWnd, point, std::move(preview));
            break;
        }
        return 0;
    }

    LRESULT OnWindow(UINT message, WPARAM w, LPARAM l, BOOL& handled) {
        switch (message) {
            case WM_CREATE:
                this->dividers.SetStyle(wtl::Splitter::Style::Plain);
                if (!this->frame.Attach(this->m_hWnd) ||
                    !this->dividers.Create(this->m_hWnd, L"Pane divider",
                        [this] {
                            Arrange();
                        }))
                {
                    return -1;
                }
                CreateControls();
                this->updating = false;
                Filter();
                UpdateReadouts();
                break;
            case WM_DESTROY:
                CancelDrag();
                this->updating = true;
                KillTimer(Preview);
                break;
            case WM_SIZE:
                Arrange();
                break;
            case WM_DPICHANGED:
                SetMetrics();
                wtl::ApplyDpiBounds(this->m_hWnd, l);
                break;
            case WM_GETMINMAXINFO:
                reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = { Scale(730), Scale(460) };
                break;
            case WM_CTLCOLOREDIT: {
                const auto& colors = wtl::Theme::Current();
                auto dc = reinterpret_cast<HDC>(w);
                SetTextColor(dc, colors.foreground);
                SetBkColor(dc, colors.surface);
                SetDCBrushColor(dc, colors.surface);
                return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            case WM_TIMER:
                if (w != Preview || !this->playing) {
                    handled = FALSE;
                    return 0;
                }
                this->seek.SetPos(this->seek.GetPos() + 1);
                if (this->seek.GetPos() == this->seek.GetRangeMax()) {
                    SetPlaying(false);
                }
                UpdateReadouts();
                break;
            case WM_HSCROLL:
                UpdateReadouts();
                break;
        }
        return 0;
    }

    wtl::Frame frame;
    Tree tree;
    wtl::Docking docking;
    wtl::DockSplitters<Tree> dividers { this->tree, this->docking };
    RECT libraryBounds {};
    bool transportTop = false;
    SampleLibrary library;
    List lists[PaneCount];
    CFont normal;
    CFont bold;
    CFont symbols;
    CFont note;

    CEdit search;
    CButton reset;
    CButton flip;
    CButton resetLayout;
    CButton buttons[ActionCount];
    CStatic heading;
    CStatic summary;
    CStatic art;
    CStatic title;
    CStatic credits;
    CStatic elapsed;
    CStatic duration;
    CStatic volumeLabel;
    CStatic percent;
    CTrackBarCtrl seek;
    CTrackBarCtrl volume;

    int lastVolume = 65;
    bool updating = true;
    bool flipped = false;
    bool playing = false;

    // clang-format off
    BEGIN_MSG_MAP(PlayerExample)
        MESSAGE_HANDLER(WM_CREATE, OnWindow)
        MESSAGE_HANDLER(WM_DESTROY, OnWindow)
        MESSAGE_HANDLER(WM_SIZE, OnWindow)
        MESSAGE_HANDLER(WM_SETCURSOR, Cursor)
        MESSAGE_HANDLER(WM_LBUTTONDOWN, Drag)
        MESSAGE_HANDLER(WM_DPICHANGED, OnWindow)
        MESSAGE_HANDLER(WM_GETMINMAXINFO, OnWindow)
        MESSAGE_HANDLER(WM_CTLCOLOREDIT, OnWindow)
        MESSAGE_HANDLER(WM_TIMER, OnWindow)
        MESSAGE_HANDLER(WM_HSCROLL, OnWindow)
        COMMAND_HANDLER(Search, EN_CHANGE, Command)
        COMMAND_ID_HANDLER(Reset, Command)
        COMMAND_ID_HANDLER(Flip, Command)
        COMMAND_ID_HANDLER(ResetLayout, Command)
        COMMAND_RANGE_HANDLER(FirstAction, FirstAction + ActionCount - 1, Command)
        NOTIFY_RANGE_HANDLER(Seek, FirstPane + Tracks, Notify)
    END_MSG_MAP()
    // clang-format on
};
