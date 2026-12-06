#include "context-internal.h"
#include "../common/error.h"

using namespace musik::core::ffi::dispatch;

mc_result MC_CALL mc_player_create(mc_context* context, mc_player** out_player) {
    if (!context || !out_player || *out_player) {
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
            if (!(context->services & MC_SERVICE_PLUGINS)) {
                return MC_ERROR_UNSUPPORTED;
            }
            runtime = context->runtime.get();
        }
        return runtime ? runtime->CreatePlayer(out_player) : MC_ERROR_UNSUPPORTED;
    });
}

mc_result musik::core::ffi::create_media_stream(mc_context* context, mc_string_view uri,
    mc_media_open_flags flags, mc_media_stream** output, mc_error** error)
{
    ContextRuntime* runtime;
    {
        std::lock_guard<std::mutex> lock(context->mutex);
        if (!is_dispatcher(*context)) {
            return MC_ERROR_WRONG_THREAD;
        }
        if (context->stopping) {
            return MC_ERROR_BUSY;
        }
        if (!(context->services & MC_SERVICE_PLUGINS)) {
            return MC_ERROR_UNSUPPORTED;
        }
        runtime = context->runtime.get();
    }
    return runtime ? runtime->CreateMediaStream(uri, flags, output, error) : MC_ERROR_UNSUPPORTED;
}

namespace {
    template<class Operation>
    mc_result withPlaybackContext(const mc_context& context, Operation operation) {
        return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
            std::unique_lock lock(context.mutex);
            if (context.stopping) return MC_ERROR_BUSY;
            /* configuration can bind a controller-only context here on its first call. */
            if (is_dispatcher(context)) return operation(lock);
            lock.unlock();
            return run_sync(context.WeakRef(), [&]() -> mc_result {
                std::unique_lock ownerLock(context.mutex);
                return context.stopping ? MC_ERROR_BUSY : operation(ownerLock);
            });
        });
    }
}

mc_result MC_CALL mc_context_configure_playback_destination(
    mc_context* context, mc_playback_destination destination, const mc_library* server_library)
{
    using musik::core::LibraryService;
    if (!context || (destination != MC_PLAYBACK_DESTINATION_LOCAL && destination != MC_PLAYBACK_DESTINATION_REMOTE) ||
        (server_library && (destination != MC_PLAYBACK_DESTINATION_REMOTE ||
            server_library->instance->Kind() != LibraryService::Type::Remote || !server_library->instance->Service())))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return withPlaybackContext(*context, [&](auto& lock) -> mc_result {
        const auto library = server_library ? server_library->instance : context->library.view;
        auto* runtime = context->runtime.get();
        if (!runtime) {
            if (destination == MC_PLAYBACK_DESTINATION_LOCAL || !library || library->Kind() != LibraryService::Type::Remote) {
                return MC_ERROR_UNSUPPORTED;
            }
            /* a controller-only application needs a dispatcher for network events,
            but does not need a local audio device, plugins or library database. */
            auto controller = musik::core::ffi::make_context_runtime();
            if (!controller) {
                return MC_ERROR_UNSUPPORTED;
            }
            context->dispatch.owner = std::this_thread::get_id();
            lock.unlock();
            controller->Start(*context, {}, MC_SERVICE_NONE, 0, nullptr, nullptr);
            /* caller-owned browsing remains on the context. only capture its current
            server for playback, so attaching another library can never be undone
            by a late notification from the previous server. */
            lock.lock();
            context->runtime = std::move(controller);
            runtime = context->runtime.get();
        }
        lock.unlock();
        return runtime->ConfigurePlaybackDestination(destination, library);
    });
}

mc_result MC_CALL mc_context_get_playback(const mc_context* context, mc_playback** out_playback) {
    if (!context || !out_playback || *out_playback) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return withPlaybackContext(*context, [&](auto& lock) {
        auto* runtime = context->runtime.get();
        lock.unlock();
        return runtime ? runtime->OpenPlayback(out_playback) : MC_ERROR_UNSUPPORTED;
    });
}
