#include <musikcore/api-impl/library/ConfiguredLibraries.h>
#include "context-internal.h"
#include "../common/error.h"

using namespace musik::core::ffi::dispatch;

std::shared_ptr<const musik::core::library::Library> musik::core::ffi::context_library(const mc_context& context) {
    std::lock_guard<std::mutex> lock(context.mutex);
    return context.library.view;
}

namespace {
    mc_result update_library(mc_context& context, std::shared_ptr<const musik::core::library::Library> library,
        musik::core::ffi::LibraryStatus status, bool managed, bool selectionChanged)
    {
        bool wake = false;
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            if (context.stopping) {
                return MC_ERROR_BUSY;
            }
            if (!managed && (context.services & MC_SERVICE_LIBRARY)) {
                return MC_ERROR_UNSUPPORTED;
            }
            if (!managed && context.library.view == library) {
                return MC_OK;
            }

            /* Release the previous identity after dropping the context lock. */
            context.library.view.swap(library);
            context.library.status = std::move(status);
            if (selectionChanged) {
                ++context.playlists.generation;
                context.playlists.events.clear();
            }
            if (context.library.callback) {
                context.library.pending = true;
                context.library.selectionChanged |= selectionChanged;
                wake = select_wakeup(context);
            }
        }
        if (wake) {
            signal_host(context);
        }
        return MC_OK;
    }

}

mc_result musik::core::ffi::set_context_library(mc_context& context,
    std::shared_ptr<const musik::core::library::Library> library, LibraryStatus status)
{
    if (context.services & MC_SERVICE_LIBRARY) {
        ContextRuntime* runtime;
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            if (!is_dispatcher(context)) {
                return MC_ERROR_WRONG_THREAD;
            }
            if (context.stopping) {
                return MC_ERROR_BUSY;
            }
            runtime = context.runtime.get();
        }
        return runtime && library ? runtime->SelectLibrary(library) : MC_ERROR_UNSUPPORTED;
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
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        musik::core::ffi::ContextRuntime* runtime;
        {
            std::lock_guard<std::mutex> lock(context->mutex);
            if (!is_dispatcher(*context)) {
                return MC_ERROR_WRONG_THREAD;
            }
            if (context->stopping) {
                return MC_ERROR_BUSY;
            }
            runtime = context->runtime.get();
        }
        if (!runtime) {
            return MC_ERROR_UNSUPPORTED;
        }
        return runtime->ReconnectRemote();
    });
}

mc_result MC_CALL mc_context_select_library(mc_context* context, mc_library_kind kind) {
    if (!context || (kind != MC_LIBRARY_LOCAL && kind != MC_LIBRARY_REMOTE)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        musik::core::ffi::ContextRuntime* runtime;
        {
            std::lock_guard<std::mutex> lock(context->mutex);
            if (!is_dispatcher(*context)) {
                return MC_ERROR_WRONG_THREAD;
            }
            if (context->stopping) {
                return MC_ERROR_BUSY;
            }
            runtime = context->runtime.get();
        }
        return runtime ? runtime->SelectLibrary(kind) : MC_ERROR_UNSUPPORTED;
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
            status.kind, status.state, status.error, status.configured,
            { status.endpoint.data(), status.endpoint.size() },
            { status.serverVersion.data(), status.serverVersion.size() }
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

    std::lock_guard<std::mutex> lock(context->mutex);
    if (!is_dispatcher(*context)) {
        return MC_ERROR_WRONG_THREAD;
    }
    if (context->stopping && callback) {
        return MC_ERROR_BUSY;
    }
    ++context->library.generation;
    context->library.callback = callback;
    context->library.userData = userData;
    context->library.pending = false;
    context->library.selectionChanged = false;
    return MC_OK;
}

namespace musik { namespace core { namespace ffi {

    const TrackQueryLimits &context_track_query_limits(const mc_context &context) {
        return context.track_query_limits;
    }
} } }

mc_result musik::core::library::backend::GetConfiguredLibraries(mc_context* context, ConfiguredLibraries*& libraries) {
    libraries = nullptr;
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard lock(context->mutex);
    if (!is_dispatcher(*context)) {
        return MC_ERROR_WRONG_THREAD;
    }
    if (context->stopping) {
        return MC_ERROR_BUSY;
    }
    libraries = context->runtime ? context->runtime->ConfiguredLibraryInstances() : nullptr;
    return libraries ? MC_OK : MC_ERROR_UNSUPPORTED;
}
