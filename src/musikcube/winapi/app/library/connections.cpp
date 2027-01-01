#include "connections.h"
#include "shared/LocalDaemon.h"
#include "shared/text/encoding.h"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace api = musik::core::api;

namespace {
    void Check(mc_result result) {
        if (result != MC_OK) {
            throw api::Error(result);
        }
    }
}

api::Library Connections::OpenRemoteLibrary() const {
    const auto tab = tabs.find(active);
    if (tab == tabs.end() || !tab->second.session) {
        throw api::Error(MC_ERROR_NOT_FOUND);
    }
    return tab->second.session->OpenLibrary();
}

Connections::Connections(api::Context& context, api::Playback& playback, Changed tabsChanged, Changed libraryChanged,
    Failure failure, ScanChanged scanChanged)
: context(context)
, playback(playback)
, tabsChanged(std::move(tabsChanged))
, libraryChanged(std::move(libraryChanged))
, failure(std::move(failure))
, scanChanged(std::move(scanChanged)) {
    this->locals.try_emplace(DefaultLocalLibrary, context.GetDefaultLocalLibrary(), *this, DefaultLocalLibrary);
}

Connections::Local::Local(api::Library view, Connections& owner, LibraryId id)
: view(std::move(view)) {
    /* keep observing this library when another tab becomes active. */
    this->listener =
        this->view.RegisterIndexerListener(owner.context, [this, &owner, id](const mc_indexer_event& event) {
            if (event.type == MC_INDEXER_STARTED || event.type == MC_INDEXER_PROGRESS) {
                this->updates = event.payload.updates;
            }
            else if (event.type == MC_INDEXER_FINISHED || event.type == MC_INDEXER_CANCELLED ||
                event.type == MC_INDEXER_FAILED)
            {
                this->updates.reset();
            }
            else {
                return;
            }
            owner.scanChanged(id, event);
        });
    /* a migration may have started before registration. */
    const auto state = this->view.IndexerState(owner.context);
    if (state == MC_INDEXER_INDEXING || state == MC_INDEXER_STOPPING) {
        this->updates = 0;
    }
}

std::optional<int> Connections::ScanUpdates(LibraryId id) const {
    const auto found = this->locals.find(id);
    return found == this->locals.end() ? std::nullopt : found->second.updates;
}

api::Library& Connections::OpenLocalLibrary(LibraryId id) {
    if (auto found = this->locals.find(id); found != this->locals.end()) {
        return found->second.view;
    }
    for (const auto& local : this->saved.locals) {
        if (local.id == id) {
            return this->locals.try_emplace(id, this->OpenLocalView(local), *this, id).first->second.view;
        }
    }
    throw api::Error(MC_ERROR_NOT_FOUND);
}

api::Library Connections::OpenLocalView(const musik::cube::SavedLocalLibrary& local) {
    auto view = local.Open(this->context);
    for (const auto& existing : this->locals) {
        if (view.SameLibrary(existing.second.view)) {
            throw api::Error(MC_ERROR_INVALID_ARGUMENT);
        }
    }
    return view;
}

std::vector<std::string> Connections::LocalFolders(LibraryId id) {
    return this->OpenLocalLibrary(id).IndexerPaths(this->context);
}

mc_result Connections::SetLocalFolders(LibraryId id, const std::vector<std::string>& paths) {
    try {
        return this->OpenLocalLibrary(id).SetIndexerPaths(this->context, paths);
    }
    catch (const api::Error& error) {
        return error.Result();
    }
}

void Connections::SaveTabs(LibrarySettings& draft) {
    /* an already checked tab may have failed to open at startup. verify
    the fallback before hiding the current tab. new views are staged separately. */
    if (!draft.IsOpen(this->active) && !draft.IsOpen(DefaultLocalLibrary) && !draft.order.empty() &&
        this->saved.IsOpen(draft.order.front()) && this->saved.IsLocal(draft.order.front()))
    {
        this->OpenLocalLibrary(draft.order.front());
    }
    draft.selected = this->active;
    Check(draft.Save());
}

