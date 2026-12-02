#pragma once

#include <app/util/SettingKeys.h>
#include <musikcore/context.hpp>
#include <musikcore/log.hpp>
#include <musikcore/settings.hpp>

namespace musik { namespace cube {
    inline void RestorePlaybackDestination(core::api::Context& context, const core::api::Settings& settings) {
        const bool controlServer = context.GetLibraryStatus().kind == MC_LIBRARY_REMOTE &&
            settings.GetBool(prefs::keys::ControlPlaybackOnServer);
        const auto destination = controlServer ? MC_PLAYBACK_DESTINATION_REMOTE : MC_PLAYBACK_DESTINATION_LOCAL;
        if (context.ConfigurePlaybackDestination(destination) != MC_OK) {
            core::api::WriteLog(MC_LOG_WARNING, "musikcube", "could not restore playback destination for selected library.");
        }
    }
} }
