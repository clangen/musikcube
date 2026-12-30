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

#pragma once

#include <musikcore/library.hpp>

#include <cursespp/App.h>
#include <cursespp/AppLayout.h>
#include <cursespp/TextInput.h>

#include <musikcore/playback.hpp>
#include <musikcore/settings.hpp>
#include <musikcore/message.hpp>
#include <musikcore/indexer.hpp>

#include <app/util/ConsoleLogger.h>
#include <app/util/LibraryConnections.h>
#include <app/util/LibraryMode.h>
#include <app/window/LibraryHeaderWindow.h>
#include <app/util/UpdateCheck.h>

#include <sigslot/sigslot.h>
#include <optional>

namespace musik {
    namespace cube {
        class SettingsLayout;
        class VisualizerLayout;
        class LibraryLayout;
        class LibraryNotConnectedLayout;
        class MainLayout : public cursespp::AppLayout {
            public:
                DELETE_CLASS_DEFAULTS(MainLayout)

                MainLayout(
                    cursespp::App& app,
                    ConsoleLogger* logger,
                    musik::core::api::Context& musikcore);

                virtual ~MainLayout();

                void Start();
                void Shutdown();
                bool CanControlPlayback() const;

                /* IWindow */
                bool KeyPress(const std::string& key) override;
                void OnLayout() override;
                void OnChildVisibilityChanged(bool visible, cursespp::IWindow* child) override;
                void ProcessMessage(musik::core::runtime::IMessage &message) override;

            private:
                void OnIndexerEvent(mc_indexer_event_type event, int updates);
                void CancelIndexerRefresh();
                void RefreshIndexerViews(mc_indexer_event_type event, int updates);
                void UpdateWindowTitle();
                void TogglePause(std::optional<mc_playback_transport_state> retryState = std::nullopt);
                void OnLibraryChanged(bool libraryChanged);
                void ConfirmPendingPlaylistEdits(std::function<void()> next);
                void SelectLibrary(ServerId id);
                void SetDaemonMode(bool enabled);

                bool IsLibraryConnected();

                void RunUpdateCheck();
                void SetInitialLayout();
                LayoutPtr ResolveLibraryLayout();
                void CloseLibraryLayout();
                void SwitchToPlayQueue();

                cursespp::IWindowPtr FocusedBar() override;
                void UpdateLibraryHeader();
                void RefreshCommandBar() override;

                musik::core::api::Settings prefs { MC_SETTINGS_APPLICATION };
                LibraryConnections connections;
                std::shared_ptr<LibraryHeaderWindow> libraryHeader;
                std::shared_ptr<cursespp::LayoutBase> consoleLayout;
                std::shared_ptr<VisualizerLayout> visualizerLayout;
                std::shared_ptr<LibraryLayout> libraryLayout;
                std::shared_ptr<LibraryNotConnectedLayout> libraryNotConnectedLayout;
                std::shared_ptr<SettingsLayout> settingsLayout;
                std::shared_ptr<cursespp::LayoutBase> hotkeysLayout;
                std::shared_ptr<cursespp::LayoutBase> lyricsLayout;
                musik::core::api::Playback playback;
                int syncUpdateCount;
                std::optional<int> pendingIndexerProgress;
                musik::core::api::Context& musikcore;
                musik::core::api::Listener libraryListener;
                musik::core::api::Listener playlistListener;
                musik::core::api::Listener indexerListener;
                musik::core::api::Listener playbackListener;
                UpdateCheck updateCheck;
        };
    }
}
