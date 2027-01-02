#include <stdafx.h>
#include "LibraryHeaderWindow.h"
#include <app/util/Hotkeys.h>
#include <app/util/Locale.h>
#include <cursespp/ToastOverlay.h>
#include <cursespp/Text.h>
#include <array>

using namespace cursespp;
using namespace musik::cube;

namespace {
    constexpr int spinnerIntervalMs = 85;
    const std::string dot = "●";
    const auto spinner = std::to_array<std::string>({ "⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏" });
}

LibraryHeaderWindow::LibraryHeaderWindow(LibraryConnections& connections, std::function<void(LibraryId)> select)
: connections(connections)
, select(std::move(select)) {
    this->SetFrameVisible(false);
    this->SetFocusedContentColor(Color::LibraryTab);
}

void LibraryHeaderWindow::Update(LocalState state, int tracksProcessed) {
    this->tabs.clear();
    this->buttons.clear();
    this->banner.clear();
    if (this->connections.HasMultipleTabs()) {
        this->UpdateTabs(state);
    }
    else if (state == LocalState::Syncing) {
        this->banner = tracksProcessed > 0
            ? u8fmt(_TSTR("main_syncing_banner"), tracksProcessed)
            : _TSTR("main_syncing_banner_start");
    }
    else {
        this->Hide();
        return;
    }

    const Color color = this->HasTabs() ? Color::LibraryTab : Color::ContentColorDefault;
    if (this->GetContentColor() != color) {
        this->SetContentColor(color);
    }
    if (!this->IsVisible()) {
        this->Show();
    }
    this->Redraw();
}

void LibraryHeaderWindow::UpdateTabs(LocalState state) {
    const auto local = _TSTR("settings_library_type_local");
    auto localLabel = local;
    if (state == LocalState::DaemonConnected || state == LocalState::DaemonOffline) {
        localLabel = u8fmt(_TSTR("library_tab_daemon"), local.c_str());
    }
    this->selected = 0;
    for (auto id : this->connections.TabOrder()) {
        if (id == this->connections.Active()) {
            this->selected = this->tabs.size();
        }
        const auto& remotes = this->connections.Remotes();
        const auto remote = std::ranges::find(remotes, id, &SavedRemoteLibrary::id);
        auto label = localLabel;
        const auto* named = this->connections.FindLocal(id);
        if (named) {
            label = named->name;
        }
        else if (remote != remotes.end()) {
            label = remote->Title();
            if (label == local || label == localLabel) {
                label += " (" + remote->host + ")";
            }
        }

        const bool connected = id == DefaultLocalLibrary
            ? state != LocalState::DaemonOffline
            : this->connections.IsConnected(id);
        auto status = connected ? TabStatus::Connected : TabStatus::Disconnected;
        if ((id == DefaultLocalLibrary && state == LocalState::Syncing) ||
            (named && this->connections.IsIndexing(id)))
        {
            status = TabStatus::Syncing;
        }
        this->tabs.push_back({
            .id = id,
            .label = std::move(label),
            .status = status,
        });
    }
    if (!this->IsFocused() || this->cursor >= this->tabs.size()) {
        this->cursor = this->selected;
    }
}

void LibraryHeaderWindow::ProcessMessage(core::runtime::IMessage& message) {
    if (message.Type() == AdvanceSpinner) {
        this->spinnerFrame = (this->spinnerFrame + 1) % spinner.size();
        this->Redraw();
    }
    else {
        Window::ProcessMessage(message);
    }
}

void LibraryHeaderWindow::OnFocusChanged(bool) {
    this->cursor = this->selected;
}

bool LibraryHeaderWindow::KeyPress(const std::string& key) {
    if (!this->HasTabs()) {
        return false;
    }
    const auto count = this->tabs.size();
    if (key == "KEY_ENTER") {
        this->select(this->tabs[this->cursor].id);
        return true;
    }
    const bool left = Hotkeys::Is(Hotkeys::MoveLibraryTabLeft, key);
    if (left || Hotkeys::Is(Hotkeys::MoveLibraryTabRight, key)) {
        if ((left && this->cursor == 0) || (!left && this->cursor + 1 == count)) {
            return true;
        }
        const auto previous = this->cursor;
        this->cursor = left ? previous - 1 : previous + 1;
        const auto result = this->connections.SwapTabs(previous, this->cursor);
        if (result != MC_OK) {
            this->cursor = previous;
            ToastOverlay::Show(
                _TSTR(result == MC_ERROR_STALE_SNAPSHOT ? "settings_library_stale" : "library_tab_order_save_failed"));
        }
        return true;
    }
    if (NavigationKeys().Left(key)) {
        this->cursor = (this->cursor + count - 1) % count;
    }
    else if (NavigationKeys().Right(key)) {
        this->cursor = (this->cursor + 1) % count;
    }
    else {
        return false;
    }
    this->Redraw();
    return true;
}

