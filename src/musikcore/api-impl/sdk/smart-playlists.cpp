#include "library-track-reads.h"
#include "managed-query-submit.h"
#include <musikcore/library/query/SmartPlaylistQuery.h>
#include <musikcore/library/query/TrackPredicateQuery.h>
#include <utf8.h>

namespace query = musik::core::library::query;

namespace {
    using namespace musik::core::ffi;
    using Command = query::SmartPlaylistQuery;
    using Operation = Command::Operation;
    using detail::RequestEffect;

    bool validOwner(const mc_playlist_owner& owner) {
        return (owner.ownership == MC_PLAYLIST_GLOBAL && owner.source_id == 0) ||
            (owner.ownership == MC_PLAYLIST_SOURCE && owner.source_id >= 0);
    }

    /* keep indexed strings in the query response. moving the shared pointer
    to the callback keeps the borrowed field names and values valid. */
    struct SchemaResponse {
        std::shared_ptr<Command> command;
        std::vector<mc_predicate_field> fields;
        std::vector<mc_predicate_test> tests;
        std::vector<mc_track_search_order> orders;
        mc_track_predicate_query_schema schema {};
    };

    struct DefinitionResponse {
        std::shared_ptr<Command> command;
        std::vector<mc_predicate_node> nodes;
        mc_track_predicate_query query = MC_TRACK_PREDICATE_QUERY_DEFAULT;
    };

