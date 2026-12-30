#pragma once

#include <app/util/LibraryConnections.h>
#include <cursespp/Window.h>
#include <functional>
#include <string>
#include <vector>

namespace musik { namespace cube {
    class LibraryTabsWindow : public cursespp::Window {
    public:
        explicit LibraryTabsWindow(std::function<void(ServerId)> select);

        void SetTabs(const LibraryConnections& connections, bool syncing);
        bool KeyPress(const std::string& key);
        bool ProcessMouseEvent(const cursespp::IMouseHandler::Event& event) override;

    protected:
        void OnFocusChanged(bool focused) override;
        void OnRedraw() override;

    private:
        struct Tab {
            ServerId id;
            std::string label;
            bool connected;
        };

        struct Button {
            ServerId id;
            int left;
            int right;
        };

        std::function<void(ServerId)> select;
        std::vector<Tab> tabs;
        std::vector<Button> buttons;
        size_t selected = 0;
        size_t cursor = 0;
    };
} }
