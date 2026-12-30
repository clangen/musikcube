#include <musikcore/settings.h>
#include <musikcore/common/SettingsFile.h>
#include <musikcore/support/Common.h>
#include "../common/error.h"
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
    constexpr std::array modes { "Original", "Unrecognized", "Always" };
    constexpr std::array encoders { "Mp3", "Opus", "Vorbis", "Flac", "Aac" };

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

        if (!CryptProtectData(&input, L"musikcube remote libraries", nullptr, nullptr, nullptr,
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
            return { { "servers", Json::array() }, { "tabs", { 0 } }, { "selected", 0 } };
        }
        auto doc = Json::parse(files::Read(file));
#ifdef _WIN32
        if (doc.contains("dpapi")) {
            return Json::parse(Unprotect(doc.at("dpapi").get<std::string>()));
        }
        /* allow provisioning a password-free file before the first save. */
        for (const auto& row : doc.at("servers")) {
            if (!row.value("password", "").empty()) {
                throw std::invalid_argument("unprotected password");
            }
        }
#endif
        return doc;
    }

    void require(bool valid) {
        if (!valid) {
            throw std::invalid_argument("invalid remote profiles");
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

    unsigned indexOf(const auto& choices, const Json& value) {
        const auto found = std::find(choices.begin(), choices.end(), value);
        require(found != choices.end());
        return static_cast<unsigned>(found - choices.begin());
    }

    /* keep strings in the document alive until the synchronous reader returns. */
    struct Snapshot {
        std::vector<mc_saved_remote_library> servers;
        std::vector<mc_remote_session_options> connections;
        std::vector<int32_t> tabs;
        mc_remote_library_settings view {};

        explicit Snapshot(const Json& doc) {
            const auto& rows = doc.at("servers");
            require(rows.is_array() && doc.at("tabs").is_array());
            this->connections.reserve(rows.size());
            std::set<int32_t> ids { 0 };
            std::set<std::string> names { "local" };
            for (const auto& row : rows) {
                const auto id = integer(row.at("id"), 1, INT32_MAX - 1);
                require(ids.insert(id).second);
                const auto& host = stringField(row.at("host"));
                const auto& name = row.contains("name") ? stringField(row.at("name")) : empty;
                const bool local = row.value("connect_local", false);
                require(local || !host.empty());
                validateLabel(host);
                validateLabel(name);
                std::string title = name.empty() ? (local ? "Local server" : host) : name;
                for (auto& c : title) {
                    if (c >= 'A' && c <= 'Z') {
                        c += 'a' - 'A';
                    }
                }
                require(names.insert(title).second);
                mc_remote_session_options options = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
                options.host = host.c_str();
                options.password = row.contains("password") ? stringField(row.at("password")).c_str() : "";
                options.websocket_port =
                    static_cast<uint16_t>(integer(row.value("metadata_port", Json(7905)), 1, UINT16_MAX));
                options.http_port = static_cast<uint16_t>(integer(row.value("audio_port", Json(7906)), 1, UINT16_MAX));
                options.websocket_tls = options.http_tls = row.value("tls", false);
                options.http_tls_allow_untrusted_certificate = row.value("allow_untrusted", false);
                options.transcode_mode =
                    static_cast<mc_remote_transcode_mode>(indexOf(modes, row.value("streaming", "Original")));
                options.transcoder_format =
                    static_cast<mc_remote_transcoder_format>(indexOf(encoders, row.value("encoder", "Mp3")));
                options.transcoder_bitrate_kbps = integer(row.value("bitrate", Json(128)), 1, 9998);
                this->connections.push_back(options);
                this->servers.push_back({
                    .id = id,
                    .name = name.c_str(),
                    .options = &this->connections.back(),
                    .connect_local = local,
                    .control_playback = row.value("control_playback_on_server", false),
                });
            }
            for (const auto& tab : doc.at("tabs")) {
                auto id = integer(tab, 0, INT32_MAX - 1);
                require(ids.erase(id) == 1);
                this->tabs.push_back(id);
            }
            const auto selected = integer(doc.at("selected"), 0, INT32_MAX - 1);
            require(!ids.contains(0) && std::find(this->tabs.begin(), this->tabs.end(), selected) != this->tabs.end());
            this->view = {
                .servers = this->servers.data(),
                .server_count = this->servers.size(),
                .tabs = this->tabs.data(),
                .tab_count = this->tabs.size(),
                .selected = selected,
                .revision = std::hash<std::string> {}(doc.dump()),
            };
        }

        static inline const std::string empty;
    };

    Json encode(const mc_remote_library_settings& profiles) {
        require((!profiles.server_count || profiles.servers) && profiles.tabs && profiles.tab_count &&
            profiles.server_count <= PTRDIFF_MAX / sizeof(mc_saved_remote_library) &&
            profiles.tab_count <= PTRDIFF_MAX / sizeof(int32_t) && profiles.tab_count <= profiles.server_count + 1);
        auto rows = Json::array();
        for (size_t i = 0; i < profiles.server_count; ++i) {
            const auto& s = profiles.servers[i];
            require(s.options);
            const auto& o = *s.options;
            require(o.struct_size >= sizeof(mc_remote_session_options) && o.host && s.name &&
                o.websocket_tls == o.http_tls && !o.max_pending_queries &&
                static_cast<unsigned>(o.transcode_mode) < modes.size() &&
                static_cast<unsigned>(o.transcoder_format) < encoders.size());
            Json row {
                { "id", s.id },
                { "name", s.name },
                { "host", o.host },
                { "password", o.password ? o.password : "" },
                { "metadata_port", o.websocket_port ? o.websocket_port : MC_REMOTE_DEFAULT_WEBSOCKET_PORT },
                { "audio_port", o.http_port ? o.http_port : MC_REMOTE_DEFAULT_HTTP_PORT },
                { "tls", o.websocket_tls },
                { "allow_untrusted", o.http_tls_allow_untrusted_certificate != 0 },
                { "connect_local", s.connect_local },
                { "control_playback_on_server", s.control_playback },
                { "streaming", modes[o.transcode_mode] },
                { "encoder", encoders[o.transcoder_format] },
                { "bitrate", o.transcoder_bitrate_kbps ? o.transcoder_bitrate_kbps : 128 },
            };
            rows.push_back(std::move(row));
        }
        return {
            { "servers", std::move(rows) },
            { "tabs", std::vector<int32_t>(profiles.tabs, profiles.tabs + profiles.tab_count) },
            { "selected", profiles.selected },
        };
    }

    mc_result accessProfiles(auto operation) {
        return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
            try {
                const auto directory = files::Directory(musik::core::GetDataDirectory(false));
                return operation(directory / "remote-libraries.json");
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

mc_result MC_CALL mc_remote_library_settings_read(mc_remote_library_settings_fn read, void* userData) {
    return accessProfiles([&](const fs::path& file) -> mc_result {
        require(read);
        const auto doc = readDocument(file);
        const Snapshot snapshot(doc);
        read(userData, &snapshot.view);
        return MC_OK;
    });
}

mc_result MC_CALL mc_remote_library_settings_save(mc_remote_library_settings* profiles) {
    return accessProfiles([&](const fs::path& file) -> mc_result {
        require(profiles);
        const auto lock = files::LockWriter(file);
        if (!lock) {
            return errno == EACCES || errno == EAGAIN ? MC_ERROR_BUSY : MC_ERROR_IO;
        }
        const auto current = readDocument(file);
        if (Snapshot(current).view.revision != profiles->revision) {
            return MC_ERROR_STALE_SNAPSHOT;
        }
        const auto updated = encode(*profiles);
        const Snapshot next(updated);
#ifdef _WIN32
        const auto text = Json { { "dpapi", Protect(updated.dump()) } }.dump();
#else
        const auto text = updated.dump(2) + "\n";
#endif
        const auto result = files::Replace(file, text);
        if (result == MC_OK) {
            profiles->revision = next.view.revision;
        }
        return result;
    });
}
