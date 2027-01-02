#pragma once

#include <musikcore/paths.hpp>
#include <musikcore/settings.hpp>
#include <algorithm>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace musik { namespace cube {
    using LibraryId = int32_t;
    inline constexpr LibraryId DefaultLocalLibrary = MC_DEFAULT_LOCAL_LIBRARY_ID;

    struct SavedLocalLibrary {
        bool IsNew() const { return this->access == core::api::LibraryAccess::ReadWrite; }

        core::api::Library Open(core::api::Context& context) const {
            return core::api::Library::OpenLocal(context, this->directory, this->access);
        }

        LibraryId id = DefaultLocalLibrary;
        std::string name;
        std::string directory;
        core::api::LibraryAccess access = core::api::LibraryAccess::ReadWriteExisting;
        mc_local_library_options options = MC_LOCAL_LIBRARY_OPTIONS_DEFAULT;
    };

    struct SavedRemoteLibrary {
        const std::string& Title() const {
            static const std::string localServer = "Local server";
            if (!this->name.empty()) {
                return this->name;
            }
            return this->connectLocal ? localServer : this->host;
        }

        bool SameEndpoint(const SavedRemoteLibrary& other) const {
            return this->connectLocal == other.connectLocal && this->host == other.host &&
                this->websocketPort == other.websocketPort && this->httpPort == other.httpPort &&
                this->tls == other.tls;
        }

        bool SameConnection(const SavedRemoteLibrary& other) const {
            return this->SameEndpoint(other) && this->password == other.password &&
                this->allowUntrusted == other.allowUntrusted && this->transcodeMode == other.transcodeMode &&
                (this->transcodeMode == MC_REMOTE_TRANSCODE_ORIGINAL ||
                    (this->encoder == other.encoder && this->bitrate == other.bitrate));
        }

        bool operator!=(const SavedRemoteLibrary& other) const {
            return !this->SameConnection(other) || this->name != other.name || this->encoder != other.encoder ||
                this->bitrate != other.bitrate || this->controlPlayback != other.controlPlayback;
        }

        /* the host and password point into this entry. keep it unchanged until the call returns. */
        mc_remote_session_options Options() const& {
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

        mc_remote_session_options Options() const&& = delete;

        LibraryId id = DefaultLocalLibrary;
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

        /* egui can resolve the local server at connection time. keep these
        entries and their positions in the shared tab order on every client. */
        bool connectLocal = false;
    };

    /* order contains every open tab, including the default local library
    when visible. removing a tab leaves the saved library intact. */
    struct LibrarySettings {
        static LibrarySettings Read() {
            std::optional<LibrarySettings> result;
            const auto status = mc_library_settings_read(
                [](void* data, const mc_library_settings* snapshot) noexcept {
                    auto& output = *static_cast<std::optional<LibrarySettings>*>(data);
                    try {
                        output.emplace().Load(*snapshot);
                    }
                    catch (const std::exception&) {
                        output.reset();
                    }
                },
                &result);
            if (status != MC_OK || !result) {
                throw core::api::Error(status == MC_OK ? MC_ERROR_INTERNAL : status);
            }
            return std::move(*result);
        }

        /* forgetting an entry leaves its database intact. never derive a
        new directory from a name or ID that could be reused. */
        SavedLocalLibrary NewLocal(std::string name) const {
            const auto id = this->NextId();
            if (id == INT32_MAX) {
                throw core::api::Error(MC_ERROR_INVALID_ARGUMENT);
            }
            auto directory = core::api::ReadPath(MC_PATH_DATA);
            if (directory.empty()) {
                throw core::api::Error(MC_ERROR_IO);
            }
            try {
                std::random_device random;
                directory += "libraries/" + std::to_string(random()) + "-" + std::to_string(random()) + "-" +
                    std::to_string(random()) + "-" + std::to_string(random());
            }
            catch (const std::runtime_error&) {
                throw core::api::Error(MC_ERROR_IO);
            }
            return { id, std::move(name), std::move(directory), core::api::LibraryAccess::ReadWrite };
        }

        SavedLocalLibrary ExistingLocal(std::string name, const std::string& directory) const {
            namespace fs = std::filesystem;
            const auto path = fs::u8path(directory);
            std::error_code error;
            if (!path.is_absolute() || !fs::is_regular_file(path / "musik.db", error)) {
                throw core::api::Error(error && error != std::errc::no_such_file_or_directory
                    ? MC_ERROR_IO
                    : MC_ERROR_NOT_FOUND);
            }
            for (const auto& local : this->locals) {
                if (fs::equivalent(path / "musik.db", fs::u8path(local.directory) / "musik.db", error)) {
                    throw core::api::Error(MC_ERROR_INVALID_ARGUMENT);
                }
            }
            return { this->NextId(), std::move(name), directory };
        }

        bool IsLocal(LibraryId id) const {
            return id == DefaultLocalLibrary || std::any_of(this->locals.begin(), this->locals.end(),
                [id](const auto& local) { return local.id == id; });
        }

        bool NeedsDefaultLibrarySetup(const core::api::Context& context) const {
            /* hidden libraries still count even when only the default tab is open. */
            return this->locals.empty() && this->remotes.empty() &&
                !context.GetDefaultLocalLibrary().GetStatus().configured;
        }

        bool IsOpen(LibraryId id) const {
            return std::find(this->order.begin(), this->order.end(), id) != this->order.end();
        }

        void SetOpen(LibraryId id, bool open) {
            const auto tab = std::find(this->order.begin(), this->order.end(), id);
            if (open) {
                if (tab == this->order.end()) {
                    this->order.push_back(id);
                }
            }
            else if (tab != this->order.end()) {
                this->order.erase(tab);
                if (this->order.empty()) {
                    this->order.push_back(DefaultLocalLibrary);
                }
            }
        }

        bool TitleInUse(std::string_view title, LibraryId except = DefaultLocalLibrary) const {
            const auto lower = [](unsigned char c) {
                return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
            };
            const auto matches = [&](std::string_view value) {
                return std::equal(value.begin(), value.end(), title.begin(), title.end(), [&](char a, char b) {
                    return lower(a) == lower(b);
                });
            };
            return matches("Local") ||
                std::any_of(this->locals.begin(), this->locals.end(),
                    [&](const auto& local) {
                        return local.id != except && matches(local.name);
                    }) ||
                std::any_of(this->remotes.begin(), this->remotes.end(), [&](const auto& remote) {
                    return remote.id != except && matches(remote.Title());
                });
        }

        /* INT32_MAX means the client has exhausted its usable IDs. */
        LibraryId NextId() const {
            auto next = this->nextId;
            const auto include = [&](LibraryId id) {
                if (id >= next) {
                    next = id == INT32_MAX ? id : id + 1;
                }
            };
            for (const auto& local : this->locals) {
                include(local.id);
            }
            for (const auto& remote : this->remotes) {
                include(remote.id);
            }
            return next;
        }

        /* use `Save()` for edits. selecting the current tab does no work. */
        mc_result Select(LibraryId id) { return this->selected == id ? MC_OK : this->Save(id); }

        /* choose a fallback only after the final edit. hiding and reopening
        a tab before saving must leave the selection intact. */
        mc_result Save() {
            if (this->IsOpen(this->selected)) {
                return this->Save(this->selected);
            }
            if (this->order.empty()) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            return this->Save(this->IsOpen(DefaultLocalLibrary) ? DefaultLocalLibrary : this->order.front());
        }

        mc_local_library_options defaultLocal = MC_LOCAL_LIBRARY_OPTIONS_DEFAULT;
        std::vector<SavedLocalLibrary> locals;
        std::vector<SavedRemoteLibrary> remotes;
        std::vector<LibraryId> order { DefaultLocalLibrary };
        LibraryId selected = DefaultLocalLibrary;

    private:
        void Load(const mc_library_settings& snapshot) {
            this->revision = snapshot.revision;
            this->selected = snapshot.selected;
            this->order.assign(snapshot.tabs, snapshot.tabs + snapshot.tab_count);
            this->defaultLocal = snapshot.default_local;
            this->locals.reserve(snapshot.local_count);
            for (size_t i = 0; i < snapshot.local_count; ++i) {
                const auto& local = snapshot.locals[i];
                this->locals.push_back({
                    local.id, local.name, local.directory, core::api::LibraryAccess::ReadWriteExisting, local.options
                });
            }
            this->remotes.reserve(snapshot.server_count);
            for (size_t i = 0; i < snapshot.server_count; ++i) {
                const auto& server = snapshot.servers[i];
                const auto& options = *server.options;
                auto& remote = this->remotes.emplace_back();
                remote.id = server.id;
                remote.name = server.name;
                remote.host = options.host;
                remote.password = options.password ? options.password : "";
                remote.websocketPort = options.websocket_port;
                remote.httpPort = options.http_port;
                remote.tls = options.websocket_tls;
                remote.allowUntrusted = options.http_tls_allow_untrusted_certificate != 0;
                remote.transcodeMode = options.transcode_mode;
                remote.encoder = options.transcoder_format;
                remote.bitrate = options.transcoder_bitrate_kbps;
                remote.controlPlayback = server.control_playback;
                remote.connectLocal = server.connect_local;
            }
            this->nextId = this->NextId();
        }

        mc_result Save(LibraryId selection) {
            std::vector<mc_saved_local_library> localRows;
            localRows.reserve(this->locals.size());
            for (const auto& local : this->locals) {
                if (local.name.find('\0') != std::string::npos || local.directory.find('\0') != std::string::npos) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                localRows.push_back({ local.id, local.name.c_str(), local.directory.c_str(), local.options });
            }

            std::vector<mc_saved_remote_library> servers;
            std::vector<mc_remote_session_options> options;
            servers.reserve(this->remotes.size());
            /* each server points into options until the save returns. */
            options.reserve(this->remotes.size());
            for (const auto& remote : this->remotes) {
                if (remote.websocketPort <= 0 || remote.websocketPort > UINT16_MAX ||
                    remote.httpPort <= 0 || remote.httpPort > UINT16_MAX || !remote.bitrate ||
                    remote.name.find('\0') != std::string::npos || remote.host.find('\0') != std::string::npos ||
                    remote.password.find('\0') != std::string::npos)
                {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                options.push_back(remote.Options());
                servers.push_back({
                    remote.id, remote.name.c_str(), &options.back(), remote.connectLocal, remote.controlPlayback
                });
            }

            mc_library_settings snapshot {
                servers.data(), servers.size(), localRows.data(), localRows.size(),
                this->order.data(), this->order.size(), selection, this->revision, this->defaultLocal
            };
            const auto status = mc_library_settings_save(&snapshot);
            if (status == MC_OK) {
                for (auto& local : this->locals) {
                    local.access = core::api::LibraryAccess::ReadWriteExisting;
                }
                this->revision = snapshot.revision;
                this->selected = selection;
                this->nextId = this->NextId();
            }
            return status;
        }

        /* an old tab may still be closing. do not recycle its ID while
        this settings instance survives. */
        LibraryId nextId = 1;
        uint64_t revision = 0;
    };
} }
