#include "library-operation-submit.h"
#include "managed-query-submit.h"
#include "library-track-reads.h"
#include "../common/library-filter.h"
#include "../common/primitives.h"

#include <musikcore/library/query/AppendPlaylistQuery.h>
#include <musikcore/library/query/DeletePlaylistQuery.h>
#include <musikcore/library/query/GetPlaylistQuery.h>
#include <musikcore/library/query/MarkTrackPlayedQuery.h>
#include <musikcore/library/query/MovePlaylistRowsQuery.h>
#include <musikcore/library/query/RemovePlaylistRowsQuery.h>
#include <musikcore/library/query/SetTrackRatingQuery.h>
#include <musikcore/library/query/PlaylistTrackQueries.h>
#include <musikcore/library/query/SavePlaylistQuery.h>

namespace musik { namespace core { namespace library {
    namespace {
        template<typename Payload>
        const Payload* payloadOf(const mc_library_request& envelope) {
            if (!envelope.payload || envelope.payload_size != sizeof(Payload) ||
                reinterpret_cast<uintptr_t>(envelope.payload) % alignof(Payload) != 0)
            {
                return nullptr;
            }
            return static_cast<const Payload*>(envelope.payload);
        }

        std::vector<int64_t> trackIds(const int64_t* ids, size_t count) {
            return count ? std::vector<int64_t>(ids, ids + count) : std::vector<int64_t>();
        }

        template<typename Command, typename Collect>
        mc_result queueLibraryChange(const Library& view, mc_context* context, const char* description,
            std::shared_ptr<Command> command,
            Collect collect, LibraryBackendCompletion completion, mc_request_id* request, const void* owner)
        {
            return ffi::detail::submitManaged<int64_t>(
                view, context, description, std::move(command), std::move(collect),
                [completion = std::move(completion)](mc_result status, int64_t* id, const mc_error* error, void*) {
                    const std::unique_ptr<int64_t> result(id);
                    completion(status, result ? LibraryBackendResult(*result) : LibraryBackendResult(), error);
                }, nullptr, request, ffi::RequestEffect::Mutation, {}, owner);
        }

        template<typename Command>
        mc_result queueTrackListQuery(Library::Shared view, mc_context* context, const char* description,
            std::shared_ptr<Command> command,
            LibraryBackendCompletion completion, mc_request_id* request, const void* owner)
        {
            return ffi::detail::submitManaged<mc_track_list>(
                *view, context, description, std::move(command),
                [view](auto& query, auto& result) { return ffi::detail::MakeOrderedResult(query, view, result); },
                [completion = std::move(completion)](mc_result status, mc_track_list* tracks,
                    const mc_error* error, void*) {
                    completion(status, LibraryBackendResult(std::unique_ptr<mc_track_list>(tracks)), error);
                }, nullptr, request, ffi::RequestEffect::Read, {}, owner);
        }

        mc_result saveResult(query::SavePlaylistQuery& command, std::unique_ptr<int64_t>& result) {
            *result = command.GetPlaylistId();
            return command.ResultCode();
        }
    }

