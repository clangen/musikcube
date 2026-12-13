#include <musikcore/api-impl/sdk/playback-handles.h>

/* the standalone ABI fixture has no playback engine to open. */
mc_playback::~mc_playback() = default;

mc_result mc_playback::Subscribe(mc_playback_changed_fn, void*, std::vector<mc_playback_event_type>, mc_subscription**) {
    return MC_ERROR_UNSUPPORTED;
}

mc_result MC_CALL mc_play_queue_register_listener(mc_playback* playback, mc_play_queue_changed_fn callback, void*,
    mc_subscription** out) {
    return !playback || !callback || !out || *out ? MC_ERROR_INVALID_ARGUMENT : MC_ERROR_UNSUPPORTED;
}
