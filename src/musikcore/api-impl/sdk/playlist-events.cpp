#include "context-internal.h"
#include "../common/error.h"

using namespace musik::core::ffi::dispatch;

void musik::core::ffi::publish_playlist_event(mc_context& context, mc_playlist_event event, int64_t playlistId) {
    bool wake = false;
    {
        std::lock_guard<std::mutex> lock(context.mutex);
        if (context.stopping || !context.playlists.callback || context.library.status.kind != MC_LIBRARY_LOCAL) {
            return;
        }
        context.playlists.events.emplace_back(event, playlistId);
        wake = select_wakeup(context);
    }
    if (wake) {
        signal_host(context);
    }
}

mc_result MC_CALL mc_context_set_playlist_changed_callback(
    mc_context* context, mc_playlist_changed_fn callback, void* data)
{
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&] {
        std::lock_guard<std::mutex> lock(context->mutex);
        if (!is_dispatcher(*context)) {
            return MC_ERROR_WRONG_THREAD;
        }
        if (context->stopping) {
            return MC_ERROR_BUSY;
        }
        ++context->playlists.generation;
        context->playlists.events.clear();
        context->playlists.callback = callback;
        context->playlists.userData = callback ? data : nullptr;
        return MC_OK;
    });
}
