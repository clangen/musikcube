#include "connections.h"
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

Connections::Connections(
    api::Context& context, api::Playback& playback, Changed tabsChanged, Changed libraryChanged, Failure failure)
: context(context)
, playback(playback)
, tabsChanged(std::move(tabsChanged))
, libraryChanged(std::move(libraryChanged))
, failure(std::move(failure)) {
}

bool Connections::IsOpen(ServerId id) const {
    const auto tab = tabs.find(id);
    return tab != tabs.end() && (tab->second.status == Status::Connecting || tab->second.status == Status::Connected);
}

bool Connections::IsConnecting(ServerId id) const {
    const auto tab = tabs.find(id);
    return tab != tabs.end() && tab->second.status == Status::Connecting;
}

std::wstring Connections::ServerTitle(const api::Library& trackLibrary) {
    // A restored queue can refer to a background session before its first visit.
    for (auto& [id, tab] : tabs) {
        if (!tab.library && tab.status == Status::Connected) {
            tab.library = tab.session->OpenLibrary();
        }
        if (tab.library && tab.library->SameLibrary(trackLibrary)) {
            if (const auto* profile = FindServer(this->saved.profiles, id)) {
                return wtl::Wide(profile->Title());
            }
        }
    }
    return {};
}

void Connections::Restore(const std::wstring& host) {
    this->saved = RemoteLibrarySettings::Read();
    if (!host.empty()) {
        try {
            this->SaveHost(host);
        }
        catch (const api::Error& error) {
            this->failure(LocalLibrary, wtl::Wide(error.what()));
        }
    }
    for (const auto& profile : this->saved.profiles) {
        if (profile.showTab) {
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
    const auto found = std::find_if(draft.profiles.begin(), draft.profiles.end(), [&](const Server& server) {
        return server.SameEndpoint(requested);
    });
    if (found != draft.profiles.end()) {
        found->showTab = true;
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
        draft.profiles.push_back(std::move(requested));
    }
    Check(draft.Save());
    this->saved = std::move(draft);
}

void Connections::OpenHost(const std::wstring& host) {
    this->SaveHost(host);
    this->Select(this->saved.selected);
}

void Connections::Apply(Servers updated) {
    const auto error = ValidateServers(updated);
    if (!error.empty()) {
        throw std::runtime_error(wtl::Utf8(error));
    }

    auto draft = this->saved;
    draft.profiles = updated;
    if (this->active != this->saved.VisibleSelection()) {
        draft.selected = this->active;
    }
    Check(draft.Save());

    // Names and playback preferences can change without reconnecting.
    // Retire changed sessions before creating replacements under the same ID.
    const auto requested = this->pending;
    bool refreshDestination = false;
    for (const auto& prior : this->saved.profiles) {
        if (tabs.find(prior.id) == tabs.end()) {
            continue;
        }

        const auto* next = FindServer(updated, prior.id);
        if (!next || !prior.SameConnection(*next)) {
            Remove(prior.id);
        }
        else if (prior.showTab && !next->showTab) {
            Disconnect(prior.id);
        }
        else if (next->showTab && active == prior.id && Ready() && prior.controlPlayback != next->controlPlayback) {
            refreshDestination = true;
        }
    }

    const auto* selected = FindServer(updated, active);
    if (active != LocalLibrary && (!selected || !selected->showTab)) {
        this->UseLocalLibrary();
        this->active = LocalLibrary;
        this->pending = LocalLibrary;
        this->libraryChanged();
    }

    const auto previous = std::exchange(this->saved, std::move(draft)).profiles;
    if (refreshDestination) {
        Activate(active);
    }

    for (const auto& profile : this->saved.profiles) {
        if (!profile.showTab) {
            continue;
        }

        const auto tab = tabs.find(profile.id);
        // Rechecking a closed server reconnects it. An unrelated edit must
        // leave an explicitly disconnected tab offline.
        const auto* prior = FindServer(previous, profile.id);
        if (tab == tabs.end() || tab->second.status == Status::Offline || !prior || !prior->showTab) {
            /* replacing a background connection must not steal focus. keep a
            pending selection if the user edits it before the server replies. */
            auto selection = Selection::Background;
            if (profile.id == this->active) {
                selection = Selection::Immediate;
            }
            else if (!prior || !prior->showTab || profile.id == requested) {
                selection = Selection::WhenConnected;
            }
            this->Open(profile, selection);
        }
    }

    tabsChanged();
}

void Connections::UseLocalLibrary() {
    Check(this->context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL));
    Check(this->context.SelectLibrary(MC_LIBRARY_LOCAL));
}

void Connections::Select(ServerId id) {
    pending = LocalLibrary;
    if (id == LocalLibrary) {
        if (active != LocalLibrary) {
            this->UseLocalLibrary();
            active = LocalLibrary;
            libraryChanged();
        }

        RememberSelection();
        tabsChanged();
        return;
    }

    if (const auto* profile = FindServer(this->saved.profiles, id); profile && profile->showTab) {
        const auto tab = tabs.find(id);
        if (tab != tabs.end() && tab->second.status == Status::DisconnectedByUser) {
            if (active != id) {
                this->UseLocalLibrary();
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
    const ServerId id = profile.id;
    if (selection != Selection::Background) {
        pending = id;
    }

    try {
        auto& tab = tabs[id];
        if (tab.status == Status::Connected && tab.session->State() == MC_REMOTE_CONNECTED) {
            if (selection != Selection::Background) {
                pending = LocalLibrary;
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
            if (active != LocalLibrary && active != id) {
                this->UseLocalLibrary();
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
            tab.session = std::make_shared<api::RemoteSession>(profile.Options());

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
                        pending = LocalLibrary;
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

void Connections::Activate(ServerId id) {
    try {
        auto view = tabs.at(id).session->OpenLibrary();
        const bool control = FindServer(this->saved.profiles, id)->controlPlayback;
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
        failure(LocalLibrary, wtl::Wide(error.what()));
    }
}

api::Playback* Connections::PlaybackForTab() const {
    const auto* profile = FindServer(this->saved.profiles, this->active);
    if (profile && profile->controlPlayback && !this->Ready()) {
        return nullptr;
    }
    return &this->playback;
}

void Connections::ToggleServerPlayback(ServerId id) {
    // A mode change needs no new session, even if the tab is offline.
    auto updated = this->saved.profiles;
    for (auto& server : updated) {
        if (server.id == id && server.showTab) {
            server.controlPlayback = !server.controlPlayback;
            this->Apply(std::move(updated));
            return;
        }
    }
}

void Connections::Disconnect(ServerId id) {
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
        pending = LocalLibrary;
    }
    if (id == active) {
        this->UseLocalLibrary();
        libraryChanged();
    }
    tabsChanged();
}

void Connections::Reconnect(ServerId id) {
    const auto* profile = FindServer(this->saved.profiles, id);
    if (profile && profile->showTab && !IsOpen(id)) {
        Open(*profile, active == id ? Selection::Immediate : Selection::Background);
    }
}

void Connections::Remove(ServerId id) {
    if (pending == id) {
        pending = LocalLibrary;
    }
    tabs.erase(id);
    if (active == id) {
        this->UseLocalLibrary();
        libraryChanged();
    }

    tabsChanged();
}

void Connections::Move(ServerId id, ServerId destination) {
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

void Connections::Close(ServerId id) {
    if (id == LocalLibrary) {
        return;
    }

    auto updated = this->saved.profiles;
    for (auto& profile : updated) {
        if (profile.id == id) {
            profile.showTab = false;
            this->Apply(std::move(updated));
            return;
        }
    }
}

void Connections::Disconnected(ServerId id, std::wstring detail) {
    tabs.at(id).status = Status::Offline;
    if (pending == id) {
        pending = LocalLibrary;
    }
    if (active == id) {
        this->UseLocalLibrary();
        libraryChanged();
    }
    tabsChanged();
    failure(id, detail);
}

void Connections::Failed(ServerId id, std::wstring detail) {
    try {
        Remove(id);
    }
    catch (const std::exception& error) {
        failure(LocalLibrary, wtl::Wide(error.what()));
        return;
    }

    failure(id, detail);
}

void Connections::Shutdown() {
    this->tabs.clear();
    this->active = this->pending = LocalLibrary;
}
