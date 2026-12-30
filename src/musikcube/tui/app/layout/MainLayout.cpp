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
#include <musikcore/log.hpp>
#include <musikcore/common/InternalSettingKeys.h>

#include <musikcore/settings.hpp>

#include <cursespp/Colors.h>
#include <cursespp/ToastOverlay.h>

#include <musikcore/message.hpp>
#include <musikcore/common/version.h>
#include <musikcube-revision.h>

#include <app/overlay/RemoteLibrariesOverlay.h>
#include <app/util/Messages.h>
#include <app/util/SettingKeys.h>
#include <app/layout/ConsoleLayout.h>
#include <app/layout/LyricsLayout.h>
#include <app/layout/LibraryLayout.h>
#include <app/layout/LibraryNotConnectedLayout.h>
#include <app/layout/SettingsLayout.h>
#include <app/layout/LocalLibrarySettingsLayout.h>
#include <app/layout/HotkeysLayout.h>
#include <app/util/Hotkeys.h>

#include "MainLayout.h"

using namespace musik;
using namespace musik::cube;
using namespace musik::core;
using namespace musik::core::runtime;
using namespace cursespp;

MainLayout::MainLayout(cursespp::App& app, ConsoleLogger* logger, api::Context& musikcore)
: AppLayout(app)
, connections(musikcore, [this](bool changed) { this->OnLibraryChanged(changed); })
, playback(musikcore.GetPlayback())
, syncUpdateCount(0)
, musikcore(musikcore) {
    /* defer creating `LibraryLayout` until the selected library is ready. */
    this->libraryNotConnectedLayout = std::make_shared<LibraryNotConnectedLayout>(musikcore, this->connections);
    this->lyricsLayout = std::make_shared<LyricsLayout>(musikcore);
    this->consoleLayout = std::make_shared<ConsoleLayout>(logger);
    this->settingsLayout = std::make_shared<SettingsLayout>(app, musikcore);
    this->hotkeysLayout = std::make_shared<HotkeysLayout>();

    this->libraryTabs = std::make_shared<LibraryTabsWindow>([this](ServerId id) {
        if (this->FocusedBar()) {
            this->BlurBar();
        }
        if (id != this->connections.Active() || !this->connections.Ready()) {
            this->ConfirmPendingPlaylistEdits([this, id] {
                this->Post(message::SelectLibrary, id);
            });
        }
    });
    this->libraryTabs->Hide();
    this->AddWindow(this->libraryTabs);
    this->CommandBar()->SetChangedCallback([this](const std::string& key) {
        if (this->libraryTabs->IsFocused()) {
            this->BlurBar();
        }
        if (key == App::Instance().GetQuitKey()) {
            App::Instance().Quit();
        }
        else {
            this->KeyPress(key);
        }
    });
    this->SetAutoHideCommandBar(this->prefs.GetBool(prefs::keys::AutoHideCommandBar, false));

    this->RunUpdateCheck();
}

MainLayout::~MainLayout() {
    this->Shutdown();
    this->updateCheck.Cancel();
}

void MainLayout::RefreshCommandBar() {
    AppLayout::RefreshCommandBar();
    if (this->GetLayout()) {
        this->CommandBar()->AddShortcut(App::Instance().GetQuitKey(), _TSTR("shortcuts_quit"));
    }
}

void MainLayout::UpdateLibraryTabs() {
    const auto mode = GetLibraryMode(this->connections, this->prefs);
    const bool syncing =
        mode != LibraryMode::LocalViaDaemon && api::Indexer(this->musikcore).State() == MC_INDEXER_INDEXING;
    std::string status;
    if (!this->connections.Profiles().empty()) {
        this->libraryTabs->SetTabs(this->connections, syncing);
    }
    else if (mode == LibraryMode::LocalViaDaemon && this->IsLibraryConnected()) {
        status = _TSTR("library_local_daemon_connected_banner");
    }
    else if (syncing) {
        status = this->syncUpdateCount > 0
            ? u8fmt(_TSTR("main_syncing_banner"), this->syncUpdateCount)
            : _TSTR("main_syncing_banner_start");
    }
    this->CommandBar()->SetStatus(status, Color::ShortcutRowDefault);
}

