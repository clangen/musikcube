#include "context-internal.h"

void musik::core::ffi::publish_playlist_event(mc_context& context, mc_playlist_event event, int64_t playlistId) {
    {
        std::lock_guard<std::mutex> lock(context.mutex);
        if (context.mainDispatcher->IsStopping() || !context.playlists.callback || context.library.status.kind != MC_LIBRARY_LOCAL) {
            return;
        }
        context.playlists.events.emplace_back(event, playlistId);
    }
    context.mainDispatcher->Queue()->Wake();
}

mc_result MC_CALL mc_context_set_playlist_changed_callback(
    mc_context* context, mc_playlist_changed_fn callback, void* data)
{
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->mainDispatcher->Call([&] {
        std::lock_guard<std::mutex> lock(context->mutex);
        context->playlists.deliverBatch = false;
        context->playlists.events.clear();
        context->playlists.callback = callback;
        context->playlists.userData = callback ? data : nullptr;
        return MC_OK;
    });
}
