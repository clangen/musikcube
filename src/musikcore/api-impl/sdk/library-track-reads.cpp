#include "library-operations.h"
#include "library-track-reads.h"
#include "async-library-read.h"
#include "request.h"
#include "../common/error.h"
#include "../common/primitives.h"

namespace query = musik::core::library::query;
using namespace musik::core::ffi;

namespace {
    using musik::core::library::Library;

    mc_result readPage(const Library& view, const query::TrackPageQuery& query,
        std::unique_ptr<mc_track_page>& output, std::stop_token canceled)
    {
        auto page = std::unique_ptr<mc_track_page>(new mc_track_page);
        if (!view.Reader()->Run(query, *page, canceled)) {
            return MC_ERROR_IO;
        }
        for (const auto& row : page->rows) {
            if (row.id <= 0) {
                return MC_ERROR_IO;
            }
        }
        view.MetadataCache().Store(*page);
        output = std::move(page);
        return MC_OK;
    }

    mc_result openSearch(const std::shared_ptr<const musik::core::library::Library>& library,
        const query::TrackSearchQuery& query,
        std::unique_ptr<mc_track_list>& output, std::stop_token canceled) {
        std::shared_ptr<const TrackListData> result;
        if (!library->Reader()->Run(query, result, library, canceled)) {
            return MC_ERROR_IO;
        }
        if (!valid_ids(result->ids.data(), result->ids.size())) {
            return MC_ERROR_IO;
        }
        output.reset(new mc_track_list { std::move(result) });
        return MC_OK;
    }

}

namespace musik { namespace core { namespace library {
    mc_result QueryTracks(const LibraryRequestContext& requestContext, const query::TrackPageQuery& query,
        mc_track_query_completion_fn callback, void* data, mc_request_id* request)
    {
        if (!requestContext.library->Reader()) {
            if (!requestContext.library->Service()) {
                return MC_ERROR_UNSUPPORTED;
            }
            return ffi::detail::QueryRemoteTracks(requestContext, query, callback, data, request);
        }
        const auto filtered = requestContext.WithSourceFilter();
        auto read = [instance = requestContext.library, search = std::string(query.search), fields = std::vector<std::string>(query.fields),
            offset = query.offset, limit = query.limit, includeTotal = query.includeTotal,
            matchMode = query.matchMode, selections = query.selections,
            filter = filtered.sourceFilter](auto& page, const auto& cancelled) {
            query::TrackPageQuery command(search, fields, offset, limit);
            command.includeTotal = includeTotal;
            command.matchMode = matchMode;
            command.selections = selections;
            command.scope = filter->Sources();
            return readPage(*instance, command, page, cancelled);
        };

        auto completion = ffi::detail::libraryCompletion("Read track details", callback, data);

        return ffi::detail::readLibrary<mc_track_page>(filtered, read, completion, request);
    }

    mc_result Search(const LibraryRequestContext& requestContext, const query::TrackSearchQuery& query,
        mc_track_search_completion_fn callback, void* data, mc_request_id* request)
    {
        if (!requestContext.library->Reader()) {
            if (!requestContext.library->Service()) {
                return MC_ERROR_UNSUPPORTED;
            }
            return ffi::detail::SearchRemoteTracks(requestContext, query, callback, data, request);
        }
        const auto instance = requestContext.library;
        const auto filtered = requestContext.WithSourceFilter();
        auto scoped = query;
        scoped.scope = filtered.sourceFilter->Sources();
        auto read = [instance, query = std::move(scoped)](auto& result, const auto& cancelled) {
            return openSearch(instance, query, result, cancelled);
        };

        auto completion = ffi::detail::libraryCompletion("Search library", callback, data);

        return ffi::detail::readLibrary<mc_track_list>(filtered, read, completion, request);
    }

    mc_result ReadPage(const LibraryRequestContext& requestContext, std::vector<int64_t> ids,
        std::vector<std::string> fields, bool keepMissing, mc_track_query_completion_fn callback, void* data,
        mc_request_id* request, size_t total) {
        if (!requestContext.library->Reader()) {
            if (!requestContext.library->Service()) {
                return MC_ERROR_UNSUPPORTED;
            }
            return ffi::detail::ReadRemotePage(requestContext, std::move(ids), std::move(fields),
                keepMissing, callback, data, request, total);
        }
        auto read = [instance = requestContext.library, ids = std::move(ids), fields = std::move(fields), keepMissing, total](
            auto& page, const auto& cancelled) -> mc_result {
            if (ids.empty()) {
                page = std::make_unique<mc_track_page>();
                page->names = fields;
                page->total = total;
                return MC_OK;
            }
            const auto status =
                readPage(*instance, { "", fields, 0, ids.size(), ids.data(), keepMissing }, page, cancelled);
            if (status != MC_OK) {
                return status;
            }
            page->total = total;
            return !keepMissing && page->rows.empty() ? MC_ERROR_NOT_FOUND : MC_OK;
        };

        auto completion = ffi::detail::libraryCompletion("Read track details", callback, data);

        return ffi::detail::readLibrary<mc_track_page>(requestContext, read, completion, request);
    }
} } }
