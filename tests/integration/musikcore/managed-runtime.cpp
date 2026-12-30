#include "../../support/NullOutputWrites.h"
#include "../../support/DispatchWorker.h"
#include <musikcore/common/InternalSettingKeys.h>
#include <musikcore/musikcore.hpp>
#include <musikcore/common/ServerSettings.h>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/steady_timer.hpp>
#include <nlohmann/json.hpp>
#include <websocketpp/config/asio_no_tls_client.hpp>
#include <websocketpp/client.hpp>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <source_location>
#include <thread>
#include <vector>

namespace {
    namespace api = musik::core::api;
    using namespace musik::core::api;
    using namespace std::chrono_literals;

    /* Owns the blocking host wakeup state. Neither copyable nor movable. */
    class Host {
    public:
        static void MC_CALL Wake(void* data) {
            auto& host = *static_cast<Host*>(data);
            std::lock_guard lock(host.mutex);
            ++host.generation;
            host.changed.notify_one();
        }

        static void MC_CALL WriteReturned(void* data) {
            auto& host = *static_cast<Host*>(data);
            ++host.writes;
            Wake(data);
        }

        size_t WriteCount() const { return this->writes.load(); }

        size_t Generation() const {
            std::lock_guard lock(this->mutex);
            return this->generation;
        }

        bool WaitSince(size_t observed, std::chrono::steady_clock::time_point deadline) {
            std::unique_lock lock(this->mutex);
            return this->changed.wait_until(lock, deadline, [&] { return observed != this->generation; });
        }

    private:
        mutable std::mutex mutex;
        std::condition_variable changed;
        size_t generation = 0;
        std::atomic<size_t> writes { 0 };
    };

    template<typename Predicate>
    bool waitFor(Context& context, Host& host, Predicate ready,
        std::source_location caller = std::source_location::current())
    {
        const auto initial = host.Generation();
        const auto start = std::chrono::steady_clock::now();
        const auto deadline = start + 5s;
        size_t dispatches = 0;
        while (std::chrono::steady_clock::now() < deadline) {
            const auto observed = host.Generation();
            const auto result = context.Dispatch();
            ++dispatches;
            if (result != MC_OK) {
                std::fprintf(stderr, "%s:%u: host dispatch failed (%d)\n", caller.file_name(), caller.line(), result);
                return false;
            }
            if (ready()) {
                return true;
            }
            if (!host.WaitSince(observed, deadline)) {
                break;
            }
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start);
        std::fprintf(stderr, "%s:%u: timed out after %lldms; host dispatches=%zu wakeups=%zu\n",
            caller.file_name(), caller.line(), static_cast<long long>(elapsed.count()), dispatches,
            host.Generation() - initial);
        return false;
    }

    bool checkLocaleIntegers(const std::string& originalDirectory) {
        namespace fs = std::filesystem;
        const auto directory = fs::u8path(ReadPath(MC_PATH_DATA)) / "test-locales";
        fs::create_directories(directory);
        std::ofstream(directory / "en_US.json") <<
            R"({"integers":{"limit":10,"fallback":12,"overflow":13,"wrong_type":14}})";
        std::ofstream(directory / "fixture.json") <<
            R"({"integers":{"limit":-3,"overflow":18446744073709551615,"wrong_type":2.5}})";

        const char* missing = "missing";
        int32_t unchanged = 17;
        const bool passed = LoadLocales(directory.string() + '\0' + "suffix") == MC_ERROR_INVALID_ARGUMENT &&
            LoadLocales(directory.string()) == MC_OK &&
            SelectLocale("fixture") == MC_OK &&
            LocaleInteger("limit", 0) == -3 &&
            LocaleInteger("fallback", 0) == 12 &&
            LocaleInteger("overflow", 0) == 13 &&
            LocaleInteger("wrong_type", 0) == 14 &&
            mc_locale_read_integer(missing, &unchanged) == MC_ERROR_NOT_FOUND && unchanged == 17;

        const bool restored = SelectLocale("en_US") == MC_OK && LoadLocales(originalDirectory) == MC_OK;
        return passed && restored;
    }

    bool checkSettings() {
        mc_settings_store* store = nullptr;
        if (mc_settings_open_named("occupied", &store) != MC_OK) {
            return false;
        }
        auto* original = store;
        const bool preserved = mc_settings_open_named("other", &store) == MC_ERROR_INVALID_ARGUMENT &&
            store == original && mc_settings_open(MC_SETTINGS_SESSION, &store) == MC_ERROR_INVALID_ARGUMENT &&
            store == original;
        mc_settings_close(&original);
        if (!preserved) {
            std::fputs("settings open lost an occupied handle\n", stderr);
            return false;
        }

        Settings probe("read-contract");
        if (probe.GetInt("missing", 7) != 7 || probe.GetInt("missing", 42) != 42 || !probe.Keys().empty()) {
            std::fputs("settings read stored its fallback\n", stderr);
            return false;
        }
        probe.SetDouble("whole", 5.0);
        probe.SetDouble("fraction", 1.75);
        probe.SetDouble("overflow", 4294967297.0);
        probe.SetString("blank", "");
        probe.SetInt("count", 5);
        if (probe.GetInt("fraction", 42) != 42 || probe.GetInt("overflow", 42) != 42 ||
            probe.GetInt("whole", 42) != 5 || probe.GetDouble("count") != 5 ||
            probe.GetString("blank", "fallback") != "fallback" || !probe.GetString("blank").empty())
        {
            std::fputs("settings fallback converted or overwrote an incompatible value\n", stderr);
            return false;
        }

        mc_settings_store* invalid = nullptr;
        for (const char* name : {"", "../settings", "A", "nul.json", "a/b", "settings", "session", "plugins",
                                   "playback", "playback-session", "plugin_remoteserver", "remote-libraries"}) {
            if (mc_settings_open_named(name, &invalid) != MC_ERROR_INVALID_ARGUMENT || invalid) {
                return false;
            }
        }
        {
            Settings first("test.layout");
            Settings second("test.layout");
            Settings other("test.other");
            first.SetInt("columns", 3);
            if (second.GetInt("columns") != 3 || other.GetInt("columns", 1) != 1 || first.Save() != MC_OK) {
                return false;
            }
            first.SetInt("columns", 4);
        }
        const auto data = std::filesystem::u8path(ReadPath(MC_PATH_DATA));
        if (Settings("test.layout").GetInt("columns") != 3 || !std::filesystem::exists(data / "test.layout.json") ||
            std::filesystem::exists(data / "apps"))
        {
            return false;
        }

        constexpr char name[] = "RuntimeFixtureName";
        constexpr char length[] = "RuntimeFixtureLength";
        constexpr char enabled[] = "RuntimeFixtureEnabled";
        constexpr char gain[] = "RuntimeFixtureGain";
        Settings session { MC_SETTINGS_SESSION };
        if (session.GetInt(length, 3) != 3 || session.GetString(name, "default") != "default") {
            return false;
        }

        std::string text = "public";
        mc_setting_entry values[] = {
            { name, { MC_SETTING_TEXT, {} } },
            { length, { MC_SETTING_INTEGER, {} } }
        };
        values[0].value.data.text = { text.data(), text.size() };
        values[1].value.data.integer = 42;
        if (mc_settings_write(MC_SETTINGS_SESSION, values, std::size(values)) != MC_OK) {
            return false;
        }

        /* an invalid key must not overwrite the setting before the NUL. */
        try {
            session.SetInt(std::string(length) + '\0' + "suffix", 99);
            return false;
        }
        catch (const Error& error) {
            if (error.Result() != MC_ERROR_INVALID_ARGUMENT || session.GetInt(length) != 42) {
                return false;
            }
        }

        /* reject the entire batch before invalid UTF-8 can reach JSON autosave. */
        text[0] = '\xff';
        values[1].value.data.integer = 99;
        if (mc_settings_write(MC_SETTINGS_SESSION, values, std::size(values)) != MC_ERROR_INVALID_ARGUMENT ||
            session.GetString(name) != "public" || session.GetInt(length) != 42)
        {
            return false;
        }

        text[0] = 'X';
        values[1].key = "\xff";
        if (mc_settings_write(MC_SETTINGS_SESSION, values, std::size(values)) != MC_ERROR_INVALID_ARGUMENT ||
            session.GetString(name) != "public")
        {
            return false;
        }
        values[1].key = length;
        values[1].value.type = static_cast<mc_setting_type>(UINT32_MAX);
        if (mc_settings_write(MC_SETTINGS_SESSION, values, std::size(values)) != MC_ERROR_INVALID_ARGUMENT ||
            session.GetString(name) != "public" || session.GetInt(length) != 42)
        {
            return false;
        }

        session.SetBool(enabled, true);
        session.SetDouble(gain, 10.25);
        const Settings settings { MC_SETTINGS_APPLICATION };
        const auto keys = session.Keys();
        return session.GetBool(enabled) && session.GetDouble(gain) == 10.25 && !settings.GetBool(enabled) &&
            std::ranges::find(keys, name) != keys.end() && session.Save() == MC_OK;
    }

    bool checkEqualizer(Context& context, Host& host) {
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        Context tab(options);
        mc_subscription* rejected = nullptr;
        if (tab.Dispatch() != MC_OK ||
            mc_equalizer_register_listener(tab.Get(), [](void*, const mc_equalizer_event*) {}, nullptr, &rejected) !=
                MC_ERROR_UNSUPPORTED || rejected)
        {
            mc_unregister_listener(&rejected);
            return false;
        }

        const auto before = ReadEqualizer(context);
        if (!before || mc_equalizer_set_enabled(tab.Get(), !before->enabled) != MC_ERROR_UNSUPPORTED ||
            mc_output_reload(nullptr) != MC_ERROR_INVALID_ARGUMENT ||
            mc_output_reload(tab.Get()) != MC_ERROR_UNSUPPORTED ||
            mc_visualizer_set_spectrum_enabled(tab.Get(), true) != MC_ERROR_UNSUPPORTED ||
            mc_plugins_list(tab.Get(), [](void*, const mc_plugin_info*) {}, nullptr) != MC_ERROR_UNSUPPORTED)
        {
            return false;
        }
        const auto unchanged = ReadEqualizer(context);
        if (!unchanged || unchanged->enabled != before->enabled) {
            return false;
        }

        unsigned updates = 0;
        auto listener = RegisterEqualizerListener(context, [&](const mc_equalizer_event&) { ++updates; });

        auto gains = EqualizerGains {};
        gains.front() = 1.0;
        const bool updated = SetEqualizerEnabled(context, !before->enabled) == MC_OK &&
            SetEqualizerGains(context, gains) == MC_OK &&
            waitFor(context, host, [&] { return updates != 0; });
        listener.UnregisterListener();
        const auto after = CallFromTestWorker(context.Get(), [&] { return ReadEqualizer(context); });
        return updated && updates == 1 && after &&
            before->enabled != after->enabled && after->bands[0].gain == gains.front();
    }

    using namespace musik::core::serverprefs;
    constexpr int MC_SERVER_DEFAULT_METADATA_PORT = DefaultMetadataPort;
    constexpr int MC_SERVER_DEFAULT_AUDIO_PORT = DefaultAudioPort;
    constexpr int MC_SERVER_DEFAULT_CACHE_COUNT = DefaultCacheCount;
    constexpr int MC_SERVER_DEFAULT_ACTIVE_TRANSCODE_LIMIT = DefaultActiveTranscodeLimit;

    struct ServerConfiguration {
        bool metadataEnabled;
        bool audioEnabled;
        bool ipv6;
        bool synchronousTranscoding;
        uint16_t metadataPort;
        uint16_t audioPort;
        int32_t cacheCount;
        int32_t activeTranscodeLimit;
        std::string password;
    };

    constexpr std::string_view serverPluginId = "9fc897a3-dfd5-4524-a0fc-b02f46aea4a9";

