#include "LibraryMode.h"
#include "PlaybackDestination.h"
#include "SettingKeys.h"

#include <app/util/Locale.h>
#include <cursespp/App.h>
#include <cursespp/DialogOverlay.h>
#include <musikcore/common/InternalSettingKeys.h>
#include <musikcore/common/ServerSettings.h>
#include <musikcore/paths.hpp>
#include <musikcore/playback.hpp>
#include <musikcore/plugins.hpp>

namespace api = musik::core::api;
using musik::cube::LibraryMode;

#ifdef MUSIKCUBE_HAS_DAEMON
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <spawn.h>
#include <system_error>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace {
    constexpr bool hasDaemon = true;

    mc_result runDaemon(const api::Settings& settings, const char* action) {
        constexpr char executableName[] = "musikcubed";
        auto program = settings.GetString(musik::cube::prefs::keys::DaemonExecutablePath);
        bool searchPath = false;
        if (program.empty()) {
            const auto sibling = std::filesystem::path(api::ReadPath(MC_PATH_APPLICATION)) / executableName;
            std::error_code error;
            if (std::filesystem::is_regular_file(sibling, error) && access(sibling.c_str(), X_OK) == 0) {
                program = sibling.string();
            }
            else {
                program = executableName;
                searchPath = true;
            }
        }

        char* const argv[] { const_cast<char*>(program.c_str()), const_cast<char*>(action), nullptr };
        posix_spawn_file_actions_t actions;
        if (posix_spawn_file_actions_init(&actions) != 0) {
            return MC_ERROR_IO;
        }
        int error = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        if (error == 0) {
            error = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        }
        pid_t child;
        if (error == 0) {
            error = searchPath
                ? posix_spawnp(&child, program.c_str(), &actions, nullptr, argv, environ)
                : posix_spawn(&child, program.c_str(), &actions, nullptr, argv, environ);
        }
        posix_spawn_file_actions_destroy(&actions);
        if (error != 0) {
            api::WriteLog(MC_LOG_ERROR, "musikcube",
                "could not launch " + program + ": " + std::error_code(error, std::generic_category()).message());
            return MC_ERROR_IO;
        }

        /* `--start` waits for daemon readiness and `--stop` waits for shutdown.
        wait for the launcher before connecting or restarting the TUI listeners. */
        int status;
        pid_t waited;
        do {
            waited = waitpid(child, &status, 0);
        } while (waited == -1 && errno == EINTR);

        return waited == child && WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS
            ? MC_OK : MC_ERROR_IO;
    }
}
#else
namespace {
    constexpr bool hasDaemon = false;

    mc_result runDaemon(const api::Settings&, const char*) {
        return MC_ERROR_UNSUPPORTED;
    }
}
#endif

namespace {
    namespace serverprefs = musik::core::serverprefs;