void Connections::ApplyLocalLibraries(LibrarySettings& draft) {
    /* open additions even if unchecked. after saving, the database must
    exist and subsequent opens must never create a missing database. */
    std::map<LibraryId, Local> opened;
    for (const auto& local : draft.locals) {
        const bool added = !this->saved.IsLocal(local.id);
        const bool reopening = draft.IsOpen(local.id) && !this->saved.IsOpen(local.id);
        if (this->locals.count(local.id) || (!added && !reopening)) {
            continue;
        }
        auto view = this->OpenLocalView(local);
        for (const auto& other : opened) {
            if (view.SameLibrary(other.second.view)) {
                throw api::Error(MC_ERROR_INVALID_ARGUMENT);
            }
        }
        opened.try_emplace(local.id, std::move(view), *this, local.id);
    }

    /* a failed save must leave the live tabs and their identities intact. */
    this->SaveTabs(draft);
    this->saved = draft;
    this->locals.merge(opened);
    for (auto it = this->locals.begin(); it != this->locals.end();) {
        if (this->saved.IsLocal(it->first)) {
            ++it;
            continue;
        }
        const auto result = it->second.view.CancelScan(this->context);
        if (result != MC_OK) {
            this->failure(it->first, wtl::Wide(api::Error(result).what()));
        }
        it = this->locals.erase(it);
    }

    if (!this->saved.IsOpen(this->active)) {
        this->Select(this->saved.selected);
    }
    else {
        this->tabsChanged();
    }
}

bool Connections::IsOpen(LibraryId id) const {
    if (this->locals.count(id)) {
        return this->saved.IsOpen(id);
    }
    const auto tab = tabs.find(id);
    return tab != tabs.end() && (tab->second.status == Status::Connecting || tab->second.status == Status::Connected);
}

bool Connections::IsConnecting(LibraryId id) const {
    const auto tab = tabs.find(id);
    return tab != tabs.end() && tab->second.status == Status::Connecting;
}

std::wstring Connections::LibraryTitle(const api::Library& trackLibrary) {
    for (const auto& local : this->saved.locals) {
        const auto found = this->locals.find(local.id);
        if (found != this->locals.end() && found->second.view.SameLibrary(trackLibrary)) {
            return wtl::Wide(local.name);
        }
    }
    // A restored queue can refer to a background session before its first visit.
    for (auto& [id, tab] : tabs) {
        if (!tab.library && tab.status == Status::Connected) {
            tab.library = tab.session->OpenLibrary();
        }
        if (tab.library && tab.library->SameLibrary(trackLibrary)) {
            if (const auto* profile = FindServer(this->saved.remotes, id)) {
                return wtl::Wide(profile->Title());
            }
        }
    }
    return {};
}

void Connections::Restore(const std::wstring& host) {
    this->saved = LibrarySettings::Read();
    if (!host.empty()) {
        try {
            this->SaveHost(host);
        }
        catch (const api::Error& error) {
            this->failure(DefaultLocalLibrary, wtl::Wide(error.what()));
        }
    }
    const auto restoreLocal = [&](LibraryId id, const mc_local_library_options& options) {
        if (!this->saved.IsOpen(id)) {
            return;
        }
        try {
            auto& view = this->OpenLocalLibrary(id);
            if (id == this->saved.selected) {
                this->Select(id);
            }
            if (options.scan_on_startup) {
                Check(view.ScheduleScan(this->context, MC_INDEXER_SCAN_ALL));
            }
        }
        catch (const api::Error& error) {
            this->failure(id, wtl::Wide(error.what()));
        }
    };
    restoreLocal(DefaultLocalLibrary, this->saved.defaultLocal);
    for (const auto& local : this->saved.locals) {
        restoreLocal(local.id, local.options);
    }
    if (this->saved.IsLocal(this->saved.selected) && !this->locals.count(this->saved.selected)) {
        this->Select(DefaultLocalLibrary);
    }
    for (const auto& profile : this->saved.remotes) {
        if (this->saved.IsOpen(profile.id)) {
            Open(profile, profile.id == this->saved.selected ? Selection::Immediate : Selection::Background);
        }
    }

    tabsChanged();
}

