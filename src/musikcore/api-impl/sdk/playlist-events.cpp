#include "context-internal.h"
#include <musikcore/support/Messages.h>

#include <optional>
#include <tuple>

namespace {
    std::optional<mc_playlist_event_type> playlistChange(int type) {
        using namespace musik::core;
        switch (type) {
            case message::PlaylistModified:
                return MC_PLAYLIST_CONTENTS_CHANGED;
            case message::PlaylistCreated:
                return MC_PLAYLIST_CREATED;
            case message::PlaylistRenamed:
                return MC_PLAYLIST_RENAMED;
            case message::PlaylistDeleted:
                return MC_PLAYLIST_DELETED;
            default:
                return {};
        }
    }

    mc_playlist_event playlistEvent(mc_playlist_event_type type, int64_t id) {
        return {
            .struct_size = sizeof(mc_playlist_event),
            .type = type,
            .payload = {
                .playlist_id = id,
            },
        };
    }
}

decltype(mc_context::playlists.changes) musik::core::ffi::observe_playlists(
    mc_context& context, const library::Library::Shared& library)
{
    if (!library || !(library->Capabilities() & MC_LIBRARY_CAPABILITY_PLAYLIST_EVENTS)) {
        return {};
    }

    /* capture listeners on the writer or socket thread. a session may
    reconnect to another database before the dispatcher handles the change. */
    auto dispatcher = std::weak_ptr(context.mainDispatcher);
    auto source = std::weak_ptr(library);
    return library->Service()->LibraryChanged.Subscribe(
        [dispatcher, source, subscribers = context.playlists.subscribers, &context](int type, int64_t id) {
            const auto change = playlistChange(type);
            auto owner = dispatcher.lock();
            if (!change || !owner) {
                return;
            }
            if (auto listeners = subscribers->Capture()) {
                owner->Notify([source, &context, event = *change, id, listeners] {
                    if (auto playlistLibrary = source.lock()) {
                        publish_playlist_event(context, playlistLibrary.get(), event, id, listeners);
                    }
                });
            }
        });
}

void musik::core::ffi::publish_playlist_event(mc_context& context, const library::Library* source,
    mc_playlist_event_type event, int64_t playlistId, mc_context::PlaylistState::Subscribers::Delivery listeners)
{
    {
        std::lock_guard<std::mutex> lock(context.mutex);
        const auto& selected = context.libraryState.library;
        if (context.mainDispatcher->IsStopping() || !listeners || selected.get() != source ||
            (!source && context.libraryState.status.kind != MC_LIBRARY_LOCAL) ||
            (source && !source->Matches(source->Service().get())))
        {
            return;
        }
        context.playlists.events.emplace_back(std::move(listeners), playlistEvent(event, playlistId));
    }
    context.mainDispatcher->Wake();
}

mc_result MC_CALL mc_playlist_register_listener(
    mc_context* context, const mc_library* library, mc_playlist_changed_fn callback,
    void* data, mc_subscription** out)
{
    using namespace musik::core;
    if (!context || !callback || !out || *out) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!library) {
        return context->mainDispatcher->Call([&] {
            return register_listener(*context->playlists.subscribers, callback, data, out);
        });
    }
    const auto& playlistLibrary = library->instance;
    if (!ffi::ContextRuntime::Accepts(*context->mainDispatcher, *playlistLibrary)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!(playlistLibrary->Capabilities() & MC_LIBRARY_CAPABILITY_PLAYLIST_EVENTS)) {
        return MC_ERROR_UNSUPPORTED;
    }

    return context->mainDispatcher->Call([&] {
        return make_subscription(out, [&] {
            /* capture a weak delivery so unregistering also invalidates queued
            events. the dispatcher never borrows the host's context pointer. */
            api::Subscriptions<const mc_playlist_event*> listeners;
            auto listener = listeners.Subscribe([callback, data](const mc_playlist_event* event) {
                ffi::exception_barrier(nullptr, [&] {
                    callback(data, event);
                    return MC_OK;
                });
            }, std::this_thread::get_id());
            auto dispatcher = std::weak_ptr(context->mainDispatcher);
            auto changes = playlistLibrary->Service()->LibraryChanged.Subscribe(
                [dispatcher, source = std::weak_ptr(playlistLibrary), deliver = listeners.Capture()](int type, int64_t id) {
                    const auto change = playlistChange(type);
                    auto owner = dispatcher.lock();
                    if (change && owner) {
                        owner->Notify([dispatcher, source, deliver, event = playlistEvent(*change, id)] {
                            const auto playlistLibrary = source.lock();
                            if (auto target = dispatcher.lock(); target && !target->IsStopping() && playlistLibrary &&
                                playlistLibrary->Matches(playlistLibrary->Service().get()))
                            {
                                deliver(&event);
                            }
                        });
                    }
                });
            return std::make_tuple(playlistLibrary, std::move(listener), std::move(changes));
        });
    });
}
