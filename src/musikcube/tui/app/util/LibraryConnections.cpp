#include "LibraryConnections.h"
#include "AsyncCallbackScope.h"
#include "Locale.h"
#include <shared/LocalDaemon.h>
#include <musikcore/library/remote-session.hpp>
#include <musikcore/log.hpp>
#include <musikcore/playback.hpp>
#include <algorithm>
#include <utility>

namespace api = musik::core::api;
using namespace musik::cube;

struct LibraryConnections::Connection {
    explicit Connection(const SavedRemoteLibrary& remote, std::optional<SavedRemoteLibrary> localServer)
    : session((localServer ? *localServer : remote).Options())
    , localServer(std::move(localServer)) {}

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
    std::optional<SavedRemoteLibrary> localServer;
    api::Listener listener;
    AsyncCallbackScope attempt;
    bool pending = false;
    bool disconnected = false;
    std::string detail;
};

LibraryConnections::LibraryConnections(api::Context& context, std::function<void(bool libraryChanged)> changed,
    std::function<void(LibraryId, const mc_indexer_event&)> indexed)
: context(context)
, changed(std::move(changed))
, indexed(std::move(indexed))
{
}

LibraryConnections::~LibraryConnections() = default;

bool LibraryConnections::HasMultipleTabs() const {
    return this->TabOrder().size() > 1;
}

const SavedRemoteLibrary* LibraryConnections::FindTab(LibraryId id) const {
    const auto found = std::ranges::find(this->Remotes(), id, &SavedRemoteLibrary::id);
    return found == this->Remotes().end() || !this->TabVisible(id) ? nullptr : &*found;
}

mc_result LibraryConnections::Restore() {
    try {
        const api::Settings prefs(MC_SETTINGS_APPLICATION);
        auto& primary = this->OpenLocal(DefaultLocalLibrary);
        const bool useDaemon = daemon::Enabled(prefs);
        try {
            *this->settings = LibrarySettings::Read();
        }
        catch (const api::Error& error) {
            /* daemon mode lives in the application preferences. a damaged tab list
            must never send its playback commands to the in-process service. */
            this->Activate();
            return error.Result();
        }
        if (useDaemon) {
            this->settings->SetOpen(DefaultLocalLibrary, true);
        }
        this->active = useDaemon ? DefaultLocalLibrary : this->settings->selected;
        const auto scan = [this](Local& local, const std::string& name) {
            const auto status = local.view.ScheduleScan(this->context, MC_INDEXER_SCAN_ALL);
            if (status != MC_OK) {
                /* a rejected scan never sends an indexer event. */
                api::WriteLog(MC_LOG_ERROR, "LibraryConnections",
                    "could not schedule startup scan for " + name + ": " + api::Error(status).what());
            }
        };
        if (!useDaemon && this->TabVisible(DefaultLocalLibrary) && this->settings->defaultLocal.scan_on_startup) {
            scan(primary, _TSTR("settings_local_default"));
        }
        for (const auto& local : this->Locals()) {
            if (!this->TabVisible(local.id)) {
                continue;
            }
            try {
                auto& opened = this->OpenLocal(local.id);
                if (local.options.scan_on_startup) {
                    scan(opened, local.name);
                }
            }
            catch (const api::Error& error) {
                api::WriteLog(MC_LOG_ERROR, "LibraryConnections", "could not open " + local.name + ": " + error.what());
            }
        }

        /* background sessions can restore queued tracks without changing the
        selected library or leaving daemon mode. */
        for (const auto& remote : this->Remotes()) {
            if (this->TabVisible(remote.id) && remote.id != this->active) {
                this->Connect(remote);
            }
        }
        if (useDaemon || this->active != DefaultLocalLibrary) {
            return this->Activate();
        }
        this->ready = true;
        this->changed(false);
        return MC_OK;
    }
    catch (const api::Error& error) {
        return error.Result();
    }
}

const SavedLocalLibrary* LibraryConnections::FindLocal(LibraryId id) const {
    const auto found = std::ranges::find(this->Locals(), id, &SavedLocalLibrary::id);
    return found == this->Locals().end() ? nullptr : &*found;
}

bool LibraryConnections::IsIndexing(LibraryId id) const {
    const auto found = this->locals.find(id);
    return found != this->locals.end() && found->second.view.IndexerState(this->context) == MC_INDEXER_INDEXING;
}