/* match the endpoint without taking credentials from an unrelated
profile. relaunches must leave the other live connections intact. */
void Connections::SaveHost(const std::wstring& host) {
    auto draft = this->saved;
    Server requested;
    requested.host = wtl::Utf8(host);
    const auto found = std::find_if(draft.remotes.begin(), draft.remotes.end(), [&](const Server& server) {
        return server.SameEndpoint(requested);
    });
    if (found != draft.remotes.end()) {
        draft.selected = found->id;
    }
    else {
        requested.id = draft.NextId();
        requested.name = requested.host;
        int suffix = 2;
        while (draft.TitleInUse(requested.name)) {
            requested.name = requested.host + " (" + std::to_string(suffix++) + ")";
        }
        draft.selected = requested.id;
        draft.remotes.push_back(std::move(requested));
    }
    draft.SetOpen(draft.selected, true);
    Check(draft.Save());
    this->saved = std::move(draft);
}

void Connections::OpenHost(const std::wstring& host) {
    this->SaveHost(host);
    this->Select(this->saved.selected);
}

void Connections::Apply(LibrarySettings draft) {
    const auto& updated = draft.remotes;
    const auto error = ValidateServers(updated);
    if (!error.empty()) {
        throw std::runtime_error(wtl::Utf8(error));
    }

    this->SaveTabs(draft);

    // Names and playback preferences can change without reconnecting.
    // Retire changed sessions before creating replacements under the same ID.
    const auto requested = this->pending;
    bool refreshDestination = false;
    for (const auto& prior : this->saved.remotes) {
        if (tabs.find(prior.id) == tabs.end()) {
            continue;
        }

        const auto* next = FindServer(updated, prior.id);
        if (!next || !prior.SameConnection(*next)) {
            Remove(prior.id);
        }
        else if (this->saved.IsOpen(prior.id) && !draft.IsOpen(prior.id)) {
            Disconnect(prior.id);
        }
        else if (draft.IsOpen(prior.id) && this->active == prior.id && this->Ready() &&
            prior.controlPlayback != next->controlPlayback)
        {
            refreshDestination = true;
        }
    }

    const auto previous = std::exchange(this->saved, std::move(draft));
    if (!this->saved.IsOpen(this->active)) {
        this->Select(this->saved.selected);
    }
    else if (refreshDestination) {
        this->Activate(this->active);
    }

    for (const auto& profile : this->saved.remotes) {
        if (!this->saved.IsOpen(profile.id)) {
            continue;
        }

        const auto tab = this->tabs.find(profile.id);
        // Rechecking a closed server reconnects it. An unrelated edit must
        // leave an explicitly disconnected tab offline.
        const bool reopened = !previous.IsOpen(profile.id);
        if (tab == this->tabs.end() || tab->second.status == Status::Offline || reopened) {
            /* replacing a background connection must not steal focus. keep a
            pending selection if the user edits it before the server replies. */
            auto selection = Selection::Background;
            if (profile.id == this->active) {
                selection = Selection::Immediate;
            }
            else if (reopened || profile.id == requested) {
                selection = Selection::WhenConnected;
            }
            this->Open(profile, selection);
        }
    }

    tabsChanged();
}

void Connections::UseDefaultLocalLibrary() {
    Check(this->context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL));
    this->context.SetLibrary(this->locals.at(DefaultLocalLibrary).view);
}

void Connections::Select(LibraryId id) {
    pending = DefaultLocalLibrary;
    if (this->saved.IsLocal(id)) {
        auto& view = this->OpenLocalLibrary(id);
        if (!this->saved.IsOpen(id)) {
            auto draft = this->saved;
            draft.SetOpen(id, true);
            draft.selected = id;
            Check(draft.Save());
            this->saved = std::move(draft);
        }
        if (this->active != id) {
            Check(this->context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL));
            this->context.SetLibrary(view);
            this->active = id;
            this->libraryChanged();
        }

        this->RememberSelection();
        this->tabsChanged();
        return;
    }

    if (const auto* profile = FindServer(this->saved.remotes, id); profile && this->saved.IsOpen(id)) {
        const auto tab = tabs.find(id);
        if (tab != tabs.end() && tab->second.status == Status::DisconnectedByUser) {
            if (this->active != id) {
                this->UseDefaultLocalLibrary();
                active = id;
                RememberSelection();
                libraryChanged();
                tabsChanged();
            }
            return;
        }
        Open(*profile, Selection::Immediate);
    }
}

