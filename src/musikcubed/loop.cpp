/* runs the SDK and signal callbacks on libev and handles incoming playback and status requests. */
#include "loop.h"
#include "ipc.h"
#include "commands.h"

#include <cmath>
#include <csignal>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <unistd.h>
#include <ev++.h>
#include <shared/LibrarySettings.h>
#include <shared/SettingKeys.h>
#include <musikcore/musikcore.hpp>

namespace api = musik::core::api;

static const char* indexerName(mc_indexer_state state) {
    switch (state) {
        case MC_INDEXER_IDLE:
            return "idle";
        case MC_INDEXER_INDEXING:
            return "indexing";
        case MC_INDEXER_STOPPING:
            return "stopping";
        case MC_INDEXER_STOPPED:
            return "stopped";
    }
    return "unknown";
}

static const char* playbackName(mc_playback_transport_state state) {
    switch (state) {
        case MC_PLAYBACK_STOPPED:
            return "stopped";
        case MC_PLAYBACK_PREPARED:
            return "prepared";
        case MC_PLAYBACK_PAUSED:
            return "paused";
        case MC_PLAYBACK_PLAYING:
            return "playing";
    }
    return "unknown";
}

static std::string statusText(api::Context& context, const std::string& lockPath, int intervalSeconds) {
    std::ostringstream output;
    output << "\n  musikcubed is running with pid " << getpid() << "\n\n  lockfile: " << lockPath << '\n';
    auto playback = context.GetPlayback();
    mc_indexer_state state {};
    const auto result = mc_library_indexer_get_state(context.Get(), context.GetDefaultLocalLibrary().Get(), &state);
    output << "  indexer: " << (result == MC_OK ? indexerName(state) : "unavailable") << '\n';
    output << "  rescan interval: " << (intervalSeconds > 0 ? std::to_string(intervalSeconds) + " s" : "disabled")
           << '\n';
    try {
        const auto playbackState = playback.State();
        output << "  playback: " << (playbackState ? playbackName(playbackState->transport_state) : "unavailable") << '\n';
        if (playbackState) {
            output << "    volume: " << std::lround(playbackState->volume * 100) << "%"
                   << (playbackState->muted ? " (muted)" : "") << '\n';
        }
        if (const auto track = playback.CurrentTrackMetadata()) {
            output << "    current track:\n";
            for (const auto& [label, value] :
                { std::pair { "title", track->Title() }, { "artist", track->Artist() }, { "album", track->Album() } })
            {
                if (!value.empty()) {
                    output << "      " << label << ": " << value << '\n';
                }
            }
        }
    }
    catch (const api::Error& error) {
        output << "  playback status error: " << error.what() << '\n';
    }

    return output.str();
}

class DaemonLoop {
public:
    explicit DaemonLoop(const std::string& lockPath)
    : lockPath(lockPath) {
        this->musikcoreWakeup.set<DaemonLoop, &DaemonLoop::Dispatch>(this);
        this->interrupt.set<DaemonLoop, &DaemonLoop::Quit>(this);
        this->terminate.set<DaemonLoop, &DaemonLoop::Quit>(this);
        this->rescan.set<DaemonLoop, &DaemonLoop::Rescan>(this);
        this->musikcoreWakeup.start();
        this->interrupt.start(SIGINT);
        this->terminate.start(SIGTERM);
        this->rescan.start(SIGUSR1);
    }

    static void MC_CALL Wake(void* data) { static_cast<DaemonLoop*>(data)->musikcoreWakeup.send(); }

    int Run(api::Context& context, int intervalSeconds, const std::function<void()>& ready) {
        this->context = &context;
        try {
            if (musik::cube::LibrarySettings::Read().defaultLocal.scan_on_startup) {
                this->ScheduleScan("startup");
            }
        }
        catch (const api::Error& error) {
            api::WriteLog(MC_LOG_WARNING, "daemon", std::string("skipping startup scan: ") + error.what());
        }

        ipc::Listener ipcRequests(this->loop, [this](std::string_view request) {
            return this->HandleIpcCommand(request);
        });
        if (intervalSeconds > 0) {
            this->periodic.set<DaemonLoop, &DaemonLoop::PeriodicRescan>(this);
            this->periodic.start(intervalSeconds, intervalSeconds);
        }
        ready();
        this->musikcoreWakeup.send();
        this->loop.run();
        this->periodic.stop();
        this->context = nullptr;
        return this->status == MC_OK ? EXIT_SUCCESS : EXIT_FAILURE;
    }

private:
    void Dispatch(ev::async&, int) {
        this->status = this->context->Dispatch();
        if (this->status != MC_OK) {
            this->loop.break_loop(ev::ALL);
        }
    }

