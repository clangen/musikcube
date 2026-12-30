/* exercise URI playback through installed-style C/C++ surfaces with real
providers and a headless output. the parent supplies media and a loopback server. */
#include <optional>
#include <musikcore/musikcore.hpp>
#include "../../support/host-wakeup.h"
#include "../../support/check.h"
#include "../../support/DispatchWorker.h"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>
#include <limits>

namespace {
    namespace api = musik::core::api;
    using Clock = std::chrono::steady_clock;

    /* wait through the real context wakeup/dispatch boundary with one deadline,
    so repeated unrelated events cannot hide a hung open or missed completion. */
    template<typename Ready>
    bool await(api::Context& context, test_host_event* event, Ready ready, const char* phase) {
        std::cerr << "URI player waiting for " << phase << '\n';
        const auto deadline = Clock::now() + std::chrono::seconds(8);
        while (!ready()) {
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
            if (!TEST_CHECK(remaining.count() > 0) ||
                !TEST_CHECK(test_host_event_wait_for(event, (unsigned) remaining.count())) ||
                !TEST_CHECK(context.Dispatch() == MC_OK)) {
                std::cerr << "URI player timed out in " << phase << '\n';
                return false;
            }
        }
        return true;
    }

    bool waitForRequest(const std::string& route) {
        std::cerr << "URI player waiting for HTTP fixture signal " << route << '\n';
        std::string received;
        return std::getline(std::cin, received) && received == route;
    }

    /* sampling is separate from notifications, so tests assert observable state
    without depending on exactly how many intermediate changes coalesce. */
    std::optional<mc_player_state> state(mc_player* player) {
        mc_player_snapshot snapshot = MC_PLAYER_SNAPSHOT_DEFAULT;
        if (mc_player_get_snapshot(player, &snapshot) != MC_OK) {
            return std::nullopt;
        }
        return snapshot.state;
    }

    /* record delivery thread and reentrant destruction rejection. */
    struct Observer {
            std::thread::id owner = std::this_thread::get_id();
            mc_player** slot = nullptr;
            unsigned calls = 0;
            bool valid = true;

            /* callbacks may inspect state, but cannot destroy their active delivery. */
            static void MC_CALL Changed(void* data, const mc_player_event*) {
                auto& self = *static_cast<Observer*>(data);
                ++self.calls;
                self.valid &= self.owner == std::this_thread::get_id();
                if (self.slot) {
                    self.valid &= mc_player_destroy(self.slot) == MC_ERROR_BUSY && *self.slot;
                }
            }
    };

    /* keep all C owners alive until context shutdown settles provider work,
    including assertion failures and retained handles after context destruction. */
    struct Players {
            mc_player* first = nullptr;
            mc_player* second = nullptr;
            ~Players() {
                mc_player_destroy(&this->second);
                mc_player_destroy(&this->first);
            }
    };