void Connections::Open(const Server& profile, Selection selection) {
    const LibraryId id = profile.id;
    if (selection != Selection::Background) {
        pending = id;
    }

    try {
        auto& tab = tabs[id];
        if (tab.status == Status::Connected && tab.session->State() == MC_REMOTE_CONNECTED) {
            if (selection != Selection::Background) {
                pending = DefaultLocalLibrary;
                if (id != active) {
                    Activate(id);
                }
            }

            tabsChanged();
            return;
        }

        // Publish the selection before waiting for the server. The SDK has no
        // disconnected library to select, so detach the previous remote view
        // and keep the UI empty until this specific session becomes ready.
        const bool inProgress = tab.status == Status::Connecting;
        tab.status = Status::Connecting;
        // A new connection from the editor takes focus only on success.
        // A direct click always selects the tab immediately.
        if (selection == Selection::Immediate && (!inProgress || active != id)) {
            if (this->active != DefaultLocalLibrary && this->active != id) {
                this->UseDefaultLocalLibrary();
            }

            active = id;
            RememberSelection();
            libraryChanged();
        }

        tabsChanged();
        if (inProgress) {
            return;
        }

        if (!tab.session) {
            if (profile.connectLocal) {
                auto endpoint = musik::cube::daemon::Connection(this->context);
                endpoint.transcodeMode = profile.transcodeMode;
                endpoint.encoder = profile.encoder;
                endpoint.bitrate = profile.bitrate;
                tab.session = std::make_shared<api::RemoteSession>(endpoint.Options());
            }
            else {
                tab.session = std::make_shared<api::RemoteSession>(profile.Options());
            }

            // Explicit attempts have their own completion. Keep the offline
            // message stable while the session retries in the background.
            tab.listener = tab.session->RegisterListener(context, [this, id](const mc_remote_session_event& event) {
                const auto current = tabs.find(id);
                if (event.type != MC_REMOTE_SESSION_STATE_CHANGED || current == tabs.end()) {
                    return;
                }

                auto& remote = current->second;
                if (remote.status == Status::Connecting || remote.status == Status::DisconnectedByUser ||
                    event.payload.state != remote.session->State())
                {
                    return;
                }

                if (event.payload.state == MC_REMOTE_CONNECTED && remote.status == Status::Offline) {
                    remote.status = Status::Connected;
                    if (active == id) {
                        Activate(id);
                    }
                    tabsChanged();
                }
                else if (event.payload.state == MC_REMOTE_AUTHENTICATION_FAILED) {
                    this->Disconnected(id, L"The server rejected the password.");
                }
                else if (remote.status == Status::Connected && event.payload.state != MC_REMOTE_CONNECTED &&
                    event.payload.state != MC_REMOTE_CONNECTING)
                {
                    Disconnected(id, L"Disconnected.");
                }
            });
        }

        // A reconnect reuses the session. Ignore the old completion even if
        // the user has already rechecked the same server before dispatch.
        const auto attempt = ++tab.attempt;
        std::weak_ptr<api::RemoteSession> weak = tab.session;
        tab.session->Connect(
            context, [this, id, weak, attempt](mc_result result, mc_remote_state, std::string_view detail) {
                const auto session = weak.lock();
                if (!session || tabs.at(id).attempt != attempt) {
                    return;
                }

                // The socket can drop or recover before the dispatcher delivers the first result.
                if (session->State() != MC_REMOTE_CONNECTED) {
                    const auto message = detail.empty() ? L"Could not connect to the server." : wtl::Wide(detail);
                    Disconnected(id, result == MC_OK ? L"Disconnected." : message);
                    return;
                }

                tabs.at(id).status = Status::Connected;
                // Completion order must never decide which library takes focus.
                if (pending == id || active == id) {
                    if (pending == id) {
                        pending = DefaultLocalLibrary;
                    }
                    Activate(id);
                }

                tabsChanged();
            });
    }
    catch (const std::exception& error) {
        Failed(id, wtl::Wide(error.what()));
    }
}

