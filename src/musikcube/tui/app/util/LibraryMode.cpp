#include "LibraryMode.h"
#include "LibraryConnections.h"
#include <shared/LocalDaemon.h>

#include <app/util/Locale.h>
#include <cursespp/App.h>
#include <cursespp/DialogOverlay.h>
#include <musikcore/paths.hpp>
#include <musikcore/playback.hpp>
#include <musikcore/plugins.hpp>

namespace api = musik::core::api;
using musik::cube::LibraryMode;

bool musik::cube::DaemonAvailable() {
    return daemon::available;
}

LibraryMode musik::cube::GetLibraryMode(const LibraryConnections& connections, const api::Settings& settings) {
    if (daemon::Enabled(settings)) {
        return LibraryMode::LocalViaDaemon;
    }
    return connections.IsLocal(connections.Active()) ? LibraryMode::Local : LibraryMode::Remote;
}

std::unique_ptr<api::Context> musik::cube::CreateLibraryContext(
    const mc_context_options& options, api::Settings& settings)
{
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
    return daemon::Start(context, settings, api::ReadPath(MC_PATH_APPLICATION));
}

mc_result musik::cube::EnterDaemonMode(api::Context& context, api::Settings& settings) {
    const auto started = daemon::Start(context, settings, api::ReadPath(MC_PATH_APPLICATION));
    if (started != MC_OK) {
        return started;
    }
    if (context.GetPlayback().Status().destination == MC_PLAYBACK_DESTINATION_LOCAL) {
        context.GetPlayback().Control(MC_PLAYBACK_STOP);
    }
    return MC_OK;
}

mc_result musik::cube::LeaveDaemonMode(api::Context& context, api::Settings& settings) {
    const auto stopped = daemon::Stop(context, settings, api::ReadPath(MC_PATH_APPLICATION));
    if (stopped != MC_OK) {
        return stopped;
    }
    mc_result result;
    try {
        context.SetLibrary(context.GetDefaultLocalLibrary());
        result = context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL);
    }
    catch (const api::Error& error) {
        result = error.Result();
    }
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
