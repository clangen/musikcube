#include <stdafx.h>
#include <cursespp/LayoutBase.h>
#include <cursespp/RawOutputWindow.h>
#include <cursespp/Screen.h>

#include "../support/check.h"

#include <clocale>
#include <cstdio>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

namespace {
    using namespace cursespp;

    class Child final : public Window {
    public:
        std::vector<bool> TakeEvents() { return std::exchange(this->events, {}); }
        int Redraws() const { return this->redraws; }

    protected:
        void OnVisibilityChanged(bool visible) override { this->events.push_back(visible); }
        void OnRedraw() override { ++this->redraws; }

    private:
        std::vector<bool> events;
        int redraws { 0 };
    };

    bool checkVisibility() {
        auto parent = std::make_shared<LayoutBase>();
        auto child = std::make_shared<Child>();
        const auto check = [&](bool visible, const std::vector<bool>& events) {
            /* the parent's notification can enqueue the child's for the next dispatch. */
            Window::DispatchMessages();
            Window::DispatchMessages();
            bool ok = TEST_CHECK(child->IsVisible() == visible);
            ok &= TEST_CHECK((child->GetContent() != nullptr) == visible);
            ok &= TEST_CHECK(child->TakeEvents() == events);
            return ok;
        };

        parent->MoveAndResize(0, 0, 30, 10);
        parent->Show();
        child->MoveAndResize(0, 0, 20, 6);
        parent->AddWindow(child);
        /* a shortcut can close a layout before its first visibility
        notification. its children must still leave the panel stack. */
        parent->Hide();
        bool ok = TEST_CHECK(check(false, {}));
        parent->Show();
        ok &= TEST_CHECK(check(true, { true }));
        parent->Hide();
        parent->Show();
        ok &= TEST_CHECK(check(true, {}));

        parent->Hide();
        ok &= TEST_CHECK(child->IsVisibleInParent());
        ok &= TEST_CHECK(!child->IsVisible());
        ok &= TEST_CHECK(check(false, { false }));
        child->MoveAndResize(0, 0, 21, 6);
        ok &= TEST_CHECK(check(false, {}));
        parent->Show();
        ok &= TEST_CHECK(check(true, { true }));

        child->MoveAndResize(0, 0, 31, 6);
        ok &= TEST_CHECK(!child->IsVisibleInParent());
        ok &= TEST_CHECK(check(false, { false }));
        child->MoveAndResize(0, 0, 20, 6);
        ok &= TEST_CHECK(check(true, { true }));

        child->Hide();
        child->Show();
        ok &= TEST_CHECK(check(true, {}));
        child->Hide();
        ok &= TEST_CHECK(!child->IsVisibleInParent());
        ok &= TEST_CHECK(check(false, { false }));
        child->SetSize(22, 7);
        child->SetPosition(1, 1);
        ok &= TEST_CHECK(check(false, {}));
        parent->Hide();
        ok &= TEST_CHECK(check(false, {}));
        parent->Show();
        ok &= TEST_CHECK(check(false, {}));
        parent->Hide();
        child->Show();
        ok &= TEST_CHECK(child->IsVisibleInParent());
        ok &= TEST_CHECK(check(false, {}));
        parent->Show();
        ok &= TEST_CHECK(check(true, { true }));
        /* the app may still hold the old focus when a dialog goes away.
        losing focus must not recreate a panel for the detached child. */
        child->Focus();
        parent->Hide();
        parent.reset();
        child->Blur();
        ok &= TEST_CHECK(check(false, { false }));

        /* quitting with a focused dialog can destroy the layout without
        a preceding hide. callbacks into the dialog are no longer safe. */
        parent = std::make_shared<LayoutBase>();
        parent->MoveAndResize(0, 0, 30, 10);
        parent->Show();
        parent->AddWindow(child);
        child->Focus();
        const int redraws = child->Redraws();
        parent.reset();
        ok &= TEST_CHECK(child->Redraws() == redraws);
        ok &= TEST_CHECK(!child->IsFocused() && !child->IsVisible());
        return ok;
    }

