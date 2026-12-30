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
#include <cursespp/Window.h>
#include <cursespp/IWindowGroup.h>
#include <cursespp/ILayout.h>
#include <cursespp/Colors.h>
#include <cursespp/Screen.h>
#include <cursespp/Text.h>

#include <musikcore/message-queue.hpp>

#include <cassert>
#include <climits>

using namespace cursespp;
using namespace musik::core::runtime;

static int NEXT_ID = 0;

static Window* top = nullptr;
static Window* focused = nullptr;

static MessageQueue messageQueue;
static std::shared_ptr<INavigationKeys> keys;

#if defined(DEBUG) || defined(_DEBUG)
    #ifdef WIN32
        static DWORD mainThreadId = GetCurrentThreadId();
        #define ASSERT_MAIN_THREAD() assert(GetCurrentThreadId() == mainThreadId);
    #else
        static pthread_t mainThreadId = pthread_self();
        #define ASSERT_MAIN_THREAD() assert(pthread_self() == mainThreadId);
    #endif
#else
    #define ASSERT_MAIN_THREAD()
#endif

const int Window::kLastReservedMessageId = INT_MAX;
const int Window::kFirstReservedMessageId = kLastReservedMessageId - 1024;
static const int kNotifyVisibilityChangedMessageId = Window::kFirstReservedMessageId + 1;

#define ENABLE_BOUNDS_CHECK 1

/* clangen says: we used to just be able to call wbkgd() prior to ncurses 6.2;
however, something changed internally that causes the drawing to get corrupted
if we don't call wbkgdset() first. this looks like a bug, and the release notes
mention wbkgd() was changed, but it's unclear what exactly happened... */
#ifndef WIN32
    #define wbkgd_internal(window, color) \
        wbkgdset(window, color); \
        wbkgd(window, color);
#else
    #define wbkgd_internal(window, color) \
        wbkgd(window, color);
#endif

IMessageQueue& Window::MessageQueue() {
    return messageQueue;
}

void Window::DispatchMessages() {
    messageQueue.Dispatch();
}

void Window::SetQueueWakeup(std::function<void()> wakeup) {
    messageQueue.SetWakeup(std::move(wakeup));
}

Window::Window(IWindow *parent) {
    this->frame = this->content = 0;
    this->framePanel = this->contentPanel = 0;
    this->parent = parent;
    this->height = 0;
    this->width = 0;
    this->x = 0;
    this->y = 0;
    this->contentColor = Color(Color::ContentColorDefault);
    this->frameColor = Color(Color::FrameDefault);
    this->focusedContentColor = Color(Color::ContentColorDefault);
    this->focusedFrameColor = Color(Color::FrameFocused);
    this->drawFrame = true;
    this->isVisibleInParent = false;
    this->isDirty = true;
    this->focusOrder = -1;
    this->id = NEXT_ID++;
    this->badBounds = false;
    Window::MessageQueue().Register(this);
}

Window::~Window() {
    Window::MessageQueue().Unregister(this);
    if (::top == this) { top = nullptr; }
    if (::focused == this) { focused = nullptr; }
    this->Destroy();
}

int Window::GetId() const {
    return this->id;
}

void Window::ProcessMessage(musik::core::runtime::IMessage &message) {
    if (message.Type() == kNotifyVisibilityChangedMessageId) {
        /* resizing can destroy and recreate the same panel before dispatch. */
        const bool visible = this->IsVisible();
        if (visible != this->lastNotifiedVisible) {
            this->lastNotifiedVisible = visible;
            this->OnVisibilityChanged(visible);
            if (this->parent) {
                this->parent->OnChildVisibilityChanged(visible, this);
            }
        }
    }
}

bool Window::IsVisibleInParent() const {
    ASSERT_MAIN_THREAD();

    return this->isVisibleInParent && !this->badBounds;
}

bool Window::IsVisible() const {
    ASSERT_MAIN_THREAD();

    return this->framePanel && this->IsVisibleInParent() && (!this->parent || this->parent->IsVisible());
}

bool Window::IsFocused() {
    ASSERT_MAIN_THREAD();

    return ::focused == this;
}

void Window::BringToTop() {
    ASSERT_MAIN_THREAD();

    if (this->framePanel) {
        top_panel(this->framePanel);

        if (this->contentPanel && this->contentPanel != this->framePanel) {
            top_panel(this->contentPanel);
        }

        ::top = this;
    }
}

