#include "context-internal.h"
#include <musikcore/api-impl/common/error.h>
#include <musikcore/library/Indexer.h>
#include <algorithm>
#include <cstring>
#include <utf8.h>

namespace {
    bool validPath(const char* path) {
        return path && *path && utf8::is_valid(path, path + std::strlen(path));
    }

    template<class Operation>
    mc_result withIndexer(const mc_context* context, const mc_library* library, Operation operation) {
        if (!context || !library) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (!library->instance->BelongsTo(*context->mainDispatcher)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (context->mainDispatcher->IsStopping()) {
            return MC_ERROR_BUSY;
        }
        if (!(library->instance->Capabilities() & MC_LIBRARY_CAPABILITY_INDEX)) {
            return MC_ERROR_UNSUPPORTED;
        }
        return context->mainDispatcher->Call([&] {
            auto* indexer = library->instance->Service()->Indexer();
            return indexer ? operation(*indexer) : MC_ERROR_UNSUPPORTED;
        });
    }
}

mc_result MC_CALL mc_library_indexer_get_state(
    const mc_context* context, const mc_library* library, mc_indexer_state* state)
{
    if (!state) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return withIndexer(context, library, [&](musik::core::Indexer& indexer) {
        *state = static_cast<mc_indexer_state>(indexer.GetState());
        return MC_OK;
    });
}

mc_result MC_CALL mc_library_indexer_read_paths(
    const mc_context* context, const mc_library* library, mc_indexer_paths_fn read, void* data)
{
    if (!read) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return withIndexer(context, library, [&](musik::core::Indexer& indexer) {
        std::vector<std::string> paths;
        indexer.GetPaths(paths);
        std::vector<const char*> views;
        views.reserve(paths.size());
        for (const auto& path : paths) {
            views.push_back(path.c_str());
        }
        read(data, views.data(), views.size());
        return MC_OK;
    });
}

mc_result MC_CALL mc_library_indexer_add_path(
    mc_context* context, const mc_library* library, const char* path)
{
    if (!validPath(path)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return withIndexer(context, library, [&](musik::core::Indexer& indexer) {
        return indexer.AddPath(path);
    });
}

mc_result MC_CALL mc_library_indexer_remove_path(
    mc_context* context, const mc_library* library, const char* path)
{
    if (!validPath(path)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return withIndexer(context, library, [&](musik::core::Indexer& indexer) {
        return indexer.RemovePath(path);
    });
}

mc_result MC_CALL mc_library_indexer_set_paths(
    mc_context* context, const mc_library* library, const char* const* paths, size_t count)
{
    if ((count && !paths) || count > PTRDIFF_MAX / sizeof(*paths)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!validPath(paths[i])) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
    }
    return withIndexer(context, library, [&](musik::core::Indexer& indexer) {
        return indexer.SetPaths(paths, count);
    });
}

mc_result MC_CALL mc_library_indexer_schedule(
    mc_context* context, const mc_library* library, mc_indexer_scan scan,
    mc_library_completion_fn completion, void* data, mc_request_id* out)
{
    if (out) {
        *out = 0;
    }
    if ((scan != MC_INDEXER_SCAN_ALL && scan != MC_INDEXER_REBUILD) ||
        (completion == nullptr) != (out == nullptr) || (!completion && data))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return withIndexer(context, library, [&](musik::core::Indexer& indexer) {
        if (!completion) {
            return indexer.Schedule(scan);
        }
        return context->mainDispatcher->Write(
            [&](auto finish, std::stop_token) {
                return indexer.Schedule(scan, std::move(finish));
            },
            [completion, data](mc_result result) {
                const musik::core::ffi::CompletionError error(result, "Scan library");
                completion(result, error.Get(), data);
            },
            out);
    });
}

mc_result MC_CALL mc_library_indexer_cancel(mc_context* context, const mc_library* library) {
    return withIndexer(context, library, [&](musik::core::Indexer& indexer) {
        indexer.Cancel();
        return MC_OK;
    });
}

mc_result MC_CALL mc_library_indexer_register_listener(
    mc_context* context, const mc_library* library,
    mc_indexer_event_fn callback, void* data, mc_subscription** out)
{
    if (!callback || !out || *out) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return withIndexer(context, library, [&](musik::core::Indexer& indexer) {
        return make_subscription(out, [&] {
            mc_context::IndexerListeners listeners;
            auto listener = listeners.Subscribe([callback, data](const mc_indexer_event* event) {
                musik::core::ffi::exception_barrier(nullptr, [&] {
                    callback(data, event);
                    return MC_OK;
                });
            }, std::this_thread::get_id());
            auto events = indexer.Events.Subscribe([context, deliver = listeners.Capture()](const mc_indexer_event& event) {
                {
                    std::lock_guard lock(context->mutex);
                    if (context->mainDispatcher->IsStopping()) {
                        return;
                    }
                    auto& pending = context->indexerEvents;
                    if (event.type == MC_INDEXER_PROGRESS) {
                        /* other listeners can interleave. only the last event for
                        this subscription can belong to the current scan. */
                        const auto last = std::find_if(pending.rbegin(), pending.rend(), [&](const auto& entry) {
                            return entry.first == deliver;
                        });
                        if (last != pending.rend() && last->second.type == MC_INDEXER_PROGRESS) {
                            last->second = event;
                            return;
                        }
                    }
                    pending.emplace_back(deliver, event);
                }
                context->mainDispatcher->Wake();
            });
            return std::make_pair(std::move(listener), std::move(events));
        });
    });
}