void MainLayout::OnLayout() {
    const bool show = !this->connections.Profiles().empty();
    this->SetPadding(show ? 1 : 0, 0, 0, 0);
    if (show) {
        this->libraryTabs->MoveAndResize(0, 0, this->GetContentWidth(), 1);
        this->libraryTabs->Show();
    }
    else {
        this->libraryTabs->Hide();
    }

    this->UpdateLibraryTabs();
    AppLayout::OnLayout();
}

IWindowPtr MainLayout::FocusedBar() {
    if (this->libraryTabs && this->libraryTabs->IsFocused()) {
        return this->libraryTabs;
    }
    return AppLayout::FocusedBar();
}

bool MainLayout::KeyPress(const std::string& key) {
    if (this->libraryTabs->IsFocused()) {
        if (NavigationKeys().Down(key)) {
            this->FocusBar(this->CommandBar());
            return true;
        }
        if (NavigationKeys().Mode(key) || Hotkeys::Is(Hotkeys::FocusLibraryTabs, key)) {
            this->BlurBar();
            return true;
        }
        return this->libraryTabs->KeyPress(key);
    }
    const bool fromCommands = this->CommandBar()->IsFocused() && NavigationKeys().Up(key);
    if (this->libraryTabs->IsVisible() && (fromCommands || Hotkeys::Is(Hotkeys::FocusLibraryTabs, key))) {
        this->FocusBar(this->libraryTabs);
        return true;
    }
    if (this->GetLayout() == this->libraryNotConnectedLayout && this->connections.Active() != LocalLibrary &&
        Hotkeys::Is(Hotkeys::ViewRefresh, key))
    {
        if (!this->connections.Connecting() && this->connections.Retry() != MC_OK) {
            ShowLibraryModeError();
        }
        return true;
    }

    /* deal with top-level view switching first. */
    if (Hotkeys::Is(Hotkeys::NavigateConsole, key)) {
        this->SetLayout(this->consoleLayout);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::NavigateLyrics, key)) {
        this->Broadcast(message::JumpToLyrics);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::NavigateHotkeys, key)) {
        this->SetLayout(this->hotkeysLayout);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::NavigateLibrary, key)) {
        this->SwitchToLibraryLayout();
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::NavigateSettings, key)) {
        this->SetLayout(this->settingsLayout);
        return true;
    }
    else if (key == "M-`") {
        std::string version = u8fmt("%s %s", MUSIKCUBE_VERSION, MUSIKCUBE_VERSION_COMMIT_HASH);
        ToastOverlay::Show(u8fmt(_TSTR("console_version"), version.c_str()), -1);
        return true;
    }
    else if (this->GetLayout()->KeyPress(key)) {
        return true;
    }
    return AppLayout::KeyPress(key);
}

void MainLayout::Start() {
    MessageQueue().RegisterForBroadcasts(this->shared_from_this());
    this->libraryListener = this->musikcore.RegisterLibraryListener([this](const mc_library_event& notification) {
        /* named sessions report their own changes, including while the
        context still points to the previous library. */
        if (notification.type == MC_LIBRARY_CHANGED &&
            GetLibraryMode(this->connections, this->prefs) == LibraryMode::LocalViaDaemon)
        {
            this->OnLibraryChanged(true);
        }
    });
    this->playlistListener = this->musikcore.RegisterPlaylistListener([this](const mc_playlist_event& notification) {
        if (this->libraryLayout && notification.type <= MC_PLAYLIST_DELETED) {
            this->libraryLayout->OnPlaylistChanged(notification);
        }
    });
    this->playbackListener = this->playback.RegisterListener([this](const mc_playback_event& notification) {
        this->Remove(message::RetryPause);
        if (notification.type == MC_PLAYBACK_CHANGED_TRACK) {
            this->UpdateWindowTitle();
        }
    }, { MC_PLAYBACK_CHANGED_TRACK, MC_PLAYBACK_CHANGED_TARGET });
    this->indexerListener = api::Indexer(this->musikcore).RegisterListener([this](const mc_indexer_event& notification) {
        if (notification.type <= MC_INDEXER_CANCELLED) {
            this->OnIndexerEvent(notification.type, notification.payload.updates);
        }
    });
    const auto result = this->connections.Restore();
    if (GetLibraryMode(this->connections, this->prefs) == LibraryMode::Local &&
        this->prefs.GetBool(MC_SETTING_KEY_SYNC_ON_STARTUP, true))
    {
        api::Indexer(this->musikcore).Schedule(MC_INDEXER_SCAN_ALL);
    }
    this->SetInitialLayout();
    if (result != MC_OK) {
        ShowLibraryModeError();
    }
    this->UpdateWindowTitle();
    this->musikcore.Dispatch();
}

