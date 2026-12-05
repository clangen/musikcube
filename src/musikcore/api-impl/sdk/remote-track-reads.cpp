#include "library-track-reads.h"
#include "managed-query-submit.h"
#include "../common/library-filter.h"
#include <musikcore/library/query/CategoryTrackListQuery.h>
#include <musikcore/library/query/DirectoryTrackListQuery.h>

#include <musikcore/library/query/SearchTrackListQuery.h>
#include <musikcore/library/query/TrackMetadataBatchQuery.h>
#include <musikcore/library/query/TrackProjectedPageQuery.h>

namespace musik { namespace core { namespace ffi { namespace detail {
    namespace query = library::query;

    mc_result QueryRemoteTracks(library::Library::Shared view, mc_context* context,
        const query::TrackPageQuery& request, TrackPageCompletion completion, void* data,
        mc_request_id* outRequest, std::shared_ptr<const query::LibraryQueryScope> scope, const void* owner)
    {
        const auto command = std::make_shared<query::TrackProjectedPageQuery>(request);
        return submitManaged<mc_track_page>(
            *view, context, "Query track page", command,
            [view](auto& result, auto& output) -> mc_result {
                auto page = std::make_unique<mc_track_page>();
                page->names = result.Page().names;
                page->rows = result.Page().rows;
                page->total = result.Page().total;
                view->MetadataCache().Store(*page);
                output = std::move(page);
                return MC_OK;
            },
            std::move(completion), data, outRequest, RequestEffect::Read, view->GetScopeState(), owner, std::move(scope));
    }

    mc_result SearchRemoteTracks(library::Library::Shared view, mc_context* context,
        const query::TrackSearchQuery& request, TrackSearchCompletion completion,
        mc_request_id* outRequest, std::shared_ptr<const query::LibraryQueryScope> scope, const void* owner)
    {
        const auto command = query::MakeTrackSearchQuery(request);
        command->SetScope(request.scope);
        return submitManaged<mc_track_list>(
            *view, context, "Search library", command,
            [view, limit = request.limit](auto& search, auto& output) -> mc_result {
                const auto& rows = search.GetResult();
                if (!rows.playlistTrackIds.empty() || (limit >= 0 && rows.ids.size() > size_t(limit))) return MC_ERROR_IO;
                return MakeOrderedResult(search, view, output);
            },
            std::move(completion), nullptr, outRequest, RequestEffect::Read, view->GetScopeState(), owner, std::move(scope));
    }

    mc_result ReadRemotePage(library::Library::Shared view, mc_context* context, std::vector<int64_t> ids,
        std::vector<std::string> fields, bool keepMissing, mc_track_query_completion_fn completion, void* data,
        mc_request_id* request, const void* owner, size_t total)
    {
        if (ids.empty()) {
            const auto output = std::make_shared<std::unique_ptr<mc_track_page>>(std::make_unique<mc_track_page>());
            (*output)->names = std::move(fields);
            (*output)->total = total;
            return submit_request(
                context,
                [view]() -> mc_result {
                    return view->Matches(view->Service().get()) ? MC_OK : MC_ERROR_IO;
                },
                [completion, output](mc_result status, void* data) {
                    const CompletionError error(status, "Read track details");
                    completion(status, status == MC_OK ? output->release() : nullptr, error.Get(), data);
                },
                data, request, {}, RequestEffect::Read, owner);
        }

        const auto command = std::make_shared<query::TrackMetadataBatchQuery>(
            std::unordered_set<int64_t>(ids.begin(), ids.end()), fields);
        return submitManaged<mc_track_page>(
            *view, context, "Read track details", command,
            [view, ids = std::move(ids), fields = std::move(fields), keepMissing, total](
                auto& batch, auto& output) -> mc_result {
                if (!fields.empty() && batch.Page().names != fields) {
                    return MC_ERROR_IO;
                }
                auto page = std::make_unique<mc_track_page>();
                page->names = fields;
                page->total = total;
                const auto& rows = batch.Page().rows;
                for (const auto id : ids) {
                    const auto found =
                        std::lower_bound(rows.begin(), rows.end(), id, [](const auto& row, int64_t value) {
                            return row.id < value;
                        });
                    if (found == rows.end() || found->id != id) {
                        if (!keepMissing) {
                            return MC_ERROR_NOT_FOUND;
                        }
                        page->rows.push_back({ id, std::vector<std::vector<std::string>>(fields.size()) });
                    }
                    else {
                        auto row = *found;
                        if (fields.empty()) { row.fields.clear(); }
                        page->rows.push_back(std::move(row));
                    }
                }
                view->MetadataCache().Store(*page);
                output = std::move(page);
                return MC_OK;
            },
            completion, data, request, RequestEffect::Read, {}, owner);
    }
} } } }

namespace musik { namespace core { namespace library {
    using namespace ffi;

    mc_result HandleTrackListQuery(Library::Shared view, mc_context* context, const mc_library_request& envelope,
        LibraryBackendCompletion completion, mc_request_id* request, const void* owner)
    {
        const auto payloadOf = [&]<typename T>() -> const T* {
            if (!envelope.payload || envelope.payload_size != sizeof(T) ||
                reinterpret_cast<uintptr_t>(envelope.payload) % alignof(T) != 0)
            {
                return nullptr;
            }
            return static_cast<const T*>(envelope.payload);
        };
        std::shared_ptr<query::TrackListQueryBase> command;
        int32_t limit = -1, offset = 0;
        if (envelope.operation == MC_LIBRARY_OPERATION_CATEGORY_TRACKS) {
            const auto* input = payloadOf.operator()<mc_library_category_tracks>();
            if (!input || input->order > MC_TRACK_SEARCH_DURATION || input->filter.track_match_mode != MC_TRACK_SEARCH_SUBSTRING) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            std::string filter;
            std::vector<query::CategorySelection> selections;
            const auto status = copyLibraryFilter(input->filter, filter, selections);
            if (status != MC_OK) {
                return status;
            }
            query::category::PredicateList predicates;
            for (auto& selection : selections) {
                predicates.emplace_back(std::move(selection.field), selection.key);
            }
            command = std::make_shared<query::CategoryTrackListQuery>(std::move(predicates), filter,
                static_cast<query::TrackSortType>(input->order));
            limit = input->limit;
            offset = input->offset;
        }
        else {
            const auto* input = payloadOf.operator()<mc_library_directory_tracks>();
            if (!input || !valid_text(input->directory) || !valid_text(input->filter)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            command = std::make_shared<query::DirectoryTrackListQuery>(
                std::string(input->directory.data ? input->directory.data : "", input->directory.length),
                std::string(input->filter.data ? input->filter.data : "", input->filter.length));
            limit = input->limit;
            offset = input->offset;
        }
        command->SetLimitAndOffset(limit, offset);
        const auto scope = view->GetScopeState();
        const auto snapshot = scope->Capture();
        query::LibraryQueryScope selection = *snapshot;
        if (envelope.scope) {
            const auto status = copyLibraryScope(envelope.scope, selection);
            if (status != MC_OK) {
                return status;
            }
        }
        command->SetScope(std::move(selection));
        return ffi::detail::submitManaged<mc_track_list>(*view, context, "Read matching tracks", std::move(command),
            [view](auto& result, auto& output) { return ffi::detail::MakeOrderedResult(result, view, output); },
            [completion = std::move(completion)](mc_result status, mc_track_list* tracks, const mc_error* error, void*) {
                completion(status, std::unique_ptr<mc_track_list>(tracks), error);
            }, nullptr, request, RequestEffect::Read, scope, owner, snapshot);
    }
} } }
