#include "LibraryConnections.h"
#include "AsyncCallbackScope.h"
#include "Locale.h"
#include <musikcore/common/InternalSettingKeys.h>
#include <musikcore/library/remote-session.hpp>
#include <musikcore/log.hpp>
#include <musikcore/playback.hpp>
#include <algorithm>
#include <limits>
#include <utility>

namespace api = musik::core::api;
using namespace musik::cube;

namespace {
    constexpr auto storeName = "tui-libraries";
    constexpr auto countKey = "Count";
    constexpr auto selectedKey = "Selected";
    constexpr auto nextIdKey = "NextId";
    constexpr auto maxBitrate = 9998;

    const std::map<std::string, mc_remote_transcoder_format> encoders {
        { "mp3", MC_REMOTE_TRANSCODER_MP3 },
        { "ogg", MC_REMOTE_TRANSCODER_OGG },
        { "opus", MC_REMOTE_TRANSCODER_OPUS },
        { "flac", MC_REMOTE_TRANSCODER_FLAC },
        { "aac", MC_REMOTE_TRANSCODER_AAC },
    };

    bool validLabel(const std::string& label) {
        /* terminal control characters can move the cursor outside the tab. */
        return label.find_first_not_of(' ') != std::string::npos && std::ranges::none_of(label, [](unsigned char ch) {
            return ch < ' ' || ch == 0x7f;
        });
    }

    bool validProfile(const ServerProfile& profile) {
        return validLabel(profile.name) && validLabel(profile.host) &&
            profile.password.find('\0') == std::string::npos && profile.websocketPort > 0 &&
            profile.websocketPort <= UINT16_MAX && profile.httpPort > 0 && profile.httpPort <= UINT16_MAX &&
            profile.bitrate > 0 && profile.bitrate <= maxBitrate && encoders.contains(profile.format);
    }

    mc_remote_options optionsFor(const ServerProfile& profile) {
        mc_remote_options options = MC_REMOTE_OPTIONS_DEFAULT;
        options.host = profile.host.c_str();
        options.password = profile.password.c_str();
        options.websocket_port = static_cast<uint16_t>(profile.websocketPort);
        options.http_port = static_cast<uint16_t>(profile.httpPort);
        options.websocket_tls = options.http_tls = profile.tls;
        options.http_tls_allow_untrusted_certificate = profile.allowUntrusted;
        if (profile.transcode) {
            options.transcode_mode = MC_REMOTE_TRANSCODE_ALWAYS;
            options.transcoder_format = encoders.at(profile.format);
            options.transcoder_bitrate_kbps = profile.bitrate;
        }
        return options;
    }

    ServerProfile readProfile(const api::Settings& store, size_t index) {
        const auto key = "Server" + std::to_string(index);
        ServerProfile profile;
        profile.id = store.GetInt(key + "Id");
        profile.name = store.GetString(key + "Name");
        profile.host = store.GetString(key + "Host");
        profile.password = store.GetString(key + "Password");
        profile.websocketPort = store.GetInt(key + "WebsocketPort", profile.websocketPort);
        profile.httpPort = store.GetInt(key + "HttpPort", profile.httpPort);
        profile.tls = store.GetBool(key + "Tls");
        profile.allowUntrusted = store.GetBool(key + "AllowUntrusted");
        profile.transcode = store.GetBool(key + "Transcode");
        profile.format = store.GetString(key + "Format", profile.format);
        profile.bitrate = store.GetInt(key + "Bitrate", profile.bitrate);
        profile.controlPlayback = store.GetBool(key + "ControlPlayback");
        profile.showTab = store.GetBool(key + "ShowTab", true);
        return profile;
    }

    void writeProfile(api::Settings& store, size_t index, const ServerProfile& profile) {
        const auto key = "Server" + std::to_string(index);
        store.SetInt(key + "Id", profile.id);
        store.SetString(key + "Name", profile.name);
        store.SetString(key + "Host", profile.host);
        store.SetString(key + "Password", profile.password);
        store.SetInt(key + "WebsocketPort", profile.websocketPort);
        store.SetInt(key + "HttpPort", profile.httpPort);
        store.SetBool(key + "Tls", profile.tls);
        store.SetBool(key + "AllowUntrusted", profile.allowUntrusted);
        store.SetBool(key + "Transcode", profile.transcode);
        store.SetString(key + "Format", profile.format);
        store.SetInt(key + "Bitrate", profile.bitrate);
        store.SetBool(key + "ControlPlayback", profile.controlPlayback);
        store.SetBool(key + "ShowTab", profile.showTab);
    }