void MainLayout::Shutdown() {
    this->Remove(message::RetryPause);
    this->CancelIndexerRefresh();
    this->playbackListener.UnregisterListener();
    this->indexerListener.UnregisterListener();
    this->libraryListener.UnregisterListener();
    this->playlistListener.UnregisterListener();
    this->CloseLibraryLayout();
    this->connections.Shutdown();
    this->musikcore.Shutdown();
    MessageQueue().Remove(nullptr, message::DispatchCoreRequests);
    MessageQueue().UnregisterForBroadcasts(this);
}

void MainLayout::TogglePause(std::optional<mc_playback_transport_state> retryState) {
    if (!this->CanControlPlayback()) {
        return;
    }
    /* a second press cancels a toggle that has yet to take effect. */
    if (!retryState && this->MessageQueue().Remove(this, message::RetryPause)) {
        return;
    }

    const bool local = this->playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL;
    const auto state = local ? this->playback.State() : std::nullopt;
    if (retryState && (!state || state->transport_state != *retryState)) {
        return;
    }

    /* a remote toggle belongs to the server. locally, repeat only the
    requested operation so another controller cannot reverse the result. */
    auto command = MC_PLAYBACK_TOGGLE_PAUSE;
    if (state) {
        command = state->transport_state == MC_PLAYBACK_PLAYING ? MC_PLAYBACK_PAUSE : MC_PLAYBACK_RESUME;
    }
    const auto result = this->playback.Control(command);
    if (result == MC_ERROR_IN_FLIGHT && state && !retryState) {
        /* a paced write can outlast the control wait. there is no public
        write notification, so give the UI a turn and try just once. */
        constexpr int retryDelayMs = 50;
        this->Post(message::RetryPause, state->transport_state, 0, retryDelayMs);
    }
    else if (result != MC_OK) {
        ToastOverlay::Show(_TSTR(result == MC_ERROR_IN_FLIGHT ? "transport_busy" : "transport_control_failed"));
    }
}

