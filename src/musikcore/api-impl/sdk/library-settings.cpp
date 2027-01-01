#include <musikcore/settings.h>
#include <musikcore/debug.h>
#include <musikcore/common/SettingsFile.h>
#include <musikcore/support/Common.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/SettingKeys.h>
#include <utf8.h>
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/library/RemoteLibraryService.h>
#include <musikcore/api-impl/common/error.h>
#include <musikcore/api-impl/sdk/remote-session-options.h>
#include <musikcore/api-impl/sdk/settings-shape.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cerrno>
#include <set>
#include <stdexcept>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#endif

namespace {
    using Json = nlohmann::json;
    namespace fs = std::filesystem;
    constexpr uint32_t defaultBitrateKbps = 128;
    constexpr std::array modes { "Original", "Unrecognized", "Always" };
    constexpr std::array encoders { "Mp3", "Opus", "Vorbis", "Flac", "Aac" };

    namespace key {
        constexpr char servers[] = "servers";
        constexpr char locals[] = "locals";
        constexpr char defaultLocal[] = "default_local";
        constexpr char scanOnStartup[] = "scan_on_startup";
        constexpr char removeMissingFiles[] = "remove_missing_files";
        constexpr char tabs[] = "tabs";
        constexpr char selected[] = "selected";
        constexpr char dpapi[] = "dpapi";
        constexpr char id[] = "id";
        constexpr char name[] = "name";
        constexpr char directory[] = "directory";
        constexpr char host[] = "host";
        constexpr char password[] = "password";
        constexpr char metadataPort[] = "metadata_port";
        constexpr char audioPort[] = "audio_port";
        constexpr char tls[] = "tls";
        constexpr char allowUntrusted[] = "allow_untrusted";
        constexpr char connectLocal[] = "connect_local";
        constexpr char controlPlaybackOnServer[] = "control_playback_on_server";
        constexpr char streaming[] = "streaming";
        constexpr char encoder[] = "encoder";
        constexpr char bitrate[] = "bitrate";
    }

    namespace files = musik::core::settings_file;

#ifdef _WIN32
    constexpr DWORD MaxProtectedSize = 64 * 1024 * 1024;
    struct OwnedBytes {
        DATA_BLOB bytes {};
        ~OwnedBytes() { LocalFree(bytes.pbData); }
    };

    std::string Unprotect(const std::string& encoded) {
        if (encoded.empty() || encoded.size() > 4 * ((MaxProtectedSize + 2) / 3)) {
            throw std::runtime_error("Could not read the protected connection settings.");
        }

        DWORD length = 0;

        if (!CryptStringToBinaryA(encoded.c_str(), static_cast<DWORD>(encoded.size()), CRYPT_STRING_BASE64, nullptr,
                &length, nullptr, nullptr) ||
            !length || length > MaxProtectedSize)
        {
            throw std::runtime_error("Could not read the protected connection settings.");
        }

        std::vector<BYTE> bytes(length);

        if (!CryptStringToBinaryA(encoded.c_str(), static_cast<DWORD>(encoded.size()), CRYPT_STRING_BASE64,
                bytes.data(), &length, nullptr, nullptr))
        {
            throw std::runtime_error("Could not read the protected connection settings.");
        }

        DATA_BLOB input { length, bytes.data() };
        OwnedBytes plain;

        if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain.bytes)) {
            throw std::runtime_error("Could not read the protected connection settings.");
        }

        return { reinterpret_cast<const char*>(plain.bytes.pbData), plain.bytes.cbData };
    }

    std::string Protect(const std::string& bytes) {
        if (bytes.size() > MaxProtectedSize) {
            throw std::runtime_error("The connection settings are too large.");
        }

        DATA_BLOB input { (DWORD) bytes.size(), (BYTE*) bytes.data() };
        OwnedBytes encrypted;

        if (!CryptProtectData(&input, L"musikcube libraries", nullptr, nullptr, nullptr,
                CRYPTPROTECT_UI_FORBIDDEN, &encrypted.bytes))
        {
            throw std::runtime_error("Could not protect server settings.");
        }

        constexpr DWORD encoding = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
        DWORD length = 0;

        if (encrypted.bytes.cbData > MaxProtectedSize ||
            !CryptBinaryToStringA(encrypted.bytes.pbData, encrypted.bytes.cbData, encoding, nullptr, &length))
        {
            throw std::runtime_error("Could not encode server settings.");
        }

        std::string encoded(length, '\0');

        if (!CryptBinaryToStringA(encrypted.bytes.pbData, encrypted.bytes.cbData, encoding, encoded.data(), &length)) {
            throw std::runtime_error("Could not encode server settings.");
        }

        encoded.resize(length);
        return encoded;
    }