    /* prove the minimal service path never bootstraps a library as a side effect. */
    bool noLibrary() {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                 std::filesystem::u8path(api::ReadPath(MC_PATH_DATA)))) {
            if (entry.path().filename() == "musik.db") {
                return false;
            }
        }
        return true;
    }

    /* use URI spelling that covers escaped spaces, non-ASCII, percent/hash, and
    filesystem-to-file URI conversion; the parent uses the same fixture path. */
    std::string fileUri(const std::string& path) {
        const auto bytes = std::filesystem::absolute(std::filesystem::u8path(path)).generic_u8string();
        std::string uri = "file://";
#ifdef WIN32
        uri += '/';
#endif
        const char hex[] = "0123456789ABCDEF";
        for (unsigned char c : bytes) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '/' || c == ':' || c == '-' || c == '.') {
                uri += (char) c;
            }
            else {
                uri += '%';
                uri += hex[c >> 4];
                uri += hex[c & 15];
            }
        }
        return uri;
    }

    /* the first player replaces the second player's listener while both changes
       are queued. only a later change should reach the new listener. */
    bool checkObserverReplacement(api::Context& context) {
        api::Player first(context), second(context);
        unsigned oldCalls = 0;
        unsigned newCalls = 0;
        auto secondListener = second.RegisterListener([&](const mc_player_event&) { ++oldCalls; });
        auto firstListener = first.RegisterListener([&](const mc_player_event&) {
            secondListener = second.RegisterListener([&](const mc_player_event&) { ++newCalls; });
        });
        if (!TEST_CHECK(first.SetVolume(0.2) == MC_OK) || !TEST_CHECK(second.SetVolume(0.3) == MC_OK) ||
            !TEST_CHECK(context.Dispatch() == MC_OK) || !TEST_CHECK(oldCalls == 0 && newCalls == 0) ||
            !TEST_CHECK(second.SetVolume(0.4) == MC_OK) || !TEST_CHECK(context.Dispatch() == MC_OK)) {
            return false;
        }
        return TEST_CHECK(oldCalls == 0 && newCalls == 1);
    }

    /* replay a short chunked track first with disk caching disabled in the
    saved setting file, then with caching enabled through the public API.
    the loopback server counts requests to verify that the provider sees both. */
    bool checkHttpSettings(api::Context& context, test_host_event* event, const std::string& http) {
        constexpr char id[] = "b153adad-ee98-4331-ad32-4ff7f34828cd";
        struct Settings {
            size_t count = 0;
            int maxFiles = -1;
        } settings;

        if (!TEST_CHECK(mc_plugin_read_settings(context.Get(), id, [](void* data, const mc_plugin_setting* setting) {
            auto& observed = *static_cast<Settings*>(data);
            ++observed.count;
            if (std::string_view(setting->key) == "max_cache_files") {
                observed.maxFiles = setting->value.data.integer;
            }
        }, &settings) == MC_OK) || !TEST_CHECK(settings.count == 5 && settings.maxFiles == 0)) {
            return false;
        }

        /* the same settings can be read and saved from a worker while the host dispatches. */
        mc_result readStatus = MC_OK;
        mc_result writeStatus = MC_OK;
        mc_result batchStatus = MC_OK;
        unsigned workerCallbacks = 0;
        CallFromTestWorker(context.Get(), [&] {
            const auto read = [](void* data, const mc_plugin_setting*) {
                ++*static_cast<unsigned*>(data);
            };
            mc_setting_entry entry {};
            entry.key = "max_cache_files";
            entry.value.type = MC_SETTING_INTEGER;
            entry.value.data.integer = 0;
            readStatus = mc_plugin_read_settings(context.Get(), id, read, &workerCallbacks);
            writeStatus = mc_plugin_write_setting(context.Get(), id, &entry);
            batchStatus = mc_plugin_write_settings(context.Get(), id, &entry, 1);
        });
        if (!TEST_CHECK(readStatus == MC_OK && writeStatus == MC_OK &&
            batchStatus == MC_OK && workerCallbacks == settings.count))
        {
            return false;
        }

        /* reject the entire batch when a later value violates the schema. */
        mc_setting_entry batch[2] {};
        batch[0].key = "max_cache_files";
        batch[0].value.type = MC_SETTING_INTEGER;
        batch[0].value.data.integer = 4;
        batch[1].key = "read_timeout_seconds";
        batch[1].value.type = MC_SETTING_INTEGER;
        batch[1].value.data.integer = 0;
        if (!TEST_CHECK(mc_plugin_write_settings(context.Get(), id, batch, 2) == MC_ERROR_INVALID_ARGUMENT)) {
            return false;
        }
        /* duplicate keys are ambiguous and must not change the saved value. */
        batch[1] = batch[0];
        batch[1].value.data.integer = 5;
        if (!TEST_CHECK(mc_plugin_write_settings(context.Get(), id, batch, 2) == MC_ERROR_INVALID_ARGUMENT)) {
            return false;
        }
        settings = {};
        if (!TEST_CHECK(mc_plugin_read_settings(context.Get(), id, [](void* data, const mc_plugin_setting* setting) {
            auto& observed = *static_cast<Settings*>(data);
            ++observed.count;
            if (std::string_view(setting->key) == "max_cache_files") {
                observed.maxFiles = setting->value.data.integer;
            }
        }, &settings) == MC_OK) || !TEST_CHECK(settings.maxFiles == 0)) {
            return false;
        }

        const auto replay = [&](const char* route) {
            const auto url = http + route;
            for (unsigned pass = 0; pass < 2; ++pass) {
                /* closing the player joins the worker that publishes the cache. */
                api::Player playback(context);
                if (!TEST_CHECK(playback.Play(url) == MC_OK) ||
                    !await(context, event, [&] { return playback.Snapshot().state == MC_PLAYER_FINISHED; }, route) ||
                    !TEST_CHECK(playback.Close() == MC_OK))
                {
                    return false;
                }
            }
            return true;
        };

        mc_setting_entry change {};
        change.key = "read_timeout_seconds";
        change.value.type = MC_SETTING_INTEGER;
        change.value.data.integer = 0;
        if (!TEST_CHECK(mc_plugin_write_setting(context.Get(), id, &change) == MC_ERROR_INVALID_ARGUMENT) || !replay("/uncached")) {
            return false;
        }
        change.key = "max_cache_files";
        change.value.data.integer = 4;
        return TEST_CHECK(mc_plugin_write_setting(context.Get(), id, &change) == MC_OK) && replay("/cached");
    }

    /* a cancelled download must discard only its own temporary file, even
    when another player has already completed and cached the same track. */
    bool checkOverlappingDownloads(api::Context& context, test_host_event* event, mc_player* first,
        const std::string& http)
    {
        Players peer;
        const auto url = http + "/overlap.wav";
        const char* uri = url.c_str();
        if (!TEST_CHECK(mc_player_play_uri(first, uri) == MC_OK) ||
            !TEST_CHECK(waitForRequest("/overlap.wav")) ||
            !TEST_CHECK(mc_player_create(context.Get(), &peer.first) == MC_OK) ||
            !TEST_CHECK(mc_player_play_uri(peer.first, uri) == MC_OK) ||
            !await(context, event, [&] { return state(peer.first) == MC_PLAYER_FINISHED; }, "concurrent HTTP EOF") ||
            !TEST_CHECK(mc_player_destroy(&peer.first) == MC_OK) || !TEST_CHECK(mc_player_stop(first) == MC_OK))
        {
            return false;
        }
        return TEST_CHECK(mc_player_play_uri(first, uri) == MC_OK) &&
            await(context, event, [&] { return state(first) == MC_PLAYER_FINISHED; }, "concurrent cache replay");
    }

    bool checkIndependentBlockedSession(api::Context& context, test_host_event* event,
        mc_player* stalled, const std::string& path, const std::string& http)
    {
        const auto blocked = http + "/blocked-independent.wav";
        if (!TEST_CHECK(mc_player_play_uri(stalled, blocked.c_str()) == MC_OK) ||
            !TEST_CHECK(waitForRequest("/blocked-independent.wav")) ||
            !TEST_CHECK(state(stalled) == MC_PLAYER_BUFFERING)) {
            return false;
        }

        /* the server retains the first response body throughout the other
        session's playback and destruction. no timer releases the stalled read. */
        Players independent;
        if (!TEST_CHECK(mc_player_create(context.Get(), &independent.first) == MC_OK) ||
            !TEST_CHECK(mc_player_play_uri(independent.first, path.c_str()) == MC_OK) ||
            !await(context, event, [&] { return state(independent.first) == MC_PLAYER_PLAYING; },
                "independent playing with stalled peer") ||
            !await(context, event, [&] { return state(independent.first) == MC_PLAYER_FINISHED; },
                "independent EOF with stalled peer") ||
            !TEST_CHECK(state(stalled) == MC_PLAYER_BUFFERING) ||
            !TEST_CHECK(mc_player_play_uri(independent.first, path.c_str()) == MC_OK) ||
            !await(context, event, [&] { return state(independent.first) == MC_PLAYER_PLAYING; },
                "independent restart with stalled peer")) {
            return false;
        }

        if (!TEST_CHECK(mc_player_destroy(&independent.first) == MC_OK) ||
            !TEST_CHECK(state(stalled) == MC_PLAYER_BUFFERING)) {
            return false;
        }
        return TEST_CHECK(mc_player_stop(stalled) == MC_OK);
    }

    bool checkInterruptedOpen(api::Context& context, test_host_event* event,
        mc_player* player, const std::string& path, const std::string& http)
    {
        /* Gate on a request whose response body the server never sends. */
        auto openBlocked = [&](const std::string& route) {
            const auto url = http + route;
            return TEST_CHECK(mc_player_play_uri(player, url.c_str()) == MC_OK) &&
                TEST_CHECK(waitForRequest(route)) &&
                TEST_CHECK(state(player) == MC_PLAYER_BUFFERING) &&
                TEST_CHECK(mc_player_seek(player, 0.1) == MC_ERROR_BUSY);
        };

        if (!openBlocked("/blocked-stop.wav")) {
            return false;
        }
        if (!TEST_CHECK(mc_player_stop(player) == MC_OK) ||
            !TEST_CHECK(context.Dispatch() == MC_OK) ||
            !TEST_CHECK(state(player) == MC_PLAYER_STOPPED) ||
            !openBlocked("/blocked-replace.wav")) {
            return false;
        }

        /* Reuse the same handle while the old decoder is still waiting for data. */
        return TEST_CHECK(mc_player_play_uri(player, path.c_str()) == MC_OK) &&
            await(context, event, [&] { return state(player) == MC_PLAYER_PLAYING; }, "replacement playing") &&
            await(context, event, [&] { return state(player) == MC_PLAYER_FINISHED; }, "replacement EOF");
    }

    /* control, independent lifetime, EOF, failure, and context-owned teardown
    all use the same production URI player rather than a mock transport. */
    bool check(const std::string& path, const std::string& http) {
        const std::unique_ptr<test_host_event, decltype(&test_host_event_destroy)> event(
            test_host_event_create(), test_host_event_destroy);
        if (!TEST_CHECK(bool(event))) {
            return false;
        }
        Observer observer;
        Players players;
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLUGINS;
        struct HttpWaits {
            bool retrying = false;
            unsigned reads = 0;
        } waits;
        options.flags |= MC_CONTEXT_ENABLE_LOGGING;
        options.log_user_data = &waits;
        options.log = [](void* data, mc_log_level, mc_string_view tag, mc_string_view text) {
            if (std::string_view(tag.data, tag.length) == "HttpDataStream") {
                auto& observed = *static_cast<HttpWaits*>(data);
                const std::string_view message(text.data, text.length);
                if (message == "waiting to retry HTTP transfer") {
                    observed.retrying = true;
                }
                if (message == "read waiting for HTTP data") {
                    ++observed.reads;
                }
            }
        };
        options.wakeup = test_host_event_signal;
        options.wakeup_user_data = event.get();
        api::Context context(options);
        if (!checkObserverReplacement(context)) {
            return false;
        }
        if (!TEST_CHECK(mc_player_create(context.Get(), &players.first) == MC_OK) ||
            !TEST_CHECK(context.Services() == MC_SERVICE_PLUGINS && !context.GetLibrary()) ||
            !TEST_CHECK(noLibrary())) {
            return false;
        }
        observer.slot = &players.first;
        mc_subscription* registration = nullptr;
        const auto status = mc_player_register_listener(players.first, Observer::Changed, &observer, &registration);
        api::Listener listener(registration);
        if (!TEST_CHECK(status == MC_OK)) {
            return false;
        }

        const bool workerControls = CallFromTestWorker(context.Get(), [&] {
            mc_player* player = nullptr;
            return mc_player_create(context.Get(), &player) == MC_OK &&
                mc_player_stop(player) == MC_OK && mc_player_destroy(&player) == MC_OK && !player;
        });
        if (!TEST_CHECK(workerControls) ||
            !TEST_CHECK(mc_player_create(context.Get(), &players.first) == MC_ERROR_INVALID_ARGUMENT) ||
            !TEST_CHECK(mc_player_play_uri(players.first, nullptr) == MC_ERROR_INVALID_ARGUMENT) ||
            !TEST_CHECK(mc_player_play_uri(players.first, "file:///x%00y") == MC_ERROR_INVALID_ARGUMENT) ||
            !TEST_CHECK(mc_player_play_uri(players.first, "musikcore:private") == MC_ERROR_UNSUPPORTED) ||
            !TEST_CHECK(mc_player_set_volume(players.first, std::numeric_limits<double>::quiet_NaN()) == MC_ERROR_INVALID_ARGUMENT) ||
            !TEST_CHECK(mc_player_seek(players.first, -1) == MC_ERROR_INVALID_ARGUMENT) ||
            !TEST_CHECK(mc_player_seek(players.first, 0) == MC_ERROR_NOT_FOUND)) {
            return false;
        }

        /* opening owns its URI bytes before returning, even during buffering. */
        std::string temporary = path;
        if (!TEST_CHECK(mc_player_play_uri(players.first, temporary.c_str()) == MC_OK)) {
            return false;
        }
        temporary.assign(temporary.size(), 'x');
        if (!await(context, event.get(), [&] {
                return state(players.first) == MC_PLAYER_PLAYING;
            },
                "first playing") ||
            !TEST_CHECK(observer.valid && observer.calls > 0) || !TEST_CHECK(mc_player_set_volume(players.first, 0.25) == MC_OK) || !TEST_CHECK(mc_player_pause(players.first) == MC_OK) || !TEST_CHECK(state(players.first) == MC_PLAYER_PAUSED)) {
            return false;
        }

        /* closing another live player cannot wait on this paused player's worker. */
        if (!TEST_CHECK(mc_player_create(context.Get(), &players.second) == MC_OK) ||
            !TEST_CHECK(mc_player_play_uri(players.second, path.c_str()) == MC_OK) ||
            !await(context, event.get(), [&] {
                return state(players.second) == MC_PLAYER_PLAYING;
            },
                "second playing")) {
            return false;
        }
        if (!TEST_CHECK(mc_player_destroy(&players.second) == MC_OK) ||
            !TEST_CHECK(state(players.first) == MC_PLAYER_PAUSED)) {
            return false;
        }

        /* a standalone seek resumes the selected track, including when the
        output is paused. verify EOF to catch a worker left waiting for Resume. */
        if (!TEST_CHECK(mc_player_seek(players.first, 0.1) == MC_OK) ||
            !await(context, event.get(), [&] {
                return state(players.first) == MC_PLAYER_FINISHED;
            },
                "seek EOF")) {
            return false;
        }
        auto snapshot = mc_player_snapshot MC_PLAYER_SNAPSHOT_DEFAULT;
        if (!TEST_CHECK(mc_player_get_snapshot(players.first, &snapshot) == MC_OK && snapshot.volume == 0.25) ||
            !TEST_CHECK(mc_player_seek(players.first, 0) == MC_ERROR_NOT_FOUND) ||
            !TEST_CHECK(state(players.first) == MC_PLAYER_FINISHED)) {
            return false;
        }

        /* file URI decoding and asynchronous failures must reach the same host loop. */
        const auto encoded = fileUri(path);
        if (!TEST_CHECK(mc_player_play_uri(players.first, encoded.c_str()) == MC_OK) ||
            !await(context, event.get(), [&] {
                return state(players.first) == MC_PLAYER_FINISHED;
            },
                "file URI EOF")) {
            return false;
        }
        const std::string missing = path + ".missing";
        if (!TEST_CHECK(mc_player_play_uri(players.first, missing.c_str()) == MC_OK) ||
            !await(context, event.get(), [&] {
                return state(players.first) == MC_PLAYER_FAILED;
            },
                "missing source failure")) {
            return false;
        }

        /* cancellation before publication must never lose an interrupt or leave
        a queued callback targeting a destroyed URI player. */
        for (unsigned cycle = 0; cycle < 12; ++cycle) {
            if (!TEST_CHECK(mc_player_create(context.Get(), &players.second) == MC_OK) ||
                !TEST_CHECK(mc_player_play_uri(players.second, path.c_str()) == MC_OK) ||
                !TEST_CHECK(mc_player_destroy(&players.second) == MC_OK)) {
                return false;
            }
        }
        if (!http.empty()) {
            if (!checkHttpSettings(context, event.get(), http) ||
                !checkOverlappingDownloads(context, event.get(), players.first, http) ||
                !checkIndependentBlockedSession(context, event.get(), players.first, path, http) ||
                !checkInterruptedOpen(context, event.get(), players.first, path, http)) {
                return false;
            }

            /* Exercise teardown after the server has rejected an open with 429. */
            const auto retry = http + "/retry.wav";
            if (!TEST_CHECK(mc_player_create(context.Get(), &players.second) == MC_OK) ||
                !TEST_CHECK(mc_player_play_uri(players.second, retry.c_str()) == MC_OK) ||
                !await(context, event.get(), [&] { return waits.retrying; }, "HTTP retry backoff"))
            {
                return false;
            }

            if (!TEST_CHECK(mc_player_destroy(&players.second) == MC_OK)) {
                return false;
            }

            const auto url = http + "/tone.wav";
            if (!TEST_CHECK(mc_player_play_uri(players.first, url.c_str()) == MC_OK) ||
                !await(context, event.get(), [&] {
                    return state(players.first) == MC_PLAYER_FINISHED;
                },
                    "HTTP EOF")) {
                return false;
            }
            /* a broken chunked response must fail and leave the next open free
            to download a complete copy at the same URL. */
            const auto truncated = http + "/truncated.wav";
            const char* interruptedUri = truncated.c_str();
            if (!TEST_CHECK(mc_player_play_uri(players.first, interruptedUri) == MC_OK) ||
                !await(context, event.get(), [&] { return state(players.first) == MC_PLAYER_FAILED; },
                    "truncated HTTP transfer") ||
                !TEST_CHECK(mc_player_play_uri(players.first, interruptedUri) == MC_OK) ||
                !await(context, event.get(), [&] { return state(players.first) == MC_PLAYER_FINISHED; },
                    "retry truncated transfer"))
            {
                return false;
            }

            /* a completed empty source is EOF, not an endless buffering wait. */
            const auto empty = http + "/empty.wav";
            if (!TEST_CHECK(mc_player_play_uri(players.first, empty.c_str()) == MC_OK) ||
                !await(context, event.get(), [&] { return state(players.first) == MC_PLAYER_FAILED; }, "empty HTTP failure"))
            {
                return false;
            }

            /* a response stays open after exceeding the default precache size.
            playback must start from readiness, without waiting for HTTP EOF. */
            const auto live = http + "/live.wav";
            if (!TEST_CHECK(mc_player_play_uri(players.first, live.c_str()) == MC_OK) ||
                !await(context, event.get(), [&] { return state(players.first) == MC_PLAYER_PLAYING; },
                    "live HTTP readiness"))
            {
                return false;
            }

            /* the server holds the tail after 12 seconds. seeking beyond it
            must not prevent a later seek into audio already on disk. wait
            for the worker to reach the same boundary again after replay. */
            const auto seekUntilBlocked = [&](double seconds, const char* phase) {
                const auto previous = waits.reads;
                return TEST_CHECK(mc_player_seek(players.first, seconds) == MC_OK) &&
                    await(context, event.get(), [&] { return waits.reads > previous; }, phase);
            };
            if (!seekUntilBlocked(14.0, "seek past HTTP prefix") ||
                !seekUntilBlocked(2.0, "replay buffered HTTP audio") ||
                /* a read from the previous seek can still be queued for delivery.
                wait for playback to advance beyond the new seek position. */
                !await(context, event.get(), [&] {
                    return mc_player_get_snapshot(players.first, &snapshot) == MC_OK &&
                        snapshot.state == MC_PLAYER_PLAYING && snapshot.position > 3 && snapshot.position <= 12;
                }, "playback progress after seeking back") ||
                !TEST_CHECK(mc_player_stop(players.first) == MC_OK))
            {
                return false;
            }
            const auto blocked = http + "/blocked.wav";
            if (!TEST_CHECK(mc_player_play_uri(players.first, blocked.c_str()) == MC_OK)) {
                return false;
            }
            /* the parent signals only after the blocked request reaches its
            loopback server; closing must interrupt the decoder's blocked read. */
            if (!TEST_CHECK(waitForRequest("/blocked.wav"))) {
                return false;
            }
            if (!TEST_CHECK(mc_player_destroy(&players.first) == MC_OK) ||
                !TEST_CHECK(mc_player_create(context.Get(), &players.first) == MC_OK)) {
                return false;
            }
        }

        /* the C++ wrapper transfers exactly one owner using public headers only. */
        {
            api::Player first(context);
            api::Player moved(std::move(first));
            if (!TEST_CHECK(!first.Get() && moved.Get())) {
                return false;
            }
            first = std::move(moved);
            if (!TEST_CHECK(first.Get() && !moved.Get())) {
                return false;
            }
        }
        /* shutting down the context also interrupts live child work, not just
        idle handles. the HTTP parent acknowledges the second blocked request. */
        const auto closingUri = http.empty() ? path : http + "/blocked-context.wav";
        mc_subscription* closingRegistration = nullptr;
        const auto closingStatus = mc_player_register_listener(players.first, Observer::Changed, &observer, &closingRegistration);
        api::Listener closingListener(closingRegistration);
        if (!TEST_CHECK(closingStatus == MC_OK) ||
            !TEST_CHECK(mc_player_play_uri(players.first, closingUri.c_str()) == MC_OK)) {
            return false;
        }
        if (!http.empty()) {
            if (!TEST_CHECK(waitForRequest("/blocked-context.wav"))) {
                return false;
            }
        }
        else if (!await(context, event.get(), [&] {
                     return state(players.first) == MC_PLAYER_PLAYING;
                 },
                     "shutdown playing")) {
            return false;
        }
        const auto calls = observer.calls;
        if (!TEST_CHECK(context.Shutdown() == MC_OK) || !TEST_CHECK(context.Dispatch() == MC_OK) ||
            !TEST_CHECK(observer.calls == calls) || !TEST_CHECK(mc_player_stop(players.first) == MC_ERROR_NOT_FOUND) ||
            !TEST_CHECK(noLibrary()) || !TEST_CHECK(context.Close() == MC_OK) ||
            !TEST_CHECK(mc_player_destroy(&players.first) == MC_OK)) {
            return false;
        }
        return true;
    }
}

/* argv comes from an isolated fixture with no library, user media, or devices. */
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        return 1;
    }

    const auto path = std::filesystem::path(argv[1]).u8string();
    const auto http = std::filesystem::path(argc > 2 ? argv[2] : L"").u8string();
    return check(std::string(path.begin(), path.end()), std::string(http.begin(), http.end())) ? 0 : 1;
}
#else
int main(int argc, char** argv) {
    return argc >= 2 && check(argv[1], argc > 2 ? argv[2] : "") ? 0 : 1;
}
#endif
