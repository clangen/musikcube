#pragma once

#include <musikcore/playback.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/support/Settings.h>

namespace musik { namespace core { namespace audio {
    inline mc_playback_gain_settings ReadGainSettings(Settings& prefs) {
        const auto mode = prefs.GetInt(prefs::keys::ReplayGainMode, MC_REPLAY_GAIN_DISABLED);
        mc_replay_gain_mode replayGain = MC_REPLAY_GAIN_DISABLED;
        if (mode == MC_REPLAY_GAIN_ALBUM) {
            replayGain = MC_REPLAY_GAIN_ALBUM;
        }
        else if (mode != MC_REPLAY_GAIN_DISABLED) {
            replayGain = MC_REPLAY_GAIN_TRACK;
        }
        return { prefs.GetDouble(prefs::keys::PreampDecibels, 0.0), replayGain };
    }
}}}