    bool usesDaemon(const api::Settings& settings) {
        return hasDaemon && settings.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL);
    }

    template<typename Operation>
    auto withLocalSessionSaveDisabled(api::Settings& settings, Operation operation) {
        if (!usesDaemon(settings) || !settings.GetBool(MC_SETTING_KEY_SAVE_SESSION_ON_EXIT, true)) {
            return operation();
        }

        /* the core reads this setting when a context opens or closes. temporarily
        disable it so the TUI cannot load or overwrite the daemon's saved queue.
        restore it afterward so the user's preference still applies to the daemon
        and to future TUI sessions. */
        settings.SetBool(MC_SETTING_KEY_SAVE_SESSION_ON_EXIT, false);
        auto result = [&] {
            try {
                return operation();
            }
            catch (...) {
                settings.SetBool(MC_SETTING_KEY_SAVE_SESSION_ON_EXIT, true);
                throw;
            }
        }();
        settings.SetBool(MC_SETTING_KEY_SAVE_SESSION_ON_EXIT, true);
        return result;
    }

    mc_result stopTuiServer(api::Context& context) {
        const auto settings = api::ReadPluginSettings(context, serverprefs::PluginGuid);
        if (!settings) {
            return MC_ERROR_NOT_FOUND;
        }

        std::vector<mc_setting_entry> stopped;
        std::vector<mc_setting_entry> configured;
        bool metadataEnabled = false;
        for (const auto& field : *settings) {
            if ((field.key == serverprefs::MetadataEnabled || field.key == serverprefs::AudioEnabled) &&
                std::get<bool>(field.value))
            {
                stopped.push_back(api::Setting(field.key.c_str(), false));
                configured.push_back(api::Setting(field.key.c_str(), true));
                metadataEnabled = metadataEnabled || field.key == serverprefs::MetadataEnabled;
            }
        }

        const auto disabled = api::WritePluginSettings(context, serverprefs::PluginGuid, stopped);
        if (disabled != MC_OK) {
            return disabled;
        }
        /* applying the disabled settings waits for both TUI listeners to stop.
        write the original settings back for the daemon without applying them
        again in the TUI, which would reopen the ports. */
        const auto applied = api::ApplyPluginSettings(context, serverprefs::PluginGuid);
        const auto restored = api::WritePluginSettings(context, serverprefs::PluginGuid, configured);
        if (restored != MC_OK) {
            return restored;
        }
        if (applied != MC_OK) {
            return applied;
        }
        return metadataEnabled ? MC_OK : MC_ERROR_UNSUPPORTED;
    }

    mc_result selectDaemonLibrary(api::Context& context, api::Settings& settings) {
        constexpr auto libraryTypeKey = "LibraryType";
        constexpr int storedLocalLibraryType = 1; /* value stored in settings.json */
        const auto savedType = settings.GetInt(libraryTypeKey, storedLocalLibraryType);
        /* `SelectLibrary()` also updates the stored library type. the daemon uses
        the remote backend, but the stored type still controls the fallback. */
        const auto selected = context.SelectLibrary(MC_LIBRARY_REMOTE);
        settings.SetInt(libraryTypeKey, savedType);
        return selected == MC_OK ? context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) : selected;
    }

    bool serverNeedsPorts(api::Context& context) {
        const auto settings = api::ReadPluginSettings(context, serverprefs::PluginGuid);
        if (settings) {
            for (const auto& field : *settings) {
                if ((field.key == serverprefs::MetadataEnabled || field.key == serverprefs::AudioEnabled) &&
                    std::get<bool>(field.value))
                {
                    return true;
                }
            }
        }
        return false;
    }
}

std::span<const LibraryMode> musik::cube::AvailableLibraryModes() {
    static constexpr LibraryMode standardModes[] { LibraryMode::Local, LibraryMode::Remote };
    static constexpr LibraryMode daemonModes[] { LibraryMode::Local, LibraryMode::LocalViaDaemon, LibraryMode::Remote };
    return hasDaemon ? std::span<const LibraryMode>(daemonModes) : std::span<const LibraryMode>(standardModes);
}

LibraryMode musik::cube::GetLibraryMode(api::Context& context, const api::Settings& settings) {
    if (usesDaemon(settings)) {
        return LibraryMode::LocalViaDaemon;
    }
    return context.GetLibraryStatus().kind == MC_LIBRARY_LOCAL ? LibraryMode::Local : LibraryMode::Remote;
}

const char* musik::cube::LibraryModeLabel(LibraryMode mode) {
    switch (mode) {
        case LibraryMode::Local:
            return "settings_library_type_local";
        case LibraryMode::Remote:
            return "settings_library_type_remote";
        case LibraryMode::LocalViaDaemon:
            return "settings_library_type_local_via_daemon";
    }
    return "settings_library_type_local";
}

std::unique_ptr<api::Context> musik::cube::CreateLibraryContext(
    const mc_context_options& options, api::Settings& settings)
{
    /* the core also reads the localhost override, so clear it before opening
    a context on a build that cannot start the daemon. */
    if (!hasDaemon && settings.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL)) {
        settings.SetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL, false);
        settings.Save();
    }
    return withLocalSessionSaveDisabled(settings, [&] {
        return std::make_unique<api::Context>(options);
    });
}

mc_result musik::cube::CloseLibraryContext(api::Context& context, api::Settings& settings) {
    return withLocalSessionSaveDisabled(settings, [&] {
        return context.Close();
    });
}

