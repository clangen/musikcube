/* the standalone ABI fixture has no audio runtime and cannot open a player. */
#include <musikcore/audio/UriPlayer.h>

namespace musik { namespace core { namespace audio {
    mc_result UriPlayer::Close() {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result UriPlayer::Play(mc_string_view view) {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result UriPlayer::Control(PlayerCommand command, double value) {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result UriPlayer::Snapshot(mc_player_snapshot& result) const {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result UriPlayer::SetCallback(mc_player_changed_fn callback, void* data) {
        return MC_ERROR_UNSUPPORTED;
    }
} } }
