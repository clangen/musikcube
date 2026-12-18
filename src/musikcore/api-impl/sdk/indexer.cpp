#include "context-internal.h"
#include "../common/primitives.h"

void musik::core::ffi::publish_indexer_event(mc_context& context, mc_indexer_event_type event, int updates) {
    {
        std::lock_guard<std::mutex> lock(context.mutex);
        auto listeners = context.indexer.subscribers.Capture();
        if (context.mainDispatcher->IsStopping() || !listeners) {
            return;
        }
        if (event == MC_INDEXER_PROGRESS && !context.indexer.events.empty() &&
            context.indexer.events.back().first == listeners && context.indexer.events.back().second.type == event)
        {
            context.indexer.events.back().second.payload.updates = updates;
        }
        else {
            mc_indexer_event change {
                .struct_size = sizeof(mc_indexer_event),
                .type = event,
                .payload = {
                    .updates = updates,
                },
            };
            context.indexer.events.emplace_back(std::move(listeners), change);
        }
    }

    context.mainDispatcher->Wake();
}

mc_result MC_CALL mc_indexer_get_state(const mc_context* context, mc_indexer_state* state) {
    if (!context || !state) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([&](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.IndexerState(state);
    });
}

mc_result MC_CALL mc_indexer_read_paths(const mc_context* context, mc_indexer_paths_fn read, void* userData) {
    if (!context || !read) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([&](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.IndexerPaths(read, userData);
    });
}

mc_result MC_CALL mc_indexer_add_path(mc_context* context, const char* path) {
    if (!context || !musik::core::ffi::valid_text(path, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([&](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.AddIndexerPath(std::string(path));
    });
}

mc_result MC_CALL mc_indexer_remove_path(mc_context* context, const char* path) {
    if (!context || !musik::core::ffi::valid_text(path, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([&](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.RemoveIndexerPath(std::string(path));
    });
}

mc_result MC_CALL mc_indexer_schedule(mc_context* context, mc_indexer_scan scan) {
    if (!context || scan > MC_INDEXER_REBUILD) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([&](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.ScheduleIndexer(scan);
    });
}

mc_result MC_CALL mc_indexer_cancel(mc_context* context) {
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.CancelIndexer();
    });
}

mc_result MC_CALL mc_indexer_register_listener(
    mc_context* context, mc_indexer_event_fn callback, void* data, mc_subscription** out)
{
    if (!context || !callback || !out || *out) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!(context->services & MC_SERVICE_INDEXER)) {
        return MC_ERROR_UNSUPPORTED;
    }
    return context->mainDispatcher->Call([&] {
        return register_listener(context->indexer.subscribers, callback, data, out);
    });
}
