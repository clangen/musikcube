#include "context-internal.h"
#include "../common/error.h"

std::shared_ptr<const musik::core::library::Library> musik::core::ffi::context_library(const mc_context& context) {
    std::lock_guard<std::mutex> lock(context.mutex);
    return context.library.view;
}

namespace {
    auto observePlaylists(mc_context& context, const musik::core::library::Library::Shared& library) {
        decltype(context.playlists.changes) changes;
        if (library && library->Kind() == musik::core::LibraryService::Type::Local && library->Service()) {
            /* explicit writers have no host queue. forward their changes to each
            selecting dispatcher. shutdown closes its tasks before freeing context. */
            auto dispatcher = std::weak_ptr(context.mainDispatcher);
            auto source = std::weak_ptr(library->Service());
            changes = library->Service()->LibraryChanged.Subscribe([dispatcher, source, &context](int type, int64_t id) {
                if (auto owner = dispatcher.lock()) {
                    owner->Post([source, &context, type, id] {
                        if (auto service = source.lock()) {
                            musik::core::ffi::publish_playlist_message(context, service.get(), type, id);
                        }
                    });
                }
            });
        }
        return changes;
    }

    mc_result update_library(mc_context& context, std::shared_ptr<const musik::core::library::Library> library,
        musik::core::ffi::LibraryStatus status, bool managed, bool selectionChanged)
    {
        std::stop_source previousSelection(std::nostopstate);
        bool wake = false;
        decltype(context.playlists.changes) changes;
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            if (context.mainDispatcher->IsStopping()) {
                return MC_ERROR_BUSY;
            }
            if (!managed && (context.services & MC_SERVICE_LIBRARY)) {
                return MC_ERROR_UNSUPPORTED;
            }
            if (!managed && context.library.view == library) {
                return MC_OK;
            }

            if (context.library.view != library) {
                const auto& current = context.library.view;
                if (!current || !library || current->Service() != library->Service()) {
                    changes = observePlaylists(context, library);
                    std::swap(context.playlists.changes, changes);
                }
                previousSelection = std::exchange(context.library.selectionChangedStop, std::stop_source{});
            }
            /* Release the previous identity after dropping the context lock. */
            context.library.view.swap(library);
            context.library.status = std::move(status);
            if (selectionChanged) {
                context.playlists.deliverBatch = false;
                context.playlists.events.clear();
            }
            if (auto listeners = context.library.subscribers.Capture()) {
                auto& events = context.library.events;
                if (!events.empty() && events.back().first == listeners) {
                    events.back().second.payload.selection_changed |= selectionChanged;
                }
                else {
                    mc_library_event event {
                        .struct_size = sizeof(mc_library_event),
                        .type = MC_LIBRARY_CHANGED,
                        .payload = {
                            .selection_changed = selectionChanged,
                        },
                    };
                    events.emplace_back(std::move(listeners), event);
                }
                wake = true;
            }
        }
        previousSelection.request_stop();
        if (wake) {
            context.mainDispatcher->Wake();
        }
        return MC_OK;
    }

}

mc_result musik::core::ffi::set_context_library(mc_context& context,
    std::shared_ptr<const musik::core::library::Library> library, LibraryStatus status)
{
    if (context.services & MC_SERVICE_LIBRARY) {
        return context.CallOnContextThread([&](ContextRuntime& runtime) {
            return library ? runtime.SelectLibrary(library) : MC_ERROR_UNSUPPORTED;
        });
    }
    return update_library(context, std::move(library), std::move(status), false, true);
}

mc_result musik::core::ffi::publish_library_selection(mc_context& context,
    std::shared_ptr<const musik::core::library::Library> library, LibraryStatus status, bool selectionChanged)
{
    return update_library(context, std::move(library), std::move(status), true, selectionChanged);
}

mc_result MC_CALL mc_context_reconnect_remote_library(mc_context* context) {
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([&](auto& runtime) {
        return runtime.ReconnectRemote();
    });
}

mc_result MC_CALL mc_context_select_library(mc_context* context, mc_library_kind kind) {
    if (!context || (kind != MC_LIBRARY_LOCAL && kind != MC_LIBRARY_REMOTE)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return context->CallOnContextThread([&](auto& runtime) {
        return runtime.SelectLibrary(kind);
    });
}

mc_result MC_CALL mc_context_read_library_status(const mc_context* context, mc_library_status_fn read, void* userData) {
    if (!context || !read) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return musik::core::ffi::exception_barrier(nullptr, [&] {
        musik::core::ffi::LibraryStatus status;
        {
            std::lock_guard<std::mutex> lock(context->mutex);
            status = context->library.status;
        }
        const mc_library_status snapshot {
            .kind = status.kind,
            .state = status.state,
            .error = status.error,
            .configured = status.configured,
            .endpoint = status.endpoint.c_str(),
            .server_version = status.serverVersion.c_str(),
        };
        read(userData, &snapshot);
        return MC_OK;
    });
}

namespace musik { namespace core { namespace ffi {

    const TrackQueryLimits &context_track_query_limits(const mc_context &context) {
        return context.track_query_limits;
    }
} } }

mc_result MC_CALL mc_library_register_listener(
    mc_context* context, mc_library_changed_fn callback, void* data, mc_subscription** out)
{
    if (!context || !callback || !out || *out) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->mainDispatcher->Call([&] {
        return register_listener(context->library.subscribers, callback, data, out);
    });
}
