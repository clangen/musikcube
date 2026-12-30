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
#include <cursespp/AppLayout.h>
#include <cursespp/Screen.h>
#include <cursespp/Colors.h>

#include <algorithm>

using namespace cursespp;

#define ENABLE_DEMO_MODE 0

#if ENABLE_DEMO_MODE
static std::string lastKey;
static int lastKeyRepeat = 0;
#endif

AppLayout::AppLayout(cursespp::App& app)
: LayoutBase() {
    this->Initialize();
    this->EnableDemoModeIfNecessary();
}

AppLayout::~AppLayout() {
}

void AppLayout::OnLayout() {
    this->LayoutContent(this->autoHideCommandBar);
}

void AppLayout::LayoutContent(bool autoHideCommandBar) {
    const int cx = bounded_int(Screen::GetWidth()) - bounded_int(paddingL + paddingR);
    const int cy = bounded_int(Screen::GetHeight()) - bounded_int(paddingT + paddingB);

#if ENABLE_DEMO_MODE
    this->hotkey->MoveAndResize(0, cy - 1, cx, 1);
    --cy;
#endif

    const int mainCyOffset = autoHideCommandBar ? 0 : 1;

    if (auto layout = this->GetLayout()) {
        layout->MoveAndResize(bounded_int(paddingL), bounded_int(paddingT), cx, cy - mainCyOffset);
        layout->Show();
        layout->BringToTop();
    }

    this->shortcuts->MoveAndResize(
        0, Screen::GetHeight() - 1, Screen::GetWidth(), 1);

    if (!autoHideCommandBar || this->shortcuts->IsFocused()) {
        this->shortcuts->Show();
        this->shortcuts->BringToTop();
    }
    else {
        this->shortcuts->Hide();
    }
}

void AppLayout::Initialize() {
    this->shortcuts = std::make_shared<ShortcutsWindow>();
    this->AddWindow(this->shortcuts);

#if ENABLE_DEMO_MODE
    this->hotkey.reset(new TextLabel());
    this->hotkey->SetContentColor(Color::Footer);
    this->hotkey->SetText("keypress: <none>", text::AlignCenter);
    this->AddWindow(this->hotkey);
#endif
}

void AppLayout::SetPadding(size_t t, size_t l, size_t b, size_t r) {
    this->paddingT = t;
    this->paddingL = l;
    this->paddingB = b;
    this->paddingR = r;
}

IWindowPtr AppLayout::FocusedBar() {
    return this->shortcuts->IsFocused() ? this->shortcuts : nullptr;
}

IWindowPtr AppLayout::GetFocus() {
    if (auto bar = this->FocusedBar()) {
        return bar;
    }
    if (auto layout = this->GetLayout()) {
        return layout->GetFocus();
    }
    return cursespp::IWindowPtr();
}

IWindowPtr AppLayout::FocusNext() {
    if (this->FocusedBar()) {
        return this->BlurBar();
    }
    else if (auto layout = this->GetLayout()) {
        return layout->FocusNext();
    }
    return cursespp::IWindowPtr();
}

IWindowPtr AppLayout::FocusPrev() {
    if (this->FocusedBar()) {
        return this->BlurBar();
    }
    else if (auto layout = this->GetLayout()) {
        return layout->FocusPrev();
    }
    return cursespp::IWindowPtr();
}

AppLayout::LayoutPtr AppLayout::GetLayout() const {
    return this->layouts.empty() ? nullptr : this->layouts.back();
}

AppLayout::LayoutPtr AppLayout::GetRootLayout() const {
    return this->layouts.empty() ? nullptr : this->layouts.front();
}

void AppLayout::SetLayout(LayoutPtr layout) {
    if (layout == this->GetLayout()) {
        if (layout) {
            this->layouts.erase(this->layouts.begin(), this->layouts.end() - 1);
        }
        return;
    }

    this->DetachLayout();
    this->layouts.clear();
    if (layout) {
        this->layouts.push_back(std::move(layout));
    }
    this->AttachLayout();
}

void AppLayout::ReplaceRootLayout(LayoutPtr layout) {
    if (this->layouts.size() <= 1) {
        this->SetLayout(std::move(layout));
    }
    else if (layout) {
        /* keep the visible layout and its shortcuts untouched. */
        this->layouts.front() = std::move(layout);
    }
}

void AppLayout::PushLayout(LayoutPtr layout) {
    if (!layout || std::ranges::find(this->layouts, layout) != this->layouts.end()) {
        return;
    }

    this->DetachLayout();
    this->layouts.push_back(std::move(layout));
    this->AttachLayout();
}

bool AppLayout::PopLayout() {
    if (this->layouts.size() <= 1) {
        return false;
    }

    this->DetachLayout();
    this->layouts.pop_back();
    this->AttachLayout();
    return true;
}