void Connections::Activate(LibraryId id) {
    try {
        auto view = tabs.at(id).session->OpenLibrary();
        const bool control = FindServer(this->saved.remotes, id)->controlPlayback;
        Check(control ? context.ConfigurePlaybackDestination(view)
                      : context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL));
        context.SetLibrary(view);
        tabs.at(id).library = std::move(view);
        active = id;
        RememberSelection();
        libraryChanged();
    }
    catch (const std::exception& error) {
        Failed(id, wtl::Wide(error.what()));
    }
}

void Connections::RememberSelection() {
    try {
        Check(this->saved.Select(this->active));
    }
    catch (const std::exception& error) {
        failure(DefaultLocalLibrary, wtl::Wide(error.what()));
    }
}

api::Playback* Connections::PlaybackForTab() const {
    const auto* profile = FindServer(this->saved.remotes, this->active);
    if (profile && profile->controlPlayback && !this->Ready()) {
        return nullptr;
    }
    return &this->playback;
}

void Connections::ToggleServerPlayback(LibraryId id) {
    // A mode change needs no new session, even if the tab is offline.
    auto updated = this->saved;
    for (auto& server : updated.remotes) {
        if (server.id == id && updated.IsOpen(id)) {
            server.controlPlayback = !server.controlPlayback;
            this->Apply(std::move(updated));
            return;
        }
    }
}

void Connections::Disconnect(LibraryId id) {
    const auto found = tabs.find(id);
    if (found == tabs.end() || found->second.status == Status::DisconnectedByUser) {
        return;
    }

    // Keep the session and library identity so existing queue entries become
    // playable again when the user reconnects to the same database.
    auto& tab = found->second;
    Check(tab.session->Disconnect());
    ++tab.attempt;
    tab.status = Status::DisconnectedByUser;
    if (pending == id) {
        pending = DefaultLocalLibrary;
    }
    if (id == active) {
        this->UseDefaultLocalLibrary();
        libraryChanged();
    }
    tabsChanged();
}

void Connections::Reconnect(LibraryId id) {
    const auto* profile = FindServer(this->saved.remotes, id);
    if (profile && this->saved.IsOpen(id) && !IsOpen(id)) {
        Open(*profile, active == id ? Selection::Immediate : Selection::Background);
    }
}

void Connections::Remove(LibraryId id) {
    if (pending == id) {
        pending = DefaultLocalLibrary;
    }
    tabs.erase(id);
    if (active == id) {
        this->UseDefaultLocalLibrary();
        libraryChanged();
    }

    tabsChanged();
}

void Connections::Move(LibraryId id, LibraryId destination) {
    auto updated = this->saved.order;
    auto from = std::find(updated.begin(), updated.end(), id);
    auto to = std::find(updated.begin(), updated.end(), destination);
    if (from == to || from == updated.end() || to == updated.end()) {
        return;
    }

    if (from < to) {
        std::rotate(from, from + 1, to + 1);
    }
    else {
        std::rotate(to, from, from + 1);
    }

    auto draft = this->saved;
    draft.order = std::move(updated);
    Check(draft.Save());
    this->saved = std::move(draft);
    tabsChanged();
}

void Connections::Close(LibraryId id) {
    if (!this->saved.IsOpen(id) || (id == DefaultLocalLibrary && this->saved.order.size() == 1)) {
        return;
    }

    auto draft = this->saved;
    draft.SetOpen(id, false);
    if (draft.IsLocal(id)) {
        this->ApplyLocalLibraries(draft);
    }
    else {
        this->Apply(std::move(draft));
    }
}

void Connections::Disconnected(LibraryId id, std::wstring detail) {
    tabs.at(id).status = Status::Offline;
    if (pending == id) {
        pending = DefaultLocalLibrary;
    }
    if (active == id) {
        this->UseDefaultLocalLibrary();
        libraryChanged();
    }
    tabsChanged();
    failure(id, detail);
}

void Connections::Failed(LibraryId id, std::wstring detail) {
    try {
        Remove(id);
    }
    catch (const std::exception& error) {
        failure(DefaultLocalLibrary, wtl::Wide(error.what()));
        return;
    }

    failure(id, detail);
}

void Connections::Shutdown() {
    this->tabs.clear();
    this->locals.clear();
    this->active = this->pending = DefaultLocalLibrary;
}