    mc_result importSettings(api::Settings& store, const api::Settings& prefs) {
        constexpr int legacyRemote = 2;
        constexpr auto controlPlaybackKey = "ControlPlaybackOnServer";
        constexpr auto defaultHost = "127.0.0.1";
        ServerProfile profile;
        profile.host = prefs.GetString(MC_SETTING_KEY_REMOTE_LIBRARY_HOSTNAME, defaultHost);
        profile.websocketPort = prefs.GetInt(MC_SETTING_KEY_REMOTE_LIBRARY_WSS_PORT, profile.websocketPort);
        profile.httpPort = prefs.GetInt(MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_PORT, profile.httpPort);

        /* the old client also wrote defaults on a local-only startup. the
        daemon reads its own plugin settings, never a saved server profile. */
        if (!prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_VIEWED) && profile.host == defaultHost &&
            profile.websocketPort == MC_REMOTE_DEFAULT_WEBSOCKET_PORT &&
            profile.httpPort == MC_REMOTE_DEFAULT_HTTP_PORT)
        {
            return MC_OK;
        }

        profile.id = 1;
        profile.name = profile.host;
        profile.password = prefs.GetString(MC_SETTING_KEY_REMOTE_LIBRARY_PASSWORD);
        profile.tls = prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_WSS_TLS) ||
            prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_TLS);
        profile.allowUntrusted = prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_TLS_ALLOW_UNTRUSTED_CERTIFICATE);
        profile.transcode = prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_ENABLED);
        profile.format = prefs.GetString(MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_FORMAT, profile.format);
        profile.bitrate = prefs.GetInt(MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_BITRATE, profile.bitrate);
        profile.controlPlayback = prefs.GetBool(controlPlaybackKey);
        if (!validProfile(profile)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        writeProfile(store, 0, profile);
        store.SetInt(countKey, 1);
        store.SetInt(nextIdKey, profile.id + 1);
        store.SetInt(selectedKey, prefs.GetInt("LibraryType") == legacyRemote ? profile.id : LocalLibrary);
        return store.Save();
    }
}

bool ServerProfile::SameConnection(const ServerProfile& other) const {
    return this->host == other.host && this->password == other.password && this->websocketPort == other.websocketPort &&
        this->httpPort == other.httpPort && this->tls == other.tls && this->allowUntrusted == other.allowUntrusted &&
        this->transcode == other.transcode &&
        (!this->transcode || (this->format == other.format && this->bitrate == other.bitrate));
}

struct LibraryConnections::Connection {
    explicit Connection(const ServerProfile& profile)
    : session(optionsFor(profile)) {}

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
    return std::ranges::any_of(this->profiles, &ServerProfile::showTab);
}

const ServerProfile* LibraryConnections::FindTab(ServerId id) const {
    const auto found = std::ranges::find(this->profiles, id, &ServerProfile::id);
    return found == this->profiles.end() || !found->showTab ? nullptr : &*found;
}

