#include <musikcore/settings.h>
#include <musikcore/common/Filesystem.h>
#include <musikcore/support/Common.h>
#include "../common/error.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <set>
#include <stdexcept>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#include <share.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace {
    using Json = nlohmann::json;
    namespace fs = std::filesystem;
    constexpr std::array modes { "Original", "Unrecognized", "Always" };
    constexpr std::array encoders { "Mp3", "Opus", "Vorbis", "Flac", "Aac" };

    fs::path profilePath() {
        using musik::core::sdk::fs::pathFromUtf8;
#ifdef _WIN32
        const auto* directory = _wgetenv(L"MUSIKCUBE_GUI_CONFIG");
#else
        const auto* directory = std::getenv("MUSIKCUBE_GUI_CONFIG");
#endif
        if (directory && *directory) {
            return fs::path(directory) / "remote-libraries.json";
        }
        const auto base = musik::core::GetDataDirectory(false);
        if (base.empty()) {
            throw std::runtime_error("missing settings directory");
        }
        return pathFromUtf8(base) / "apps" / "remote-libraries.json";
    }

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

    using FileHandle = std::unique_ptr<void, decltype(&CloseHandle)>;

    std::string readSharedFile(const fs::path& file) {
        /* replacement needs delete sharing, even when the old file is only open for reading. */
        const auto handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            throw std::runtime_error("cannot open remote profiles");
        }
        const FileHandle input(handle, CloseHandle);
        LARGE_INTEGER size {};
        if (!GetFileSizeEx(handle, &size) || size.QuadPart > MAXDWORD) {
            throw std::runtime_error("cannot determine remote profile size");
        }
        std::string text(static_cast<size_t>(size.QuadPart), '\0');
        DWORD count = 0;
        if (!ReadFile(handle, text.data(), static_cast<DWORD>(text.size()), &count, nullptr) || count != text.size()) {
            throw std::runtime_error("cannot read remote profiles");
        }
        return text;
    }

    bool replaceSharedFile(const fs::path& temp, const fs::path& file) {
        /* POSIX rename lets existing readers finish on the old file while new readers open the replacement. */
        const auto handle = CreateFileW(temp.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            return false;
        }
        const FileHandle source(handle, CloseHandle);
        const auto path = fs::absolute(file);
        const auto length = path.native().size() * sizeof(wchar_t);
        std::vector<char> buffer(sizeof(FILE_RENAME_INFO) + length);
        auto* info = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
        info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
        info->FileNameLength = static_cast<DWORD>(length);
        std::memcpy(info->FileName, path.c_str(), length);
        return SetFileInformationByHandle(handle, FileRenameInfoEx, info, static_cast<DWORD>(buffer.size())) != 0;
    }
#endif

    Json readDocument(const fs::path& file) {
        if (!fs::exists(file)) {
            return { { "servers", Json::array() }, { "tabs", { 0 } }, { "selected", 0 } };
        }
#ifdef _WIN32
        auto doc = Json::parse(readSharedFile(file));
        if (doc.contains("dpapi")) {
            return Json::parse(Unprotect(doc.at("dpapi").get<std::string>()));
        }
        /* allow provisioning a password-free file before the first save. */
        for (const auto& row : doc.at("servers")) {
            if (!row.value("password", "").empty()) {
                throw std::invalid_argument("unprotected password");
            }
        }
        return doc;
#else
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            throw std::runtime_error("cannot open remote profiles");
        }
        return Json::parse(in);
