#include <stdafx.h>
#include "LibraryTabsWindow.h"
#include <app/util/Locale.h>
#include <cursespp/Text.h>

using namespace cursespp;
using namespace musik::cube;

LibraryTabsWindow::LibraryTabsWindow(std::function<void(ServerId)> select)
: select(std::move(select)) {
    this->SetFrameVisible(false);
    this->SetContentColor(Color::TextDefault);
    this->SetFocusedContentColor(Color::TextDefault);
}

void LibraryTabsWindow::SetTabs(const LibraryConnections& connections, bool syncing) {
    this->tabs.clear();
    this->selected = 0;
    const auto local = _TSTR("settings_library_type_local");
    this->tabs.push_back({
        .id = LocalLibrary,
        .label = syncing ? u8fmt(_TSTR("library_tab_syncing"), local.c_str()) : local,
        .connected = connections.IsConnected(LocalLibrary),
    });
    for (const auto& profile : connections.Profiles()) {
        if (!profile.showTab) {
            continue;
        }
        if (profile.id == connections.Active()) {
            this->selected = this->tabs.size();
        }
        this->tabs.push_back({
            .id = profile.id,
            .label = profile.name,
            .connected = connections.IsConnected(profile.id),
        });
    }
    if (!this->IsFocused() || this->cursor >= this->tabs.size()) {
        this->cursor = this->selected;
    }
    this->Redraw();
}

void LibraryTabsWindow::OnFocusChanged(bool) {
    this->cursor = this->selected;
}

bool LibraryTabsWindow::KeyPress(const std::string& key) {
    const auto count = this->tabs.size();
    if (key == "KEY_ENTER") {
        this->select(this->tabs[this->cursor].id);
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

bool LibraryTabsWindow::ProcessMouseEvent(const IMouseHandler::Event& event) {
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

void LibraryTabsWindow::OnRedraw() {
    this->Clear();
    this->buttons.clear();
    auto* window = this->GetContent();
    const int width = this->GetContentWidth();
    const std::string pointer = "> ";
    const std::string indicator = "● ";
    const int pointerWidth = bounded_int(u8cols(pointer));
    const int labelOffset = pointerWidth + bounded_int(u8cols(indicator));
    const int tabPadding = labelOffset + 1;
    const int available = width - 2;
    if (this->tabs.empty() || available < tabPadding + 2) {
        return;
    }

    /* leave an edge cell for each overflow arrow. fit the cursor first,
    then its neighbors. */
    constexpr int tabGap = 1;
    const auto active = text::Ellipsize(this->tabs[this->cursor].label, available - tabPadding);
    int used = bounded_int(u8cols(active)) + tabPadding;
    const auto fits = [&](size_t index) {
        const auto columns = u8cols(this->tabs[index].label) + tabPadding + tabGap;
        if (columns > static_cast<size_t>(available - used)) {
            return false;
        }
        used += bounded_int(columns);
        return true;
    };
    auto first = this->cursor;
    auto last = this->cursor;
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
    const auto button = [&](ServerId id, int left, int right) {
        this->buttons.push_back({
            .id = id,
            .left = left,
            .right = right,
        });
    };
    if (first > 0) {
        draw(0, "<", Color::ButtonDefault);
        button(this->tabs[first - 1].id, 0, 1);
    }
    const bool focused = this->IsFocused();
    const auto highlightColor = focused ? Color::TextFocused : Color::TextWarning;
    int x = (width - used) / 2;
    for (size_t i = first; i <= last; ++i) {
        const auto& tab = this->tabs[i];
        const bool highlighted = i == this->cursor;
        const auto& label = highlighted ? active : tab.label;

        /* reserve the pointer on every tab so previewing a name never shifts its neighbors. */
        if (highlighted && focused) {
            draw(x, pointer, highlightColor);
        }
        draw(x + pointerWidth, indicator, tab.connected ? Color::TextActive : Color::TextError);
        draw(x + labelOffset, label, highlighted ? highlightColor : Color::TextDefault, highlighted);

        const int right = x + tabPadding + bounded_int(u8cols(label));
        button(tab.id, x, right);
        x = right + tabGap;
    }
    if (last + 1 < this->tabs.size()) {
        draw(width - 1, ">", Color::ButtonDefault);
        button(this->tabs[last + 1].id, width - 1, width);
    }
}