mc_result LibraryConnections::Restore() {
    try {
        api::Settings store(storeName);
        const api::Settings prefs(MC_SETTINGS_APPLICATION);
        if (store.GetInt(countKey, -1) == -1) {
            const auto result = importSettings(store, prefs);
            if (result != MC_OK) {
                return result;
            }
        }
        const auto count = store.GetInt(countKey);
        std::vector<ServerProfile> saved;
        for (int i = 0; i < count; ++i) {
            auto profile = readProfile(store, i);
            if (profile.id <= LocalLibrary || !validProfile(profile) ||
                std::ranges::find(saved, profile.id, &ServerProfile::id) != saved.end())
            {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            saved.push_back(std::move(profile));
        }
        this->profiles = std::move(saved);

        const auto selected = store.GetInt(selectedKey);
        if (!prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL) && this->FindTab(selected)) {
            this->active = selected;
        }

        /* background sessions can restore queued tracks without changing the
        selected library or leaving daemon mode. */
        for (const auto& profile : this->profiles) {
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

bool LibraryConnections::WouldReopenLibrary(const ServerProfile& profile) const {
    if (profile.id == LocalLibrary || profile.id != this->active) {
        return false;
    }
    const auto* current = this->FindTab(profile.id);
    return current &&
        (!profile.showTab || current->controlPlayback != profile.controlPlayback || !current->SameConnection(profile));
}

mc_result LibraryConnections::Save(ServerProfile profile) {
    if (!validProfile(profile) || profile.name == _TSTR("settings_library_type_local")) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    for (const auto& existing : this->profiles) {
        if (existing.id != profile.id && existing.name == profile.name) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
    }

    const bool adding = profile.id == LocalLibrary;
    auto prior = std::ranges::find(this->profiles, profile.id, &ServerProfile::id);
    if (!adding && prior == this->profiles.end()) {
        return MC_ERROR_NOT_FOUND;
    }
    try {
        api::Settings store(storeName);
        if (adding) {
            profile.id = store.GetInt(nextIdKey, 1);
            for (const auto& existing : this->profiles) {
                if (existing.id == std::numeric_limits<ServerId>::max()) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                profile.id = std::max(profile.id, existing.id + 1);
            }
            if (profile.id <= LocalLibrary || profile.id == std::numeric_limits<ServerId>::max()) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            store.SetInt(nextIdKey, profile.id + 1);
            store.SetInt(countKey, static_cast<int>(this->profiles.size() + 1));
        }
        writeProfile(store, prior - this->profiles.begin(), profile);
        if (!profile.showTab && this->active == profile.id) {
            store.SetInt(selectedKey, LocalLibrary);
        }
        const auto saved = store.Save();
        if (saved != MC_OK) {
            return saved;
        }
    }
    catch (const api::Error& error) {
        return error.Result();
    }

    const bool reopen = this->WouldReopenLibrary(profile);
    const bool replace = !adding && !prior->SameConnection(profile);
    const bool connect = profile.showTab && (adding || replace || !prior->showTab);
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

    auto& saved = adding ? this->profiles.emplace_back() : *prior;
    saved = std::move(profile);
    if (reopen) {
        if (!saved.showTab) {
            this->active = LocalLibrary;
        }
        return this->Activate();
    }
    if (connect) {
        this->Connect(saved, true);
    }
    this->changed(false);
    return MC_OK;
}

mc_result LibraryConnections::Remove(ServerId id) {
    auto it = std::ranges::find(this->profiles, id, &ServerProfile::id);
    if (it == this->profiles.end()) {
        return MC_ERROR_NOT_FOUND;
    }
    try {
        api::Settings store(storeName);
        for (auto next = it + 1; next != this->profiles.end(); ++next) {
            writeProfile(store, next - this->profiles.begin() - 1, *next);
        }
        /* clear the unused slot too, including its password. */
        writeProfile(store, this->profiles.size() - 1, {});
        store.SetInt(countKey, static_cast<int>(this->profiles.size() - 1));
        if (this->active == id) {
            store.SetInt(selectedKey, LocalLibrary);
        }
        const auto saved = store.Save();
        if (saved != MC_OK) {
            return saved;
        }
    }
    catch (const api::Error& error) {
        return error.Result();
    }

    this->connections.erase(id);
    this->profiles.erase(it);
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
    try {
        api::Settings store(storeName);
        store.SetInt(selectedKey, id);
        const auto saved = store.Save();
        if (saved != MC_OK) {
            return saved;
        }
    }
    catch (const api::Error& error) {
        return error.Result();
    }

    this->active = id;
    return this->Activate(true);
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

mc_result LibraryConnections::Connect(const ServerProfile& profile, bool retry) {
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

std::optional<api::Settings> LibraryConnections::OpenLayoutSettings() const {
    /* during a switch the context can still point at the previous library. */
    if (!this->Ready()) {
        return std::nullopt;
    }
    const auto status = this->context.GetLibraryStatus();
    if (status.state != MC_LIBRARY_CONNECTED) {
        return std::nullopt;
    }

    const auto name = "tui-session-" + std::to_string(this->active) + "-" + status.uuid;
    try {
        return api::Settings(name.c_str());
    }
    catch (const api::Error& error) {
        api::WriteLog(MC_LOG_ERROR, "LibraryConnections", "could not open " + name + ": " + error.what());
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