    bool checkNativeColors() {
        Colors::Init(Colors::RGB);
        RawOutputWindow panel;
        panel.MoveAndResize(0, 0, 1, 1);
        panel.Show();
        const ColorCell blue {
            .glyph = L'A',
            .fg = 0x000033,
        };
        panel.Draw({ &blue, 1 });
        const auto cell = mvwinch(panel.GetContent(), 0, 0);
        short fg, bg;
        return TEST_CHECK(!Screen::SupportsRawOutput()) &&
            TEST_CHECK(pair_content(PAIR_NUMBER(cell), &fg, &bg) == OK) &&
            TEST_CHECK(fg == Colors::PaletteIndex(blue.fg));
    }

    bool paintPanels(bool raw) {
        use_default_colors();
        init_pair(Color::ContentColorDefault, COLOR_WHITE, COLOR_BLUE);
        auto present = [] {
            Screen::Flush(nullptr);
            std::fputc('\f', stdout);
            std::fflush(stdout);
        };

        Window base;
        base.SetFrameVisible(false);
        base.MoveAndResize(0, 0, 30, 10);
        base.Show();
        present();

        RawOutputWindow left, right;
        left.MoveAndResize(1, 2, 8, 3);
        left.Show();
        right.MoveAndResize(6, 2, 6, 3);
        right.Show();
        const auto fill = [](RawOutputWindow& panel, wchar_t glyph) {
            std::vector<ColorCell> cells(panel.GetWidth() * panel.GetHeight(),
                ColorCell {
                    .glyph = glyph,
                    .fg = 0xf91c12,
                    .bg = 0x1820ff,
                });
            cells.front() = ColorCell {
                .glyph = glyph,
                .fg = 0xf91c12,
            };
            cells[1].bg = 0;
            panel.Draw(cells);
        };
        fill(left, L'A');
        fill(right, L'B');
        bool ok = TEST_CHECK(RawOutputWindow::GetRawPanelCount() == (raw ? 2 : 0));
        present();

        Window dialog;
        dialog.SetFrameVisible(false);
        dialog.MoveAndResize(4, 3, 6, 1);
        dialog.Show();
        mvwaddstr(dialog.GetContent(), 0, 2, "hi");
        present();
        fill(left, L'C');
        ok &= TEST_CHECK(!raw || !is_wintouched(left.GetContent()));
        present();
        dialog.Hide();
        present();
        left.BringToTop();
        left.Invalidate();
        present();
        init_pair(Color::ContentColorDefault, COLOR_WHITE, -1);
        left.MoveAndResize(2, 2, 3, 3);
        fill(left, L'D');
        ok &= TEST_CHECK(RawOutputWindow::GetRawPanelCount() == (raw ? 2 : 0));
        present();
        present();
        Screen::SetFrozen(true);
        present();
        Screen::SetFrozen(false);
        present();
        left.Hide();
        ok &= TEST_CHECK(RawOutputWindow::GetRawPanelCount() == (raw ? 1 : 0));
        right.Hide();
        ok &= TEST_CHECK(RawOutputWindow::GetRawPanelCount() == 0);
        present();
        return ok;
    }
}

int main(int argc, char** argv) {
    const bool panels = argc > 1;
    std::setlocale(LC_ALL, "");
    auto screen = newterm(panels ? argv[1] : "xterm", stdout, stdin);
    if (!TEST_CHECK(screen != nullptr)) {
        return 1;
    }
    bool ok = true;
    if (argc > 2 && !std::strcmp(argv[2], "--native-colors")) {
        ok = checkNativeColors();
    }
    else if (panels) {
        start_color();
        curs_set(0);
        ok = paintPanels(argc > 2);
    }
    else {
        ok = checkVisibility();
    }
    endwin();
    delscreen(screen);
    return ok ? 0 : 1;
}