bool Window::IsTop() {
    ASSERT_MAIN_THREAD();

    return (::top == this);
}

void Window::SendToBottom() {
    ASSERT_MAIN_THREAD();

    if (this->framePanel) {
        bottom_panel(this->contentPanel);

        if (this->contentPanel != this->framePanel) {
            bottom_panel(this->framePanel);
        }
    }
}

void Window::Post(int messageType, int64_t user1, int64_t user2, int64_t delay) {
    messageQueue.Post(Message::Create(this, messageType, user1, user2), delay);
}

void Window::Broadcast(int messageType, int64_t user1, int64_t user2, int64_t delay) {
    messageQueue.Broadcast(Message::Create(nullptr, messageType, user1, user2), delay);
}

void Window::Debounce(int messageType, int64_t user1, int64_t user2, int64_t delay) {
    messageQueue.Debounce(Message::Create(this, messageType, user1, user2), delay);
}

void Window::Remove(int messageType) {
    messageQueue.Remove(this, messageType);
}

void Window::SetParent(IWindow* parent) {
    ASSERT_MAIN_THREAD();

    if (this->parent != parent) {
        IWindow* oldParent = this->parent;
        /* a hidden parent can already have removed the panel. clear the
        child's request to be shown too, or a later redraw after detaching
        can create it as a top-level window. */
        const bool visible = this->isVisibleInParent;

        if (visible) {
            this->Hide();
        }

        this->parent = parent;

        if (this->parent && visible) {
            this->Show();
        }

        if (parent) {
            this->OnAddedToParent(parent);
        }
        else {
            this->OnRemovedFromParent(oldParent);
        }
    }
}

void Window::RecreateForUpdatedDimensions() {
    this->Recreate();
    this->OnDimensionsChanged();
}

void Window::MoveAndResize(int x, int y, int width, int height) {
    ASSERT_MAIN_THREAD();

    this->x = x;
    this->y = y;
    int absX = this->GetAbsoluteX();
    int absY = this->GetAbsoluteY();

    /* curses can resize existing panels while the terminal is too small
    for layout. even a return to the original size can leave a panel
    stretched over its neighbors. compare the actual bounds. */
    if (!this->frame || this->badBounds || this->width != width || this->height != height ||
        getbegx(this->frame) != absX || getbegy(this->frame) != absY ||
        getmaxx(this->frame) != width || getmaxy(this->frame) != height)
    {
        this->width = width;
        this->height = height;
        if (this->isVisibleInParent) {
            this->RecreateForUpdatedDimensions();
        }
    }
    else {
        this->DestroyIfBadBounds();
    }
}

void Window::DestroyIfBadBounds() {
    if (this->CheckForBoundsError()) {
        this->badBounds = true;
        this->Destroy();
    }
}

void Window::SetSize(int width, int height) {
    this->MoveAndResize(this->x, this->y, width, height);
}

void Window::SetPosition(int x, int y) {
    this->MoveAndResize(x, y, this->width, this->height);
}

void Window::OnDimensionsChanged() {
    this->Invalidate();
}

void Window::OnVisibilityChanged(bool visible) {
    /* for subclass use */
}

void Window::OnFocusChanged(bool focused) {
    /* for subclass use */
}

void Window::OnRedraw() {
    /* for subclass use */
}

void Window::OnAddedToParent(IWindow* newParent) {
    /* for subclass use */
}

void Window::OnRemovedFromParent(IWindow* oldParent) {
    /* for subclass use */
}

void Window::OnChildVisibilityChanged(bool visible, IWindow* child) {
    /* for subclass use */
}

void Window::DecorateFrame() {
    /* for subclass use */
}

void Window::Redraw() {
    ASSERT_MAIN_THREAD();

    this->isDirty = true;

    if (!this->frame && this->IsVisibleInParent()) {
        /* a title or frame change can invalidate the panel without hiding the window. */
        this->Create();
        return;
    }
    if (!this->IsVisible()) {
        return;
    }

#if defined(__FreeBSD__) || (NCURSES_VERSION_PATCH >= 20200301)
    /* newer curses versions need the background restored before repainting. */
    this->RepaintBackground();
#endif
    this->OnRedraw();
    this->Invalidate();
    this->isDirty = false;
}

