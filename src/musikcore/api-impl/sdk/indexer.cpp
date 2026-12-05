#include "context-internal.h"
#include "../common/error.h"
#include "../common/primitives.h"

using namespace musik::core::ffi::dispatch;

uint64_t musik::core::ffi::change_indexer_source(mc_context& context) {
    std::lock_guard lock(context.mutex);
    ++context.indexer.generation;
    context.indexer.events.clear();
    return ++context.indexer.source;
}

void musik::core::ffi::publish_indexer_event(mc_context& context, uint64_t source, mc_indexer_event event, int updates) {
    bool wake = false;
    {
        std::lock_guard<std::mutex> lock(context.mutex);
        if (context.stopping || !context.indexer.callback || context.indexer.source != source) {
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
        wake = select_wakeup(context);
    }
    if (wake) {
        signal_host(context);
    }
}

namespace {
    template<typename Operation>
    mc_result with_indexer(const mc_context* context, Operation operation) {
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
            return runtime ? operation(*runtime) : MC_ERROR_UNSUPPORTED;
        });
    }
}

mc_result MC_CALL mc_indexer_get_state(const mc_context* context, mc_indexer_state* state) {
    if (!state) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return with_indexer(context, [&](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.IndexerState(state);
    });
}

mc_result MC_CALL mc_indexer_read_paths(const mc_context* context, mc_indexer_paths_fn read, void* userData) {
    if (!read) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return with_indexer(context, [&](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.IndexerPaths(read, userData);
    });
}

mc_result MC_CALL mc_indexer_add_path(mc_context* context, mc_string_view path) {
    if (!musik::core::ffi::valid_text(path, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return with_indexer(context, [&](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.AddIndexerPath(std::string(path.data, path.length));
    });
}

mc_result MC_CALL mc_indexer_remove_path(mc_context* context, mc_string_view path) {
    if (!musik::core::ffi::valid_text(path, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return with_indexer(context, [&](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.RemoveIndexerPath(std::string(path.data, path.length));
    });
}

mc_result MC_CALL mc_indexer_schedule(mc_context* context, mc_indexer_scan scan) {
    if (scan > MC_INDEXER_REBUILD) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return with_indexer(context, [&](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.ScheduleIndexer(scan);
    });
}

mc_result MC_CALL mc_indexer_cancel(mc_context* context) {
    return with_indexer(context, [](musik::core::ffi::ContextRuntime& runtime) {
        return runtime.CancelIndexer();
    });
}

mc_result MC_CALL mc_indexer_set_callback(mc_context* context, mc_indexer_event_fn callback, void* userData) {
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard<std::mutex> lock(context->mutex);
    if (!(context->services & MC_SERVICE_INDEXER)) {
        return MC_ERROR_UNSUPPORTED;
    }
    if (!is_dispatcher(*context)) {
        return MC_ERROR_WRONG_THREAD;
    }
    if (context->stopping && callback) {
        return MC_ERROR_BUSY;
    }

    context->indexer.callback = callback;
    context->indexer.userData = userData;
    ++context->indexer.generation;
    context->indexer.events.clear();
    return MC_OK;
}