#endif

    Json readDocument(const fs::path& file) {
        if (!fs::exists(file)) {
            return {
                { key::servers, Json::array() },
                { key::locals, Json::array() },
                { key::tabs, { MC_DEFAULT_LOCAL_LIBRARY_ID } },
                { key::selected, MC_DEFAULT_LOCAL_LIBRARY_ID },
            };
        }
        auto doc = Json::parse(files::Read(file));
#ifdef _WIN32
        if (doc.contains(key::dpapi)) {
            return Json::parse(Unprotect(doc.at(key::dpapi).get<std::string>()));
        }
        /* allow provisioning a password-free file before the first save. */
        for (const auto& row : doc.at(key::servers)) {
            if (!row.value(key::password, "").empty()) {
                throw std::invalid_argument("unprotected password");
            }
        }
#endif
        return doc;
    }

    void require(bool valid) {
        if (!valid) {
            throw std::invalid_argument("invalid library settings");
        }
    }

    int integer(const Json& value, int minimum, int maximum) {
        require(value.is_number_integer() && value >= minimum && value <= maximum);
        return value.get<int>();
    }

    const std::string& stringField(const Json& value) {
        const auto& text = value.get_ref<const std::string&>();
        require(text.find('\0') == std::string::npos);
        return text;
    }

    void validateLabel(const std::string& text) {
        require(text.empty() || text.find_first_not_of(' ') != std::string::npos);
        for (unsigned char ch : text) {
            require(ch >= ' ' && ch != 0x7f);
        }
    }

    std::string titleKey(std::string title) {
        validateLabel(title);
        for (auto& c : title) {
            if (c >= 'A' && c <= 'Z') {
                c += 'a' - 'A';
            }
        }
        return title;
    }

    unsigned indexOf(const auto& choices, const Json& value) {
        const auto found = std::find(choices.begin(), choices.end(), value);
        require(found != choices.end());
        return static_cast<unsigned>(found - choices.begin());
    }

    mc_local_library_options localOptions(const Json& row) {
        require(row.is_object());
        return {
            .scan_on_startup = row.value(key::scanOnStartup, true),
            .remove_missing_files = row.value(key::removeMissingFiles, true),
        };
    }

    Json encodeOptions(const mc_local_library_options& options) {
        return {
            { key::scanOnStartup, options.scan_on_startup },
            { key::removeMissingFiles, options.remove_missing_files },
        };
    }

    uint64_t revision(const Json& doc) {
        return std::hash<std::string> {}(doc.dump());
    }

    /* keep strings in the document alive until the synchronous reader returns. */
    struct Snapshot {
        std::vector<mc_saved_remote_library> servers;
        std::vector<mc_saved_local_library> locals;
        std::vector<mc_remote_session_options> connections;
        std::vector<int32_t> tabs;
        mc_library_settings view {};

        explicit Snapshot(const Json& doc) {
            const auto& rows = doc.at(key::servers);
            require(rows.is_array() && doc.at(key::tabs).is_array());
            this->connections.reserve(rows.size());
            std::set<int32_t> ids { MC_DEFAULT_LOCAL_LIBRARY_ID };
            std::set<std::string> names { "local" };
            const auto saved = doc.find(key::locals);
            require(saved == doc.end() || saved->is_array());
            if (saved != doc.end() && !saved->empty()) {
                /* keep tab edits independent of removable or offline volumes.
                actual file identity is checked when the library opens. */
                const auto normalize = [](fs::path path) {
                    path = path.lexically_normal();
                    return path.has_filename() ? path : path.parent_path();
                };
                using namespace musik::core;
                const auto settings = Settings::ForComponent(prefs::components::Settings, Settings::ModeReadOnly);
                std::set<fs::path> directories { normalize(library::LocalLibraryService::DefaultDirectory(*settings)) };
                for (const auto& row : *saved) {
                    const auto id = integer(row.at(key::id), 1, INT32_MAX - 1);
                    const auto& name = stringField(row.at(key::name));
                    const auto& directory = stringField(row.at(key::directory));
                    require(utf8::is_valid(directory.begin(), directory.end()));
                    const auto path = sdk::fs::pathFromUtf8(directory);
                    require(ids.insert(id).second && !name.empty() && names.insert(titleKey(name)).second);
                    require(path.is_absolute() && directories.insert(normalize(path)).second);
                    this->locals.push_back({
                        .id = id,
                        .name = name.c_str(),
                        .directory = directory.c_str(),
                        .options = localOptions(row),
                    });
                }
            }
            for (const auto& row : rows) {
                const auto id = integer(row.at(key::id), 1, INT32_MAX - 1);
                require(ids.insert(id).second);
                const auto& host = stringField(row.at(key::host));
                const auto& name = row.contains(key::name) ? stringField(row.at(key::name)) : empty;
                const bool local = row.value(key::connectLocal, false);
                require(local || !host.empty());
                validateLabel(host);
                require(names.insert(titleKey(name.empty() ? (local ? "Local server" : host) : name)).second);
                mc_remote_session_options options = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
                options.host = host.c_str();
                options.password = row.contains(key::password) ? stringField(row.at(key::password)).c_str() : "";
                options.websocket_port = static_cast<uint16_t>(
                    integer(row.value(key::metadataPort, Json(MC_REMOTE_DEFAULT_WEBSOCKET_PORT)), 1, UINT16_MAX));
                options.http_port = static_cast<uint16_t>(
                    integer(row.value(key::audioPort, Json(MC_REMOTE_DEFAULT_HTTP_PORT)), 1, UINT16_MAX));
                options.websocket_tls = options.http_tls = row.value(key::tls, false);
                options.http_tls_allow_untrusted_certificate = row.value(key::allowUntrusted, false);
                options.transcode_mode = static_cast<mc_remote_transcode_mode>(
                    indexOf(modes, row.value(key::streaming, modes[MC_REMOTE_TRANSCODE_ORIGINAL])));
                options.transcoder_format = static_cast<mc_remote_transcoder_format>(
                    indexOf(encoders, row.value(key::encoder, encoders[MC_REMOTE_TRANSCODER_MP3])));
                options.transcoder_bitrate_kbps = integer(row.value(key::bitrate, Json(defaultBitrateKbps)), 1,
                    musik::core::library::RemoteLibraryService::MaxTranscoderBitrateKbps);
                this->connections.push_back(options);
                this->servers.push_back({
                    .id = id,
                    .name = name.c_str(),
                    .options = &this->connections.back(),
                    .connect_local = local,
                    .control_playback = row.value(key::controlPlaybackOnServer, false),
                });
            }
            for (const auto& tab : doc.at(key::tabs)) {
                auto id = integer(tab, MC_DEFAULT_LOCAL_LIBRARY_ID, INT32_MAX - 1);
                require(ids.erase(id) == 1);
                this->tabs.push_back(id);
            }
            const auto selected = integer(doc.at(key::selected), MC_DEFAULT_LOCAL_LIBRARY_ID, INT32_MAX - 1);
            require(std::find(this->tabs.begin(), this->tabs.end(), selected) != this->tabs.end());
            this->view = {
                .servers = this->servers.data(),
                .server_count = this->servers.size(),
                .locals = this->locals.data(),
                .local_count = this->locals.size(),
                .tabs = this->tabs.data(),
                .tab_count = this->tabs.size(),
                .selected = selected,
                .revision = revision(doc),
                .default_local = localOptions(doc.value(key::defaultLocal, Json::object())),
            };
        }

        static inline const std::string empty;
    };

    Json encode(const mc_library_settings& settings) {
        require((!settings.server_count || settings.servers) && settings.tabs && settings.tab_count &&
            settings.server_count <= PTRDIFF_MAX / sizeof(mc_saved_remote_library) &&
            (!settings.local_count || settings.locals) &&
            settings.local_count <= PTRDIFF_MAX / sizeof(mc_saved_local_library) &&
            settings.tab_count <= PTRDIFF_MAX / sizeof(int32_t) &&
            settings.tab_count <= settings.server_count + settings.local_count + 1);
        auto localRows = Json::array();
        for (size_t i = 0; i < settings.local_count; ++i) {
            const auto& local = settings.locals[i];
            require(local.name && local.directory);
            auto row = encodeOptions(local.options);
            row[key::id] = local.id;
            row[key::name] = local.name;
            row[key::directory] = local.directory;
            localRows.push_back(std::move(row));
        }
        auto rows = Json::array();
        for (size_t i = 0; i < settings.server_count; ++i) {
            const auto& s = settings.servers[i];
            mc_remote_session_options o = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
            require(musik::core::ffi::readRemoteSessionOptions(s.options, o));
            require(o.host && s.name &&
                o.websocket_tls == o.http_tls && !o.max_pending_queries &&
                static_cast<unsigned>(o.transcode_mode) < modes.size() &&
                static_cast<unsigned>(o.transcoder_format) < encoders.size());
            Json row {
                { key::id, s.id },
                { key::name, s.name },
                { key::host, o.host },
                { key::password, o.password ? o.password : "" },
                { key::metadataPort, o.websocket_port ? o.websocket_port : MC_REMOTE_DEFAULT_WEBSOCKET_PORT },
                { key::audioPort, o.http_port ? o.http_port : MC_REMOTE_DEFAULT_HTTP_PORT },
                { key::tls, o.websocket_tls },
                { key::allowUntrusted, o.http_tls_allow_untrusted_certificate != 0 },
                { key::connectLocal, s.connect_local },
                { key::controlPlaybackOnServer, s.control_playback },
                { key::streaming, modes[o.transcode_mode] },
                { key::encoder, encoders[o.transcoder_format] },
                { key::bitrate, o.transcoder_bitrate_kbps ? o.transcoder_bitrate_kbps : defaultBitrateKbps },
            };
            rows.push_back(std::move(row));
        }
        return {
            { key::servers, std::move(rows) },
            { key::locals, std::move(localRows) },
            { key::defaultLocal, encodeOptions(settings.default_local) },
            { key::tabs, std::vector<int32_t>(settings.tabs, settings.tabs + settings.tab_count) },
            { key::selected, settings.selected },
        };
    }

    mc_result accessSettings(auto operation) {
        return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
            try {
                const auto directory = files::Directory(musik::core::GetDataDirectory(false));
                auto file = directory / musik::core::ffi::LibrarySettingsStore;
                return operation(file.replace_extension(".json"));
            }
            catch (const Json::exception&) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            catch (const std::invalid_argument&) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            catch (const std::runtime_error&) {
                return MC_ERROR_IO;
            }
        });
    }
}

