#include "library-track-reads.h"
#include "managed-query-submit.h"
#include "context-internal.h"

#include <musikcore/library/query/SearchTrackListQuery.h>
#include <musikcore/library/query/TrackMetadataBatchQuery.h>
#include <musikcore/library/query/TrackProjectedPageQuery.h>

namespace musik { namespace core { namespace ffi { namespace detail {
    namespace query = library::query;

    mc_result QueryRemoteTracks(const LibraryRequestContext& requestContext,
        const query::TrackPageQuery& request, mc_track_query_completion_fn callback, void* data,
        mc_request_id* outRequest)
    {
        const auto command = std::make_shared<query::TrackProjectedPageQuery>(request);
        auto collect = [library = requestContext.library](auto& result, auto& output) -> mc_result {
            auto page = std::make_unique<mc_track_page>();
            page->names = result.Page().names;
            page->rows = result.Page().rows;
            page->total = result.Page().total;
            library->MetadataCache().Store(*page);
            output = std::move(page);
            return MC_OK;
        };

        auto completion = libraryCompletion("Query track page", callback, data);

        return readQuery<mc_track_page>(requestContext.WithSourceFilter(), command, collect, completion, outRequest);
    }

    mc_result SearchRemoteTracks(const LibraryRequestContext& requestContext,
        const query::TrackSearchQuery& request, mc_track_search_completion_fn callback, void* data,
        mc_request_id* outRequest)
    {
        const auto command = query::MakeTrackSearchQuery(request);
        auto collect = [library = requestContext.library](auto& search, auto& output) {
            return MakeOrderedResult(search, library, output);
        };

        auto completion = libraryCompletion("Search library", callback, data);

        return readQuery<mc_track_list>(requestContext.WithSourceFilter(), command, collect, completion, outRequest);
    }

    mc_result ReadRemotePage(const LibraryRequestContext& requestContext, std::vector<int64_t> ids,
        std::vector<std::string> fields, bool keepMissing, mc_track_query_completion_fn callback, void* data,
        mc_request_id* request, size_t total)
    {
        if (ids.empty()) {
            const auto output = std::make_shared<std::unique_ptr<mc_track_page>>(std::make_unique<mc_track_page>());
            (*output)->names = std::move(fields);
            (*output)->total = total;
            /* an empty page needs no server request. the context still
            delivers its callback on the next dispatch. */
            auto start = [library = requestContext.library](auto finish, std::stop_token) {
                finish(library->Matches(library->Service().get()) ? MC_OK : MC_ERROR_IO);
                return MC_OK;
            };

            auto completion = [callback, output, data](mc_result status) {
                const CompletionError error(status, "Read track details");
                callback(status, status == MC_OK ? output->release() : nullptr, error.Get(), data);
            };

            return requestContext.Read(start, completion, request);
        }

        /* ask the server for each id once. rebuild the requested order below
        so repeated tracks each get a row when `MixedPage` merges the reply. */
        const auto command = std::make_shared<query::TrackMetadataBatchQuery>(
            std::unordered_set<int64_t>(ids.begin(), ids.end()), fields);
        auto collect = [library = requestContext.library, ids = std::move(ids), fields = std::move(fields), keepMissing, total](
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
            library->MetadataCache().Store(*page);
            output = std::move(page);
            return MC_OK;
        };

        auto completion = libraryCompletion("Read track details", callback, data);

        return readQuery<mc_track_page>(requestContext, command, collect, completion, request);
    }
} } } }