int Window::GetWidth() const {
    ASSERT_MAIN_THREAD();

    return this->width;
}

int Window::GetHeight() const {
    ASSERT_MAIN_THREAD();

    return this->height;
}

int Window::GetContentHeight() const {
    ASSERT_MAIN_THREAD();

    if (!this->drawFrame) {
        return this->height;
    }

    return this->height ? this->height - 2 : 0;
}

int Window::GetContentWidth() const {
    ASSERT_MAIN_THREAD();

    if (!this->drawFrame) {
        return this->width;
    }

    return this->width ? this->width - 2 : 0;
}

int Window::GetX() const {
    ASSERT_MAIN_THREAD();

    return this->x;
}

int Window::GetY() const {
    ASSERT_MAIN_THREAD();

    return this->y;
}

void Window::SetContentColor(Color color) {
    ASSERT_MAIN_THREAD();

    this->contentColor = (color == Color::Default)
        ? Color::ContentColorDefault : color;

    this->RepaintBackground();
    this->Redraw();
}

void Window::SetFocusedContentColor(Color color) {
    ASSERT_MAIN_THREAD();

    this->focusedContentColor = (color == Color::Default)
        ? Color::ContentColorDefault : color;

    this->RepaintBackground();
    this->Redraw();
}

void Window::SetFrameColor(Color color) {
    ASSERT_MAIN_THREAD();

    this->frameColor = (color == Color::Default)
        ? Color::FrameDefault : color;

    this->RepaintBackground();
    this->Redraw();
}

void Window::SetFocusedFrameColor(Color color) {
    ASSERT_MAIN_THREAD();

    this->focusedFrameColor = (color == Color::Default)
        ? Color::FrameFocused : color;

    this->RepaintBackground();
    this->Redraw();
}

void Window::DrawFrameAndTitle() {
    ASSERT_MAIN_THREAD();

    box(this->frame, 0, 0);

    /* draw the title, if one is specified */
    size_t titleLen = u8len(this->title);
    if (titleLen > 0) {
        int max = this->width - 4; /* 4 = corner + space + space + corner */
        if (max > 3) { /* 3 = first character plus ellipse (e.g. 'F..')*/
            std::string adjusted = " " + text::Ellipsize(this->title, (size_t) max - 2) + " ";
            wmove(this->frame, 0, 2);
            checked_waddstr(this->frame, adjusted.c_str());
        }
    }

    this->DecorateFrame();
}

void Window::RepaintBackground() {
    ASSERT_MAIN_THREAD();

    bool focused = IsFocused();

    if (this->drawFrame &&
        this->frameColor != Color::Default &&
        this->frame &&
        this->content != this->frame)
    {
        werase(this->frame);
        wbkgd_internal(this->frame, focused? this->focusedFrameColor : this->frameColor);
        this->DrawFrameAndTitle();
    }

    if (this->content) {
        werase(this->content);
        wbkgd_internal(this->content, focused ? this->focusedContentColor : this->contentColor);
    }

    this->Invalidate();
}

WINDOW* Window::GetContent() const {
    ASSERT_MAIN_THREAD();

    return this->content;
}

WINDOW* Window::GetFrame() const {
    ASSERT_MAIN_THREAD();

    return this->frame;
}

int Window::GetFocusOrder() {
    ASSERT_MAIN_THREAD();

    return this->focusOrder;
}

void Window::SetFocusOrder(int order) {
    ASSERT_MAIN_THREAD();

    this->focusOrder = order;
}

void Window::Show() {
    ASSERT_MAIN_THREAD();

    this->isVisibleInParent = true;
    if (this->parent && !this->parent->IsVisible()) {
        return;
    }

    if (!this->frame) {
        this->RecreateForUpdatedDimensions();
    }
    else if (this->isDirty) {
        this->Redraw();
    }
}

void Window::Recreate() {
    this->Destroy();
    this->Create();
}

void Window::OnParentVisibilityChanged(bool visible) {
    if (!visible && this->isVisibleInParent) {
        if (this->framePanel) {
            this->Destroy();
        }
    }
    else if (visible && this->isVisibleInParent) {
        if (this->framePanel) {
            this->Redraw();
        }
        else {
            this->Recreate();
        }
    }
}

