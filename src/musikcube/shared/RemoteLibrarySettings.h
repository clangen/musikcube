#pragma once

#include <musikcore/settings.hpp>
#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace musik { namespace cube {
    using ServerId = int32_t;
    inline constexpr ServerId LocalLibrary = 0;

    struct SavedRemoteLibrary {
        const std::string& Title() const { return this->name.empty() ? this->host : this->name; }

        bool SameEndpoint(const SavedRemoteLibrary& other) const {
            return this->host == other.host && this->websocketPort == other.websocketPort &&
                this->httpPort == other.httpPort && this->tls == other.tls;
        }

        bool SameConnection(const SavedRemoteLibrary& other) const {
            return this->SameEndpoint(other) && this->password == other.password &&
                this->allowUntrusted == other.allowUntrusted && this->transcodeMode == other.transcodeMode &&
                (this->transcodeMode == MC_REMOTE_TRANSCODE_ORIGINAL ||
                    (this->encoder == other.encoder && this->bitrate == other.bitrate));
        }

        bool operator!=(const SavedRemoteLibrary& other) const {
            return !this->SameConnection(other) || this->name != other.name || this->encoder != other.encoder ||
                this->bitrate != other.bitrate || this->controlPlayback != other.controlPlayback ||
                this->showTab != other.showTab;
        }

        /* the host and password point into this profile. keep it unchanged until the call returns. */
        mc_remote_session_options Options() const {
            mc_remote_session_options options = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
            options.host = this->host.c_str();
            options.password = this->password.c_str();
            options.websocket_port = static_cast<uint16_t>(this->websocketPort);
            options.http_port = static_cast<uint16_t>(this->httpPort);
            options.websocket_tls = options.http_tls = this->tls;
            options.http_tls_allow_untrusted_certificate = this->allowUntrusted;
            options.transcode_mode = this->transcodeMode;
            options.transcoder_format = this->encoder;
            options.transcoder_bitrate_kbps = this->bitrate;
            return options;
        }

        ServerId id = LocalLibrary;
        std::string name;
        std::string host;
        std::string password;
        int websocketPort = MC_REMOTE_DEFAULT_WEBSOCKET_PORT;
        int httpPort = MC_REMOTE_DEFAULT_HTTP_PORT;
        bool tls = false;
        bool allowUntrusted = false;
        mc_remote_transcode_mode transcodeMode = MC_REMOTE_TRANSCODE_ORIGINAL;
        mc_remote_transcoder_format encoder = MC_REMOTE_TRANSCODER_MP3;
        uint32_t bitrate = 128;
        bool controlPlayback = false;
        bool showTab = true;
    };

    /* the native desktop clients edit remote servers. keep egui's local server
    entries and their tab positions intact without trying to resolve them. */
    struct RemoteLibrarySettings {
        static RemoteLibrarySettings Read(const char* frontend = nullptr) {
            RemoteLibrarySettings result;
            auto read = [](void* data, const mc_remote_library_settings* snapshot) {
                auto& out = *static_cast<RemoteLibrarySettings*>(data);
                try {
                    out.selected = snapshot->selected;
                    out.revision = snapshot->revision;
                    out.order.assign(snapshot->tabs, snapshot->tabs + snapshot->tab_count);
                    for (size_t i = 0; i < snapshot->server_count; ++i) {
                        const auto& s = snapshot->servers[i];
                        const auto& o = *s.options;
                        auto& row = s.connect_local ? out.daemons.emplace_back() : out.profiles.emplace_back();
                        row.id = s.id;
                        out.nextId = std::max(out.nextId, s.id + 1);
                        row.name = s.name;
                        row.host = o.host;
                        row.password = o.password;
                        row.websocketPort = o.websocket_port;
                        row.httpPort = o.http_port;
                        row.tls = o.websocket_tls;
                        row.allowUntrusted = o.http_tls_allow_untrusted_certificate != 0;
                        row.transcodeMode = o.transcode_mode;
                        row.encoder = o.transcoder_format;
                        row.bitrate = o.transcoder_bitrate_kbps;
                        row.controlPlayback = s.control_playback;
                        const auto tab = std::find(snapshot->tabs, snapshot->tabs + snapshot->tab_count, s.id);
                        row.showTab = tab != snapshot->tabs + snapshot->tab_count;
                        if (s.session_layout) {
                            out.layouts[s.id] = s.session_layout;
                        }
                        if (s.connect_local && row.showTab) {
                            out.hiddenTabs[tab - snapshot->tabs] = s.id;
                            out.order.erase(std::find(out.order.begin(), out.order.end(), s.id));
                        }
                    }
                }
                catch (...) {
                    out.order.clear();
                }
            };
            const auto status = mc_remote_library_settings_read(frontend, read, &result);
            if (status != MC_OK || result.order.empty()) {
                throw core::api::Error(status == MC_OK ? MC_ERROR_INTERNAL : status);
            }
            return result;
        }

        /* only egui can open a local daemon. keep its selection on disk when another client edits a profile. */
        ServerId VisibleSelection() const {
            return std::find(this->order.begin(), this->order.end(), this->selected) == this->order.end()
                ? LocalLibrary
                : this->selected;
        }

        bool TitleInUse(const std::string& title) const {
            const auto matches = [&](const std::string& value) {
                return std::equal(value.begin(), value.end(), title.begin(), title.end(), [](unsigned char a, unsigned char b) {
                    return std::tolower(a) == std::tolower(b);
                });
            };
            return matches("Local") ||
                std::any_of(this->profiles.begin(), this->profiles.end(), [&](const auto& profile) {
                    return matches(profile.Title());
                }) ||
                std::any_of(this->daemons.begin(), this->daemons.end(), [&](const auto& daemon) {
                    return matches(daemon.name.empty() ? "Local server" : daemon.name);
                });
        }

        ServerId NextId() const {
            ServerId next = this->nextId;
            for (const auto* list : { &this->profiles, &this->daemons }) {
                for (const auto& row : *list) {
                    next = std::max(next, row.id + 1);
                }
            }
            return next;
        }

        mc_result Select(ServerId id, const char* frontend = nullptr) {
            if (this->selected == id) {
                return MC_OK;
            }
            const auto prior = std::exchange(this->selected, id);
            const auto result = this->Save(frontend);
            if (result != MC_OK) {
                this->selected = prior;
            }
            return result;
        }

        mc_result Save(const char* frontend = nullptr) {
            std::vector<mc_saved_remote_library> rows;
            std::vector<mc_remote_session_options> options;
            /* keep every pointer in rows valid until the save returns. */
            options.reserve(this->profiles.size() + this->daemons.size());
            std::vector<ServerId> visible { LocalLibrary };
            for (const auto* list : { &this->profiles, &this->daemons }) {
                const bool daemon = list == &this->daemons;
                for (const auto& s : *list) {
                    if (s.id <= 0 || s.id == INT32_MAX || s.websocketPort <= 0 || s.websocketPort > UINT16_MAX ||
                        s.httpPort <= 0 || s.httpPort > UINT16_MAX || !s.bitrate ||
                        s.name.find('\0') != std::string::npos || s.host.find('\0') != std::string::npos ||
                        s.password.find('\0') != std::string::npos)
                    {
                        return MC_ERROR_INVALID_ARGUMENT;
                    }
                    const auto layout = this->layouts.find(s.id);
                    options.push_back(s.Options());
                    rows.push_back({ s.id, s.name.c_str(), &options.back(), daemon, s.controlPlayback,
                        layout == this->layouts.end() ? nullptr : layout->second.c_str() });
                    if (!daemon && s.showTab) {
                        visible.push_back(s.id);
                    }
                }
            }
            /* retain the relative order of existing tabs, then append newly opened ones. */
            auto ordered = visible.begin();
            for (auto id : this->order) {
                const auto found = std::find(ordered, visible.end(), id);
                if (found != visible.end()) {
                    std::rotate(ordered, found, found + 1);
                    ++ordered;
                }
            }
            auto tabs = visible;
            for (const auto& [index, id] : this->hiddenTabs) {
                tabs.insert(tabs.begin() + std::min(index, tabs.size()), id);
            }
            const auto active = std::find(tabs.begin(), tabs.end(), this->selected) == tabs.end()
                ? LocalLibrary
                : this->selected;
            mc_remote_library_settings snapshot { rows.data(), rows.size(), tabs.data(), tabs.size(), active,
                this->revision };
            const auto status = mc_remote_library_settings_save(frontend, &snapshot);
            if (status == MC_OK) {
                this->nextId = this->NextId();
                this->revision = snapshot.revision;
                this->order = std::move(visible);
                this->selected = active;
            }
            return status;
        }

        std::vector<SavedRemoteLibrary> profiles;
        std::vector<ServerId> order { LocalLibrary };
        ServerId selected = LocalLibrary;
        std::map<ServerId, std::string> layouts;

    private:
        ServerId nextId = 1;
        uint64_t revision = 0;
        std::vector<SavedRemoteLibrary> daemons;
        std::map<size_t, ServerId> hiddenTabs;
    };
} }
