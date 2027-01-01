#pragma once

#include "LibrarySettings.h"
#include "SettingKeys.h"
#include "ServerSettings.h"
#include <musikcore/log.hpp>
#include <musikcore/plugins.hpp>
#include <musikcore/settings.hpp>

#if defined(MUSIKCUBE_HAS_DAEMON) || defined(__APPLE__)
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <spawn.h>
#include <system_error>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace musik { namespace cube { namespace daemon {
    inline constexpr bool available = true;

    inline mc_result Run(const core::api::Settings& settings, const std::string& runtime, const char* action) {
        constexpr char executableName[] = "musikcubed";
        auto program = settings.GetString(appprefs::keys::DaemonExecutablePath);
        bool searchPath = false;
        if (program.empty()) {
            const auto sibling = std::filesystem::path(runtime) / executableName;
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
            core::api::WriteLog(MC_LOG_ERROR, "musikcube",
                "could not launch " + program + ": " + std::error_code(error, std::generic_category()).message());
            return MC_ERROR_IO;
        }

        /* `--start` waits for daemon readiness and `--stop` waits for shutdown.
        wait for the launcher before connecting or restarting the application listeners. */
        int status;
        pid_t waited;
        do {
            waited = waitpid(child, &status, 0);
        } while (waited == -1 && errno == EINTR);

        return waited == child && WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS
            ? MC_OK : MC_ERROR_IO;
    }
} } }
#else
namespace musik { namespace cube { namespace daemon {
    inline constexpr bool available = false;

    inline mc_result Run(const core::api::Settings&, const std::string&, const char*) {
        return MC_ERROR_UNSUPPORTED;
    }
} } }
#endif

namespace musik { namespace cube { namespace daemon {
    inline constexpr auto modeKey = appprefs::keys::RemoteLibraryConnectLocal;
    inline constexpr auto sessionKey = appprefs::keys::SaveSessionOnExit;
    using serverprefs::PluginGuid;
    using serverprefs::MetadataEnabled;
    using serverprefs::AudioEnabled;

    inline SavedRemoteLibrary Connection(core::api::Context& context) {
        SavedRemoteLibrary server;
        server.host = "127.0.0.1";
        server.controlPlayback = true;
        if (const auto settings = core::api::ReadPluginSettings(context, PluginGuid)) {
            for (const auto& field : *settings) {
                if (field.key == serverprefs::UseIpv6 && std::get<bool>(field.value)) {
                    server.host = "localhost";
                }
                else if (field.key == serverprefs::Password) {
                    server.password = std::get<std::string>(field.value);
                }
                else if (field.key == serverprefs::MetadataPort) {
                    server.websocketPort = std::get<int32_t>(field.value);
                }
                else if (field.key == serverprefs::AudioPort) {
                    server.httpPort = std::get<int32_t>(field.value);
                }
            }
        }
        return server;
    }

    inline bool Enabled(const core::api::Settings& settings) {
        return available && settings.GetBool(modeKey);
    }

    template<typename Operation>
    auto WithoutLocalSession(core::api::Settings& settings, Operation operation) {
        if (!Enabled(settings) || !settings.GetBool(sessionKey, true)) {
            return operation();
        }

        /* the core reads this setting when a context opens or closes. temporarily
        disable it so the app cannot load or overwrite the daemon's saved queue.
        restore it afterward so the user's preference still applies to the daemon
        and to future app sessions. */
        settings.SetBool(sessionKey, false);
        auto result = [&] {
            try {
                return operation();
            }
            catch (...) {
                settings.SetBool(sessionKey, true);
                throw;
            }
        }();
        settings.SetBool(sessionKey, true);
        return result;
    }

    inline mc_result StopServer(core::api::Context& context) {
        const auto settings = core::api::ReadPluginSettings(context, PluginGuid);
        if (!settings) {
            return MC_ERROR_NOT_FOUND;
        }

        std::vector<mc_setting_entry> stopped;
        std::vector<mc_setting_entry> configured;
        bool metadataEnabled = false;
        for (const auto& field : *settings) {
            if ((field.key == MetadataEnabled || field.key == AudioEnabled) &&
                std::get<bool>(field.value))
            {
                stopped.push_back(core::api::Setting(field.key.c_str(), false));
                configured.push_back(core::api::Setting(field.key.c_str(), true));
                metadataEnabled = metadataEnabled || field.key == MetadataEnabled;
            }
        }

        const auto disabled = core::api::WritePluginSettings(context, PluginGuid, stopped);
        if (disabled != MC_OK) {
            return disabled;
        }
        /* applying the disabled settings waits for both app listeners to stop.
        write the original settings back for the daemon without applying them
        again in the app, which would reopen the ports. */
        const auto applied = core::api::ApplyPluginSettings(context, PluginGuid);
        const auto restored = core::api::WritePluginSettings(context, PluginGuid, configured);
        if (restored != MC_OK) {
            return restored;
        }
        if (applied != MC_OK) {
            return applied;
        }
        return metadataEnabled ? MC_OK : MC_ERROR_UNSUPPORTED;
    }

    inline bool ServerNeedsPorts(core::api::Context& context) {
        const auto settings = core::api::ReadPluginSettings(context, PluginGuid);
        if (settings) {
            for (const auto& field : *settings) {
                if ((field.key == MetadataEnabled || field.key == AudioEnabled) &&
                    std::get<bool>(field.value))
                {
                    return true;
                }
            }
        }
        return false;
    }

    inline mc_result Start(core::api::Context& context, core::api::Settings& settings, const std::string& runtime) {
        const bool wasDaemon = Enabled(settings);
        if (!available) {
            return MC_ERROR_UNSUPPORTED;
        }
        const auto stopped = StopServer(context);
        if (stopped != MC_OK) {
            if (!wasDaemon) {
                core::api::ApplyPluginSettings(context, PluginGuid);
            }
            return stopped;
        }
        if (!wasDaemon) {
            settings.SetBool(modeKey, true);
        }
        /* the daemon reads the shared settings file during startup. */
        const auto saved = wasDaemon ? MC_OK : settings.Save();
        const auto started = saved == MC_OK ? Run(settings, runtime, "--start") : saved;
        if (started != MC_OK) {
            /* undo a new handoff. keep an existing daemon selection available
            for retry if its daemon could not start this time. */
            if (!wasDaemon) {
                settings.SetBool(modeKey, false);
                settings.Save();
                core::api::ApplyPluginSettings(context, PluginGuid);
            }
            return started;
        }
        return MC_OK;
    }

    inline mc_result Stop(core::api::Context& context, core::api::Settings& settings, const std::string& runtime) {
        /* leave the daemon running if this app does not need its ports. */
        if (ServerNeedsPorts(context) && Run(settings, runtime, "--stop") != MC_OK) {
            return MC_ERROR_IO;
        }
        settings.SetBool(modeKey, false);
        return MC_OK;
    }
} } }
