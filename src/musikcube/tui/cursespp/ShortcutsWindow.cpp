//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include <stdafx.h>

#include <cursespp/ShortcutsWindow.h>
#include <cursespp/Colors.h>
#include <cursespp/Text.h>

using namespace cursespp;

ShortcutsWindow::ShortcutsWindow()
: Window(nullptr)
, alignment(text::AlignCenter) {
    this->SetFrameVisible(false);
    this->SetFocusedContentColor(Color::ShortcutRowFocused);
    this->SetContentColor(Color::ShortcutRowDefault);
}

ShortcutsWindow::~ShortcutsWindow() {
}

void ShortcutsWindow::SetAlignment(text::TextAlign align) {
    this->alignment = align;
    this->Redraw();
}

void ShortcutsWindow::AddShortcut(
    const std::string& key,
    const std::string& description,
    int64_t attrs)
{
    this->entries.push_back(std::make_shared<Entry>(key, description, attrs));

    this->Redraw();
}

void ShortcutsWindow::SetStatus(const std::string& text, Color color) {
    this->status = text;
    this->statusColor = color;
    this->Redraw();
}

void ShortcutsWindow::RemoveAll() {
    this->entries.clear();
    this->status.clear();
    this->activeKey = this->originalKey = "";
    this->Redraw();
}

void ShortcutsWindow::SetActive(const std::string& key) {
    this->activeKey = key;
    this->originalKey = "";
    this->Redraw();
}

size_t ShortcutsWindow::ShortcutWidth(const std::string& key, const std::string& description) {
    /* one leading cell and a space on either side of each label. */
    return u8cols(key::Label(key)) + u8cols(description) + 5;
}

void ShortcutsWindow::SetChangedCallback(ChangedCallback callback) {
    this->changedCallback = callback;
}

bool ShortcutsWindow::KeyPress(const std::string& key) {
    if (this->changedCallback && this->IsFocused()) {
        int count = (int) this->entries.size();
        if (count > 0) {
            auto& keys = NavigationKeys();

            if (keys.Right(key)) {
                int active = this->GetActiveIndex();
                if (active >= 0 && active + 1 < count) {
                    this->activeKey = this->entries[active + 1]->key;
                }
                else {
                    this->activeKey = this->entries[0]->key;
                }
                this->Redraw();
                return true;
            }
            else if (keys.Left(key)) {
                int active = this->GetActiveIndex();
                if (active > 0) {
                    this->activeKey = this->entries[active - 1]->key;
                }
                else {
                    this->activeKey = this->entries[count - 1]->key;
                }
                this->Redraw();
                return true;
            }
            else if (key == "KEY_ENTER") {
                /* commit the selected view when the command bar loses focus. */
                this->originalKey = this->activeKey;
                if (this->changedCallback) {
                    this->changedCallback(this->activeKey);
                }
                return true;
            }
        }
    }
    return false;
}

bool ShortcutsWindow::ProcessMouseEvent(const IMouseHandler::Event& mouseEvent) {
    if (mouseEvent.Button1Clicked()) {
        for (auto entry : this->entries) {
            auto& pos = entry->position;
            if (mouseEvent.x >= pos.offset &&
                mouseEvent.x < pos.offset + pos.width)
            {
                this->activeKey = entry->key;

                this->Redraw();

                if (this->changedCallback) {
                    this->changedCallback(this->activeKey);
                }

                return true;
            }
        }
    }
    return Window::ProcessMouseEvent(mouseEvent);
}

void ShortcutsWindow::OnFocusChanged(bool focused) {
    if (focused) {
        this->originalKey = this->activeKey;
    }
    else {
        if (this->originalKey.size()) {
            this->activeKey = this->originalKey;
            this->originalKey = "";
            this->Redraw();
        }
    }
}

int ShortcutsWindow::GetActiveIndex() {
    for (int i = 0; i < (int) this->entries.size(); i++) {
        if (this->entries[i]->key == this->activeKey) {
            return i;
        }
    }
    return -1;
}

void ShortcutsWindow::OnRedraw() {
    this->Clear();

    Color normalAttrs = Color(Color::ButtonDefault);
    Color activeAttrs = Color(Color::ButtonHighlighted);

    WINDOW* c = this->GetContent();

    const size_t width = this->GetContentWidth();
    size_t total = 0;
    const size_t count = this->entries.size();
    for (const auto& entry : this->entries) {
        entry->position = {};
        total += ShortcutWidth(entry->key, entry->description);
    }

    /* tighten gaps first, then scroll enough to reveal the focused shortcut. */
    const size_t trim = total <= width ? 0 : (total <= width + count ? 1 : 2);
    total -= trim * count;
    size_t first = 0;
    if (total > width && this->IsFocused()) {
        const auto columns = [&](size_t i) {
            const auto& entry = this->entries[i];
            return ShortcutWidth(entry->key, entry->description) - trim;
        };
        first = std::max(0, this->GetActiveIndex());
        size_t used = columns(first);
        while (first > 0 && used + columns(first - 1) <= width) {
            used += columns(--first);
        }
    }

    total += u8cols(this->status);
    const size_t extra = total < width ? width - total : 0;
    const size_t leftPadding = this->alignment == text::AlignLeft
        ? 0
        : (this->alignment == text::AlignRight ? extra : extra / 2);
    wmove(c, 0, bounded_int(leftPadding));

    size_t remaining = width - leftPadding;
    for (size_t i = first; i < count && remaining > 0; i++) {
        auto e = this->entries[i];

        int64_t keyAttrs = (e->attrs == -1) ? normalAttrs : e->attrs;
        keyAttrs = (e->key == this->activeKey) ? activeAttrs : keyAttrs;

        const bool leading = trim == 0;
        std::string key = " " + key::Label(e->key) + " ";
        std::string value = " " + e->description + (trim == 2 ? "" : " ");
        const size_t columns = u8cols(key) + u8cols(value);
        if (i != first && columns + leading > remaining) {
            break;
        }
        if (leading) {
            checked_wprintw(c, " ");
            --remaining;
        }
        e->position.offset = bounded_int(width - remaining);
        e->position.width = bounded_int(std::min(columns, remaining));

        /* draw the shortcut key */
        size_t len = u8cols(key);
        if (len > remaining) {
            key = text::Ellipsize(key, remaining);
            len = remaining;
        }

        wattron(c, keyAttrs);
        checked_wprintw(c, "%s", key.c_str());
        wattroff(c, keyAttrs);

        remaining -= len;

        if (remaining == 0) {
            continue;
        }

        /* draw the description */
        len = u8cols(value);
        if (len > remaining) {
            value = text::Ellipsize(value, remaining);
            len = remaining;
        }

        checked_wprintw(c, "%s", value.c_str());
        remaining -= len;
    }

    if (remaining && !this->status.empty()) {
        const auto label = remaining == 1 && u8cols(this->status) > 1 ? "." : text::Ellipsize(this->status, remaining);
        wattron(c, this->statusColor);
        checked_wprintw(c, "%s", label.c_str());
        wattroff(c, this->statusColor);
    }
}
