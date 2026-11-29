#include "library-track-reads.h"
#include "managed-query-submit.h"

#include <musikcore/library/query/SearchTrackListQuery.h>
#include <musikcore/library/query/TrackMetadataBatchQuery.h>
#include <musikcore/library/query/TrackProjectedPageQuery.h>

namespace musik { namespace core { namespace ffi { namespace detail {
    namespace query = library::query;

    mc_result QueryRemoteTracks(library::LibraryView::Shared view, mc_context* context,
        const query::TrackPageQuery& request, mc_track_query_completion_fn completion, void* data,
        mc_request_id* outRequest)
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
            completion, data, outRequest, RequestEffect::Read, view->GetScopeState());
    }

    mc_result SearchRemoteTracks(library::LibraryView::Shared view, mc_context* context,
        const query::TrackSearchQuery& request, mc_track_search_completion_fn completion, void* data,
        mc_request_id* outRequest)
    {
        using Match = query::SearchTrackListQuery::MatchType;
        const auto command = std::make_shared<query::SearchTrackListQuery>(request.matchMode == query::TrackMatchMode::Regex ? Match::Regex : Match::Substring, request.filter,
            request.order);
        command->SetSelections(request.selections);
        return submitManaged<mc_track_result>(
            *view, context, "Search library", command,
            [view](auto& search, auto& output) {
                return MakeOrderedResult(search, view, output);
            },
            completion, data, outRequest, RequestEffect::Read, view->GetScopeState());
    }

    mc_result ReadRemotePage(library::LibraryView::Shared view, mc_context* context, std::vector<int64_t> ids,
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