bool Window::CheckForBoundsError() {
    if (this->parent && ((Window *) this->parent)->CheckForBoundsError()) {
        return true;
    }

    int const screenCy = Screen::GetHeight();
    int const screenCx = Screen::GetWidth();

    int const cx = this->GetWidth();
    int const cy = this->GetHeight();

    if (cx <= 0 || cy <= 0) {
        return true;
    }

    if (cx > screenCx || cy > screenCy) {
        return true;
    }

    if (this->drawFrame && (cx < 3 || cy < 3)) {
        /* if a frame is visible, the minimum x and y dimensions are
        2 cells -- the left+right (and top+bottom) border, plus the
        content area (at least 1 cell) */
        return true;
    }

    if (!this->parent) {
        return false;
    }

    const int parentWidth = this->parent->GetContentWidth();
    const int parentHeight = this->parent->GetContentHeight();

    if (this->width > parentWidth || this->height > parentHeight) {
        return true;
    }

    const int right = this->x + cx;
    const int bottom = this->y + cy;

    if (right > parentWidth || bottom > parentHeight) {
        return true;
    }

    return false;
}

int Window::GetAbsoluteX() const {
    ASSERT_MAIN_THREAD();

    return this->parent
        ? this->parent->GetAbsoluteX() + (this->parent->IsFrameVisible() ? 1 : 0) + this->x
        : this->x;
}

int Window::GetAbsoluteY() const {
    ASSERT_MAIN_THREAD();

    return this->parent
        ? this->parent->GetAbsoluteY() + (this->parent->IsFrameVisible() ? 1 : 0) + this->y
        : this->y;
}

void Window::SetFrameTitle(const std::string& title) {
    ASSERT_MAIN_THREAD();

    this->title = title;
    this->Destroy();
    this->Redraw();
}

std::string Window::GetFrameTitle() const {
    ASSERT_MAIN_THREAD();

    return this->title;
}

void Window::Create() {
    ASSERT_MAIN_THREAD();

    assert(this->frame == nullptr);
    assert(this->content == nullptr);
    assert(this->framePanel == nullptr);
    assert(this->contentPanel == nullptr);

    if (this->parent && !this->parent->IsVisible()) {
        return;
    }

    this->badBounds = this->CheckForBoundsError();

    if (this->badBounds) {
        this->Destroy();
        return;
    }

    /* each framed ancestor offsets its children by one cell, including nested layouts. */
    const int top = this->GetAbsoluteY();
    const int left = this->GetAbsoluteX();
    this->frame = newwin(this->height, this->width, top, left);

    if (this->frame) { /* can fail if the screen size is too small. */
        /* create the corresponding panel. required for z-ordering. */

        this->framePanel = new_panel(this->frame);

        /* if we were asked not to draw a frame, we'll set the frame equal to
        the content view, and use the content views colors*/

        if (!this->drawFrame) {
            this->content = this->frame;
            this->RepaintBackground();
        }

        /* otherwise we'll draw a box around the frame, and create a content
        sub-window inside */

        else {
            this->content = newwin(
                this->height - 2,
                this->width - 2,
                top + 1,
                left + 1);

            if (!this->content) {
                /* should never happen. if there's enough room for this->frame,
                there's enough room for this->content */
                this->Destroy();
                return;
            }

            this->contentPanel = new_panel(this->content);
            this->RepaintBackground();
            this->DrawFrameAndTitle();
        }

        this->Show();
        this->Debounce(kNotifyVisibilityChangedMessageId);
    }
}

void Window::Hide() {
    ASSERT_MAIN_THREAD();

    this->Blur();
    this->isVisibleInParent = false;
    if (this->frame) {
        this->Destroy();
    }
}

void Window::Destroy() {
    ASSERT_MAIN_THREAD();

    if (this->frame) {
        /* removing a panel exposes the windows below it even if none
        of them have changed since the last frame. */
        Screen::RequestUpdate();
        this->Debounce(kNotifyVisibilityChangedMessageId);
        del_panel(this->framePanel);
        delwin(this->frame);

        if (this->content != this->frame) {
            del_panel(this->contentPanel);
            delwin(this->content);
        }
    }

    this->framePanel = this->contentPanel = 0;
    this->content = this->frame = 0;
    this->isDirty = true;
}