#endif
    }

    mc_result replaceDocument(const fs::path& file, const Json& doc) {
        auto temp = file;
        temp += ".tmp";
        /* the writer lock also covers cleanup after an interrupted write. */
        fs::remove(temp);
#ifdef _WIN32
        const auto text = Json { { "dpapi", Protect(doc.dump()) } }.dump();
        auto* output = _wfopen(temp.c_str(), L"wbx");
#else
        const auto text = doc.dump(2) + "\n";
        const int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
        auto* output = fd < 0 ? nullptr : fdopen(fd, "wb");
        if (!output && fd >= 0) {
            close(fd);
        }
#endif
        if (!output) {
            return MC_ERROR_IO;
        }
        const bool written = fwrite(text.data(), 1, text.size(), output) == text.size();
        std::error_code error;
        if (!fclose(output) && written) {
#ifdef _WIN32
            if (replaceSharedFile(temp, file)) {
                return MC_OK;
            }
#else
            fs::rename(temp, file, error);
            if (!error) {
                return MC_OK;
            }
#endif
        }
        fs::remove(temp, error);
        return MC_ERROR_IO;
    }

    using Lock = std::unique_ptr<FILE, decltype(&fclose)>;

    Lock lockWriter(fs::path file) {
        fs::create_directories(file.parent_path());
        file += ".lock";
#ifdef _WIN32
        Lock lock(_wfsopen(file.c_str(), L"ab", _SH_DENYRW), fclose);
#else
        Lock lock(fopen(file.c_str(), "a"), fclose);
        if (lock && flock(fileno(lock.get()), LOCK_EX | LOCK_NB) != 0) {
            lock.reset();
        }
#endif
        return lock;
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
        std::vector<std::string> layouts;
        mc_remote_library_settings view {};

        Snapshot(const Json& doc, const char* frontend) {
            const auto& rows = doc.at("servers");
            require(rows.is_array() && doc.at("tabs").is_array());
            this->connections.reserve(rows.size());
            this->layouts.reserve(rows.size());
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
                const char* layout = nullptr;
                if (row.contains("sessionLayout")) {
                    const auto& all = row.at("sessionLayout");
                    require(all.is_object());
                    for (const auto& app : all) {
                        require(app.is_object() && std::all_of(app.begin(), app.end(), [](const Json& layout) {
                            return layout.is_object();
                        }));
                    }
                    if (frontend && all.contains(frontend)) {
                        layout = this->layouts.emplace_back(all.at(frontend).dump()).c_str();
                    }
                }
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
                    .session_layout = layout,
                });
            }
            for (const auto& tab : doc.at("tabs")) {
                auto id = integer(tab, 0, INT32_MAX - 1);
                require(ids.erase(id) == 1);
                this->tabs.push_back(id);
            }
            const auto selected = integer(doc.at("selected"), 0, INT32_MAX - 1);
            require(!ids.contains(0) && std::find(this->tabs.begin(), this->tabs.end(), selected) != this->tabs.end());
            /* edits to a different frontend's layouts cannot conflict with this save. */
            auto visible = doc;
            for (auto& row : visible.at("servers")) {
                if (row.contains("sessionLayout")) {
                    const auto& layouts = row.at("sessionLayout");
                    if (frontend && layouts.contains(frontend)) {
                        auto layout = layouts.at(frontend);
                        row["sessionLayout"] = std::move(layout);
                    }
                    else {
                        row.erase("sessionLayout");
                    }
                }
            }
            this->view = {
                .servers = this->servers.data(),
                .server_count = this->servers.size(),
                .tabs = this->tabs.data(),
                .tab_count = this->tabs.size(),
                .selected = selected,
                .revision = std::hash<std::string> {}(visible.dump()),
            };
        }

        static inline const std::string empty;
    };

    Json encode(const mc_remote_library_settings& profiles, const char* frontend, const Json& current) {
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
            for (const auto& prior : current.at("servers")) {
                if (prior.at("id") == s.id && prior.contains("sessionLayout")) {
                    row["sessionLayout"] = prior.at("sessionLayout");
                    break;
                }
            }
            if (frontend && s.session_layout) {
                row["sessionLayout"][frontend] = Json::parse(s.session_layout);
            }
            rows.push_back(std::move(row));
        }
        return {
            { "servers", std::move(rows) },
            { "tabs", std::vector<int32_t>(profiles.tabs, profiles.tabs + profiles.tab_count) },
            { "selected", profiles.selected },
        };
    }

    mc_result accessProfiles(const char* frontend, auto operation) {
        return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
            try {
                require(!frontend || *frontend);
                return operation(profilePath());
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

mc_result MC_CALL mc_remote_library_settings_read(
    const char* frontend, mc_remote_library_settings_fn read, void* userData)
{
    return accessProfiles(frontend, [&](const fs::path& file) -> mc_result {
        require(read);
        const auto doc = readDocument(file);
        const Snapshot snapshot(doc, frontend);
        read(userData, &snapshot.view);
        return MC_OK;
    });
}

mc_result MC_CALL mc_remote_library_settings_save(const char* frontend, mc_remote_library_settings* profiles) {
    return accessProfiles(frontend, [&](const fs::path& file) -> mc_result {
        require(profiles);
        const auto lock = lockWriter(file);
        if (!lock) {
            return errno == EACCES || errno == EAGAIN ? MC_ERROR_BUSY : MC_ERROR_IO;
        }
        const auto current = readDocument(file);
        if (Snapshot(current, frontend).view.revision != profiles->revision) {
            return MC_ERROR_STALE_SNAPSHOT;
        }
        const auto updated = encode(*profiles, frontend, current);
        const Snapshot next(updated, frontend);
        const auto result = replaceDocument(file, updated);
        if (result == MC_OK) {
            profiles->revision = next.view.revision;
        }
        return result;
    });
}