    std::optional<ServerConfiguration> ReadServerConfiguration(Context& context) {
        const auto settings = api::ReadPluginSettings(context, serverPluginId);
        if (!settings) {
            return std::nullopt;
        }
        ServerConfiguration result { true, true, false, false, 7905, 7906, 50, 4, {} };
        for (const auto& field : *settings) {
            if (field.key == "websocket_server_enabled") {
                result.metadataEnabled = std::get<bool>(field.value);
            }
            else if (field.key == "http_server_enabled") {
                result.audioEnabled = std::get<bool>(field.value);
            }
            else if (field.key == "use_ipv6") {
                result.ipv6 = std::get<bool>(field.value);
            }
            else if (field.key == "transcoder_synchronous") {
                result.synchronousTranscoding = std::get<bool>(field.value);
            }
            else if (field.key == "websocket_server_port") {
                result.metadataPort = (uint16_t) std::get<int32_t>(field.value);
            }
            else if (field.key == "http_server_port") {
                result.audioPort = (uint16_t) std::get<int32_t>(field.value);
            }
            else if (field.key == "transcoder_cache_count") {
                result.cacheCount = std::get<int32_t>(field.value);
            }
            else if (field.key == "transcoder_max_active_count") {
                result.activeTranscodeLimit = std::get<int32_t>(field.value);
            }
            else if (field.key == "password") {
                result.password = std::get<std::string>(field.value);
            }
        }
        return result;
    }

    mc_result ConfigureServer(Context& context, const ServerConfiguration& value) {
        const std::pair<const char*, api::SettingValue> fields[] {
            { "websocket_server_enabled", value.metadataEnabled },
            { "http_server_enabled", value.audioEnabled },
            { "use_ipv6", value.ipv6 },
            { "transcoder_synchronous", value.synchronousTranscoding },
            { "websocket_server_port", (int32_t) value.metadataPort },
            { "http_server_port", (int32_t) value.audioPort },
            { "transcoder_cache_count", value.cacheCount },
            { "transcoder_max_active_count", value.activeTranscodeLimit },
            { "password", value.password },
        };
        for (const auto& [key, setting] : fields) {
            const auto status = api::WritePluginSetting(context, serverPluginId, key, setting);
            if (status != MC_OK) {
                return status;
            }
        }
        const auto status = api::ApplyPluginSettings(context, serverPluginId);
        return status == MC_ERROR_UNSUPPORTED ? MC_OK : status;
    }

    bool checkServerConfiguration(Context& context, bool expectedAvailable) {
        ServerConfiguration updated {
            false, false, false, false, MC_SERVER_DEFAULT_METADATA_PORT, MC_SERVER_DEFAULT_AUDIO_PORT,
            MC_SERVER_DEFAULT_CACHE_COUNT + 1, MC_SERVER_DEFAULT_ACTIVE_TRANSCODE_LIMIT, "runtime fixture"
        };
        if (!expectedAvailable) {
            return !ReadServerConfiguration(context);
        }
        if (ConfigureServer(context, updated) != MC_OK) {
            return false;
        }

        const auto actual = ReadServerConfiguration(context);
        if (!actual || actual->metadataEnabled || actual->audioEnabled ||
            actual->password != updated.password || actual->cacheCount != updated.cacheCount)
        {
            return false;
        }

        const auto schema = ReadPluginSettings(context, serverPluginId);
        if (!schema ||
            !std::any_of(schema->begin(), schema->end(),
                [](const auto& field) {
                    return field.key == "password" && field.allowEmpty;
                }))
        {
            std::fputs("The server schema must allow clearing the password\n", stderr);
            return false;
        }
        if (WritePluginSetting(context, serverPluginId, "password", std::string {}) != MC_OK) {
            return false;
        }
        const auto cleared = ReadServerConfiguration(context);
        return cleared && cleared->password.empty() &&
            WritePluginSetting(context, serverPluginId, "http_server_port", int32_t { 0 }) == MC_ERROR_INVALID_ARGUMENT;
    }

    /* both the real remote client and the direct HTTP probe authenticate to this
    isolated loopback server. the latter sends the base64 form of default:password. */
    constexpr char fixturePassword[] = " transcode:fixture ";
    constexpr char fixtureBasic[] = "ZGVmYXVsdDogdHJhbnNjb2RlOmZpeHR1cmUg";

    bool configureLoopbackAudio(Context& context, std::string_view format, bool synchronous, bool noTranscodeCache) {
        auto configuration = ReadServerConfiguration(context);
        if (!configuration) {
            return false;
        }

        /* Ask the kernel for distinct ports so tests can run concurrently. */
        asio::io_context sockets;
        using Tcp = asio::ip::tcp;
        const Tcp::endpoint loopback(asio::ip::address_v4::loopback(), 0);
        Tcp::acceptor metadata(sockets, loopback);
        Tcp::acceptor audio(sockets, loopback);
        configuration->metadataPort = metadata.local_endpoint().port();
        configuration->audioPort = audio.local_endpoint().port();
        configuration->metadataEnabled = true;
        configuration->audioEnabled = true;
        configuration->password = fixturePassword;
        configuration->synchronousTranscoding = synchronous;
        if (noTranscodeCache) {
            configuration->cacheCount = 0;
        }
        metadata.close();
        audio.close();

        auto settings = Settings { MC_SETTINGS_APPLICATION };
        if (ConfigureServer(context, *configuration) != MC_OK) {
            return false;
        }
        settings.Write({
            Setting(MC_SETTING_KEY_REMOTE_LIBRARY_HOSTNAME, "127.0.0.1"),
            Setting(MC_SETTING_KEY_REMOTE_LIBRARY_WSS_PORT, static_cast<int32_t>(configuration->metadataPort)),
            Setting(MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_PORT, static_cast<int32_t>(configuration->audioPort)),
            Setting(MC_SETTING_KEY_REMOTE_LIBRARY_PASSWORD, configuration->password),
            Setting(MC_SETTING_KEY_REMOTE_LIBRARY_VIEWED, true),
            Setting(MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_ENABLED, !format.empty()),
            Setting(MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_BITRATE, format.empty() ? 0 : 128),
            Setting(MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_FORMAT, format)
        });
        return true;
    }

    /* issue a real authenticated HTTP/1.0 request. closing the connection marks
    the end of an on-demand response whose encoded length is unknown. */
    std::pair<std::string, std::string> fetchAudio(
        uint16_t port, const std::string& path, std::string_view range = {}, std::string_view userAgent = {},
        std::string_view credentials = fixtureBasic)
    {
        asio::ip::tcp::iostream client;
        client.expires_after(4s);
        client.connect("127.0.0.1", std::to_string(port));
        client << "GET " << path << " HTTP/1.0\r\nHost: localhost\r\nAuthorization: Basic " << credentials << "\r\n";
        if (!userAgent.empty()) {
            client << "User-Agent: " << userAgent << "\r\n";
        }
        if (!range.empty()) {
            client << "Range: " << range << "\r\n";
        }
        client << "\r\n" << std::flush;
        std::string response(std::istreambuf_iterator<char>(client), {});
        const auto end = response.find("\r\n\r\n");
        if (end == std::string::npos) {
            return {};
        }
        return { response.substr(0, end + 2), response.substr(end + 4) };
    }

    bool checkFlacResponse(Context& context, int64_t trackId) {
        const auto config = ReadServerConfiguration(context);
        if (!config) {
            return false;
        }
        const auto path = "/audio/id/" + std::to_string(trackId) + "?format=flac&bitrate=112";
        const auto [headers, live] = fetchAudio(config->audioPort, path);
        if (headers.find(" 200 ") == std::string::npos || headers.find("Content-Length:") != std::string::npos ||
            live.size() <= 42 || !live.starts_with("fLaC"))
        {
            std::fputs("Expected a live FLAC response with unknown length\n", stderr);
            return false;
        }

        /* STREAMINFO stores a 36-bit sample count, unknown until the encoder
        drains. the remote fixture is four seconds of 8 kHz audio. */
        const auto sampleCount = [](std::string_view bytes) {
            uint64_t count = bytes[21] & 0x0f;
            for (size_t i = 22; i < 26; ++i) {
                count = (count << 8) | static_cast<unsigned char>(bytes[i]);
            }
            return count;
        };
        const auto [cached, header] = fetchAudio(config->audioPort, path, "bytes=0-41");
        if (cached.find(" 206 ") == std::string::npos || header.size() != 42 || !header.starts_with("fLaC") ||
            sampleCount(live) != 0 || sampleCount(header) != 4 * 8000)
        {
            std::fputs("Cached FLAC did not return a finalized STREAMINFO range\n", stderr);
            return false;
        }
        return true;
    }

    /* a generated MP3 has no exact length until flush. once cached, a new
    request for its last byte must return precisely that byte as a 206 response. */
    bool checkEncodedResponse(Context& context, int64_t trackId, bool rangeFallback) {
        const auto config = ReadServerConfiguration(context);
        if (!config) {
            return false;
        }
        const auto path = "/audio/id/" + std::to_string(trackId);
        const auto [originalHeaders, wav] = fetchAudio(config->audioPort, path);
        constexpr auto wrongCredentials = "ZGVmYXVsdDp0cmFuc2NvZGUtZml4dHVyZQ==";
        const auto rejected = fetchAudio(config->audioPort, path, {}, {}, wrongCredentials);
        if (originalHeaders.find(" 200 ") == std::string::npos || rejected.first.find(" 401 ") == std::string::npos) {
            std::fputs("HTTP must match passwords exactly, including colons and spaces\n", stderr);
            return false;
        }
        const std::string nameHeader = "X-musikcube-Filename-Override: ";
        const auto name = originalHeaders.find(nameHeader);
        if (name == std::string::npos || wav.compare(0, 4, "RIFF") != 0) {
            std::fputs("Original track did not supply its filename and WAV bytes\n", stderr);
            return false;
        }
        const auto start = name + nameHeader.size();
        const auto externalId = originalHeaders.substr(start, originalHeaders.find("\r\n", start) - start);
        const auto external = "/audio/external_id/" + externalId + "?format=mp3&bitrate=";
        /* musikdroid's proxy marks a download complete only at the advertised
        length. its first request already needs the finalized gapless header. */
        constexpr std::string_view androidAgent = "Dalvik/2.1.0 (Linux; U; Android 15)";
        const auto [androidHeaders, mp3] = fetchAudio(config->audioPort, external + "80", {}, androidAgent);
        if (androidHeaders.find(" 200 ") == std::string::npos || mp3.empty() ||
            androidHeaders.find("Content-Length: " + std::to_string(mp3.size()) + "\r\n") == std::string::npos ||
            mp3.substr(0, 512).find("Info") == std::string::npos)
        {
            std::fputs("Android proxy did not get a complete, gapless MP3 on its first request\n", stderr);
            return false;
        }
        const auto [androidRange, firstBytes] = fetchAudio(config->audioPort, external + "80", "bytes=0-255", androidAgent);
        if (androidRange.find(" 206 ") == std::string::npos ||
            androidRange.find("Content-Range: bytes 0-255/" + std::to_string(mp3.size()) + "\r\n") == std::string::npos ||
            firstBytes != mp3.substr(0, 256))
        {
            std::fputs("Android header range did not match the finalized first download\n", stderr);
            return false;
        }
        if (originalHeaders.find("Content-Type: audio/wav") == std::string::npos ||
            androidHeaders.find("Content-Type: audio/mpeg") == std::string::npos)
        {
            std::fputs("Audio response MIME does not match the original or encoded track\n", stderr);
            return false;
        }
        const auto [headers, bytes] = fetchAudio(config->audioPort, external + "112",
            rangeFallback ? "bytes=0-" : "");
        const bool knownLength = headers.find("\r\nContent-Length:") != std::string::npos;
        const bool refreshHeader = headers.find("X-musikcube-Estimated-Content-Length: true") != std::string::npos;
        if (headers.find(" 200 ") == std::string::npos || knownLength != config->synchronousTranscoding ||
            refreshHeader == knownLength || bytes.size() < 4096 || bytes.compare(0, 4, "RIFF") == 0)
        {
            std::fputs("MP3 must serve encoded bytes and report a length only after the file is complete\n", stderr);
            return false;
        }
        const auto last = std::to_string(bytes.size() - 1);
        const auto [cached, tail] = fetchAudio(config->audioPort, external + "112", "bytes=" + last + "-" + last);
        if (config->cacheCount || config->synchronousTranscoding || rangeFallback) {
            if (cached.find(" 206 ") == std::string::npos || tail.size() != 1 || tail.back() != bytes.back()) {
                std::fputs("Completed MP3 did not serve its final byte\n", stderr);
                return false;
            }
        }
        else if (cached.find(" 200 ") == std::string::npos || tail.size() != bytes.size()) {
            std::fputs("A live transcode with caching disabled unexpectedly retained a seekable file\n", stderr);
            return false;
        }
        /* choose a fresh bitrate so the cache cannot satisfy this seek. only a
        synchronous encode or an explicit fallback may turn it into a byte range. */
        const auto uncached = "/audio/id/" + std::to_string(trackId) + "?bitrate=96&format=mp3";
        const auto [rangeHeaders, rangeBytes] = fetchAudio(config->audioPort, uncached, "bytes=10-12");
        if (rangeFallback || config->synchronousTranscoding) {
            if (rangeHeaders.find(" 206 ") == std::string::npos ||
                rangeHeaders.find("Content-Range: bytes 10-12/") == std::string::npos || rangeBytes.size() != 3)
            {
                std::fputs("Configured range fallback did not serve the requested encoded bytes\n", stderr);
                return false;
            }
        }
        else if (rangeHeaders.find(" 200 ") == std::string::npos || rangeBytes.size() <= 3) {
            std::fputs("Default on-demand encode did not stream the whole response\n", stderr);
            return false;
        }
        return true;
    }

