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
            if (const auto* profile = FindServer(profiles, id)) {
                return profile->Title();
            }
        }
    }
    return {};
}

void Connections::Restore(const std::wstring& host) {
    auto saved = LoadConnections();
    profiles = std::move(saved.profiles);

    if (!host.empty()) {
        saved.selected = this->EnsureHost(host);
        SaveConnections(profiles, saved.selected);
    }

    order = LoadTabOrder();
    SyncOrder();
    for (const auto& profile : profiles) {
        if (profile.open) {
            Open(profile, profile.id == saved.selected ? Selection::Immediate : Selection::Background);
        }
    }

    tabsChanged();
}

/* match the endpoint without taking credentials from an unrelated
profile. relaunches must leave the other live connections intact. */
ServerId Connections::EnsureHost(const std::wstring& host) {
    Server requested;
    requested.host = host;
    const auto found = std::find_if(this->profiles.begin(), this->profiles.end(), [&](const Server& s) {
        return s.SameEndpoint(requested);
    });

    if (found != this->profiles.end()) {
        found->open = true;
        return found->id;
    }

    requested.id = NextServerId(this->profiles);
    requested.name = host;
    auto nameInUse = [&](const Server& profile) {
        return _wcsicmp(profile.Title().c_str(), requested.name.c_str()) == 0;
    };

    int suffix = 2;
    while (std::any_of(this->profiles.begin(), this->profiles.end(), nameInUse)) {
        requested.name = host + L" (" + std::to_wstring(suffix++) + L")";
    }

    this->profiles.push_back(std::move(requested));
    return this->profiles.back().id;
}

void Connections::OpenHost(const std::wstring& host) {
    const auto id = this->EnsureHost(host);
    SaveConnections(this->profiles, id);
    this->SyncOrder();
    this->Select(id);
}

void Connections::SyncOrder() {
    // Profile order belongs to the editor. Display order includes Local and
    // only checked profiles, even when their current session is unavailable.
    std::vector<ServerId> visible;
    auto append = [&](ServerId id) {
        if (std::find(visible.begin(), visible.end(), id) == visible.end()) {
            visible.push_back(id);
        }
    };

    for (auto id : order) {
        const auto* profile = FindServer(profiles, id);
        if (id == LocalLibrary || (profile && profile->open)) {
            append(id);
        }
    }

    if (std::find(visible.begin(), visible.end(), LocalLibrary) == visible.end()) {
        visible.insert(visible.begin(), LocalLibrary);
    }
    for (const auto& profile : profiles) {
        if (profile.open) {
            append(profile.id);
        }
    }
    order = std::move(visible);
}

void Connections::Apply(Servers updated) {
    const auto error = ValidateServers(updated);
    if (!error.empty()) {
        throw std::runtime_error(wtl::Utf8(error));
    }

    // Names and playback preferences can change without reconnecting.
    // Retire changed sessions before creating replacements under the same ID.
    const auto requested = this->pending;
    bool refreshDestination = false;
    for (const auto& prior : profiles) {
        if (tabs.find(prior.id) == tabs.end()) {
            continue;
        }

        const auto* next = FindServer(updated, prior.id);
        if (!next || !prior.SameConnection(*next) || !prior.SameStreaming(*next)) {
            Remove(prior.id);
        }
        else if (prior.open && !next->open) {
            Disconnect(prior.id);
        }
        else if (next->open && active == prior.id && Ready() &&
            prior.controlPlaybackOnServer != next->controlPlaybackOnServer)
        {
            refreshDestination = true;
        }
    }

    const auto* selected = FindServer(updated, active);
    if (active != LocalLibrary && (!selected || !selected->open)) {
        Select(LocalLibrary);
    }

    SaveConnections(updated, active);
    const auto previous = std::exchange(profiles, std::move(updated));
    SyncOrder();
    if (refreshDestination) {
        Activate(active);
    }

    for (const auto& profile : profiles) {
        if (!profile.open) {
            continue;
        }

        const auto tab = tabs.find(profile.id);
        // Rechecking a closed server reconnects it. An unrelated edit must
        // leave an explicitly disconnected tab offline.
        const auto* prior = FindServer(previous, profile.id);
        if (tab == tabs.end() || tab->second.status == Status::Offline || !prior || !prior->open) {
            /* replacing a background connection must not steal focus. keep a
            pending selection if the user edits it before the server replies. */
            auto selection = Selection::Background;
            if (profile.id == this->active) {
                selection = Selection::Immediate;
            }
            else if (!prior || !prior->open || profile.id == requested) {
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

    if (const auto* profile = FindServer(profiles, id); profile && profile->open) {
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
            const auto host = wtl::Utf8(profile.host);
            const auto password = wtl::Utf8(profile.password);
            mc_remote_options options = MC_REMOTE_OPTIONS_DEFAULT;
            options.host = host.c_str();
            options.password = password.c_str();
            options.websocket_port = static_cast<uint16_t>(profile.metadata);
            options.http_port = static_cast<uint16_t>(profile.audio);
            options.websocket_tls = options.http_tls = profile.tls;
            options.http_tls_allow_untrusted_certificate = profile.allowUntrusted;
            options.transcode_mode = profile.transcodeMode;
            options.transcoder_format = profile.encoder;
            options.transcoder_bitrate_kbps = profile.bitrateKbps;
            tab.session = std::make_shared<api::RemoteSession>(options);

            // Explicit attempts have their own completion. Keep the offline
            // message stable while the session retries in the background.
            tab.listener = tab.session->RegisterListener(context, [this, id](const mc_remote_session_event& event) {
                const auto current = tabs.find(id);
                if (event.type != MC_REMOTE_SESSION_STATE_CHANGED || current == tabs.end()) {
                    return;
                }

                auto& remote = current->second;
                if (remote.status == Status::Connecting || event.payload.state != remote.session->State()) {
                    return;
                }

                if (event.payload.state == MC_REMOTE_CONNECTED && remote.status == Status::Offline) {
                    remote.status = Status::Connected;
                    if (active == id) {
                        Activate(id);
                    }
                    tabsChanged();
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
        const bool control = FindServer(profiles, id)->controlPlaybackOnServer;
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
        SaveSelectedConnection(active);
    }
    catch (const std::exception& error) {
        failure(LocalLibrary, wtl::Wide(error.what()));
    }
}

api::Playback* Connections::PlaybackForTab() const {
    const auto* profile = FindServer(this->profiles, this->active);
    if (profile && profile->controlPlaybackOnServer && !this->Ready()) {
        return nullptr;
    }
    return &this->playback;
}

void Connections::ToggleServerPlayback(ServerId id) {
    // A mode change needs no new session, even if the tab is offline.
    auto updated = profiles;
    for (auto& server : updated) {
        if (server.id == id && server.open) {
            server.controlPlaybackOnServer = !server.controlPlaybackOnServer;
            SaveConnections(updated, active);
            profiles = std::move(updated);
            if (active == id && Ready()) {
                Activate(id);
            }
            tabsChanged();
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
    const auto* profile = FindServer(profiles, id);
    if (profile && profile->open && !IsOpen(id)) {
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
    auto updated = order;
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

    SaveTabOrder(updated);
    order = std::move(updated);
    tabsChanged();
}

void Connections::Close(ServerId id) {
    if (id == LocalLibrary) {
        return;
    }

    if (id == active) {
        Select(LocalLibrary);
    }
    Disconnect(id);

    for (auto& profile : profiles) {
        if (profile.id == id) {
            profile.open = false;
            SaveConnections(profiles, active);
            SyncOrder();
            tabsChanged();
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