void MainLayout::ProcessMessage(musik::core::runtime::IMessage &message) {
    const int type = message.Type();

    if (type == message::SelectLibrary) {
        this->SelectLibrary(static_cast<ServerId>(message.UserData1()));
    }
    else if (type == message::ConfigureLocalLibrary) {
        const bool daemon = GetLibraryMode(this->connections, this->prefs) == LibraryMode::LocalViaDaemon;
        App::Overlays().Push(std::make_shared<LocalLibrarySettingsLayout>(
            this->musikcore, daemon, [this](bool enabled) {
                this->ConfirmPendingPlaylistEdits([this, enabled] {
                    this->Post(message::SetDaemonMode, enabled);
                });
            }));
    }
    else if (type == message::ConfigureRemoteLibraries) {
        RemoteLibrariesOverlay::Show(this->connections, [this](std::function<void()> change) {
            this->ConfirmPendingPlaylistEdits(std::move(change));
        });
    }
    else if (type == message::SetDaemonMode) {
        this->SetDaemonMode(message.UserData1() != 0);
    }
    else if (type == message::DispatchCoreRequests) {
        this->musikcore.Dispatch();
    }
    else if (type == message::TogglePause) {
        this->TogglePause();
    }
    else if (type == message::RetryPause) {
        this->TogglePause(static_cast<mc_playback_transport_state>(message.UserData1()));
    }
    else if (type == message::RefreshIndexerProgress) {
        const auto updates = this->pendingIndexerProgress;
        this->pendingIndexerProgress.reset();
        if (updates && GetLibraryMode(this->connections, this->prefs) == LibraryMode::Local &&
            api::Indexer(this->musikcore).State() == MC_INDEXER_INDEXING)
        {
            this->RefreshIndexerViews(MC_INDEXER_PROGRESS, *updates);
        }
    }
    else if (type == message::HotkeysChanged) {
        this->RefreshCommandBar();
        this->UpdateLibraryTabs();
    }
    else if (type == message::JumpToConsole) {
        this->SetLayout(this->consoleLayout);
    }
    else if (type == message::JumpToSettings) {
        this->SetLayout(this->settingsLayout);
    }
    else if (type == message::JumpToLyrics) {
        this->SetLayout(this->lyricsLayout);
    }
    else if (type == message::JumpToHotkeys) {
        this->SetLayout(this->hotkeysLayout);
    }
    else if (type == message::JumpToLibrary) {
        this->SwitchToLibraryLayout();
    }
    else if (type == message::JumpToPlayQueue) {
        this->SwitchToPlayQueue();
    }
    else {
        LayoutBase::ProcessMessage(message);
    }
}

bool MainLayout::CanControlPlayback() const {
    return this->connections.CanControlPlayback() && this->playback.Status().availability == MC_PLAYBACK_READY;
}

void MainLayout::ConfirmPendingPlaylistEdits(std::function<void()> next) {
    if (this->libraryLayout) {
        this->libraryLayout->ConfirmPendingPlaylistEdits(std::move(next));
    }
    else {
        next();
    }
}

void MainLayout::SelectLibrary(ServerId id) {
    if (GetLibraryMode(this->connections, this->prefs) == LibraryMode::LocalViaDaemon) {
        const auto result = LeaveDaemonMode(this->musikcore, this->prefs);
        this->OnLibraryChanged(true);
        if (result != MC_OK) {
            ShowLibraryModeError();
            return;
        }
    }
    if (this->connections.Select(id) != MC_OK) {
        ShowLibraryModeError();
    }
}

void MainLayout::SetDaemonMode(bool enabled) {
    if (!enabled) {
        this->SelectLibrary(LocalLibrary);
        return;
    }

    if (this->connections.Select(LocalLibrary) != MC_OK ||
        EnterDaemonMode(this->musikcore, this->prefs) != MC_OK)
    {
        ShowLibraryModeError();
    }
    else {
        ShowLocalDaemonInformation();
    }
    this->OnLibraryChanged(true);
}

bool MainLayout::IsLibraryConnected() {
    return this->connections.Ready() && this->musikcore.GetLibraryStatus().state == MC_LIBRARY_CONNECTED;
}

void MainLayout::SetInitialLayout() {
    if (this->connections.Active() != LocalLibrary || this->musikcore.GetLibraryStatus().configured) {
        this->SwitchToLibraryLayout();
    }
    else {
        this->SetLayout(this->settingsLayout);
    }
}

void MainLayout::SwitchToPlayQueue() {
    if (this->IsLibraryConnected()) {
        this->SwitchToLibraryLayout();
        if (this->libraryLayout) {
            this->libraryLayout->KeyPress(Hotkeys::Get(Hotkeys::NavigateLibraryPlayQueue));
        }
    }
}

