#include "LibraryMode.h"
#include "LibraryConnections.h"
#include "../../../shared/LocalDaemon.h"

#include <app/util/Locale.h>
#include <cursespp/App.h>
#include <cursespp/DialogOverlay.h>
#include <musikcore/paths.hpp>
#include <musikcore/playback.hpp>
#include <musikcore/plugins.hpp>

namespace api = musik::core::api;
using musik::cube::LibraryMode;

namespace {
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
}

bool musik::cube::DaemonAvailable() {
    return daemon::available;
}

LibraryMode musik::cube::GetLibraryMode(const LibraryConnections& connections, const api::Settings& settings) {
    if (daemon::Enabled(settings)) {
        return LibraryMode::LocalViaDaemon;
    }
    return connections.Active() == LocalLibrary ? LibraryMode::Local : LibraryMode::Remote;
}

std::unique_ptr<api::Context> musik::cube::CreateLibraryContext(
    const mc_context_options& options, api::Settings& settings)
{
    /* the core also reads the localhost override, so clear it before opening
    a context on a build that cannot start the daemon. */
    if (!daemon::available && settings.GetBool(daemon::modeKey)) {
        settings.SetBool(daemon::modeKey, false);
        settings.Save();
    }
    return daemon::WithoutLocalSession(settings, [&] {
        return std::make_unique<api::Context>(options);
    });
}

mc_result musik::cube::CloseLibraryContext(api::Context& context, api::Settings& settings) {
    return daemon::WithoutLocalSession(settings, [&] {
        return context.Close();
    });
}

mc_result musik::cube::RestoreDaemonMode(api::Context& context, api::Settings& settings) {
    if (!daemon::Enabled(settings)) {
        return MC_OK;
    }
    const auto started = daemon::Start(context, settings, api::ReadPath(MC_PATH_APPLICATION));
    const auto selected = selectDaemonLibrary(context, settings);
    return started != MC_OK ? started : selected;
}

mc_result musik::cube::EnterDaemonMode(api::Context& context, api::Settings& settings) {
    const bool wasDaemon = daemon::Enabled(settings);
    const auto started = daemon::Start(context, settings, api::ReadPath(MC_PATH_APPLICATION));
    if (started != MC_OK) {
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

mc_result musik::cube::LeaveDaemonMode(api::Context& context, api::Settings& settings) {
    const auto stopped = daemon::Stop(context, settings, api::ReadPath(MC_PATH_APPLICATION));
    if (stopped != MC_OK) {
        return stopped;
    }
    const auto selected = context.SelectLibrary(MC_LIBRARY_LOCAL);
    const auto result = selected == MC_OK
        ? context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL)
        : selected;
    const auto saved = settings.Save();
    const auto applied = api::ApplyPluginSettings(context, daemon::PluginGuid);
    if (result != MC_OK) {
        return result;
    }
    return saved == MC_OK ? applied : saved;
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