    mc_result HandleLibraryChangesAndLookups(Library::Shared view, mc_context* context,
        const mc_library_request& envelope, LibraryBackendCompletion completion, mc_request_id* request,
        const void* owner)
    {
        const auto service = view->Service();
        if (!service || !context) {
            return MC_ERROR_UNSUPPORTED;
        }
        switch (envelope.operation) {
            case MC_LIBRARY_OPERATION_RESOLVE_EXTERNAL_IDS: {
                const auto* input = payloadOf<mc_library_external_ids>(envelope);
                if (!input || (input->count && !input->ids) || input->count > PTRDIFF_MAX / sizeof(*input->ids)) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                if (!view->Reader()) {
                    return MC_ERROR_UNSUPPORTED;
                }
                std::vector<std::string> storage;
                storage.reserve(input->count);
                for (size_t i = 0; i < input->count; ++i) {
                    const auto id = input->ids[i];
                    if (!ffi::valid_text(id, false)) {
                        return MC_ERROR_INVALID_ARGUMENT;
                    }
                    storage.emplace_back(id.data, id.length);
                }
                std::vector<const char*> values;
                values.reserve(storage.size());
                for (const auto& id : storage) {
                    values.push_back(id.c_str());
                }
                auto command = std::make_shared<query::ExternalIdListToTrackListQuery>(values.data(), values.size());
                query::LibraryQueryScope scope;
                const auto status = ffi::copyLibraryScope(envelope.scope, scope);
                if (status != MC_OK) {
                    return status;
                }
                command->SetScope(std::move(scope));
                return queueTrackListQuery(view, context, "Resolve external track IDs", std::move(command), std::move(completion), request, owner);
            }
            case MC_LIBRARY_OPERATION_OPEN_PLAYLIST: {
                const auto* input = payloadOf<mc_library_open_playlist>(envelope);
                if (!input || input->id <= 0 || input->limit < -1 || input->offset < 0) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                auto command = std::make_shared<query::GetPlaylistQuery>(input->id);
                if (input->limit > 0) {
                    command->SetLimitAndOffset(input->limit, input->offset);
                }
                return queueTrackListQuery(view, context, "Open playlist", std::move(command), std::move(completion), request, owner);
            }
            case MC_LIBRARY_OPERATION_SAVE_PLAYLIST: {
                const auto* input = payloadOf<mc_library_save_playlist>(envelope);
                if (!input || input->id < 0 || !ffi::valid_text(input->name, input->id != 0) ||
                    !ffi::valid_ids(input->tracks, input->count))
                {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                if (!ffi::valid_text(input->category) || (input->append && !input->id) ||
                    (input->owner_source && (input->id || *input->owner_source < 0)))
                {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                const std::string name(input->name.data ? input->name.data : "", input->name.length);
                const auto source = input->owner_source
                    ? std::optional<int32_t>(*input->owner_source) : std::nullopt;
                std::shared_ptr<query::SavePlaylistQuery> command;
                if (input->category.length) {
                    const std::string category(input->category.data, input->category.length);
                    if (input->append) {
                        command = query::SavePlaylistQuery::Append(service, input->id, category, input->category_id);
                    }
                    else if (input->id) {
                        command = query::SavePlaylistQuery::Replace(service, input->id, category, input->category_id);
                    }
                    else {
                        command = query::SavePlaylistQuery::Save(service, name, category, input->category_id, source);
                    }
                }
                else {
                    auto ids = trackIds(input->tracks, input->count);
                    if (input->append) {
                        command = query::SavePlaylistQuery::Append(service, input->id, std::move(ids));
                    }
                    else if (input->id) {
                        command = query::SavePlaylistQuery::Replace(service, input->id, std::move(ids));
                    }
                    else {
                        command = query::SavePlaylistQuery::CreateOwned(service, name, std::move(ids), source);
                    }
                }
                return queueLibraryChange(*view, context, input->append ? "Add tracks to playlist" : "Save playlist", std::move(command), saveResult,
                    std::move(completion), request, owner);
            }
            case MC_LIBRARY_OPERATION_RENAME_PLAYLIST: {
                const auto* input = payloadOf<mc_library_rename_playlist>(envelope);
                if (!input || input->id <= 0 || !ffi::valid_text(input->name, false)) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                auto command = query::SavePlaylistQuery::Rename(service, input->id,
                    std::string(input->name.data, input->name.length));
                return queueLibraryChange(*view, context, "Rename playlist", std::move(command), saveResult,
                    std::move(completion), request, owner);
            }
            case MC_LIBRARY_OPERATION_DELETE_PLAYLIST: {
                const auto* id = payloadOf<int64_t>(envelope);
                if (!id || *id <= 0) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                auto command = std::make_shared<query::DeletePlaylistQuery>(service, *id);
                return queueLibraryChange(*view, context, "Delete playlist", std::move(command),
                    [id = *id](auto&, auto& result) { *result = id; return MC_OK; },
                    std::move(completion), request, owner);
            }
            case MC_LIBRARY_OPERATION_APPEND_PLAYLIST: {
                const auto* input = payloadOf<mc_library_append_playlist>(envelope);
                if (!input || input->id <= 0 || input->offset < -1 || !ffi::valid_ids(input->tracks, input->count)) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                auto command = std::make_shared<query::AppendPlaylistQuery>(service, input->id,
                    trackIds(input->tracks, input->count), input->offset);
                return queueLibraryChange(*view, context, "Add tracks to playlist", std::move(command),
                    [id = input->id](auto&, auto& result) { *result = id; return MC_OK; },
                    std::move(completion), request, owner);
            }
            case MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ENTRIES: {
                const auto* input = payloadOf<mc_library_remove_playlist_entries>(envelope);
                if (!input || input->id <= 0 || (input->count && !input->entries) ||
                    input->count > PTRDIFF_MAX / sizeof(*input->entries))
                {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                if (!view->Reader()) {
                    return MC_ERROR_UNSUPPORTED;
                }
                std::vector<std::string> storage;
                std::vector<int> positions;
                storage.reserve(input->count);
                positions.reserve(input->count);
                for (size_t i = 0; i < input->count; ++i) {
                    const auto& entry = input->entries[i];
                    if (!ffi::valid_text(entry.external_id, false) || entry.position < 0) {
                        return MC_ERROR_INVALID_ARGUMENT;
                    }
                    storage.emplace_back(entry.external_id.data, entry.external_id.length);
                    positions.push_back(entry.position);
                }
                std::vector<const char*> ids;
                ids.reserve(storage.size());
                for (const auto& value : storage) {
                    ids.push_back(value.c_str());
                }
                auto command = std::make_shared<query::RemoveFromPlaylistQuery>(service, input->id, ids.data(),
                    positions.data(), ids.size());
                return queueLibraryChange(*view, context, "Remove playlist entries", std::move(command),
                    [](auto& query, auto& result) { *result = static_cast<int64_t>(query.GetResult()); return MC_OK; },
                    std::move(completion), request, owner);
            }
            case MC_LIBRARY_OPERATION_MOVE_PLAYLIST_ROWS:
            case MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ROWS: {
                const auto* input = payloadOf<mc_library_playlist_rows>(envelope);
                if (!input || input->id <= 0 || !input->rows || !input->count ||
                    input->count > PTRDIFF_MAX / sizeof(*input->rows))
                {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                std::vector<size_t> rows(input->rows, input->rows + input->count);
                const auto collect = [](auto& query, auto& result) {
                    *result = query.PlaylistId();
                    return query.ResultCode();
                };
                if (envelope.operation == MC_LIBRARY_OPERATION_MOVE_PLAYLIST_ROWS) {
                    auto command = std::make_shared<query::MovePlaylistRowsQuery>(service, input->id,
                        std::move(rows), input->destination);
                    return queueLibraryChange(*view, context, "Move playlist rows", std::move(command), collect,
                        std::move(completion), request, owner);
                }
                auto command = std::make_shared<query::RemovePlaylistRowsQuery>(service, input->id, std::move(rows));
                return queueLibraryChange(*view, context, "Remove playlist rows", std::move(command), collect,
                    std::move(completion), request, owner);
            }
            case MC_LIBRARY_OPERATION_SET_TRACK_RATING: {
                const auto* input = payloadOf<mc_library_track_rating>(envelope);
                if (!input || input->id <= 0) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                auto command = std::make_shared<query::SetTrackRatingQuery>(input->id, input->rating);
                return queueLibraryChange(*view, context, "Change track rating", std::move(command),
                    [id = input->id](auto&, auto& result) { *result = id; return MC_OK; },
                    std::move(completion), request, owner);
            }
            case MC_LIBRARY_OPERATION_MARK_TRACK_PLAYED: {
                const auto* id = payloadOf<int64_t>(envelope);
                if (!id || *id <= 0) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                auto command = std::make_shared<query::MarkTrackPlayedQuery>(*id);
                return queueLibraryChange(*view, context, "Mark track played", std::move(command),
                    [id = *id](auto&, auto& result) { *result = id; return MC_OK; },
                    std::move(completion), request, owner);
            }
            default:
                return MC_ERROR_UNSUPPORTED;
        }
    }
} } }
