#include "context-internal.h"
#include <musikcore/support/Messages.h>

void musik::core::ffi::publish_playlist_message(
    mc_context& context, const LibraryService* source, int type, int64_t playlistId)
{
    mc_playlist_event_type event;
    switch (type) {
        case message::PlaylistModified:
            event = MC_PLAYLIST_CONTENTS_CHANGED;
            break;
        case message::PlaylistCreated:
            event = MC_PLAYLIST_CREATED;
            break;
        case message::PlaylistRenamed:
            event = MC_PLAYLIST_RENAMED;
            break;
        case message::PlaylistDeleted:
            event = MC_PLAYLIST_DELETED;
            break;
        default:
            return;
    }
    publish_playlist_event(context, source, event, playlistId);
}

void musik::core::ffi::publish_playlist_event(mc_context& context, const LibraryService* source,
    mc_playlist_event_type event, int64_t playlistId)
{
    {
        std::lock_guard<std::mutex> lock(context.mutex);
        auto listeners = context.playlists.subscribers.Capture();
        const auto& selected = context.library.view;
        if (context.mainDispatcher->IsStopping() || !listeners || context.library.status.kind != MC_LIBRARY_LOCAL ||
            (selected ? selected->Service().get() : nullptr) != source)
        {
            return;
        }
        mc_playlist_event change {
            .struct_size = sizeof(mc_playlist_event),
            .type = event,
            .payload = {
                .playlist_id = playlistId,
            },
        };
        context.playlists.events.emplace_back(std::move(listeners), change);
    }
    context.mainDispatcher->Wake();
}

mc_result MC_CALL mc_playlist_register_listener(
    mc_context* context, mc_playlist_changed_fn callback, void* data, mc_subscription** out)
{
    if (!context || !callback || !out || *out) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->mainDispatcher->Call([&] {
        return register_listener(context->playlists.subscribers, callback, data, out);
    });
}
