#include "library-operations.h"
#include "library-track-reads.h"
#include "library-catalog-request.h"
#include "request.h"
#include "../common/error.h"
#include "../common/primitives.h"

namespace query = musik::core::library::query;
using namespace musik::core::ffi;

namespace {
    mc_result readPage(const query::TrackReadBackend& reader, const query::TrackPageQuery& query,
        std::unique_ptr<mc_track_page>& output, const std::atomic_bool& canceled)
    {
        auto page = std::unique_ptr<mc_track_page>(new mc_track_page);
        if (!reader.Run(query, *page, canceled)) {
            return MC_ERROR_IO;
        }
        for (const auto& row : page->rows) {
            if (row.id <= 0) {
                return MC_ERROR_IO;
            }
        }
        output = std::move(page);
        return MC_OK;
    }

    mc_result openSearch(const std::shared_ptr<const musik::core::library::LibraryView>& library,
        const query::TrackReadBackend& reader, const query::TrackSearchQuery& query,
        std::unique_ptr<mc_track_result>& output, const std::atomic_bool& canceled) {
        auto result = std::make_shared<TrackResultData>();
        if (!reader.Run(query, *result, canceled)) {
            return MC_ERROR_IO;
        }
        if (!valid_ids(result->ids.data(), result->ids.size())) {
            return MC_ERROR_IO;
        }
        result->library = library;
        output.reset(new mc_track_result { std::move(result) });
        return MC_OK;
    }

}

namespace musik { namespace core { namespace library {
    mc_result ReadPageNow(const LibraryView& view, const query::TrackPageQuery& query, query::ProjectedTrackPage& page,
        const std::atomic_bool& canceled)
    {
        if (!view.NativeBackend() || !view.Reader()) {
            return MC_ERROR_UNSUPPORTED;
        }
        return view.Reader()->Run(query, page, canceled) ? MC_OK : MC_ERROR_IO;
    }

    mc_result QueryTracks(const LibraryView& view, mc_context* context, const query::TrackPageQuery& query,
        mc_track_query_completion_fn completion, void* data, mc_request_id* request)
    {
        const auto reader = view.Reader();
        if (!reader) {
            if (!view.NativeBackend()) {
                return MC_ERROR_UNSUPPORTED;
            }
            return ffi::detail::QueryRemoteTracks(view.shared_from_this(), context, query, completion, data, request);
        }
        const auto scope = view.GetScopeState();
        const auto snapshot = scope->Capture();
        return ffi::detail::submitLibraryRequest<mc_track_page>(
            context, "Read track details",
            [reader, search = std::string(query.search), fields = std::vector<std::string>(query.fields),
                offset = query.offset, limit = query.limit, includeTotal = query.includeTotal,
                matchMode = query.matchMode, selections = query.selections,
                snapshot](auto& page, const auto& cancelled) {
                query::TrackPageQuery command(search, fields, offset, limit);
                command.includeTotal = includeTotal;
                command.matchMode = matchMode;
                command.selections = selections;
                command.scope = *snapshot;
                return readPage(*reader, command, page, cancelled);
            },
            completion, data, request, nullptr, scope, snapshot);
    }

    mc_result Search(const LibraryView& view, mc_context* context, const query::TrackSearchQuery& query,
        mc_track_search_completion_fn completion, void* data, mc_request_id* request)
    {
        const auto reader = view.Reader();
        if (!reader) {
            if (!view.NativeBackend()) {
                return MC_ERROR_UNSUPPORTED;
            }
            return ffi::detail::SearchRemoteTracks(view.shared_from_this(), context, query, completion, data, request);
        }
        const auto instance = view.shared_from_this();
        const auto scope = view.GetScopeState();
        const auto snapshot = scope->Capture();
        auto scoped = query;
        scoped.scope = *snapshot;
        return ffi::detail::submitLibraryRequest<mc_track_result>(
            context, "Search library",
            [instance, reader, query = std::move(scoped)](auto& result, const auto& cancelled) {
                return openSearch(instance, *reader, query, result, cancelled);
            },
            completion, data, request, nullptr, scope, snapshot);
    }

    mc_result ReadPage(const LibraryView& view, mc_context* context, std::vector<int64_t> ids,
        std::vector<std::string> fields, bool keepMissing, mc_track_query_completion_fn completion, void* data,
        mc_request_id* request, const void* owner, size_t total) {
        const auto reader = view.Reader();
        if (!reader) {
            if (!view.NativeBackend()) {
                return MC_ERROR_UNSUPPORTED;
            }
            return ffi::detail::ReadRemotePage(view.shared_from_this(), context, std::move(ids), std::move(fields),
                keepMissing, completion, data, request, owner, total);
        }
        return ffi::detail::submitLibraryRequest<mc_track_page>(
            context, "Read track details",
            [reader, ids = std::move(ids), fields = std::move(fields), keepMissing, total](
                auto& page, const auto& cancelled) -> mc_result {
                if (ids.empty()) {
                    page = std::make_unique<mc_track_page>();
                    page->names = fields;
                    page->total = total;
                    return MC_OK;
                }
                const auto status =
                    readPage(*reader, { "", fields, 0, ids.size(), ids.data(), keepMissing }, page, cancelled);
                if (status != MC_OK) {
                    return status;
                }
                page->total = total;
                return !keepMissing && page->rows.empty() ? MC_ERROR_NOT_FOUND : MC_OK;
            },
            completion, data, request, owner);
    }
} } }
