#include "library-operations.h"
#include <musikcore/library/QueryBase.h>
#include "library-track-reads.h"
#include "library-catalog-request.h"
#include "request.h"
#include "../common/error.h"
#include "../common/primitives.h"

namespace query = musik::core::library::query;
using namespace musik::core::ffi;

namespace {
    using musik::core::library::LibraryView;

    /* the service serializes this read against other catalog operations. the
    caller keeps the borrowed query and output alive until execution returns. */
    template<typename Query, typename Result> class TrackReadCommand final : public query::QueryBase {
    public:
        TrackReadCommand(
            const query::SqliteTrackReader& reader, const Query& query, Result& result, const std::atomic_bool& canceled)
        : reader(reader)
        , query(query)
        , result(result)
        , canceled(canceled)
        {
            this->SetOptions(SuppressCompletionBroadcast);
        }

        std::string Name() override { return "TrackReadCommand"; }

    private:
        bool OnRun(musik::core::db::Connection&) override {
            return this->reader.Run(this->query, this->result, this->canceled);
        }

        const query::SqliteTrackReader& reader;
        const Query& query;
        Result& result;
        const std::atomic_bool& canceled;
    };

    template<typename Query, typename Result>
    bool runLocalRead(const LibraryView& view, const Query& query, Result& result, const std::atomic_bool& canceled) {
        const auto& reader = *view.Reader();
        if (const auto& backend = view.Service()) {
            const auto command = std::make_shared<TrackReadCommand<Query, Result>>(reader, query, result, canceled);
            return backend->EnqueueAndWait(command, musik::core::kWaitIndefinite) >= 0 &&
                command->GetStatus() == musik::core::db::IQuery::Finished;
        }
        return reader.Run(query, result, canceled);
    }

    mc_result readPage(const LibraryView& view, const query::TrackPageQuery& query,
        std::unique_ptr<mc_track_page>& output, const std::atomic_bool& canceled)
    {
        auto page = std::unique_ptr<mc_track_page>(new mc_track_page);
        if (!runLocalRead(view, query, *page, canceled)) {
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

    mc_result openSearch(const std::shared_ptr<const musik::core::library::LibraryView>& library,
        const query::TrackSearchQuery& query,
        std::unique_ptr<mc_track_result>& output, const std::atomic_bool& canceled) {
        auto result = std::make_shared<TrackResultData>();
        if (!runLocalRead(*library, query, *result, canceled)) {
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
        if (!view.Service() || !view.Reader()) {
            return MC_ERROR_UNSUPPORTED;
        }
        return runLocalRead(view, query, page, canceled) ? MC_OK : MC_ERROR_IO;
    }

    mc_result QueryTracks(const LibraryView& view, mc_context* context, const query::TrackPageQuery& query,
        mc_track_query_completion_fn completion, void* data, mc_request_id* request)
    {
        if (!view.Reader()) {
            if (!view.Service()) {
                return MC_ERROR_UNSUPPORTED;
            }
            return ffi::detail::QueryRemoteTracks(view.shared_from_this(), context, query, completion, data, request);
        }
        const auto scope = view.GetScopeState();
        const auto snapshot = scope->Capture();
        return ffi::detail::submitLibraryRequest<mc_track_page>(
            context, "Read track details",
            [instance = view.shared_from_this(), search = std::string(query.search), fields = std::vector<std::string>(query.fields),
                offset = query.offset, limit = query.limit, includeTotal = query.includeTotal,
                matchMode = query.matchMode, selections = query.selections,
                snapshot](auto& page, const auto& cancelled) {
                query::TrackPageQuery command(search, fields, offset, limit);
                command.includeTotal = includeTotal;
                command.matchMode = matchMode;
                command.selections = selections;
                command.scope = *snapshot;
                return readPage(*instance, command, page, cancelled);
            },
            completion, data, request, nullptr, scope, snapshot);
    }

    mc_result Search(const LibraryView& view, mc_context* context, const query::TrackSearchQuery& query,
        mc_track_search_completion_fn completion, void* data, mc_request_id* request)
    {
        if (!view.Reader()) {
            if (!view.Service()) {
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
            [instance, query = std::move(scoped)](auto& result, const auto& cancelled) {
                return openSearch(instance, query, result, cancelled);
            },
            completion, data, request, nullptr, scope, snapshot);
    }

    mc_result ReadPage(const LibraryView& view, mc_context* context, std::vector<int64_t> ids,
        std::vector<std::string> fields, bool keepMissing, mc_track_query_completion_fn completion, void* data,
        mc_request_id* request, const void* owner, size_t total) {
        if (!view.Reader()) {
            if (!view.Service()) {
                return MC_ERROR_UNSUPPORTED;
            }
            return ffi::detail::ReadRemotePage(view.shared_from_this(), context, std::move(ids), std::move(fields),
                keepMissing, completion, data, request, owner, total);
        }
        return ffi::detail::submitLibraryRequest<mc_track_page>(
            context, "Read track details",
            [instance = view.shared_from_this(), ids = std::move(ids), fields = std::move(fields), keepMissing, total](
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
            },
            completion, data, request, owner);
    }
} } }