void AppLayout::DetachLayout() {
    if (auto layout = this->GetLayout()) {
        this->RemoveWindow(layout);
        if (auto top = dynamic_cast<ITopLevelLayout*>(layout.get())) {
            top->SetShortcutsWindow(nullptr);
        }
    }
    this->lastFocus.reset();
}

void AppLayout::AttachLayout() {
    this->RefreshCommandBar();
    if (auto layout = this->GetLayout()) {
        /* the terminal can change size while a layout is hidden. remember
        the control itself so a scrolling layout can reveal it even if its
        old position is no longer in the list of visible controls. */
        const auto focus = layout->GetFocus();
        layout->SetFocusOrder(0);
        this->AddWindow(layout);
        this->Layout();
        if (!this->FocusedBar() && (!focus || !layout->SetFocus(focus))) {
            layout->FocusFirst();
        }
    }
}

void AppLayout::RefreshCommandBar() {
    this->shortcuts->RemoveAll();
    if (auto top = dynamic_cast<ITopLevelLayout*>(this->GetLayout().get())) {
        top->SetShortcutsWindow(this->shortcuts.get());
    }
}

IWindowPtr AppLayout::BlurBar() {
    if (auto bar = this->FocusedBar()) {
        bar->Blur();
    }

    auto layout = this->GetLayout();
    if (layout) {
        bool refocused = false;
        if (this->lastFocus) {
            refocused = layout->SetFocus(this->lastFocus);
            this->lastFocus.reset();
        }

        if (!refocused) {
            layout->FocusFirst();
        }
    }

    this->Layout();
    return layout ? layout->GetFocus() : IWindowPtr();
}

void AppLayout::FocusBar(const IWindowPtr& bar) {
    if (auto layout = this->GetLayout(); layout && !this->FocusedBar()) {
        this->lastFocus = layout->GetFocus();
        layout->SetFocus(IWindowPtr());
    }
    bar->Focus();
    this->Layout();
}

bool AppLayout::KeyPress(const std::string& key) {
    /* otherwise, see if the user is monkeying around with the
    shortcut bar focus... */
    const auto shortcutsFocused = this->shortcuts->IsFocused();
    if (key == "^["  ||
        (key == "KEY_ENTER" && shortcutsFocused) ||
        (key == "KEY_UP" && shortcutsFocused))
    {
        if (shortcutsFocused) {
            this->BlurBar();
        }
        else {
            this->FocusBar(this->shortcuts);
        }
        return true;
    }

    if (shortcutsFocused) {
        if (key == "KEY_DOWN" || key == "KEY_LEFT" ||
            key == "KEY_UP" || key == "KEY_RIGHT")
        {
            /* layouts allow focusing via TAB and sometimes arrow
            keys. suppress these from bubbling. */
            return true;
        }
    }

    auto layout = this->GetLayout();
    if (!layout) {
        return false;
    }

    /* otherwise, pass along to our child layout */
    if (layout->KeyPress(key)) {
        return true;
    }

    /* the child layout didn't handle it directly, so let's walk
    up the parent hierarchy to see if there's someone who can. */
    auto focus = layout->GetFocus().get();
    while (focus != nullptr && focus != this) {
        auto asKeyHandler = dynamic_cast<IKeyHandler*>(focus);
        if (asKeyHandler) {
            if (asKeyHandler->KeyPress(key)) {
                return true;
            }
        }
        focus = focus->GetParent();
    }

    return false;
}

void AppLayout::SetAutoHideCommandBar(bool autoHide) {
    if (autoHide != this->autoHideCommandBar) {
        this->autoHideCommandBar = autoHide;
        this->Layout();
    }
}

bool AppLayout::GetAutoHideCommandBar() {
    return this->autoHideCommandBar;
}

void AppLayout::EnableDemoModeIfNecessary() {
#if ENABLE_DEMO_MODE
    App::Instance().SetKeyHook([this](const std::string& key) -> bool {
        static std::map<std::string, std::string> SANITIZE = {
            { "^I", "TAB" }, { " ", "SPACE" }, { "^[", "ESC" }
        };

        auto it = SANITIZE.find(key);
        std::string normalized = (it == SANITIZE.end()) ? key : it->second;

        if (normalized == lastKey) {
            ++lastKeyRepeat;
            if (lastKeyRepeat >= 2) {
                normalized = normalized + " (x" + std::to_string(lastKeyRepeat) + ")";
            }
        }
        else {
            lastKey = normalized;
            lastKeyRepeat = 1;
        }

        std::string keypress = "keypress: " + (normalized.size() ? normalized : "<none>");
        this->hotkey->SetText(keypress, text::AlignCenter);
        return false;
    });
#endif
}