LibraryConnections::Local LibraryConnections::WatchLocal(LibraryId id, api::Library view) {
    /* a symlink or case variant may point at another tab's writer. */
    for (const auto& [otherId, local] : this->locals) {
        if (view.SameLibrary(local.view)) {
            throw api::Error(MC_ERROR_INVALID_ARGUMENT);
        }
    }
    api::Listener listener;
    if (this->indexed) {
        listener = view.RegisterIndexerListener(this->context, [this, id](const mc_indexer_event& event) {
            switch (event.type) {
                case MC_INDEXER_STARTED:
                case MC_INDEXER_PROGRESS:
                case MC_INDEXER_FINISHED:
                case MC_INDEXER_CANCELLED:
                case MC_INDEXER_FAILED:
                    this->indexed(id, event);
                    break;
                default:
                    break;
            }
        });
    }
    return {
        .view = std::move(view),
        .listener = std::move(listener),
    };
}

LibraryConnections::Local& LibraryConnections::OpenLocal(LibraryId id) {
    const auto found = this->locals.find(id);
    if (found != this->locals.end()) {
        return found->second;
    }

    const auto* local = this->FindLocal(id);
    if (!local && id != DefaultLocalLibrary) {
        throw api::Error(MC_ERROR_NOT_FOUND);
    }
    auto view = local
        ? local->Open(this->context)
        : this->context.GetDefaultLocalLibrary();
    return this->locals.emplace(id, this->WatchLocal(id, std::move(view))).first->second;
}

std::vector<std::string> LibraryConnections::LocalPaths(LibraryId id) {
    return this->OpenLocal(id).view.IndexerPaths(this->context);
}

LibraryConnections::LocalSaveResult LibraryConnections::SaveLocalLibraries(
    LibrarySettings& draft, const MusicPaths& paths)
{
    try {
        /* open new databases before saving so a failed open leaves the editor usable. */
        std::map<LibraryId, Local> opened;
        for (const auto& local : draft.locals) {
            const bool opening = !this->IsLocal(local.id) || (draft.IsOpen(local.id) && !this->TabVisible(local.id));
            if (this->locals.contains(local.id) || (!opening && !paths.contains(local.id))) {
                continue;
            }
            auto view = local.Open(this->context);
            for (const auto& [id, other] : opened) {
                if (view.SameLibrary(other.view)) {
                    return {
                        .status = MC_ERROR_INVALID_ARGUMENT,
                    };
                }
            }
            opened.emplace(local.id, this->WatchLocal(local.id, std::move(view)));
        }
        if (const auto result = draft.Save(); result != MC_OK) {
            return {
                .status = result,
            };
        }

        for (const auto& previous : this->Locals()) {
            if (!draft.IsLocal(previous.id)) {
                /* the context keeps the writer alive after this view closes. */
                if (const auto found = this->locals.find(previous.id); found != this->locals.end()) {
                    if (found->second.view.CancelScan(this->context) != MC_OK) {
                        api::WriteLog(MC_LOG_ERROR, "LibraryConnections", "could not cancel scan for " + previous.name);
                    }
                    this->locals.erase(found);
                }
                if (LayoutSettings::Remove(previous.id) != MC_OK) {
                    api::WriteLog(MC_LOG_WARNING, "LibraryConnections", "could not remove the library layout");
                }
            }
        }
        this->locals.merge(opened);
        *this->settings = draft;
        if (!this->TabVisible(this->active)) {
            this->active = this->settings->selected;
            this->Activate();
        }
        else {
            this->changed(false);
        }
        for (const auto& [id, directories] : paths) {
            if (!draft.IsLocal(id)) {
                continue;
            }
            const auto result = this->OpenLocal(id).view.SetIndexerPaths(this->context, directories);
            if (result != MC_OK) {
                return {
                    .status = result,
                    .failedPaths = id,
                };
            }
        }
        return {
            .status = MC_OK,
        };
    }
    catch (const api::Error& error) {
        return {
            .status = error.Result(),
        };
    }
}

bool LibraryConnections::WouldReopenLibrary(const SavedRemoteLibrary& remote, bool visible) const {
    if (remote.id == DefaultLocalLibrary || remote.id != this->active) {
        return false;
    }
    const auto* current = this->FindTab(remote.id);
    return current &&
        (!visible || current->controlPlayback != remote.controlPlayback || !current->SameConnection(remote));
}

mc_result LibraryConnections::Save(SavedRemoteLibrary remote, bool visible) {
    const bool adding = remote.id == DefaultLocalLibrary;
    auto draft = *this->settings;
    const auto prior = std::ranges::find(draft.remotes, remote.id, &SavedRemoteLibrary::id);
    if (!adding && prior == draft.remotes.end()) {
        return MC_ERROR_NOT_FOUND;
    }
    const bool reopen = this->WouldReopenLibrary(remote, visible);
    const bool replace = !adding && !prior->SameConnection(remote);
    const bool connect = visible && (adding || replace || !draft.IsOpen(remote.id));
    if (adding) {
        remote.id = draft.NextId();
        draft.remotes.push_back(remote);
    }
    else {
        *prior = remote;
    }
    draft.SetOpen(remote.id, visible);
    const auto result = draft.Save();
    if (result != MC_OK) {
        return result;
    }
    *this->settings = std::move(draft);
    if (replace) {
        this->connections.erase(remote.id);
    }
    else if (!visible && this->IsOpen(remote.id)) {
        /* release the session if it cannot stop retrying while hidden. */
        if (this->connections.at(remote.id)->Disconnect() != MC_OK) {
            api::WriteLog(MC_LOG_ERROR, "LibraryConnections",
                "releasing session after disconnect failed for remote " + std::to_string(remote.id));
            this->connections.erase(remote.id);
        }
    }

    if (reopen) {
        if (!visible) {
            this->active = this->settings->selected;
        }
        return this->Activate();
    }
    if (connect) {
        this->Connect(remote, true);
    }
    this->changed(false);
    return MC_OK;
}

