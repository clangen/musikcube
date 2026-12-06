#include "context-internal.h"
#include "../common/primitives.h"

void musik::core::ffi::publish_indexer_event(mc_context& context, mc_indexer_event event, int updates) {
    {
        std::lock_guard<std::mutex> lock(context.mutex);
        if (context.mainDispatcher->IsStopping() || !context.indexer.callback) {
            return;
        }
        if (event == MC_INDEXER_PROGRESS && !context.indexer.events.empty() &&
            context.indexer.events.back().first == event)
        {
            context.indexer.events.back().second = updates;
        }
        else {
            context.indexer.events.emplace_back(event, updates);
        }
    }

    context.mainDispatcher->Queue()->Wake();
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

mc_result MC_CALL mc_indexer_add_path(mc_context* context, mc_string_view path) {
    if (!context || !musik::core::ffi::valid_text(path, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([&](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.AddIndexerPath(std::string(path.data, path.length));
    });
}

mc_result MC_CALL mc_indexer_remove_path(mc_context* context, mc_string_view path) {
    if (!context || !musik::core::ffi::valid_text(path, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([&](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.RemoveIndexerPath(std::string(path.data, path.length));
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

mc_result MC_CALL mc_indexer_set_callback(mc_context* context, mc_indexer_event_fn callback, void* userData) {
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!(context->services & MC_SERVICE_INDEXER)) {
        return MC_ERROR_UNSUPPORTED;
    }
    return context->mainDispatcher->Call([&] {
        std::lock_guard lock(context->mutex);
        context->indexer.deliverBatch = false;
        context->indexer.callback = callback;
        context->indexer.userData = userData;
        context->indexer.events.clear();
        return MC_OK;
    });
}