    /* the live queue can contain tracks whose metadata comes from this same
    server. its network worker must stay available to answer that nested read. */
    bool checkSelfRemoteQueue(Context& context, Host& host, Playback& playback, const TrackList& tracks,
        const Library& local)
    {
        auto library = context.GetLibrary();
        if (!library) {
            std::fputs("Remote library unavailable before queue paging\n", stderr);
            return false;
        }

        /* The first 1,000 rows stream from the server. Row 1,001 belongs to
           the server's own library and has the same numeric ID. Neither side
           of the page boundary may expose an actionable ID to a controller. */
        const auto expectedId = tracks.Id(0);
        const std::vector<int64_t> ids(999, expectedId);
        const auto duplicates = library->MakeTrackList(ids.data(), ids.size());
        const auto inserted = playback.InsertResult(duplicates, MC_PLAYBACK_TRACK_APPEND);
        if (inserted != MC_OK) {
            std::fprintf(stderr, "Could not append remote queue page (%d)\n", inserted);
            return false;
        }
        if (playback.InsertResult(local.MakeTrackList(&expectedId, 1), MC_PLAYBACK_TRACK_APPEND) != MC_OK) {
            std::fputs("Could not append the server's own library row\n", stderr);
            return false;
        }
        const auto mixed = playback.Queue()->Tracks();
        if (mixed.Size() != 1001 || !mixed.Ref(999).GetLibrary().SameLibrary(*library) ||
            !mixed.Ref(1000).GetLibrary().SameLibrary(local))
        {
            std::fputs("Mixed queue did not retain its two origins\n", stderr);
            return false;
        }

        const auto configuration = ReadServerConfiguration(context);
        if (!configuration) {
            std::fputs("Could not read the server configuration for queue paging\n", stderr);
            return false;
        }
        const auto port = configuration->metadataPort;
        std::optional<mc_result> saved;
        int64_t playlistId = 0;
        const auto awaitSaved = [&] {
            if (!waitFor(context, host, [&] { return saved.has_value(); })) {
                /* the accepted completion borrows saved and playlistId. a
                timeout must stop before these captures leave scope. */
                std::fputs("scope session playlist request exceeded its completion deadline\n", stderr);
                std::abort();
            }
            if (*saved != MC_OK) {
                std::fprintf(stderr, "Scope session playlist request failed (%d)\n", *saved);
                return false;
            }
            return true;
        };
        library->SavePlaylistByIds(context, 0, "Scope session paging", { expectedId, expectedId, expectedId },
            [&](mc_result status, int64_t id, std::string_view) {
                saved = status;
                playlistId = id;
            });
        if (!awaitSaved() || playlistId <= 0) {
            std::fputs("Could not create the scope session playlist\n", stderr);
            return false;
        }
        std::atomic<bool> finished { false };
        std::atomic<bool> succeeded { false };
        const auto equalizer = ReadEqualizer(context);
        EqualizerGains gains {};
        gains.front() = equalizer && equalizer->bands[0].gain == 3.0 ? -3.0 : 3.0;
        bool equalizerChanged = false;
        auto listener = RegisterEqualizerListener(context, [&](const mc_equalizer_event&) { equalizerChanged = true; });
        std::thread probe([&] {
            using Client = websocketpp::client<websocketpp::config::asio_client>;
            using json = nlohmann::json;
            try {
                Client client;
                client.clear_access_channels(websocketpp::log::alevel::all);
                client.clear_error_channels(websocketpp::log::elevel::all);
                client.init_asio();
                asio::steady_timer deadline(client.get_io_context());
                deadline.expires_after(15s);
                std::string lastReply;
                const auto finish = [&](bool passed) {
                    if (!finished.load()) {
                        if (!passed) {
                            std::fprintf(stderr, "scope session probe failed after reply %s\n", lastReply.c_str());
                        }
                        succeeded.store(passed);
                        finished.store(true);
                        Host::Wake(&host);
                    }
                    deadline.cancel();
                    client.stop();
                };
                deadline.async_wait([&](const asio::error_code& error) {
                    if (!error) {
                        finish(false);
                    }
                });
                websocketpp::connection_hdl scopedConnection, observer;
                const auto send = [&](websocketpp::connection_hdl connection,
                    const char* name, const char* id, json options)
                {
                    const auto device = connection.lock() == observer.lock() ? "queue-observer" : "self-remote-queue-test";
                    const json request {
                        { "name", name },
                        { "type", "request" },
                        { "id", id },
                        { "device_id", device },
                        { "options", std::move(options) },
                    };
                    websocketpp::lib::error_code error;
                    client.send(connection, request.dump(), websocketpp::frame::opcode::text, error);
                    if (error) {
                        finish(false);
                    }
                };
                unsigned opened = 0, scopeEvents = 0;
                size_t peerTrackCount = 0;
                bool reconnecting = false;
                bool observerReady = false;
                bool authenticatingObserver = false;
                uint64_t revision = 0;
                bool racing = false;
                bool scopedNotified = false;
                bool observerNotified = false;
                std::optional<bool> scopedMove, observerMove;
                uint64_t updatedRevision = 0;
                constexpr size_t scopedRow = 1;
                constexpr size_t observerRow = 2;
                const auto connectPeer = [&] {
                    websocketpp::lib::error_code error;
                    auto next = client.get_connection("ws://127.0.0.1:" + std::to_string(port), error);
                    if (error) {
                        finish(false);
                        return;
                    }
                    client.connect(next);
                };
                client.set_open_handler([&](auto connection) {
                    ++opened;
                    if (opened != 2) {
                        scopedConnection = connection;
                    }
                    if (opened == 2) {
                        /* leave this peer unauthenticated until the first peer observes a change. */
                        observer = connection;
                        send(scopedConnection, "toggle_mute", "observer-change", json::object());
                        return;
                    }
                    const char* id = opened == 1 ? "auth" : opened == 2 ? "peer-auth" : "reconnect-auth";
                    send(connection, "authenticate", id, { { "password", fixturePassword } });
                });
                client.set_fail_handler([&](auto) { finish(false); });
                client.set_close_handler([&](auto connection) {
                    if (reconnecting && connection.lock() == scopedConnection.lock()) {
                        reconnecting = false;
                        connectPeer();
                    }
                    else {
                        finish(false);
                    }
                });
                client.set_message_handler([&](auto connection, auto message) {
                    try {
                        const auto response = json::parse(message->get_payload());
                        const auto id = response.value("id", std::string());
                        lastReply = id;
                        if (!observerReady && connection.lock() == observer.lock() && response.at("type") == "broadcast") {
                            finish(false);
                            return;
                        }
                        if (opened == 2 && connection.lock() == scopedConnection.lock() &&
                            response.at("name") == "playback_overview_changed" && !authenticatingObserver)
                        {
                            authenticatingObserver = true;
                            send(observer, "authenticate", "peer-auth", { { "password", fixturePassword } });
                            return;
                        }
                        if (response.value("name", std::string()) == "library_scope_changed") {
                            if (connection.lock() != scopedConnection.lock() ||
                                response.value("type", std::string()) != "broadcast" || id.empty())
                            {
                                finish(false);
                                return;
                            }
                            ++scopeEvents;
                            return;
                        }
                        if (id == "auth") {
                            if (!response.at("options").value("authenticated", false)) {
                                finish(false);
                                return;
                            }
                            const auto& environment = response.at("options").at("environment");
                            if (environment.at("api_version") != 23 || environment.at("library_uuid").template get<std::string>().size() != 36) {
                                finish(false);
                                return;
                            }
                            send(connection, "list_output_drivers", "outputs", json::object());
                        }
                        else if (id == "outputs") {
                            const auto& outputs = response.at("options");
                            const auto& devices = outputs.at("all").at(0).at("devices");
                            if (outputs.at("selected").at("driver_name") != "Null Output" ||
                                outputs.at("selected").at("device_id") != "" ||
                                !std::ranges::any_of(devices, [](const json& device) {
                                    return device.at("device_id") == "null";
                                }))
                            {
                                finish(false);
                                return;
                            }
                            send(connection, "set_default_output_driver", "set-output", {
                                { "driver_name", "Null Output" }, { "device_id", "null" },
                            });
                        }
                        else if (id == "set-output") {
                            if (!response.at("options").value("success", false)) {
                                finish(false);
                                return;
                            }
                            if (equalizer) {
                                send(connection, "set_equalizer_settings", "set-equalizer", {
                                    { "enabled", !equalizer->enabled }, { "bands", gains },
                                });
                            }
                            else {
                                send(connection, "get_playback_overview", "first-overview", json::object());
                            }
                        }
                        else if (id == "set-equalizer") {
                            if (!response.at("options").value("success", false)) {
                                finish(false);
                                return;
                            }
                            send(connection, "get_equalizer_settings", "equalizer", json::object());
                        }
                        else if (id == "equalizer") {
                            const auto& settings = response.at("options");
                            const auto& bands = settings.at("bands");
                            if (!equalizer || settings.at("enabled") != !equalizer->enabled ||
                                bands.size() != MC_EQUALIZER_BAND_COUNT ||
                                bands.at(std::to_string(equalizer->bands[0].frequency)) != gains.front())
                            {
                                finish(false);
                                return;
                            }
                            send(connection, "get_playback_overview", "first-overview", json::object());
                        }
                        else if (id == "first-overview") {
                            const auto& sample = response.at("options");
                            revision = sample.at("queue_version");
                            if (!revision || sample.at("queue_uses_server_library") != false) {
                                finish(false);
                                return;
                            }
                            send(connection, "snapshot_play_queue", "reject-snapshot", json::object());
                        }
                        else if (id == "reject-snapshot") {
                            if (response.at("options").at("error_code") != MC_ERROR_LIBRARY_MISMATCH) {
                                finish(false);
                                return;
                            }
                            /* A refused snapshot must not trigger the missing-snapshot
                               fallback that stops playback and clears the live queue. */
                            send(connection, "play_snapshot_tracks", "reject-replay", json::object());
                        }
                        else if (id == "reject-replay") {
                            if (response.at("options").at("error_code") != MC_ERROR_LIBRARY_MISMATCH) {
                                finish(false);
                                return;
                            }
                            send(connection, "play_at_index", "unversioned-play", { { "index", 0 } });
                        }
                        else if (id == "unversioned-play") {
                            if (response.at("options").at("error_code") != MC_ERROR_STALE_SNAPSHOT) {
                                finish(false);
                                return;
                            }
                            send(connection, "query_play_queue_track_ids", "last-ids",
                                { { "queue_version", revision }, { "offset", 1000 }, { "limit", 10 } });
                        }
                        else if (id == "last-ids") {
                            if (response.at("options").value("success", true) || response.at("options").contains("data")) {
                                finish(false);
                                return;
                            }
                            send(connection, "query_play_queue_tracks", "external-ids",
                                { { "queue_version", revision }, { "ids_only", true }, { "limit", 1 } });
                        }
                        else if (id == "external-ids") {
                            if (response.at("options").value("success", true) || response.at("options").contains("data")) {
                                finish(false);
                                return;
                            }
                            send(connection, "query_play_queue_tracks", "display-entries", {
                                { "queue_version", revision }, { "offset", 999 }, { "limit", 2 },
                                { "fields", { "title", "album_id", "filename", "source_id" } },
                            });
                        }
                        else if (id == "display-entries") {
                            const auto& page = response.at("options");
                            if (page.at("offset") != 999 || page.at("total") != 1001 ||
                                page.at("queue_version") != revision || page.at("data").size() != 2 ||
                                page.at("fields") != json::array({ "title", "album_id", "filename", "source_id" }))
                            {
                                finish(false);
                                return;
                            }
                            for (const auto& row : page.at("data")) {
                                if (row.at("id") != 0 || row.at("values").at(0) != json::array({ "Morning Light" }) ||
                                    row.at("values").at(1) != json::array() || row.at("values").at(2) != json::array() ||
                                    row.at("values").at(3) != json::array())
                                {
                                    finish(false);
                                    return;
                                }
                            }
                            send(connection, "query_play_queue_tracks", "stale-display", {
                                { "queue_version", revision + 1 }, { "offset", 0 }, { "limit", 1 },
                                { "fields", { "title" } },
                            });
                        }
                        else if (id == "stale-display") {
                            if (response.at("options").at("error_code") != MC_ERROR_STALE_SNAPSHOT) {
                                finish(false);
                                return;
                            }
                            send(connection, "remove_queue_entry", "stale-remove",
                                { { "queue_version", revision + 1 }, { "index", 0 } });
                        }
                        else if (id == "stale-remove") {
                            if (response.at("options").value("success", true)) {
                                finish(false);
                                return;
                            }
                            send(connection, "get_playback_overview", "unchanged-rows", json::object());
                        }
                        else if (id == "unchanged-rows") {
                            const auto& sample = response.at("options");
                            if (sample.at("queue_version") != revision ||
                                sample.at("track_count") != 1001)
                            {
                                finish(false);
                                return;
                            }
                            send(connection, "query_play_queue_tracks", "queue", {
                                { "type", "live" }, { "limit", -1 }, { "offset", 0 },
                            });
                        }
                        else if (id == "queue") {
                            const auto& rows = response.at("options").at("data");
                            bool found = false;
                            for (const auto& row : rows) {
                                found |= row.at("id") == 0 && row.at("thumbnail_id") == 0 &&
                                    row.at("album_id") == 0 && row.at("external_id") == "" &&
                                    row.value("title", std::string()).find("Morning Light") != std::string::npos;
                            }
                            if (!found || rows.size() != 1000) {
                                finish(false);
                                return;
                            }
                            send(connection, "query_play_queue_tracks", "queue-next", {
                                { "type", "live" }, { "offset", 1000 },
                            });
                        }
                        else if (id == "queue-next") {
                            const auto& rows = response.at("options").at("data");
                            if (rows.size() != 1 || rows[0].at("id") != 0) {
                                finish(false);
                                return;
                            }
                            send(connection, "query_tracks", "library-projection", {
                                { "offset", 0 }, { "limit", 1 }, { "fields", { "title" } },
                            });
                        }
                        else if (id == "library-projection") {
                            const auto& page = response.at("options");
                            if (page.at("fields") != json::array({ "title" }) || page.at("count") != 1 ||
                                page.at("data").at(0).at("values").size() != 1 || page.at("total") < 1)
                            {
                                finish(false);
                                return;
                            }
                            send(connection, "query_albums", "album-page", { { "limit", 1 }, { "offset", 0 } });
                        }
                        else if (id == "album-page") {
                            const auto& page = response.at("options");
                            if (page.at("category") != "album" || page.at("total") < 1 ||
                                page.at("data").size() != 1 || page.at("offset") != 0 || page.at("limit") != 1)
                            {
                                finish(false);
                                return;
                            }
                            send(connection, "query_albums", "past-last-album",
                                { { "limit", 1 }, { "offset", page.at("total") } });
                        }
                        else if (id == "past-last-album") {
                            const auto& page = response.at("options");
                            if (page.at("data") != json::array() || page.at("total") != page.at("offset")) {
                                finish(false);
                                return;
                            }
                            send(connection, "query_albums", "invalid-album-page", { { "limit", 1 } });
                        }
                        else if (id == "invalid-album-page") {
                            if (response.at("options").value("success", true)) {
                                finish(false);
                                return;
                            }
                            send(connection, "list_categories", "categories", json::object());
                        }
                        else if (id == "categories") {
                            const auto& fields = response.at("options").at("data");
                            bool found = false;
                            for (const auto& field : fields) {
                                found |= field == "artist";
                            }
                            if (!found) {
                                finish(false);
                                return;
                            }
                            send(connection, "query_category", "artist-page",
                                { { "category", "artist" }, { "limit", 1 }, { "offset", 0 } });
                        }
                        else if (id == "artist-page") {
                            const auto& page = response.at("options");
                            if (page.at("total") < 1 || page.at("anchor_index") != -1 ||
                                page.at("limit") != 1 || page.at("offset") != 0 || page.at("data").size() != 1)
                            {
                                finish(false);
                                return;
                            }
                            send(connection, "query_category", "artist-anchor", {
                                { "category", "artist" }, { "limit", 1 }, { "offset", page.at("total") },
                                { "anchor_id", page.at("data").at(0).at("id") },
                            });
                        }
                        else if (id == "artist-anchor") {
                            const auto& page = response.at("options");
                            if (page.at("data") != json::array() || page.at("offset") != page.at("total") ||
                                page.at("anchor_index") != 0)
                            {
                                finish(false);
                                return;
                            }
                            send(connection, "query_category", "playlist-page", {
                                { "category", "playlists" }, { "offset", 0 }, { "limit", 1 }, { "anchor_id", playlistId },
                            });
                        }
                        else if (id == "playlist-page") {
                            const auto& page = response.at("options");
                            if (page.at("category") != "playlists" || page.at("data").size() != 1 ||
                                page.at("anchor_index") < 0 || page.at("anchor_index") >= page.at("total"))
                            {
                                finish(false);
                                return;
                            }
                            send(connection, "query_category", "invalid-category-page",
                                { { "category", "playlists" }, { "limit", 1 } });
                        }
                        else if (id == "invalid-category-page") {
                            if (response.at("options").value("success", true)) {
                                finish(false);
                                return;
                            }
                            send(connection, "set_library_scope", "empty-scope", { { "sources", json::array() } });
                        }
                        else if (id == "empty-scope") {
                            if (response.at("options").at("sources") != json::array()) {
                                finish(false);
                                return;
                            }
                            send(connection, "set_library_scope", "unchanged-scope", { { "sources", json::array() } });
                        }
                        else if (id == "unchanged-scope") {
                            if (scopeEvents != 1 || response.at("options").at("sources") != json::array()) {
                                finish(false);
                                return;
                            }
                            send(connection, "set_library_scope", "malformed-scope", json::array());
                        }
                        else if (id == "malformed-scope") {
                            if (response.at("options").value("success", true)) {
                                finish(false);
                                return;
                            }
                            send(
                                connection, "set_library_scope", "unsupported-filter", { { "future", json::array() } });
                        }
                        else if (id == "unsupported-filter" || id == "negative-source" || id == "oversized-selection") {
                            if (response.at("options").value("success", true)) {
                                finish(false);
                                return;
                            }
                            if (id == "unsupported-filter") {
                                send(connection, "set_library_scope", "negative-source", { { "sources", { -1 } } });
                            }
                            else if (id == "negative-source") {
                                send(connection, "set_library_scope", "oversized-selection",
                                    { { "sources", std::vector<int>(MC_LIBRARY_SCOPE_MAX_SOURCES + 1, 0) } });
                            }
                            else {
                                send(connection, "query_tracks", "empty-tracks", json::object());
                            }
                        }
                        else if (id == "empty-tracks" || id == "empty-category" || id == "empty-albums" ||
                            id == "empty-category-tracks")
                        {
                            if (response.at("options").at("data") != json::array()) {
                                finish(false);
                                return;
                            }
                            if (id == "empty-tracks") {
                                send(connection, "query_category", "empty-category", { { "category", "artist" } });
                            }
                            else if (id == "empty-category") {
                                send(connection, "query_albums", "empty-albums", json::object());
                            }
                            else if (id == "empty-albums") {
                                send(connection, "query_tracks_by_category", "empty-category-tracks",
                                    { { "category", "artist" } });
                            }
                            else {
                                send(connection, "send_raw_query", "empty-raw",
                                    {
                                        { "raw_query_data",
                                            R"({"name":"SearchTrackListQuery","options":{"filter":"","sortType":0}})" },
                                    });
                            }
                        }
                        else if (id == "empty-raw") {
                            const auto raw =
                                json::parse(response.at("options").at("raw_query_data").template get<std::string>());
                            if (!raw.at("result").at("trackList").empty()) {
                                finish(false);
                                return;
                            }
                            if (scopeEvents != 1) {
                                finish(false);
                                return;
                            }
                            send(connection, "send_raw_query", "invalid-query-scope",
                                {
                                    { "raw_query_data",
                                        R"({"name":"SearchTrackListQuery","options":{"filter":"","sortType":0,"scope":{"future":[]}}})" },
                                });
                        }
                        else if (id == "invalid-query-scope") {
                            if (response.at("options").value("success", true)) {
                                finish(false);
                                return;
                            }
                            send(connection, "send_raw_query", "scope-sources",
                                {
                                    { "raw_query_data", R"({"name":"SourceListQuery","options":{}})" },
                                });
                        }
                        else if (id == "scope-sources") {
                            const auto raw =
                                json::parse(response.at("options").at("raw_query_data").template get<std::string>());
                            bool files = false;
                            for (const auto& source : raw.at("result")) {
                                files |= source.at("id") == 0 && source.at("label") == "Music files";
                            }
                            if (!files) {
                                finish(false);
                                return;
                            }
                            send(connection, "query_tracks_by_category", "scoped-playlist-page",
                                {
                                    { "category", "playlists" },
                                    { "id", playlistId },
                                    { "limit", 1 },
                                    { "offset", 1 },
                                });
                        }
                        else if (id == "scoped-playlist-page") {
                            const auto& options = response.at("options");
                            if (options.at("data").size() != 1 || options.at("data")[0].at("id") != expectedId ||
                                options.at("limit") != 1 || options.at("offset") != 1)
                            {
                                finish(false);
                                return;
                            }
                            connectPeer();
                        }
                        else if (id == "peer-auth" || id == "reconnect-auth") {
                            observerReady = true;
                            if (!response.at("options").value("authenticated", false)) {
                                finish(false);
                                return;
                            }
                            if (id == "peer-auth") {
                                send(connection, "get_playback_overview", "peer-overview", json::object());
                            }
                            else {
                                send(connection, "get_library_scope", "reconnect-scope", json::object());
                            }
                        }
                        else if (id == "peer-overview") {
                            const auto& sample = response.at("options");
                            if (sample.at("queue_version") != revision || sample.at("current_queue_index") != 0) {
                                finish(false);
                                return;
                            }
                            /* both controllers move the same occurrence using the version
                            they observed. send both edits before processing either reply. */
                            racing = true;
                            send(scopedConnection, "move_queue_entry", "move",
                                { { "queue_version", revision }, { "index", 0 }, { "to", scopedRow } });
                            send(observer, "move_queue_entry", "move",
                                { { "queue_version", revision }, { "index", 0 }, { "to", observerRow } });
                        }
                        else if (racing && (id == "move" || response.at("name") == "play_queue_changed")) {
                            const bool scoped = connection.lock() == scopedConnection.lock();
                            if (id == "move") {
                                const auto& options = response.at("options");
                                const bool accepted = options.at("success");
                                if (!accepted && options.at("error_code") != MC_ERROR_STALE_SNAPSHOT) {
                                    finish(false);
                                    return;
                                }
                                (scoped ? scopedMove : observerMove) = accepted;
                            }
                            else {
                                (scoped ? scopedNotified : observerNotified) = true;
                            }

                            /* either controller can win. both must see the invalidation
                            before they read back the position of the moved occurrence. */
                            if (scopedMove.has_value() && observerMove.has_value() && scopedNotified && observerNotified) {
                                if (*scopedMove == *observerMove) {
                                    finish(false);
                                    return;
                                }
                                racing = false;
                                send(scopedConnection, "get_playback_overview", "after-move", json::object());
                            }
                        }
                        else if (id == "after-move") {
                            const auto& sample = response.at("options");
                            const uint64_t current = sample.at("queue_version");
                            if (!current || current == revision ||
                                sample.at("current_queue_index") != (*scopedMove ? scopedRow : observerRow) ||
                                sample.at("track_count") != 1001)
                            {
                                finish(false);
                                return;
                            }
                            if (connection.lock() == scopedConnection.lock()) {
                                updatedRevision = current;
                                send(observer, "get_playback_overview", "after-move", json::object());
                            }
                            else if (current != updatedRevision) {
                                finish(false);
                            }
                            else {
                                send(observer, "get_library_scope", "peer-scope", json::object());
                            }
                        }
                        else if (id == "peer-scope" || id == "reconnect-scope") {
                            if (!response.at("options").at("sources").is_null()) {
                                finish(false);
                                return;
                            }
                            send(connection, "query_tracks", id == "peer-scope" ? "peer-tracks" : "reconnect-tracks",
                                json::object());
                        }
                        else if (id == "peer-tracks") {
                            if (response.at("options").at("data").empty()) {
                                finish(false);
                                return;
                            }
                            peerTrackCount = response.at("options").at("data").size();
                            send(connection, "query_tracks", "peer-count",
                                { { "count_only", true }, { "limit", 0 }, { "offset", 1 } });
                        }
                        else if (id == "peer-count") {
                            const auto& options = response.at("options");
                            if (options.at("count") != peerTrackCount || options.at("data") != json::array()) {
                                finish(false);
                                return;
                            }
                            send(scopedConnection, "get_library_scope", "original-scope", json::object());
                        }
                        else if (id == "original-scope") {
                            if (response.at("options").at("sources") != json::array()) {
                                finish(false);
                                return;
                            }
                            send(connection, "clear_library_scope", "clear-scope", json::object());
                        }
                        else if (id == "clear-scope") {
                            send(connection, "query_tracks", "restored-tracks", json::object());
                        }
                        else if (id == "restored-tracks") {
                            if (response.at("options").at("data").empty()) {
                                finish(false);
                                return;
                            }
                            send(connection, "set_library_scope", "before-reconnect", { { "sources", json::array() } });
                        }
                        else if (id == "before-reconnect") {
                            if (scopeEvents != 3) {
                                finish(false);
                                return;
                            }
                            reconnecting = true;
                            client.close(connection, websocketpp::close::status::normal, "scope reconnect test");
                        }
                        else if (id == "reconnect-tracks") {
                            if (response.at("options").at("data").empty()) {
                                finish(false);
                                return;
                            }
                            send(connection, "send_raw_query", "unknown-query", {
                                { "raw_query_data", R"({"name":"UnknownQuery","options":{}})" },
                            });
                        }
                        else if (id == "unknown-query") {
                            if (response.at("options").value("success", true)) {
                                finish(false);
                                return;
                            }
                            send(connection, "send_raw_query", "raw-sql", {
                                { "raw_query_data", "SELECT * FROM tracks" },
                            });
                        }
                        else if (id == "raw-sql") {
                            if (response.at("options").value("success", true)) { finish(false); return; }
                            send(connection, "run_indexer", "indexer-service", { { "type", "reindex" } });
                        }
                        else if (id == "indexer-service") {
                            finish(response.at("options").value("success", false));
                        }
                    }
                    catch (...) {
                        finish(false);
                    }
                });
                websocketpp::lib::error_code error;
                auto connection = client.get_connection("ws://127.0.0.1:" + std::to_string(port), error);
                if (error) {
                    finish(false);
                }
                else {
                    client.connect(connection);
                    client.run();
                }
                if (!finished.load()) {
                    finish(false);
                }
            }
            catch (...) {
                succeeded.store(false);
                finished.store(true);
                Host::Wake(&host);
            }
        });
        const bool completed = waitFor(context, host, [&] { return finished.load(); });
        probe.join();
        if (!completed || !succeeded.load()) {
            std::fputs("Self-remote queue, category, or invalid-query check failed\n", stderr);
            return false;
        }
        if (ReadOutputConfiguration(context).selectedDevice.id != "null" ||
            !waitFor(context, host, [&] {
                const auto state = playback.State();
                return state && state->transport_state == MC_PLAYBACK_PREPARED && (!equalizer || equalizerChanged);
            }))
        {
            std::fputs("Server controls did not reload the paused output or deliver the EQ update\n", stderr);
            return false;
        }
        if (equalizer) {
            const auto updated = ReadEqualizer(context);
            if (!updated || updated->enabled == equalizer->enabled || updated->bands[0].gain != gains.front()) {
                std::fputs("Server EQ changes did not reach the engine\n", stderr);
                return false;
            }
        }
        /* the controller can display the server's mixed queue through the
        same paged SDK read as a local queue, without acquiring actionable IDs. */
        TrackList display;
        if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_OK ||
            !waitFor(context, host, [&] {
                mc_play_queue* raw = nullptr;
                if (mc_playback_get_queue(playback.Get(), &raw) != MC_OK) {
                    return false;
                }
                PlayQueue queue(raw);
                display = queue.Tracks();
                return display.Size() == 1001;
            }))
        {
            std::fputs("could not materialize the display-only queue\n", stderr);
            return false;
        }
        if (playback.InsertResult(mixed, MC_PLAYBACK_TRACK_APPEND) != MC_ERROR_LIBRARY_MISMATCH) {
            std::fputs("Remote controller accepted mixed IDs\n", stderr);
            return false;
        }
        mc_track_ref* ref = nullptr;
        mc_track_list* selected = nullptr;
        const size_t row = 999;
        if (display.Id(row) != 0 || mc_track_list_get_ref(display.Get(), row, &ref) != MC_ERROR_NOT_FOUND ||
            mc_track_list_copy_rows(display.Get(), &row, 1, &selected) != MC_ERROR_NOT_FOUND || selected)
        {
            mc_track_ref_destroy(&ref);
            mc_track_list_destroy(&selected);
            std::fputs("display-only result exposed a library identity\n", stderr);
            return false;
        }
        auto observed = std::make_shared<std::optional<bool>>();
        const auto request = display.Read(context, TrackRange {
            .offset = 999,
            .limit = 2,
            .fields = { MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_ALBUM_ID },
        }, [observed](mc_result status, TrackPage page, std::string_view) {
            *observed = status == MC_OK && page.Total() == 1001 && page.Size() == 2 &&
                page.Id(0) == 0 && page.Id(1) == 0 && page.Value(0, 0) == "Morning Light" &&
                page.Value(1, 0) == "Morning Light" && page.ValueCount(0, 1) == 0;
        });
        if (!request || !waitFor(context, host, [&] { return observed->has_value(); }) || !observed->value() ||
            context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL) != MC_OK)
        {
            std::fputs("could not read duplicate display-only entries through the SDK\n", stderr);
            return false;
        }
        saved.reset();
        library->DeletePlaylist(context, playlistId, [&](mc_result status, int64_t, std::string_view) {
            saved = status;
        });
        return awaitSaved();
    }

    bool waitForAudiblePlayback(Context& context, Host& host, Playback& playback, const NullOutputWrites& output) {
        const auto initialWrites = host.WriteCount();
        const NullOutputWrites::Subscription writes(output, Host::WriteReturned, &host);
        auto playbackState = mc_playback_state MC_PLAYBACK_STATE_DEFAULT;
        mc_result result = MC_OK;
        /* ordinary clock progress has no playback event. sample the public
        position after the null device returns PCM, just as a real device would. */
        const bool observed = waitFor(context, host, [&] {
            result = mc_playback_get_state(playback.Get(), &playbackState);
            return result != MC_OK || (playbackState.transport_state == MC_PLAYBACK_PLAYING && playbackState.position > 0 &&
                host.WriteCount() > initialWrites);
        });
        if (observed && result == MC_OK) {
            return true;
        }
        std::fprintf(stderr, "no audible playback: returned writes=%zu playback state result=%d state=%u "
            "stream=%u position=%.3fs duration=%.3fs\n", host.WriteCount() - initialWrites, result,
            playbackState.transport_state, playbackState.stream, playbackState.position, playbackState.duration);
        return false;
    }

    bool checkLocalControl(Host& host, Playback& playback, const NullOutputWrites& output, const char* step,
        mc_playback_command command, mc_playback_transport_state expected)
    {
        const auto start = std::chrono::steady_clock::now();
        const auto before = playback.State();
        const auto beforeTrack = playback.CurrentTrack();
        const auto initialWrites = host.WriteCount();
        const NullOutputWrites::Subscription writes(output, Host::WriteReturned, &host);
        /* control takes the same lock as the paced write. if busy, retry
        when a write returns. local success must already be visible before
        dispatching queued work such as an unrelated output reload. */
        mc_result result;
        unsigned attempts = 0;
        do {
            const auto observed = host.Generation();
            ++attempts;
            result = playback.Control(command);
            if (result != MC_ERROR_IN_FLIGHT || std::chrono::steady_clock::now() >= start + 5s ||
                !host.WaitSince(observed, start + 5s))
            {
                break;
            }
        } while (true);

        const auto after = playback.State();
        if (result == MC_OK && after && after->transport_state == expected) {
            if (attempts > 1) {
                std::fprintf(stderr, "%s succeeded after %u MC_ERROR_IN_FLIGHT responses\n", step, attempts - 1);
            }
            return true;
        }

        const auto afterTrack = playback.CurrentTrack();
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        std::fprintf(stderr,
            "%s: command=%u result=%d attempts=%u elapsed=%lldms returned writes=%zu "
            "expected=%u before/after state=%u/%u stream=%u/%u track=%lld/%lld position=%.3f/%.3fs\n",
            step, command, result, attempts, static_cast<long long>(elapsed.count()), host.WriteCount() - initialWrites,
            expected, before ? before->transport_state : 0, after ? after->transport_state : 0,
            before ? before->stream : 0, after ? after->stream : 0,
            static_cast<long long>(beforeTrack ? beforeTrack->Id() : 0),
            static_cast<long long>(afterTrack ? afterTrack->Id() : 0), before ? before->position : -1,
            after ? after->position : -1);
        return false;
    }

    bool checkRemoteSmartPlaylist(Context& context, Host& host, Library& library, const Library& local) {
        if (!(library.GetStatus().capabilities & MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS)) {
            std::fputs("remote library missing smart playlist capability\n", stderr);
            return false;
        }
        if (!(library.GetStatus().capabilities & MC_LIBRARY_CAPABILITY_PLAYLIST_EVENTS)) {
            std::fputs("server did not advertise remote playlist notifications\n", stderr);
            return false;
        }
        /* a second connection watches the same database while the host's
        selected library points back at its own server. */
        const auto configuration = ReadServerConfiguration(context);
        if (!configuration) {
            return false;
        }
        auto endpoint = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        endpoint.host = "127.0.0.1";
        endpoint.websocket_port = configuration->metadataPort;
        endpoint.password = fixturePassword;
        RemoteSession peer(endpoint);
        const auto connect = [&] {
            std::optional<mc_result> connected;
            peer.Connect(context, [&](mc_result status, mc_remote_state, std::string_view) { connected = status; });
            if (!waitFor(context, host, [&] { return connected.has_value(); })) {
                std::abort();
            }
            return connected == MC_OK;
        };
        if (!connect()) {
            return false;
        }
        auto background = peer.OpenLibrary();
        using Changes = std::vector<std::pair<mc_playlist_event_type, int64_t>>;
        Changes selected, pinned;
        auto following = context.RegisterPlaylistListener([&](const mc_playlist_event& event) {
            selected.emplace_back(event.type, event.payload.playlist_id);
        });
        auto watching = background.RegisterPlaylistListener(context, [&](const mc_playlist_event& event) {
            pinned.emplace_back(event.type, event.payload.playlist_id);
        });
        Changes expected;
        const auto observed = [&](mc_playlist_event_type type, int64_t id) {
            expected.emplace_back(type, id);
            const bool received = waitFor(context, host, [&] {
                return selected.size() >= expected.size() && pinned.size() >= expected.size();
            });
            if (!received || selected != expected || pinned != expected) {
                std::fprintf(stderr, "Playlist event mismatch after event %d for playlist %lld "
                    "(expected %zu events, selected %zu, pinned %zu)\n",
                    type, static_cast<long long>(id), expected.size(), selected.size(), pinned.size());
                return false;
            }
            return true;
        };
        std::optional<mc_result> outcome;
        const auto completed = [&](mc_result expected = MC_OK) {
            if (!waitFor(context, host, [&] { return outcome.has_value(); })) {
                /* pending callbacks borrow the test's stack. */
                std::abort();
            }
            const bool ok = *outcome == expected;
            if (!ok) {
                std::fprintf(stderr, "remote smart playlist returned %d, expected %d\n", *outcome, expected);
            }
            outcome.reset();
            return ok;
        };

        const mc_playlist_owner owner { .ownership = MC_PLAYLIST_GLOBAL, .source_id = 0 };
        bool text = false;
        library.GetTrackPredicateQuerySchema(context, &owner,
            [&](mc_result status, TrackPredicateQuerySchema schema, std::string_view) {
                text = schema.FindTest("tag:absent", MC_PRED_CONTAINS) && schema.FindTest("title", MC_PRED_EQ);
                outcome = status;
            });
        if (!completed() || !text) {
            return false;
        }

        TrackPredicateQuery query;
        query.predicate = Predicate::AnyOf({
            Predicate::Equals("title", "Morning Light"),
            Predicate::IsMissing("tag:absent"),
        });
        /* playback can update last_played between the preview and reopening
        the playlist. use the fixture's distinct titles to keep the order stable. */
        query.order = MC_TRACK_SEARCH_TITLE;
        query.maxTracks = 2;
        TrackList preview;
        library.OpenTrackPredicateQuery(context, &owner, query,
            [&](mc_result status, TrackList tracks, std::string_view) {
                preview = std::move(tracks);
                outcome = status;
            });
        if (!completed() || preview.Size() != 2) {
            return false;
        }

        int64_t id = 0;
        auto options = mc_playlist_create_options MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
        options.name = "Remote smart playlist";
        library.CreateSmartPlaylist(context, options, query, [&](mc_result status, int64_t created, std::string_view) {
            id = created;
            outcome = status;
        });
        if (!completed() || id <= 0 || !observed(MC_PLAYLIST_CREATED, id)) {
            return false;
        }

        bool smart = false;
        library.ListPlaylists(context, [&](mc_result status, std::vector<PlaylistEntry> entries, std::string_view) {
            smart = std::ranges::any_of(entries, [&](const auto& entry) {
                return entry.id == id && entry.kind == MC_PLAYLIST_SMART;
            });
            outcome = status;
        });
        if (!completed() || !smart) {
            return false;
        }

        uint64_t revision = 0;
        library.ReadSmartPlaylistDefinition(context, id,
            [&](mc_result status, SmartPlaylistDefinition definition, std::string_view) {
                revision = definition.revision;
                outcome = status;
            });
        if (!completed() || revision != 1) {
            return false;
        }
        const auto written = [&](mc_result status, int64_t, std::string_view) {
            outcome = status;
        };
        library.AppendTracksToPlaylist(context, id, preview, written);
        if (!completed(MC_ERROR_UNSUPPORTED)) {
            return false;
        }
        query.maxTracks = 1;
        options.name = "Edited remotely";
        library.UpdateSmartPlaylist(context, id, revision, options, query, written);
        if (!completed() || !observed(MC_PLAYLIST_CONTENTS_CHANGED, id)) {
            return false;
        }
        bool renamed = false;
        library.ReadSmartPlaylistDefinition(context, id,
            [&](mc_result status, SmartPlaylistDefinition definition, std::string_view) {
                renamed = definition.entry.name == options.name && definition.revision == revision + 1;
                outcome = status;
            });
        if (!completed() || !renamed) {
            return false;
        }
        library.UpdateSmartPlaylist(context, id, revision, options, query, written);
        if (!completed(MC_ERROR_STALE_SNAPSHOT)) {
            return false;
        }
        bool opened = false;
        library.OpenPlaylist(context, id, [&](mc_result status, TrackList tracks, std::string_view) {
            opened = tracks.Size() == 1 && tracks.Id(0) == preview.Id(0);
            outcome = status;
        });
        if (!completed() || !opened) {
            std::fputs("Reopened smart playlist did not match the first preview track\n", stderr);
            return false;
        }

        /* fill the combined key and text budget. each control byte takes six
        bytes in JSON, so this also exercises storage and transport after escaping. */
        constexpr size_t bytesPerRule = 8 * 1024;
        constexpr size_t ruleCount = 256 * 1024 / bytesPerRule;
        const std::string key = "title";
        const std::string value(bytesPerRule - key.size(), '\x01');
        query.predicate = Predicate::AnyOf(std::vector<Predicate>(ruleCount, Predicate::Equals(key, value)));
        library.UpdateSmartPlaylist(context, id, revision + 1, options, query, written);
        if (!completed() || !observed(MC_PLAYLIST_CONTENTS_CHANGED, id)) {
            return false;
        }

        bool intact = false;
        library.ReadSmartPlaylistDefinition(context, id,
            [&](mc_result status, SmartPlaylistDefinition definition, std::string_view) {
                const auto& rules = definition.query.predicate.children;
                intact = rules.size() == ruleCount && std::ranges::all_of(rules, [&](const auto& rule) {
                    return rule.field == key && rule.text == value;
                });
                outcome = status;
            });
        if (!completed() || !intact) {
            return false;
        }

        /* reconnect the pinned view to the same UUID, then mutate from the
        server's local handle and from the second authenticated client. */
        if (peer.Disconnect() != MC_OK || !connect()) {
            return false;
        }
        local.RenamePlaylist(context, id, "Server rename", written);
        if (!completed() || !observed(MC_PLAYLIST_RENAMED, id)) {
            return false;
        }
        background.DeletePlaylist(context, id, written);
        return completed() && observed(MC_PLAYLIST_DELETED, id);
    }

    bool checkRemoteAudio(Context& context, Host& host, Playback& playback, const NullOutputWrites& output,
        std::string_view format, bool rangeFallback)
    {
        const auto localLibrary = context.GetLibrary();
        if (context.SelectLibrary(MC_LIBRARY_REMOTE) != MC_OK ||
            !waitFor(context, host, [&] { return context.GetLibraryStatus().state == MC_LIBRARY_CONNECTED; }))
        {
            std::fputs("Could not connect to the local server plugin\n", stderr);
            return false;
        }

        /* the existing handle follows the selected destination. the loopback
        server still controls its own engine even while its UI targets itself. */
        if (format.empty()) {
            auto playbackState = mc_playback_state MC_PLAYBACK_STATE_DEFAULT;
            if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_OK ||
                !waitFor(context, host, [&] {
                    return mc_playback_get_state(playback.Get(), &playbackState) == MC_OK;
                }))
            {
                std::fputs("Remote controller never received the server overview\n", stderr);
                return false;
            }
            const double original = playbackState.volume;
            const double target = original > 0.5 ? 0.25 : 0.75;
            if (playback.SetVolume(target) != MC_OK ||
                !waitFor(context, host, [&] {
                    return mc_playback_get_state(playback.Get(), &playbackState) == MC_OK &&
                        std::abs(playbackState.volume - target) < 0.001;
                }) ||
                context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL) != MC_OK ||
                mc_playback_get_state(playback.Get(), &playbackState) != MC_OK ||
                std::abs(playbackState.volume - target) >= 0.001 ||
                playback.SetVolume(original) != MC_OK)
            {
                std::fputs("Remote volume command did not reach the host engine\n", stderr);
                return false;
            }
        }

        TrackList remoteTrack;
        std::optional<mc_result> opened;
        context.OpenTrackSearch(TrackSearch{ { "Morning Light" } },
            [&](mc_result status, TrackList result, std::string_view) {
                opened = status;
                remoteTrack = std::move(result);
            });
        if (!waitFor(context, host, [&] { return opened.has_value(); }) ||
            opened != MC_OK || remoteTrack.Size() != 1)
        {
            std::fputs("Could not open the remote track\n", stderr);
            return false;
        }

        if (format.empty()) {
            if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_OK ||
                !waitFor(context, host, [&] { return playback.Status().availability == MC_PLAYBACK_READY; }) ||
                playback.Play(remoteTrack, 0) != MC_OK ||
                !waitForAudiblePlayback(context, host, playback, output) ||
                context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL) != MC_OK)
            {
                std::fputs("could not play a browsed track on the embedded server\n", stderr);
                return false;
            }
            /* the embedded server and the streaming client see the same numeric ID. */
            const auto queue = playback.Queue();
            if (!queue || queue->Size() != 1 || queue->Tracks().Id(0) != remoteTrack.Id(0) ||
                playback.InsertResult(remoteTrack, MC_PLAYBACK_TRACK_APPEND) != MC_OK ||
                playback.Queue()->Size() != 2 ||
                playback.Queue()->Tracks().Ref(0).GetLibrary().SameLibrary(remoteTrack.Ref(0).GetLibrary()) ||
                !playback.Queue()->Tracks().Ref(1).GetLibrary().SameLibrary(remoteTrack.Ref(0).GetLibrary()))
            {
                std::fputs("mixed streaming queue lost the local or remote source\n", stderr);
                return false;
            }
        }

        if (format == "flac" && !checkFlacResponse(context, remoteTrack.Id(0))) {
            return false;
        }
        if (format == "mp3" && !checkEncodedResponse(context, remoteTrack.Id(0), rangeFallback)) {
            return false;
        }

        /* finish the blocking HTTP checks before starting this short track so we can
        observe playback as soon as decoded audio reaches the null output. */
        if (playback.Play(remoteTrack, 0) != MC_OK) {
            std::fputs("Could not start the remote track\n", stderr);
            return false;
        }

        if (!waitForAudiblePlayback(context, host, playback, output)) {
            std::fputs("Remote HTTP audio did not reach the headless output\n", stderr);
            return false;
        }

        const auto metadata = playback.CurrentTrackMetadata();
        if (!metadata || metadata->Id() != remoteTrack.Id(0) ||
            metadata->Title().find("Morning Light") == std::string_view::npos)
        {
            std::fputs("Playback did not retain the remote track's loaded metadata\n", stderr);
            return false;
        }

        if (format.empty()) {
            const auto streaming = playback.Queue();
            if (!streaming || context.SelectLibrary(MC_LIBRARY_LOCAL) != MC_OK ||
                !waitForAudiblePlayback(context, host, playback, output) ||
                !playback.Queue()->SameEntries(*streaming) || context.SelectLibrary(MC_LIBRARY_REMOTE) != MC_OK)
            {
                std::fputs("Switching browsing views interrupted remote audio\n", stderr);
                return false;
            }
            /* the file is remote, but the local output still plays it. pause
            before paging so the later server reload must leave it prepared. */
            if (!checkLocalControl(host, playback, output, "pause remote track before queue paging",
                    MC_PLAYBACK_PAUSE, MC_PLAYBACK_PAUSED) ||
                !localLibrary || !checkSelfRemoteQueue(context, host, playback, remoteTrack, *localLibrary))
            {
                return false;
            }
            /* switching between remote tracks must not block the server that
            supplies their metadata while playback notifications are pending. */
            TrackList nextTrack;
            std::optional<mc_result> nextOpened;
            context.OpenTrackSearch(TrackSearch{ { "Evening Flight" } },
                [&](mc_result status, TrackList result, std::string_view) {
                    nextOpened = status;
                    nextTrack = std::move(result);
                });
            if (!waitFor(context, host, [&] { return nextOpened.has_value(); }) ||
                nextOpened != MC_OK || nextTrack.Size() != 1 || playback.Play(remoteTrack, 0) != MC_OK ||
                !waitForAudiblePlayback(context, host, playback, output))
            {
                std::fputs("Could not prime the outgoing remote track\n", stderr);
                return false;
            }
            if (playback.ReplaceQueue(nextTrack) != MC_OK ||
                context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_OK ||
                !waitFor(context, host, [&] {
                    const auto now = playback.CurrentTrackMetadata();
                    return now && now->Title().find("Morning Light") != std::string_view::npos;
                }) || context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL) != MC_OK)
            {
                std::fputs("Remote now playing disappeared after replacing the queue\n", stderr);
                return false;
            }
            if (playback.Play(nextTrack, 0) != MC_OK) return false;
            const auto switching = playback.State();
            if (!switching || switching->transport_state == MC_PLAYBACK_PLAYING) {
                std::fputs("Outgoing audio remained active during remote metadata lookup\n", stderr);
                return false;
            }
            if (!waitFor(context, host, [&] {
                    const auto current = playback.CurrentTrackMetadata();
                    return current && current->Id() == nextTrack.Id(0);
                }))
            {
                std::fputs("Could not switch between tracks from the local server\n", stderr);
                return false;
            }

            /* exercise the real server's category and playlist wire operations. */
            std::optional<bool> fieldsOk;
            context.ListCategoryFields([&](mc_result status, std::vector<std::string> fields, std::string_view) {
                fieldsOk = status == MC_OK && std::ranges::find(fields, "artist") != fields.end();
            });
            if (!waitFor(context, host, [&] { return fieldsOk.has_value(); }) || !*fieldsOk) {
                std::fputs("Remote category fields did not round trip\n", stderr);
                return false;
            }
            auto library = context.GetLibrary();
            if (!library) {
                return false;
            }
            std::optional<mc_result> saved;
            int64_t playlistId = 0;
            library->SavePlaylist(context, 0, "Server cutover fixture", remoteTrack,
                [&](mc_result status, int64_t id, std::string_view) { saved = status; playlistId = id; });
            if (!waitFor(context, host, [&] { return saved.has_value(); }) || saved != MC_OK || playlistId <= 0) {
                std::fputs("Remote playlist creation failed\n", stderr);
                return false;
            }
            /* both libraries have this numeric ID. a late confirmation must never
            overwrite or append matching numbers from the other library. */
            const int64_t collidingId = nextTrack.Id(0);
            const auto foreign = localLibrary->MakeTrackList(&collidingId, 1);
            mc_request_id rejected = 1;
            const auto unexpected = [](mc_result, int64_t, const mc_error*, void*) { std::abort(); };
            if (mc_library_save_playlist_from_tracks_async(context.Get(), library->Get(), playlistId, "", foreign.Get(),
                    unexpected, nullptr, &rejected) != MC_ERROR_NOT_FOUND || rejected != 0 ||
                mc_library_append_tracks_to_playlist_async(context.Get(), library->Get(), playlistId, foreign.Get(),
                    unexpected, nullptr, &rejected) != MC_ERROR_NOT_FOUND || rejected != 0)
            {
                std::fputs("accepted playlist tracks from another library\n", stderr);
                return false;
            }
            std::optional<bool> readOk;
            library->OpenPlaylist(context, playlistId,
                [&](mc_result status, TrackList tracks, std::string_view) {
                    readOk = status == MC_OK && tracks.Size() == 1 && tracks.Id(0) == remoteTrack.Id(0);
                });
            if (!waitFor(context, host, [&] { return readOk.has_value(); }) || !*readOk) {
                std::fputs("Remote playlist read failed\n", stderr);
                return false;
            }
            /* the delete reply and its notification travel independently. wait
            for both before the smart playlist test starts recording events. */
            bool deletionObserved = false;
            auto listener = context.RegisterPlaylistListener([&](const mc_playlist_event& event) {
                if (event.type == MC_PLAYLIST_DELETED && event.payload.playlist_id == playlistId) {
                    deletionObserved = true;
                }
            });
            std::optional<mc_result> deleted;
            library->DeletePlaylist(context, playlistId,
                [&](mc_result status, int64_t, std::string_view) { deleted = status; });
            if (!waitFor(context, host, [&] { return deleted.has_value(); }) || deleted != MC_OK) {
                std::fputs("Remote playlist deletion failed\n", stderr);
                return false;
            }
            if (!waitFor(context, host, [&] { return deletionObserved; })) {
                std::fputs("Remote playlist deletion notification missing\n", stderr);
                return false;
            }
            listener.UnregisterListener();

            if (!checkRemoteSmartPlaylist(context, host, *library, *localLibrary)) {
                std::fputs("Remote smart playlist round trip failed\n", stderr);
                return false;
            }
        }
        return true;
    }

    bool checkPluginSettings(Context& context) {
        static constexpr char nullPlugin[] = "Null Output";
        static constexpr char sampleRate[] = "default_sample_rate";
        constexpr int32_t configuredRate = 44100;

        const auto plugins = ListPlugins(context);
        const auto null = std::ranges::find_if(plugins, [](const auto& plugin) {
            return plugin.name == nullPlugin;
        });
        if (null == plugins.end() || !null->enabled ||
            SetPluginEnabled(context, null->filename + '\0' + ".bak", false) != MC_ERROR_INVALID_ARGUMENT ||
            SetPluginEnabled(context, null->filename, false) != MC_OK)
        {
            std::fprintf(stderr, "C null plugin absent/disabled or toggle failed; plugins size=%zu\n", plugins.size());
            for (const auto& plugin : plugins) {
                std::fprintf(stderr, "plugin: %s (%s) enabled=%d\n", plugin.name.c_str(), plugin.id.c_str(), plugin.enabled);
            }
            return false;
        }
        const auto disabled = ListPlugins(context);
        const auto disabledPlugin = std::ranges::find_if(disabled,
            [&](const auto& plugin) { return plugin.filename == null->filename; });
        if (disabledPlugin == disabled.end() || disabledPlugin->enabled ||
            SetPluginEnabled(context, null->filename, true) != MC_OK)
        {
            return false;
        }

        /* applying output settings schedules a reload. the paused-playback
        check below exercises that operation while observing the restart. */
        const auto schema = ReadPluginSettings(context, null->id);
        const auto written = WritePluginSetting(context, null->id, sampleRate, configuredRate);
        if (schema || written != MC_ERROR_UNSUPPORTED) {
            std::fprintf(stderr, "C null output schema: present=%d write status=%d\n", bool(schema), written);
            return false;
        }
        return true;
    }

    struct LogProbe {
        static constexpr char tag[] = "managed-runtime-fixture";
        static constexpr char text[] = "worker emitted diagnostics";
        const std::thread::id owner = std::this_thread::get_id();
        std::atomic<bool> received { false };
        std::atomic<bool> correctThread { false };

        static void MC_CALL Receive(void* data, mc_log_level level, mc_string_view tag, mc_string_view text) {
            auto& probe = *static_cast<LogProbe*>(data);
            if (level == MC_LOG_WARNING && AsStringView(tag) == LogProbe::tag &&
                AsStringView(text) == LogProbe::text)
            {
                probe.correctThread.store(std::this_thread::get_id() == probe.owner);
                probe.received.store(true);
            }
        }
    };

    bool checkPlayback(Context& context, Host& host, Playback& playback, const TrackList& tracks,
        bool remoteAudio, std::string_view format, bool rangeFallback)
    {
        const auto inState = [&](mc_playback_transport_state state) {
            const auto playbackState = playback.State();
            return playbackState && playbackState->transport_state == state;
        };
        if (!inState(MC_PLAYBACK_STOPPED) || playback.Control(MC_PLAYBACK_PAUSE) != MC_OK ||
            playback.Control(MC_PLAYBACK_RESUME) != MC_OK || !inState(MC_PLAYBACK_STOPPED))
        {
            std::fputs("Explicit pause/resume changed stopped playback\n", stderr);
            return false;
        }
        if (playback.Play(tracks, 0) != MC_OK ||
            !waitFor(context, host, [&] { return inState(MC_PLAYBACK_PLAYING); }))
        {
            std::fputs("Managed playback did not start\n", stderr);
            return false;
        }
        const auto plugins = ListPlugins(context);
        const auto selectedOutput = std::ranges::find(plugins, "Null Output", &PluginInfo::name);
        if (selectedOutput == plugins.end()) {
            return false;
        }
        const auto pluginPath = std::filesystem::u8path(ReadPath(MC_PATH_PLUGINS)) /
            std::filesystem::u8path(selectedOutput->filename);
        const NullOutputWrites output(pluginPath);
        const auto checkControl = [&](const char* step, mc_playback_command command, mc_playback_transport_state expected) {
            return checkLocalControl(host, playback, output, step, command, expected);
        };

        const auto awaitReload = [&](const char* step, mc_result result, mc_playback_transport_state expected, bool muted) {
            std::optional<mc_playback_state> last;
            if (result == MC_OK && waitFor(context, host, [&] {
                last = playback.State();
                return last && last->transport_state == expected && (!muted ||
                    (last->stream == MC_PLAYBACK_STREAM_BUFFERED && last->volume == 0.0 && last->muted));
            })) {
                return true;
            }
            const auto current = playback.State();
            std::fprintf(stderr, "%s: reload result=%d expected=%u last/current state=%u/%u "
                "stream=%u/%u volume=%.3f muted=%d\n", step, result, expected,
                last ? last->transport_state : 0, current ? current->transport_state : 0, last ? last->stream : 0,
                current ? current->stream : 0, current ? current->volume : -1, current && current->muted);
            return false;
        };
        const auto reloadPausedOutput = [&](const char* step) {
            return awaitReload(step, ApplyPluginSettings(context, selectedOutput->id), MC_PLAYBACK_PREPARED, false);
        };
        if (!checkControl("pause playing track", MC_PLAYBACK_PAUSE, MC_PLAYBACK_PAUSED) ||
            !checkControl("pause already paused track", MC_PLAYBACK_PAUSE, MC_PLAYBACK_PAUSED) ||
            !checkControl("resume paused track", MC_PLAYBACK_RESUME, MC_PLAYBACK_PLAYING) ||
            !checkControl("resume already playing track", MC_PLAYBACK_RESUME, MC_PLAYBACK_PLAYING) ||
            !checkControl("pause before reload", MC_PLAYBACK_PAUSE, MC_PLAYBACK_PAUSED) ||
            !reloadPausedOutput("reload after first pause") ||
            !checkControl("pause prepared track", MC_PLAYBACK_PAUSE, MC_PLAYBACK_PREPARED) ||
            !checkControl("resume prepared track", MC_PLAYBACK_RESUME, MC_PLAYBACK_PLAYING) ||
            !checkControl("pause after prepared resume", MC_PLAYBACK_PAUSE, MC_PLAYBACK_PAUSED) ||
            !reloadPausedOutput("reload after prepared resume"))
        {
            return false;
        }

        /* switching a prepared track to crossfade restores it paused. switching
        back to gapless prepares it again without starting playback. */
        const auto switchPausedTransport = [&](mc_output_transport transport, mc_playback_transport_state state) {
            const auto selected = SetOutputTransport(transport);
            const char* step = transport == MC_OUTPUT_CROSSFADE ? "switch to crossfade" : "switch to gapless";
            return awaitReload(step, selected == MC_OK ? mc_output_reload(context.Get()) : selected, state, true);
        };
        if (playback.SetVolume(0.0) != MC_OK ||
            playback.Control(MC_PLAYBACK_TOGGLE_MUTE) != MC_OK ||
            !switchPausedTransport(MC_OUTPUT_CROSSFADE, MC_PLAYBACK_PAUSED) ||
            !switchPausedTransport(MC_OUTPUT_GAPLESS, MC_PLAYBACK_PREPARED))
        {
            std::fputs("Transport switch lost paused playback, zero volume, or mute\n", stderr);
            return false;
        }

        return !remoteAudio || checkRemoteAudio(context, host, playback, output, format, rangeFallback);
    }

    bool checkRuntime(
        const mc_context_options& options, Host& host, std::optional<Library>& retained, bool equalizer,
        bool remoteAudio, std::string_view format, bool rangeFallback, LogProbe& log)
    {
        TrackList tracks;
        mc_result complete = MC_ERROR_BUSY;
        bool wrongThread = false;
        auto owner = std::this_thread::get_id();

        const auto beforeStartup = host.Generation();
        Context context(options);
        /* C plugin metadata belongs to the selected runtime session; inspect
        it after startup rather than triggering old discovery before context creation. */
        if (!checkPluginSettings(context)) {
            std::fputs("Plugin metadata/configuration did not round trip through the public API\n", stderr);
            return false;
        }
        if (!host.WaitSince(beforeStartup, std::chrono::steady_clock::now() + 5s) ||
            context.GetLibraryStatus().kind != MC_LIBRARY_LOCAL ||
            bool(context.GetLibraryStatus().capabilities & MC_LIBRARY_CAPABILITY_INDEX) !=
                bool(context.Services() & MC_SERVICE_INDEXER))
        {
            std::fputs("Managed startup did not publish the local library and a wakeup\n", stderr);
            return false;
        }
        std::thread producer([] {
            WriteLog(MC_LOG_WARNING, LogProbe::tag, LogProbe::text);
        });
        producer.join();
        if (log.received.load() || !waitFor(context, host, [&] { return log.received.load(); }) ||
            !log.correctThread.load())
        {
            std::fputs("Diagnostics were not delivered on the dispatcher thread\n", stderr);
            return false;
        }

        /* The isolated fixture has no online credentials. It must complete
           through the dispatcher without attempting a network request. */
        Settings { MC_SETTINGS_APPLICATION }.SetString(MC_SETTING_KEY_AUDDIO_API_TOKEN, "");
        std::optional<mc_result> lyricsStatus;
        const auto lyricsRequest = FindLyrics(context, "Fixture artist", "Fixture title",
            [&](mc_result status, std::string_view text) {
                lyricsStatus = text.empty() ? status : MC_ERROR_INTERNAL;
            });
        if (!lyricsRequest || lyricsStatus ||
            !waitFor(context, host, [&] { return lyricsStatus.has_value(); }) ||
            *lyricsStatus != MC_ERROR_NOT_FOUND ||
            ReadLastFmAccount() || UnlinkLastFmAccount() != MC_OK || ReadLastFmAccount())
        {
            std::fputs("Online services did not handle an unconfigured account\n", stderr);
            return false;
        }

        retained = context.GetLibrary();
        if (!retained || CallFromTestWorker(context.Get(), [&] { return ReadOutputConfiguration(context); }).selectedDriver != "Null Output") {
            std::fputs("Managed startup did not load the library and headless output\n", stderr);
            return false;
        }
        if (equalizer && !checkEqualizer(context, host)) {
            std::fputs("Equalizer updates did not reach the public dispatcher\n", stderr);
            return false;
        }

        context.OpenTrackSearch(TrackSearch{ { "Morning Light" } },
            [&](mc_result status, TrackList result, std::string_view) {
                wrongThread = std::this_thread::get_id() != owner;
                complete = status;
                tracks = std::move(result);
            });
        if (!waitFor(context, host, [&] { return complete != MC_ERROR_BUSY; }) ||
            complete != MC_OK || wrongThread || !tracks.Size())
        {
            std::fputs("Managed search did not complete on the host thread\n", stderr);
            return false;
        }

        mc_indexer_state scannerState = MC_INDEXER_IDLE;
        const auto scannerStatus = mc_indexer_get_state(context.Get(), &scannerState);
        if (scannerStatus != ((context.Services() & MC_SERVICE_INDEXER) ? MC_OK : MC_ERROR_UNSUPPORTED)) {
            std::fputs("Indexer availability did not match the selected services\n", stderr);
            return false;
        }
        auto playback = context.GetPlayback();
        if (!checkPlayback(context, host, playback, tracks, remoteAudio, format, rangeFallback)) {
            return false;
        }

        const auto scheduled = CallFromTestWorker(context.Get(), [&] {
            return Indexer(context).Schedule(MC_INDEXER_SCAN_LOCAL);
        });
        if (scheduled != scannerStatus) {
            std::fputs("Worker scheduling returned the wrong indexer status\n", stderr);
            return false;
        }

        if (remoteAudio) {
            if (format.empty()) {
                /* a failed restart keeps the new settings and stops the old
                listener; callers can correct the port and restart it. */
                const auto original = ReadServerConfiguration(context);
                if (!original) {
                    std::fputs("Could not read server settings before reload failure check\n", stderr);
                    return false;
                }
                asio::io_context sockets;
                using Tcp = asio::ip::tcp;
                Tcp::acceptor occupied(sockets);
                occupied.open(Tcp::v4());
#ifdef _WIN32
                /* Windows permits another listener to reuse a bound port unless
                the first socket requests exclusive ownership before bind. */
                const BOOL exclusive = TRUE;
                if (setsockopt(occupied.native_handle(), SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                        reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) != 0)
                {
                    std::fputs("Could not reserve the test port exclusively\n", stderr);
                    return false;
                }
#endif
                occupied.bind({ Tcp::v4(), 0 });
                occupied.listen();
                const auto loopback = asio::ip::address_v4::loopback();
                for (bool blockWebSocket : { false, true }) {
                    auto unavailable = *original;
                    auto& port = blockWebSocket ? unavailable.metadataPort : unavailable.audioPort;
                    port = occupied.local_endpoint().port();
                    const auto failedReload = ConfigureServer(context, unavailable);
                    if (failedReload != MC_ERROR_PLUGIN) {
                        std::fprintf(stderr, "Expected server restart to fail on occupied %s port, got %d\n",
                            blockWebSocket ? "WebSocket" : "HTTP", failedReload);
                        return false;
                    }
                    const auto saved = ReadServerConfiguration(context);
                    if (!saved || saved->audioPort != unavailable.audioPort ||
                        saved->metadataPort != unavailable.metadataPort)
                    {
                        std::fputs("Failed server restart did not retain its settings\n", stderr);
                        return false;
                    }
                    /* a failed WebSocket bind must also release the HTTP listener started first. */
                    Tcp::socket probe(sockets);
                    asio::error_code error;
                    probe.connect({ loopback, original->audioPort }, error);
                    if (error != asio::error::connection_refused) {
                        std::fputs("Failed server restart left HTTP listening\n", stderr);
                        return false;
                    }
                    if (ConfigureServer(context, *original) != MC_OK) {
                        std::fputs("Could not restart the server after a bind failure\n", stderr);
                        return false;
                    }
                }
                Tcp::socket client(sockets);
                asio::error_code error;
                client.connect({ loopback, original->metadataPort }, error);
                if (error) {
                    std::fprintf(stderr, "WebSocket listener unavailable after restart: %s\n", error.message().c_str());
                    return false;
                }
            }
            const auto plugins = ListPlugins(context);
            const auto server = std::find_if(plugins.begin(), plugins.end(), [](const auto& plugin) {
                return plugin.filename.starts_with("libserver.") || plugin.filename == "server.dll";
            });
            if (server == plugins.end() || SetPluginEnabled(context, server->filename, false) != MC_OK) {
                return false;
            }
        }
        else if (playback.Play(tracks, 0) != MC_OK ||
            !waitFor(context, host, [&] {
                const auto playbackState = playback.State();
                return playbackState && playbackState->transport_state == MC_PLAYBACK_PLAYING;
            }))
        {
            return false;
        }

        /* close the runtime while a worker is reading plugin settings. any completed
           visitor must run on the owner and no worker may remain blocked by shutdown. */
        std::atomic<bool> finished{false};
        std::atomic<bool> firstRead{false};
        bool valid = true;
        auto configure = std::async(std::launch::async, [&] {
            while (!finished.load()) {
                const auto status = mc_plugins_list(context.Get(), [](void* data, const mc_plugin_info*) {
                    auto& expected = *static_cast<const std::thread::id*>(data);
                    if (expected != std::this_thread::get_id()) std::abort();
                }, &owner);
                if (status != MC_OK && status != MC_ERROR_BUSY && status != MC_ERROR_UNSUPPORTED) {
                    valid = false;
                }
                firstRead.store(true);
            }
        });
        while (!firstRead.load()) {
            context.Dispatch();
            std::this_thread::yield();
        }
        const auto shutdown = context.Shutdown();
        finished.store(true);
        configure.get();
        if (!valid || shutdown != MC_OK || playback.Control(MC_PLAYBACK_STOP) == MC_OK ||
            Indexer(context).Schedule(MC_INDEXER_SCAN_LOCAL) != MC_ERROR_BUSY)
        {
            std::fputs("Shut-down runtime still admitted work\n", stderr);
            return false;
        }

        if (remoteAudio) {
            const auto port = Settings { MC_SETTINGS_APPLICATION }.GetInt(MC_SETTING_KEY_REMOTE_LIBRARY_WSS_PORT);
            asio::io_context sockets;
            asio::ip::tcp::socket socket(sockets);
            asio::error_code error;
            socket.connect({ asio::ip::address_v4::loopback(), static_cast<uint16_t>(port) }, error);
            if (error != asio::error::connection_refused) {
                std::fputs("Disabled server still listened after shutdown\n", stderr);
                return false;
            }
        }
        return true;
    }
}