void MainLayout::SwitchToLibraryLayout() {
    if (this->IsLibraryConnected()) {
        if (!this->libraryLayout) {
            const auto selected = this->musikcore.GetLibrary();
            if (!selected) {
                this->SetLayout(this->libraryNotConnectedLayout);
                return;
            }
            this->libraryLayout =
                std::make_shared<LibraryLayout>(this->musikcore, this->connections.OpenLayoutSettings());
        }
        this->SetLayout(this->libraryLayout);
    }
    else {
        this->CloseLibraryLayout();
        this->SetLayout(this->libraryNotConnectedLayout);
    }
}

void MainLayout::CloseLibraryLayout() {
    if (this->libraryLayout) {
        this->libraryLayout->Shutdown();
        this->libraryLayout.reset();
    }
}

void MainLayout::OnLibraryChanged(bool libraryChanged) {
    if (!this->GetLayout()) {
        return;
    }
    if (this->GetLayout() == this->libraryNotConnectedLayout) {
        this->libraryNotConnectedLayout->UpdateErrorText();
    }
    if (!libraryChanged) {
        if (this->libraryTabs->IsVisible() && !this->connections.Profiles().empty()) {
            this->UpdateLibraryTabs();
        }
        else {
            this->Layout();
        }
        return;
    }
    this->Remove(message::RetryPause);
    this->CancelIndexerRefresh();
    const auto currentLayout = this->GetLayout();
    const bool showingLibrary = currentLayout == this->libraryLayout ||
        currentLayout == this->libraryNotConnectedLayout;

    /* disconnect and reconnect can arrive together. retire the old view either way. */
    this->CloseLibraryLayout();

    if (showingLibrary) {
        this->SwitchToLibraryLayout();
    }
    this->Layout();
}

void MainLayout::OnIndexerEvent(mc_indexer_event_type event, int updates) {
    if (GetLibraryMode(this->connections, this->prefs) != LibraryMode::Local) {
        /* a local scan can finish while the user browses a remote library. */
        if (event != MC_INDEXER_PROGRESS) {
            this->UpdateLibraryTabs();
        }
        return;
    }

    if (event == MC_INDEXER_PROGRESS) {
        constexpr int refreshIntervalMs = 10000;
        /* keep the newest count without moving the deadline during a busy scan. */
        if (!this->pendingIndexerProgress) {
            this->Post(message::RefreshIndexerProgress, 0, 0, refreshIntervalMs);
        }
        this->pendingIndexerProgress = updates;
        return;
    }

    /* start and terminal events render immediately and supersede queued progress. */
    this->CancelIndexerRefresh();
    this->RefreshIndexerViews(event, updates);
}

void MainLayout::CancelIndexerRefresh() {
    if (this->pendingIndexerProgress) {
        this->Remove(message::RefreshIndexerProgress);
        this->pendingIndexerProgress.reset();
    }
}

void MainLayout::RefreshIndexerViews(mc_indexer_event_type event, int updates) {
    this->syncUpdateCount = updates;
    if (this->libraryLayout) {
        this->libraryLayout->OnIndexerEvent(event, updates);
    }
    this->Layout();
}

void MainLayout::UpdateWindowTitle() {
    if (this->prefs.GetBool(cube::prefs::keys::DisableWindowTitleUpdates,
        cube::prefs::defaults::DisableWindowTitleUpdates))
    {
        return;
    }

    try {
        const auto track = this->playback.CurrentTrackMetadata();
        if (!track) {
            App::Instance().SetTitle("musikcube");
            return;
        }

        App::Instance().SetTitle("musikcube [" + std::string(track->Artist()) +
            " - " + std::string(track->Title()) + "]");
    }
    catch (const api::Error& error) {
        musik::core::api::WriteLog(MC_LOG_ERROR, "MainLayout", error.what());
    }
}

void MainLayout::RunUpdateCheck() {
#ifndef DISABLE_UPDATE_CHECK
    if (!prefs.GetBool(cube::prefs::keys::AutoUpdateCheck, true)) {
        return;
    }

    this->updateCheck.Run([](bool updateRequired, std::string version, std::string url) {
        if (updateRequired) {
            UpdateCheck::ShowUpgradeAvailableOverlay(version, url);
        }
    });
#endif
}