void Window::SetFrameVisible(bool enabled) {
    ASSERT_MAIN_THREAD();

    if (enabled != this->drawFrame) {
        this->drawFrame = enabled;

        if (this->frame || this->content) {
            this->Destroy();
            this->Show();
        }
    }
}

bool Window::IsFrameVisible() {
    ASSERT_MAIN_THREAD();

    return this->drawFrame;
}

IWindow* Window::GetParent() const {
    ASSERT_MAIN_THREAD();

    return this->parent;
}

void Window::Clear() {
    ASSERT_MAIN_THREAD();

    if (this->content) {
        werase(this->content);
        wmove(this->content, 0, 0);
    }

    bool focused = this->IsFocused();
    int64_t contentColor = focused ? this->focusedContentColor : this->contentColor;
    int64_t frameColor = focused ? this->focusedFrameColor : this->frameColor;

    if (this->content == this->frame && this->frame) {
        wbkgd_internal(this->frame, contentColor);
    }
    else if (this->frame && this->content) {
        wbkgd_internal(this->frame, frameColor);
        wbkgd_internal(this->content, contentColor);
    }
}

void Window::Invalidate() {
    ASSERT_MAIN_THREAD();

    if (this->isVisibleInParent) {
        if (this->frame) {
            Screen::RequestUpdate();
        }
    }
}

void Window::Focus() {
    ASSERT_MAIN_THREAD();

    if (::focused != this) {
        if (::focused) { ::focused->Blur(); }
        ::focused = this;
        this->isDirty = true;
        this->OnFocusChanged(true);
        this->RepaintBackground();
        this->Redraw();
    }
}

void Window::Blur() {
    ASSERT_MAIN_THREAD();

    if (::focused == this) {
        ::focused = nullptr;
        this->isDirty = true;
        this->OnFocusChanged(false);
        this->RepaintBackground();
        this->Redraw();
    }
}

void Window::SetNavigationKeys(std::shared_ptr<INavigationKeys> keys) {
    ASSERT_MAIN_THREAD();

    ::keys = keys;
}

bool Window::ProcessMouseEvent(const IMouseHandler::Event& mouseEvent) {
    this->MouseEvent(this, &mouseEvent);
    return false;
}

bool Window::FocusInParent() {
    ASSERT_MAIN_THREAD();

    auto layout = dynamic_cast<ILayout*>(this->GetParent());
    if (layout) {
        return layout->SetFocus(shared_from_this());
    }
    return false;
}

/* default keys for navigating around sub-views. apps can override this shim to
provide VIM-like keybindings, if it wants... */
static class DefaultNavigationKeys : public INavigationKeys {
    public:
        virtual bool Up(const std::string& key) override { return Up() == key; }
        virtual bool Down(const std::string& key) override { return Down() == key; }
        virtual bool Left(const std::string& key) override { return Left() == key; }
        virtual bool Right(const std::string& key) override { return Right() == key; }
        virtual bool Next(const std::string& key) override { return Next() == key; }
        virtual bool Prev(const std::string& key) override { return Prev() == key; }
        virtual bool Mode(const std::string& key) override { return Mode() == key; }
        virtual bool PageUp(const std::string& key) override { return PageUp() == key; }
        virtual bool PageDown(const std::string& key) override { return PageDown() == key; }
        virtual bool Home(const std::string& key) override { return Home() == key; }
        virtual bool End(const std::string& key) override { return End() == key; }

        virtual std::string Up() override { return "KEY_UP"; }
        virtual std::string Down() override { return "KEY_DOWN"; }
        virtual std::string Left() override { return "KEY_LEFT"; }
        virtual std::string Right() override { return "KEY_RIGHT"; }
        virtual std::string Next() override { return "KEY_TAB"; }
        virtual std::string Prev() override { return "KEY_BTAB"; }
        virtual std::string Mode() override  { return "^["; }
        virtual std::string PageUp() override { return "KEY_PPAGE"; }
        virtual std::string PageDown() override { return "KEY_NPAGE"; }
        virtual std::string Home() override { return "KEY_HOME"; }
        virtual std::string End() override { return "KEY_END"; }
} defaultNavigationKeys;

INavigationKeys& Window::NavigationKeys() {
    if (::keys) {
        return *::keys.get();
    }

    return defaultNavigationKeys;
}