mc_result LibraryConnections::Remove(LibraryId id) {
    auto draft = *this->settings;
    const auto matches = [id](const auto& row) {
        return row.id == id;
    };
    if (!std::erase_if(draft.remotes, matches)) {
        return MC_ERROR_NOT_FOUND;
    }
    draft.SetOpen(id, false);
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
        this->active = this->settings->selected;
        return this->Activate();
    }
    this->changed(false);
    return MC_OK;
}

mc_result LibraryConnections::Select(LibraryId id) {
    if (!this->TabVisible(id)) {
        return MC_ERROR_NOT_FOUND;
    }
    const bool useDaemon = id == DefaultLocalLibrary && daemon::Enabled(api::Settings(MC_SETTINGS_APPLICATION));
    const bool switching = useDaemon != this->connections.contains(DefaultLocalLibrary);
    if (!switching && id == this->active) {
        return this->Retry();
    }
    if (!useDaemon) {
        this->connections.erase(DefaultLocalLibrary);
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
    const bool useDaemon = id == DefaultLocalLibrary && daemon::Enabled(api::Settings(MC_SETTINGS_APPLICATION));
    if (this->IsLocal(id) && !useDaemon) {
        auto result = this->context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL);
        if (result == MC_OK) {
            try {
                this->context.SetLibrary(this->OpenLocal(id).view);
            }
            catch (const api::Error& error) {
                api::WriteLog(MC_LOG_ERROR, "LibraryConnections", error.what());
                result = error.Result();
            }
        }
        this->ready = result == MC_OK;
        this->changed(true);
        return result;
    }

    const auto result = useDaemon
        ? this->Connect(daemon::Connection(this->context), retry)
        : this->Connect(*this->FindTab(id), retry);
    if (result == MC_OK) {
        this->Refresh(id);
    }
    else {
        this->changed(true);
    }
    return result;
}

mc_result LibraryConnections::Connect(const SavedRemoteLibrary& remote, bool retry) {
    const auto id = remote.id;
    try {
        std::optional<SavedRemoteLibrary> localServer;
        if (remote.connectLocal) {
            /* a port or password change invalidates the session. otherwise
            reuse it so queued tracks can recover on reconnect. */
            localServer = daemon::Connection(this->context);
            localServer->transcodeMode = remote.transcodeMode;
            localServer->encoder = remote.encoder;
            localServer->bitrate = remote.bitrate;
            const auto found = this->connections.find(id);
            if (found != this->connections.end() && !localServer->SameConnection(*found->second->localServer)) {
                this->connections.erase(found);
            }
        }
        if (!this->connections.contains(id)) {
            auto connection = std::make_unique<Connection>(remote, std::move(localServer));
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
        /* failure to start one login must not block the remaining remotes. */
        api::WriteLog(MC_LOG_ERROR, "LibraryConnections",
            "could not start connection for remote " + std::to_string(id) + ": " + error.what());
        return error.Result();
    }
    return MC_OK;
}

void LibraryConnections::Refresh(LibraryId id) {
    if (this->active != id) {
        /* update the tab without changing the selected library or playback destination. */
        this->changed(false);
        return;
    }

    auto& connection = *this->connections.at(id);
    const bool control = id == DefaultLocalLibrary || this->FindTab(id)->controlPlayback;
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

bool LibraryConnections::IsOpen(LibraryId id) const {
    const auto found = this->connections.find(id);
    return found != this->connections.end() && !found->second->disconnected;
}

bool LibraryConnections::IsConnected(LibraryId id) const {
    const auto found = this->connections.find(id);
    if (found == this->connections.end()) {
        return this->locals.contains(id);
    }
    return !found->second->disconnected && !found->second->pending &&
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
    const auto* remote = this->FindTab(this->active);
    return remote && !remote->controlPlayback &&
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

mc_result LibraryConnections::Disconnect(LibraryId id) {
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
    this->active = DefaultLocalLibrary;
    this->ready = false;
    this->connections.clear();
    this->locals.clear();
}
