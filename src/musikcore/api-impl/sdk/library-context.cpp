#include "context-internal.h"
#include "../common/error.h"

std::shared_ptr<const musik::core::library::Library> musik::core::ffi::context_library(const mc_context& context) {
    std::lock_guard<std::mutex> lock(context.mutex);
    return context.library.view;
}

namespace {
    mc_result update_library(mc_context& context, std::shared_ptr<const musik::core::library::Library> library,
        musik::core::ffi::LibraryStatus status, bool managed, bool selectionChanged)
    {
        std::stop_source previousSelection(std::nostopstate);
        bool wake = false;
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
                previousSelection = std::exchange(context.library.selectionChangedStop, std::stop_source{});
            }
            /* Release the previous identity after dropping the context lock. */
            context.library.view.swap(library);
            context.library.status = std::move(status);
            if (selectionChanged) {
                context.playlists.deliverBatch = false;
                context.playlists.events.clear();
            }
            if (context.library.callback) {
                context.library.pending = true;
                context.library.selectionChanged |= selectionChanged;
                wake = true;
            }
        }
        previousSelection.request_stop();
        if (wake) {
            context.mainDispatcher->Queue()->Wake();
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

mc_result MC_CALL mc_context_set_library_changed_callback(
    mc_context* context, mc_library_changed_fn callback, void* userData)
{
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return context->mainDispatcher->Call([&] {
        std::lock_guard lock(context->mutex);
        context->library.deliverBatch = false;
        context->library.callback = callback;
        context->library.userData = userData;
        context->library.pending = false;
        context->library.selectionChanged = false;
        return MC_OK;
    });
}

namespace musik { namespace core { namespace ffi {

    const TrackQueryLimits &context_track_query_limits(const mc_context &context) {
        return context.track_query_limits;
    }
} } }
