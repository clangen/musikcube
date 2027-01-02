#pragma once

#include <app/util/LibraryConnections.h>
#include <cursespp/Window.h>
#include <functional>
#include <string>
#include <vector>

namespace musik { namespace cube {
    class LibraryHeaderWindow : public cursespp::Window {
    public:
        enum class LocalState { Ready, Syncing, DaemonConnected, DaemonOffline };

        LibraryHeaderWindow(LibraryConnections& connections, std::function<void(LibraryId)> select);

        void Update(LocalState state, int tracksProcessed);
        bool HasTabs() const { return !this->tabs.empty(); }

        bool KeyPress(const std::string& key);
        bool ProcessMouseEvent(const cursespp::IMouseHandler::Event& event) override;
        void ProcessMessage(core::runtime::IMessage& message) override;

    protected:
        void OnFocusChanged(bool focused) override;
        void OnRedraw() override;

    private:
        static constexpr int AdvanceSpinner = 1;

        enum class TabStatus { Connected, Disconnected, Syncing };

        struct Tab {
            LibraryId id;
            std::string label;
            TabStatus status;
        };

        struct Button {
            LibraryId id;
            int left;
            int right;
        };

        void UpdateTabs(LocalState state);

        LibraryConnections& connections;
        std::function<void(LibraryId)> select;
        std::string banner;
        std::vector<Tab> tabs;
        std::vector<Button> buttons;
        size_t selected = 0;
        size_t cursor = 0;
        size_t spinnerFrame = 0;
    };
} }