    void Quit(ev::sig&, int) { this->loop.break_loop(ev::ALL); }

    void Rescan(ev::sig&, int) { this->ScheduleScan("manual"); }

    void PeriodicRescan(ev::timer&, int) {
        const auto state = this->context->GetDefaultLocalLibrary().IndexerState(*this->context);
        if (state == MC_INDEXER_INDEXING || state == MC_INDEXER_STOPPING) {
            api::WriteLog(MC_LOG_INFO, "daemon", "indexer busy, skipping periodic scan");
            return;
        }
        this->ScheduleScan("periodic");
    }

    void ScheduleScan(const std::string& reason) {
        try {
            this->context->GetDefaultLocalLibrary().ScheduleScan(*this->context, MC_INDEXER_SCAN_ALL,
                [reason](mc_result result, std::string_view detail) {
                    if (result == MC_OK) {
                        api::WriteLog(MC_LOG_INFO, "daemon", reason + " scan finished");
                    }
                    else if (result != MC_ERROR_CANCELLED) {
                        api::WriteLog(MC_LOG_ERROR, "daemon", reason + " scan failed: " + std::string(detail));
                    }
                });
            api::WriteLog(MC_LOG_INFO, "daemon", "starting " + reason + " scan");
        }
        catch (const api::Error& error) {
            api::WriteLog(MC_LOG_ERROR, "daemon", "could not schedule " + reason + " scan: " + error.what());
        }
    }

    ipc::Reply HandleIpcCommand(std::string_view request) try {
        if (request == command::Status) {
            return {
                .success = true,
                .text = statusText(*this->context, this->lockPath,
                    this->periodic.is_active() ? static_cast<int>(this->periodic.repeat) : 0),
            };
        }
        const auto control = command::parsePlayback(request);
        if (!control) {
            return {
                .success = false,
                .text = "invalid playback command or argument\n",
            };
        }
        auto playback = this->context->GetPlayback();
        const auto* volume = std::get_if<command::Volume>(&*control);
        const auto result = volume
            ? playback.SetVolume(volume->fraction)
            : playback.Control(std::get<mc_playback_command>(*control));
        if (result != MC_OK) {
            return {
                .success = false,
                .text = std::string(api::Error(result).what()) + "\n",
            };
        }
        return {
            .success = true,
            .text = {},
        };
    }

    catch (const api::Error& error) {
        return {
            .success = false,
            .text = std::string(error.what()) + "\n",
        };
    }

    const std::string& lockPath;
    ev::default_loop loop;
    ev::async musikcoreWakeup { this->loop };
    ev::sig interrupt { this->loop };
    ev::sig terminate { this->loop };
    ev::timer periodic { this->loop };
    ev::sig rescan { this->loop };
    api::Context* context {};
    mc_result status { MC_OK };
};

static void MC_CALL logToConsole(void*, mc_log_level, mc_string_view tag, mc_string_view text) {
    std::cerr << api::AsStringView(tag) << ": " << api::AsStringView(text) << '\n';
}

int runDaemonLoop(const std::string& lockPath, bool foreground, const std::function<void()>& ready) {
    DaemonLoop loop(lockPath);
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.flags = MC_CONTEXT_ENABLE_LOGGING;
    options.wakeup = DaemonLoop::Wake;
    options.wakeup_user_data = &loop;
    options.log = foreground ? logToConsole : nullptr;
    api::Context context(options);

    const api::Settings prefs { MC_SETTINGS_APPLICATION };
    const int intervalSeconds = prefs.GetInt(musik::appprefs::keys::DaemonRescanIntervalSeconds, 0);
    const int result = loop.Run(context, intervalSeconds, ready);
    return context.Close() == MC_OK ? result : EXIT_FAILURE;
}