    template<RequestEffect effect, typename Callback, typename Submit>
    mc_result submit(
        mc_context* context, const mc_library* library, Callback callback, mc_request_id* request, Submit start)
    {
        if (!request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *request = 0;
        if (!context || !callback || (effect == RequestEffect::Mutation && !library)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return exception_barrier(nullptr, [&]() -> mc_result {
            const LibraryRequestContext requestContext(context, library);
            if (!requestContext.library) {
                return MC_ERROR_NOT_FOUND;
            }
            return start(requestContext);
        });
    }

    bool supports(const LibraryRequestContext& requestContext, mc_library_capability feature) {
        return (requestContext.library->Capabilities() & feature) != 0;
    }

    /* only browsing queries inherit scope changes and cancellation. explicit
    global ownership means every source, even when the library is filtered. */
    LibraryRequestContext applyOwner(
        const LibraryRequestContext& requestContext, Command& command, const mc_playlist_owner* owner) {
        if (!owner) {
            return requestContext.WithSourceFilter();
        }
        if (owner->ownership == MC_PLAYLIST_SOURCE) {
            command.SetScope(query::LibraryQueryScope::ForSources({ owner->source_id }));
        }
        return requestContext;
    }

    mc_result openPredicateQuery(const LibraryRequestContext& requestContext, const mc_playlist_owner* owner,
        const mc_track_predicate_query* predicateQuery, mc_track_search_completion_fn callback, void* data,
        mc_request_id* request) {
        if (!predicateQuery || (owner && !validOwner(*owner))) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        query::SmartPlaylist playlist;
        const auto status = query::EncodePredicateQuery(*predicateQuery, playlist.definition);
        if (status != MC_OK) {
            return status;
        }
        if (!supports(requestContext, owner ? MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS : MC_LIBRARY_CAPABILITY_TRACK_PREDICATES)) {
            return MC_ERROR_UNSUPPORTED;
        }
        auto command = std::make_shared<Command>(requestContext.library->Service(), Operation::Select, std::move(playlist));
        const auto scoped = applyOwner(requestContext, *command, owner);
        auto collect = [instance = requestContext.library](Command& command, auto& result) {
            return detail::MakeOrderedResult(command, instance, result);
        };
        auto done = detail::libraryCompletion("Evaluate track predicate query", callback, data);
        return detail::readQuery<mc_track_list>(scoped, command, collect, done, request);
    }

    mc_result writePredicateQuery(const LibraryRequestContext& requestContext, query::SmartPlaylist playlist,
        const mc_playlist_create_options* options, const mc_track_predicate_query* predicateQuery,
        mc_playlist_write_completion_fn callback, void* data, mc_request_id* request) {
        if (!options || !options->name || !*options->name ||
            !validOwner({ .ownership = options->ownership, .source_id = options->source_id }))
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        playlist.name = options->name;
        if (!utf8::is_valid(playlist.name.begin(), playlist.name.end())) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (options->ownership == MC_PLAYLIST_SOURCE) {
            playlist.source = options->source_id;
        }
        if (!predicateQuery) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto status = query::EncodePredicateQuery(*predicateQuery, playlist.definition);
        if (status != MC_OK) {
            return status;
        }
        if (!supports(requestContext, MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS) || !supports(requestContext, MC_LIBRARY_CAPABILITY_WRITE)) {
            return MC_ERROR_UNSUPPORTED;
        }
        const auto operation = playlist.id ? Operation::Update : Operation::Create;
        auto command = std::make_shared<Command>(requestContext.library->Service(), operation, std::move(playlist));
        auto collect = [](Command& query, auto& result) {
            *result = query.Playlist().id;
            return query.ResultCode();
        };
        auto receive = [callback](mc_result status, int64_t* id, const mc_error* error, void* data) {
            const std::unique_ptr<int64_t> owned(id);
            callback(status, id ? *id : 0, error, data);
        };
        auto done = detail::libraryCompletion("Save smart playlist", receive, data);
        return detail::writeQuery<int64_t>(requestContext, command, collect, done, request);
    }
}

mc_result MC_CALL mc_library_get_track_predicate_query_schema_async(mc_context* context, const mc_library* library,
    const mc_playlist_owner* owner, mc_track_predicate_query_schema_fn callback, void* data, mc_request_id* request)
{
    return submit<RequestEffect::Read>(context, library, callback, request, [&](const auto& requestContext) -> mc_result {
        if (owner && !validOwner(*owner)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (!supports(requestContext, MC_LIBRARY_CAPABILITY_TRACK_PREDICATES)) {
            return MC_ERROR_UNSUPPORTED;
        }
        auto command = std::make_shared<Command>(requestContext.library->Service(), Operation::Schema, query::SmartPlaylist {});
        const auto scoped = applyOwner(requestContext, *command, owner);
        auto collect = [command](Command& query, auto& result) {
            if (query.ResultCode() != MC_OK) {
                return query.ResultCode();
            }
            result = std::make_unique<SchemaResponse>();
            result->command = command;
            return query::DecodeSchema(
                query.Playlist().definition, result->fields, result->tests, result->orders, result->schema);
        };
        auto receive = [callback](mc_result status, SchemaResponse* response, const mc_error* error, void* data) {
            const std::unique_ptr<SchemaResponse> owned(response);
            callback(status, response ? &response->schema : nullptr, error, data);
        };
        auto done = detail::libraryCompletion("Get track predicate query schema", receive, data);
        return detail::readQuery<SchemaResponse>(scoped, command, collect, done, request);
    });
}

mc_result MC_CALL mc_library_open_track_predicate_query_async(mc_context* context, const mc_library* library,
    const mc_playlist_owner* owner, const mc_track_predicate_query* predicateQuery, mc_track_search_completion_fn callback,
    void* data, mc_request_id* request)
{
    return submit<RequestEffect::Read>(context, library, callback, request, [&](const LibraryRequestContext& requestContext) {
        return openPredicateQuery(requestContext, owner, predicateQuery, callback, data, request);
    });
}

mc_result MC_CALL mc_library_create_smart_playlist_async(mc_context* context, const mc_library* library,
    const mc_playlist_create_options* options, const mc_track_predicate_query* predicateQuery,
    mc_playlist_write_completion_fn callback, void* data, mc_request_id* request)
{
    return submit<RequestEffect::Mutation>(context, library, callback, request, [&](const LibraryRequestContext& requestContext) {
        query::SmartPlaylist playlist;
        return writePredicateQuery(requestContext, std::move(playlist), options, predicateQuery, callback, data, request);
    });
}

mc_result MC_CALL mc_library_update_smart_playlist_async(mc_context* context, const mc_library* library, int64_t id,
    uint64_t expectedRevision, const mc_playlist_create_options* options, const mc_track_predicate_query* predicateQuery,
    mc_playlist_write_completion_fn callback, void* data, mc_request_id* request)
{
    return submit<RequestEffect::Mutation>(context, library, callback, request, [&](const LibraryRequestContext& requestContext) {
        if (id <= 0 || !expectedRevision || expectedRevision > INT64_MAX) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        query::SmartPlaylist playlist;
        playlist.id = id;
        playlist.revision = expectedRevision;
        return writePredicateQuery(requestContext, std::move(playlist), options, predicateQuery, callback, data, request);
    });
}

mc_result MC_CALL mc_library_read_smart_playlist_definition_async(mc_context* context, const mc_library* library,
    int64_t id, mc_smart_playlist_definition_fn callback, void* data, mc_request_id* request)
{
    return submit<RequestEffect::Read>(context, library, callback, request, [&](const LibraryRequestContext& requestContext) {
        if (id <= 0) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (!supports(requestContext, MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS)) {
            return MC_ERROR_UNSUPPORTED;
        }
        query::SmartPlaylist target;
        target.id = id;
        auto command = std::make_shared<Command>(requestContext.library->Service(), Operation::Read, std::move(target));
        auto collect = [command](Command& query, auto& result) {
            if (query.ResultCode() != MC_OK) {
                return query.ResultCode();
            }
            result = std::make_unique<DefinitionResponse>();
            result->command = command;
            return query::DecodePredicateQuery(query.Playlist().definition, result->nodes, result->query);
        };
        auto receive = [callback](mc_result status, DefinitionResponse* response, const mc_error* error, void* data) {
            const std::unique_ptr<DefinitionResponse> owned(response);
            if (!response) {
                callback(status, nullptr, nullptr, 0, error, data);
                return;
            }
            const auto& playlist = response->command->Playlist();
            const mc_playlist_entry entry {
                .id = playlist.id,
                .name = { .data = playlist.name.data(), .length = playlist.name.size() },
                .ownership = playlist.source ? MC_PLAYLIST_SOURCE : MC_PLAYLIST_GLOBAL,
                .source_id = playlist.source.value_or(0),
                .kind = MC_PLAYLIST_SMART,
            };
            callback(status, &entry, &response->query, playlist.revision, error, data);
        };
        auto done = detail::libraryCompletion("Read smart playlist definition", receive, data);
        return detail::readQuery<DefinitionResponse>(requestContext, command, collect, done, request);
    });
}