int main(int argc, char** argv) {
    if (!std::filesystem::is_directory(std::filesystem::u8path(ReadPath(MC_PATH_APPLICATION))) ||
        !std::filesystem::is_directory(std::filesystem::u8path(ReadPath(MC_PATH_DATA))) ||
        mc_path_read(MC_PATH_HOME, nullptr, nullptr) != MC_ERROR_INVALID_ARGUMENT ||
        !ReadPath(static_cast<mc_path_kind>(UINT32_MAX)).empty())
    {
        std::fprintf(stderr, "public path contract failed\n");
        return 1;
    }

    const auto localeDirectory = ReadPath(MC_PATH_APPLICATION) + "/locales";
    const auto loaded = LoadLocales(localeDirectory);
    const auto locales = ReadLocales();
    if (loaded != MC_OK || std::ranges::find(locales, "en_US") == locales.end() ||
        ReadSelectedLocale() != "en_US" ||
        SelectLocale("unavailable-locale") != MC_ERROR_NOT_FOUND ||
        Translate("settings_selected_locale") == "settings_selected_locale" ||
        Translate("missing-fixture-key") != "missing-fixture-key" ||
        !checkLocaleIntegers(localeDirectory))
    {
        std::fprintf(stderr, "public locale contract failed\n");
        return 1;
    }

    if (!checkSettings()) {
        std::fputs("Setting values did not round trip atomically through the public API\n", stderr);
        return 1;
    }

    Host host;
    bool equalizer = false;
    bool server = false;
    bool remoteAudio = false;
    bool synchronous = false;
    bool rangeFallback = false;
    bool noTranscodeCache = false;
    bool playbackOnly = false;
    std::string_view transcodeFormat;
    for (int i = 1; i < argc; ++i) {
        const std::string_view option(argv[i]);
        equalizer |= option == "--check-equalizer";
        server |= option == "--check-server";
        remoteAudio |= option == "--check-remote-audio";
        synchronous |= option == "--synchronous-transcode";
        rangeFallback |= option == "--range-fallback";
        noTranscodeCache |= option == "--no-transcode-cache";
        playbackOnly |= option == "--playback-only";
        constexpr std::string_view transcodeOption = "--transcode=";
        if (option.starts_with(transcodeOption)) {
            transcodeFormat = option.substr(transcodeOption.size());
        }
    }
    /* configure the plugin through its public schema before starting playback. */
    {
        auto setup = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        setup.services = MC_SERVICE_PLUGINS;
        Context plugins(setup);
        if (!checkServerConfiguration(plugins, server)) {
            std::fputs("Server plugin settings did not round trip\n", stderr);
            return 1;
        }
        if (remoteAudio && !configureLoopbackAudio(plugins, transcodeFormat, synchronous, noTranscodeCache)) {
            std::fputs("Could not configure the loopback server\n", stderr);
            return 1;
        }
    }

    LogProbe log;
    auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
    /* reuse the real decoder/output lifecycle contract without a scanner.
    this catches accidental Indexer dependencies during playback or teardown. */
    options.services = playbackOnly ? MC_SERVICE_PLAYBACK : MC_SERVICE_ALL;
    options.flags = MC_CONTEXT_ENABLE_LOGGING;
    options.log = LogProbe::Receive;
    options.log_user_data = &log;
    options.wakeup = Host::Wake;
    options.wakeup_user_data = &host;
    std::optional<Library> oldLibrary;
    if (!checkRuntime(options, host, oldLibrary, equalizer, remoteAudio, transcodeFormat, rangeFallback, log)) {
        return 1;
    }

    if (remoteAudio) {
        std::ifstream logFile(std::filesystem::u8path(ReadPath(MC_PATH_DATA) + "log.txt"));
        const std::string recorded(std::istreambuf_iterator<char>(logFile), {});
        if (recorded.find("musikcore://remote-track/[redacted]") == std::string::npos ||
            recorded.find(R"("password":)") != std::string::npos)
        {
            std::fputs("Remote playback logs did not redact the URI payload\n", stderr);
            return 1;
        }
        return 0;
    }

    /* a retained library pins its closed backend safely across a restart with
    fewer services. saved scan roots must still report configured without an
    indexer, and library reads must work without a new provider session. */
    options.services = MC_SERVICE_LIBRARY;
    Context reopened(options);
    oldLibrary.reset();
    if (!reopened.GetLibrary() || !reopened.GetLibraryStatus().configured ||
        reopened.Services() != MC_SERVICE_LIBRARY)
    {
        return 1;
    }
    std::optional<mc_result> readStatus;
    reopened.OpenTrackSearch(TrackSearch{ { "Morning Light" } },
        [&](mc_result status, TrackList tracks, std::string_view) {
            readStatus = status == MC_OK && tracks.Size() ? MC_OK : MC_ERROR_INTERNAL;
        });
    const bool read = waitFor(reopened, host, [&] { return readStatus.has_value(); });
    const auto stopped = reopened.Shutdown();
    return read && readStatus == MC_OK && stopped == MC_OK ? 0 : 1;
}
