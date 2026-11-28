#pragma once

#include <musikcore/replay_gain.h>
#include <optional>

namespace musik { namespace core { namespace library { namespace query {
    inline std::optional<mc_replay_gain_values> StoredReplayGain(const mc_replay_gain_values& gain) {
        if (!gain.track_gain.present && !gain.track_peak.present && !gain.album_gain.present && !gain.album_peak.present) {
            return std::nullopt;
        }
        return gain;
    }
} } } }
