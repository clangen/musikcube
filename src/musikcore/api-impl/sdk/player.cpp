#include "player-handle.h"
#include <musikcore/runtime/Dispatcher.h>
#include "../common/primitives.h"
#include <cmath>

using musik::core::ffi::PlayerCommand;

template<typename Operation>
static mc_result withSession(const mc_player& player, Operation operation) {
#ifdef MUSIKCORE_ABI_TEST_WITHOUT_PLAYBACK
    /* the ABI-only runtime validates arguments but cannot create a session. */
    return MC_ERROR_UNSUPPORTED;
#else
    const auto mainDispatcher = player.mainDispatcher.lock();
    if (!mainDispatcher || !player.session->IsActive()) {
        return MC_ERROR_NOT_FOUND;
    }
    return mainDispatcher->Call([&] { return operation(*player.session); });
#endif
}

mc_result MC_CALL mc_player_play_uri(mc_player* player, const char* uri) {
    if (!player || !musik::core::ffi::valid_text(uri, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return withSession(*player, [&](auto& session) {
        return session.Play(uri);
    });
}

/* validate shared handle state before the transport sees a command. */
static mc_result control(mc_player* player, PlayerCommand command, double value = 0) {
    if (!player) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return withSession(*player, [&](auto& session) {
        return session.Control(command, value);
    });
}
mc_result MC_CALL mc_player_pause(mc_player* player) {
    return control(player, PlayerCommand::Pause);
}
mc_result MC_CALL mc_player_resume(mc_player* player) {
    return control(player, PlayerCommand::Resume);
}
mc_result MC_CALL mc_player_stop(mc_player* player) {
    return control(player, PlayerCommand::Stop);
}
mc_result MC_CALL mc_player_seek(mc_player* player, double seconds) {
    if (!std::isfinite(seconds) || seconds < 0) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return control(player, PlayerCommand::Seek, seconds);
}
mc_result MC_CALL mc_player_set_volume(mc_player* player, double volume) {
    if (!std::isfinite(volume) || volume < 0 || volume > 1) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return control(player, PlayerCommand::Volume, volume);
}
mc_result MC_CALL mc_player_get_snapshot(const mc_player* player, mc_player_snapshot* snapshot) {
    if (!player || !snapshot || snapshot->struct_size < sizeof(*snapshot)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return withSession(*player, [&](auto& session) {
        mc_player_snapshot result = MC_PLAYER_SNAPSHOT_DEFAULT;
        const auto status = session.Snapshot(result);
        if (status == MC_OK) {
            result.struct_size = snapshot->struct_size;
            *snapshot = result;
        }
        return status;
    });
}
mc_result MC_CALL mc_player_destroy(mc_player** player) {
    if (!player || !*player) {
        return MC_OK;
    }
    const auto status = withSession(**player, [](auto& session) { return session.Close(); });
    if (status != MC_OK && status != MC_ERROR_NOT_FOUND) {
        return status;
    }
    delete *player;
    *player = nullptr;
    return MC_OK;
}

mc_result MC_CALL mc_player_register_listener(mc_player* player, mc_player_changed_fn callback, void* data, mc_subscription** out) {
    if (!player || !callback || !out || *out) return MC_ERROR_INVALID_ARGUMENT;
    return withSession(*player, [&](auto& session) { return session.Subscribe(callback, data, out); });
}
