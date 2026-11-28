#include <musikcore/api-impl/sdk/playback-handles.h>

/* the standalone ABI fixture has no playback engine to open. */
mc_playback::~mc_playback() = default;

mc_result mc_playback::SetQueueChangedCallback(mc_play_queue_changed_fn callback, void* data) {
    return MC_ERROR_UNSUPPORTED;
}

mc_result mc_playback::SetChangedCallback(
    mc_playback_changed_fn callback, void* data, std::vector<mc_playback_event> filter) {
    return MC_ERROR_UNSUPPORTED;
}
