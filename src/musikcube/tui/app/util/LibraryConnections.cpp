#include "LibraryConnections.h"
#include "AsyncCallbackScope.h"
#include "Locale.h"
#include <musikcore/common/InternalSettingKeys.h>
#include <musikcore/library/remote-session.hpp>
#include <musikcore/log.hpp>
#include <musikcore/playback.hpp>
#include <algorithm>
#include <utility>

namespace api = musik::core::api;
using namespace musik::cube;

struct LibraryConnections::Connection {
    explicit Connection(const SavedRemoteLibrary& profile)
    : session(profile.Options()) {}

    mc_result Disconnect() {
        const auto result = this->session.Disconnect();
        if (result == MC_OK) {
            /* keep the session for queued tracks that can recover on retry. */
            this->attempt.Invalidate();
            this->pending = false;
            this->disconnected = true;
        }
        return result;
    }

    api::RemoteSession session;
    api::Listener listener;
    AsyncCallbackScope attempt;
    bool pending = false;
    bool disconnected = false;
    std::string detail;
};

LibraryConnections::LibraryConnections(api::Context& context, std::function<void(bool libraryChanged)> changed)
: context(context)
, changed(std::move(changed)) {
}

LibraryConnections::~LibraryConnections() = default;

bool LibraryConnections::HasRemoteTabs() const {
    return this->TabOrder().size() > 1;
}

const SavedRemoteLibrary* LibraryConnections::FindTab(ServerId id) const {
    const auto found = std::ranges::find(this->Profiles(), id, &SavedRemoteLibrary::id);
    return found == this->Profiles().end() || !found->showTab ? nullptr : &*found;
}

mc_result LibraryConnections::Restore() {
    try {
        const api::Settings prefs(MC_SETTINGS_APPLICATION);
        *this->settings = RemoteLibrarySettings::Read();
        const auto selected = this->settings->selected;
        if (!prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL) && this->FindTab(selected)) {
            this->active = selected;
        }

        /* background sessions can restore queued tracks without changing the
        selected library or leaving daemon mode. */
        for (const auto& profile : this->Profiles()) {
            if (profile.showTab && profile.id != this->active) {
                this->Connect(profile);
            }
        }
        if (this->active != LocalLibrary) {
            return this->Activate();
        }
        this->changed(false);
        return MC_OK;
    }
    catch (const api::Error& error) {
        return error.Result();
    }
}

bool LibraryConnections::WouldReopenLibrary(const SavedRemoteLibrary& profile) const {
    if (profile.id == LocalLibrary || profile.id != this->active) {
        return false;
    }
    const auto* current = this->FindTab(profile.id);
    return current &&
        (!profile.showTab || current->controlPlayback != profile.controlPlayback || !current->SameConnection(profile));
}

mc_result LibraryConnections::Save(SavedRemoteLibrary profile) {
    const bool adding = profile.id == LocalLibrary;
    auto draft = *this->settings;
    const auto prior = std::ranges::find(draft.profiles, profile.id, &SavedRemoteLibrary::id);
    if (!adding && prior == draft.profiles.end()) {
        return MC_ERROR_NOT_FOUND;
    }
    const bool reopen = this->WouldReopenLibrary(profile);
    const bool replace = !adding && !prior->SameConnection(profile);
    const bool connect = profile.showTab && (adding || replace || !prior->showTab);
    if (adding) {
        profile.id = draft.NextId();
        draft.profiles.push_back(profile);
    }
    else {
        *prior = profile;
    }
    const auto result = draft.Save();
    if (result != MC_OK) {
        return result;
    }
    *this->settings = std::move(draft);
    if (replace) {
        this->connections.erase(profile.id);
    }
    else if (!profile.showTab && this->IsOpen(profile.id)) {
        /* release the session if it cannot stop retrying while hidden. */
        if (this->connections.at(profile.id)->Disconnect() != MC_OK) {
            api::WriteLog(MC_LOG_ERROR, "LibraryConnections",
                "releasing session after disconnect failed for profile " + std::to_string(profile.id));
            this->connections.erase(profile.id);
        }
    }

    if (reopen) {
        if (!profile.showTab) {
            this->active = LocalLibrary;
        }
        return this->Activate();
    }
    if (connect) {
        this->Connect(profile, true);
    }
    this->changed(false);
    return MC_OK;
}