bool LibraryHeaderWindow::ProcessMouseEvent(const IMouseHandler::Event& event) {
    if (event.Button1Clicked()) {
        for (const auto& button : this->buttons) {
            if (event.x >= button.left && event.x < button.right) {
                this->select(button.id);
                return true;
            }
        }
    }
    return Window::ProcessMouseEvent(event);
}

void LibraryHeaderWindow::OnRedraw() {
    this->Clear();
    this->buttons.clear();
    auto* window = this->GetContent();
    const int width = this->GetContentWidth();
    if (!this->HasTabs()) {
        if (!this->banner.empty() && width > 0) {
            const auto label = text::Align(this->banner, text::AlignCenter, width);
            mvwaddstr(window, 0, 0, label.c_str());
        }
        return;
    }

    const std::string previous = " < ";
    const std::string next = " > ";
    /* reserve the same dot and gap for every frame so labels and click targets stay put. */
    const int indicatorWidth = bounded_int(u8cols(dot)) + 1;
    const int arrowWidth = bounded_int(u8cols(previous));
    constexpr int arrowGap = 1;
    const int arrowSpace = arrowWidth + arrowGap;
    constexpr int tabGap = 3;
    auto first = this->cursor;
    auto last = this->cursor;
    const int arrows = (first > 0 ? arrowSpace : 0) + (last + 1 < this->tabs.size() ? arrowSpace : 0);
    const int available = width - arrows - indicatorWidth;
    if (available < 2) {
        return;
    }

    /* fit the cursor first. reaching either end frees the space for that arrow. */
    const auto active = text::Ellipsize(this->tabs[this->cursor].label, available);
    int used = arrows + indicatorWidth + bounded_int(u8cols(active));
    const auto fits = [&](size_t index) {
        const bool atEnd = index == 0 || index + 1 == this->tabs.size();
        const auto columns = u8cols(this->tabs[index].label) + indicatorWidth + tabGap - (atEnd ? arrowSpace : 0);
        if (columns > static_cast<size_t>(width - used)) {
            return false;
        }
        used += bounded_int(columns);
        return true;
    };
    while (first > 0 && fits(first - 1)) {
        --first;
    }
    while (last + 1 < this->tabs.size() && fits(last + 1)) {
        ++last;
    }

    const auto draw = [&](int x, const std::string& text, Color color, bool underline = false) {
        const auto attributes = color | (underline ? A_UNDERLINE : 0);
        wattron(window, attributes);
        mvwaddstr(window, 0, x, text.c_str());
        wattroff(window, attributes);
    };
    const auto button = [&](LibraryId id, int left, int right) {
        this->buttons.push_back({
            .id = id,
            .left = left,
            .right = right,
        });
    };
    int x = (width - used) / 2;
    if (first > 0) {
        draw(x, previous, Color::ButtonDefault);
        button(this->tabs[first - 1].id, x, x + arrowWidth);
        x += arrowSpace;
    }
    const auto highlightColor = this->IsFocused() ? Color::LibraryTabFocused : Color::LibraryTabSelected;
    bool animate = false;
    for (size_t i = first; i <= last; ++i) {
        const auto& tab = this->tabs[i];
        const bool highlighted = i == this->cursor;
        const auto& label = highlighted ? active : tab.label;

        const bool syncing = tab.status == TabStatus::Syncing;
        const auto color = tab.status == TabStatus::Disconnected
            ? Color::LibraryTabDisconnected
            : Color::LibraryTabConnected;
        draw(x, syncing ? spinner[this->spinnerFrame] : dot, color);
        draw(x + indicatorWidth, label, highlighted ? highlightColor : Color::LibraryTab, highlighted);
        animate = animate || syncing;

        const int right = x + indicatorWidth + bounded_int(u8cols(label));
        button(tab.id, i == first ? x : x - 1, i == last ? right : right + 1);
        x = right + (i == last ? 0 : tabGap);
    }
    if (last + 1 < this->tabs.size()) {
        x += arrowGap;
        draw(x, next, Color::ButtonDefault);
        button(this->tabs[last + 1].id, x, x + arrowWidth);
    }

    /* all visible scans share a tick. unrelated repaints must not postpone it. */
    if (animate) {
        if (!this->MessageQueue().Contains(this, AdvanceSpinner)) {
            this->Post(AdvanceSpinner, 0, 0, spinnerIntervalMs);
        }
    }
    else {
        this->Remove(AdvanceSpinner);
        this->spinnerFrame = 0;
    }
}