mc_result musik::cube::ApplySavedLibraryMode(api::Context& context, api::Settings& settings) {
    if (GetLibraryMode(context, settings) == LibraryMode::LocalViaDaemon) {
        const auto stopped = stopTuiServer(context);
        const auto started = stopped == MC_OK ? runDaemon(settings, "--start") : stopped;
        const auto status = context.GetLibraryStatus();
        /* core startup can try the remote endpoint before the daemon is ready. */
        if (started == MC_OK && (status.kind != MC_LIBRARY_REMOTE || status.state != MC_LIBRARY_CONNECTED)) {
            context.ReconnectRemoteLibrary();
        }
        const auto selected = selectDaemonLibrary(context, settings);
        return started != MC_OK ? started : selected;
    }
    RestorePlaybackDestination(context, settings);
    return MC_OK;
}

mc_result musik::cube::SelectLibraryMode(api::Context& context, api::Settings& settings, LibraryMode mode) {
    const bool wasDaemon = GetLibraryMode(context, settings) == LibraryMode::LocalViaDaemon;
    if (mode == LibraryMode::LocalViaDaemon) {
        if (!hasDaemon) {
            return MC_ERROR_UNSUPPORTED;
        }
        if (!wasDaemon) {
            const auto stopped = stopTuiServer(context);
            if (stopped != MC_OK) {
                api::ApplyPluginSettings(context, serverprefs::PluginGuid);
                return stopped;
            }
        }
        if (!wasDaemon) {
            settings.SetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL, true);
        }
        /* the daemon reads the shared settings file during startup. */
        const auto saved = settings.Save();
        const auto started = saved == MC_OK ? runDaemon(settings, "--start") : saved;
        if (started != MC_OK) {
            /* undo a new handoff. keep an existing daemon selection available
            for retry if its daemon could not start this time. */
            if (!wasDaemon) {
                settings.SetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL, false);
                settings.Save();
                api::ApplyPluginSettings(context, serverprefs::PluginGuid);
            }
            return started;
        }
        if (!wasDaemon || context.GetLibraryStatus().state != MC_LIBRARY_CONNECTED) {
            context.ReconnectRemoteLibrary();
        }
        if (context.GetPlayback().Status().destination == MC_PLAYBACK_DESTINATION_LOCAL) {
            context.GetPlayback().Control(MC_PLAYBACK_STOP);
        }
        return selectDaemonLibrary(context, settings);
    }

    if (wasDaemon) {
        /* only stop the daemon if the TUI will reopen its configured ports. */
        if (serverNeedsPorts(context) && runDaemon(settings, "--stop") != MC_OK) {
            return MC_ERROR_IO;
        }
        settings.SetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL, false);
        context.ReconnectRemoteLibrary();
    }
    const auto selected = context.SelectLibrary(mode == LibraryMode::Local ? MC_LIBRARY_LOCAL : MC_LIBRARY_REMOTE);
    if (selected == MC_OK) {
        RestorePlaybackDestination(context, settings);
    }
    if (wasDaemon) {
        settings.Save();
        const auto applied = api::ApplyPluginSettings(context, serverprefs::PluginGuid);
        return selected == MC_OK ? applied : selected;
    }
    return selected;
}

void musik::cube::ShowLocalDaemonInformation() {
    auto dialog = std::make_shared<cursespp::DialogOverlay>();
    dialog->SetTitle(_TSTR("settings_library_type_local_via_daemon"))
        .SetMessage(_TSTR("settings_library_local_daemon_information"))
        .AddButton("KEY_ENTER", "ENTER", _TSTR("button_ok"), [](std::string) {});
    cursespp::App::Overlays().Push(dialog);
}

void musik::cube::ShowLibraryModeError() {
    auto dialog = std::make_shared<cursespp::DialogOverlay>();
    dialog->SetTitle(_TSTR("default_overlay_title"))
        .SetMessage(_TSTR("settings_library_mode_error"))
        .AddButton("KEY_ENTER", "ENTER", _TSTR("button_ok"), [](std::string) {});
    cursespp::App::Overlays().Push(dialog);
}