bool musik::core::library::LocalLibraryService::ShouldRemoveMissingFiles() const {
    bool remove = false;
    const auto result = accessSettings([&](const fs::path& file) -> mc_result {
        const auto doc = readDocument(file);
        const Snapshot snapshot(doc);
        /* migration scans can run before an editor saves a new entry. a
        forgotten library or redirected alias can also leave no matching
        preference. only a single matching entry can authorize cleanup. */
        const auto settings = Settings::ForComponent(prefs::components::Settings);
        const auto* options = this->OwnsDatabase(DefaultDirectory(*settings)) ? &snapshot.view.default_local : nullptr;
        for (const auto& local : snapshot.locals) {
            if (this->OwnsDatabase(sdk::fs::pathFromUtf8(local.directory))) {
                if (options) {
                    return MC_OK;
                }
                options = &local.options;
            }
        }
        remove = options && options->remove_missing_files;
        return MC_OK;
    });
    if (result != MC_OK) {
        /* an unreadable preference must not cause a destructive cleanup. */
        musik::debug::warning("Indexer", "could not read library settings, keeping missing files");
        return false;
    }
    return remove;
}

mc_result MC_CALL mc_library_settings_read(mc_library_settings_fn read, void* userData) {
    return accessSettings([&](const fs::path& file) -> mc_result {
        require(read);
        const auto doc = readDocument(file);
        const Snapshot snapshot(doc);
        read(userData, &snapshot.view);
        return MC_OK;
    });
}

mc_result MC_CALL mc_library_settings_save(mc_library_settings* settings) {
    return accessSettings([&](const fs::path& file) -> mc_result {
        require(settings);
        const auto lock = files::LockWriter(file);
        if (!lock) {
            return errno == EACCES || errno == EAGAIN ? MC_ERROR_BUSY : MC_ERROR_IO;
        }
        if (revision(readDocument(file)) != settings->revision) {
            return MC_ERROR_STALE_SNAPSHOT;
        }
        const auto updated = encode(*settings);
        const Snapshot next(updated);
#ifdef _WIN32
        const auto text = Json { { key::dpapi, Protect(updated.dump()) } }.dump();
#else
        const auto text = updated.dump(2) + "\n";
#endif
        const auto result = files::Replace(file, text);
        if (result == MC_OK) {
            settings->revision = next.view.revision;
        }
        return result;
    });
}