mc_result LibraryConnections::Remove(ServerId id) {
    auto draft = *this->settings;
    if (!std::erase_if(draft.profiles, [id](const auto& row) { return row.id == id; })) {
        return MC_ERROR_NOT_FOUND;
    }
    const auto result = draft.Save();
    if (result != MC_OK) {
        return result;
    }
    *this->settings = std::move(draft);
    if (LayoutSettings::Remove(id) != MC_OK) {
        api::WriteLog(MC_LOG_ERROR, "LibraryConnections", "could not remove the library layout");
    }
    this->connections.erase(id);
    if (this->active == id) {
        this->active = LocalLibrary;
        return this->Activate();
    }
    this->changed(false);
    return MC_OK;
}

mc_result LibraryConnections::Select(ServerId id) {
    if (id == this->active) {
        return this->Retry();
    }
    if (id != LocalLibrary && !this->FindTab(id)) {
        return MC_ERROR_NOT_FOUND;
    }
    if (this->settings->Select(id) != MC_OK) {
        api::WriteLog(MC_LOG_WARNING, "LibraryConnections", "could not save the selected library");
    }

    this->active = id;
    return this->Activate(true);
}

mc_result LibraryConnections::SwapTabs(size_t first, size_t second) {
    auto& order = this->settings->order;
    if (first >= order.size() || second >= order.size()) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    std::swap(order[first], order[second]);
    const auto result = this->settings->Save();
    if (result != MC_OK) {
        std::swap(order[first], order[second]);
        return result;
    }
    this->changed(false);
    return MC_OK;
}

mc_result LibraryConnections::Activate(bool retry) {
    this->ready = false;
    const auto id = this->active;
    if (id == LocalLibrary) {
        auto result = this->context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL);
        if (result == MC_OK) {
            result = this->context.SelectLibrary(MC_LIBRARY_LOCAL);
        }
        this->ready = result == MC_OK;
        this->changed(true);
        return result;
    }

    const auto result = this->Connect(*this->FindTab(id), retry);
    if (result == MC_OK) {
        this->Refresh(id);
    }
    else {
        this->changed(true);
    }
    return result;
}

mc_result LibraryConnections::Connect(const SavedRemoteLibrary& profile, bool retry) {
    const auto id = profile.id;
    try {
        if (!this->connections.contains(id)) {
            auto connection = std::make_unique<Connection>(profile);
            connection->listener =
                connection->session.RegisterListener(this->context, [this, id](const mc_remote_session_event& event) {
                    auto& current = *this->connections.at(id);
                    if (!current.disconnected && !current.pending && event.payload.state == current.session.State()) {
                        this->Refresh(id);
                    }
                });
            this->connections.emplace(id, std::move(connection));
            retry = true;
        }

        auto& connection = *this->connections.at(id);
        if (retry && !connection.pending && connection.session.State() != MC_REMOTE_CONNECTED) {
            connection.detail.clear();
            connection.disconnected = false;
            connection.session.Connect(this->context,
                connection.attempt.Begin([this, id](mc_result result, mc_remote_state, std::string_view detail) {
                    auto& current = *this->connections.at(id);
                    current.pending = false;
                    if (result != MC_OK) {
                        current.detail = detail;
                    }
                    this->Refresh(id);
                }));
            connection.pending = true;
        }
    }
    catch (const api::Error& error) {
        /* failure to start one login must not block the remaining profiles. */
        api::WriteLog(MC_LOG_ERROR, "LibraryConnections",
            "could not start connection for profile " + std::to_string(id) + ": " + error.what());
        return error.Result();
    }
    return MC_OK;
}

void LibraryConnections::Refresh(ServerId id) {
    if (this->active != id) {
        /* update the tab without changing the selected library or playback destination. */
        this->changed(false);
        return;
    }

    auto& connection = *this->connections.at(id);
    const bool control = this->FindTab(id)->controlPlayback;
    if (connection.pending || connection.disconnected || connection.session.State() != MC_REMOTE_CONNECTED) {
        this->ready = false;
        if (!control && this->context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL) != MC_OK) {
            connection.detail = _TSTR("settings_playback_destination_unavailable");
        }
    }
    else {
        /* a disconnect and a new authentication can arrive together. a new
        database on this session must replace the old browsing view. */
        try {
            auto library = connection.session.OpenLibrary();
            if (this->ready) {
                auto current = this->context.GetLibrary();
                if (current && current->SameLibrary(library)) {
                    return;
                }
            }

            this->ready = false;
            const auto routed = control
                ? this->context.ConfigurePlaybackDestination(library)
                : this->context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL);
            if (routed == MC_OK) {
                this->context.SetLibrary(library);
                this->ready = true;
                connection.detail.clear();
            }
            else {
                connection.detail = _TSTR("settings_playback_destination_unavailable");
            }
        }
        catch (const api::Error& error) {
            this->ready = false;
            connection.detail = error.what();
        }
    }
    this->changed(true);
}

bool LibraryConnections::IsOpen(ServerId id) const {
    const auto found = this->connections.find(id);
    return found != this->connections.end() && !found->second->disconnected;
}

bool LibraryConnections::IsConnected(ServerId id) const {
    if (id == LocalLibrary) {
        return true;
    }
    const auto found = this->connections.find(id);
    return found != this->connections.end() && !found->second->disconnected && !found->second->pending &&
        found->second->session.State() == MC_REMOTE_CONNECTED;
}

bool LibraryConnections::Ready() const {
    return this->ready && this->IsConnected(this->active);
}

bool LibraryConnections::Connecting() const {
    const auto found = this->connections.find(this->active);
    return found != this->connections.end() && found->second->pending;
}

std::string LibraryConnections::Error() const {
    const auto found = this->connections.find(this->active);
    if (found == this->connections.end() || found->second->disconnected) {
        return {};
    }
    const auto state = found->second->session.State();
    if (state == MC_REMOTE_AUTHENTICATION_FAILED) {
        return _TSTR("library_error_invalid_password");
    }
    if (state == MC_REMOTE_INCOMPATIBLE_VERSION && found->second->detail.empty()) {
        return _TSTR("library_error_incompatible_version");
    }
    return found->second->detail;
}

bool LibraryConnections::CanControlPlayback() const {
    if (this->Ready()) {
        return true;
    }
    const auto* profile = this->FindTab(this->active);
    return profile && !profile->controlPlayback &&
        this->context.GetPlayback().Status().destination == MC_PLAYBACK_DESTINATION_LOCAL;
}

std::optional<LayoutSettings> LibraryConnections::OpenLayoutSettings() const {
    /* during a switch the context can still point at the previous library. */
    if (!this->Ready()) {
        return std::nullopt;
    }
    const auto status = this->context.GetLibraryStatus();
    if (status.state != MC_LIBRARY_CONNECTED) {
        return std::nullopt;
    }

    try {
        return LayoutSettings(this->settings, this->active, status.uuid);
    }
    catch (const std::exception&) {
        api::WriteLog(MC_LOG_ERROR, "LibraryConnections", "could not open library layout");
        return std::nullopt;
    }
}

mc_result LibraryConnections::Retry() {
    if (this->Ready() || this->Connecting()) {
        return MC_OK;
    }
    return this->Activate(true);
}

mc_result LibraryConnections::Disconnect(ServerId id) {
    if (!this->IsOpen(id)) {
        return MC_ERROR_NOT_FOUND;
    }
    const auto result = this->connections.at(id)->Disconnect();
    if (result == MC_OK) {
        this->Refresh(id);
    }
    return result;
}

void LibraryConnections::Shutdown() {
    this->active = LocalLibrary;
    this->ready = false;
    this->connections.clear();
}
