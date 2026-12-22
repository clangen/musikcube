#include "library-operations.h"
#include "library-track-reads.h"
#include "async-library-read.h"
#include "request.h"
#include "../common/error.h"
#include "../common/primitives.h"
#include <map>

namespace query = musik::core::library::query;
using namespace musik::core::ffi;

namespace {
    using musik::core::library::Library;

    /* the caller requests one page. group its rows by library handle and put
    each reply back in page order. for [a:7, b:7, a:7], the batch for a fills
    positions 0 and 2, even if b replies first. */
    struct MixedPage : std::enable_shared_from_this<MixedPage> {
        struct Batch {
            Library::Shared library;
            std::vector<size_t> positions;
            mc_request_id request = 0;
            size_t nextOnConnection = SIZE_MAX;
        };

        /* each accepted read keeps the page alive until its callback runs.
        build all batches before starting reads so these references stay valid. */
        struct Pending {
            std::shared_ptr<MixedPage> parent;
            Batch& batch;
        };

        mc_context* context;
        std::stop_token owner;
        std::stop_token cancelled;
        musik::core::runtime::Dispatcher::Completion finish;
        std::unique_ptr<mc_track_page> output = std::make_unique<mc_track_page>();
        std::vector<Batch> batches;
        std::vector<size_t> ready;
        size_t active = 0;

        /* cancel outstanding reads when the page fails or the caller cancels it.
        clear the completion first so a queued reply cannot finish the page twice. */
        void Stop() {
            this->finish = {};
            for (const auto& batch : this->batches) {
                if (batch.request) {
                    this->context->mainDispatcher->Cancel(batch.request);
                }
            }
        }

        /* handle one library's reply. put each track back in its original
        position on the page, then ask `Pump()` to continue or report an error. */
        static void MC_CALL Complete(mc_result status, mc_track_page* raw, const mc_error*, void* data) {
            std::unique_ptr<mc_track_page> page(raw);
            std::unique_ptr<Pending> pending(static_cast<Pending*>(data));
            auto& read = *pending->parent;
            auto& batch = pending->batch;
            batch.request = 0;
            --read.active;
            if (!read.finish || read.cancelled.stop_requested()) {
                return;
            }

            /* a missing track still takes up one row. reject a short or reordered
            reply before it can put another track's metadata in that slot. */
            if (status == MC_OK) {
                if (!page || page->names != read.output->names || page->rows.size() != batch.positions.size()) {
                    status = MC_ERROR_IO;
                }
                else {
                    for (size_t i = 0; i < batch.positions.size(); ++i) {
                        auto& row = read.output->rows[batch.positions[i]];
                        if (page->rows[i].id != row.id) {
                            status = MC_ERROR_IO;
                            break;
                        }
                        row = std::move(page->rows[i]);
                    }
                }
            }
            if (status == MC_OK && batch.nextOnConnection != SIZE_MAX) {
                read.ready.push_back(batch.nextOnConnection);
            }
            read.Pump(status);
        }

        /* start the first few reads and start more as each batch finishes.
        limit concurrent reads so a large page cannot fill the dispatcher's
        request queue. finish the page after the last reply or the first error. */
        void Pump(mc_result status) {
            constexpr size_t maxConcurrentReads = 4;
            while (status == MC_OK && !this->cancelled.stop_requested() &&
                this->active < maxConcurrentReads && !this->ready.empty())
            {
                auto& batch = this->batches[this->ready.back()];
                this->ready.pop_back();
                status = exception_barrier(nullptr, [&] {
                    std::vector<int64_t> ids;
                    ids.reserve(batch.positions.size());
                    for (const auto position : batch.positions) {
                        ids.push_back(this->output->rows[position].id);
                    }
                    auto pending = std::make_unique<Pending>(Pending {
                        .parent = shared_from_this(),
                        .batch = batch,
                    });

                    /* even an immediate reply waits for the dispatcher to call
                    `Complete()`. `Pump()` can record the active read and return
                    before the next callback runs. */
                    const auto result = musik::core::library::ReadPage(
                        { context, batch.library, owner }, std::move(ids), this->output->names, true,
                        Complete, pending.get(), &batch.request, batch.positions.size());
                    if (result == MC_OK) {
                        pending.release();
                        ++this->active;
                    }
                    return result;
                });
            }

            /* deliver one result for the whole page. a page with only offline
            rows is already complete on the first call to `Pump()`. */
            if (status != MC_OK || !this->active) {
                this->finish(status);
                Stop();
            }
        }
    };

    mc_result readPage(const Library& library, const query::TrackPageQuery& query,
        std::unique_ptr<mc_track_page>& output, std::stop_token canceled)
    {
        auto page = std::unique_ptr<mc_track_page>(new mc_track_page);
        if (!library.Reader()->Run(query, *page, canceled)) {
            return MC_ERROR_IO;
        }
        for (const auto& row : page->rows) {
            if (row.id <= 0) {
                return MC_ERROR_IO;
            }
        }
        library.MetadataCache().Store(*page);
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
    mc_result ReadPage(mc_context* context, const std::shared_ptr<const TrackListData>& tracks,
        size_t offset, size_t count,
        std::vector<std::string> fields, mc_track_query_completion_fn callback, void* data,
        mc_request_id* request, std::stop_token owner)
    {
        /* a server queue can include tracks from libraries the client cannot
        access. ask the server for metadata by queue position in that case. */
        if (tracks->readDisplayPage) {
            auto output = std::make_shared<std::unique_ptr<mc_track_page>>(std::make_unique<mc_track_page>());
            auto page = std::shared_ptr<mc_track_page>(output, output->get());
            page->names = std::move(fields);
            auto read = [tracks, offset, count, page](auto finish, std::stop_token stop) {
                return tracks->readDisplayPage(offset, count, page, stop, std::move(finish));
            };
            auto completion = [output, callback, data](mc_result status) {
                const CompletionError error(status, "Read queue metadata");
                callback(status, status == MC_OK ? output->release() : nullptr, error.Get(), data);
            };
            return context->mainDispatcher->Read(read, completion, request, owner);
        }

        /* ordinary search results share one handle. read the requested slice
        directly and keep the full list size as the page total. */
        const auto libraries = tracks->Libraries();
        if (libraries.size() == 1 && libraries.front()) {
            auto start = tracks->ids.begin() + offset;
            return ReadPage({ context, libraries.front(), owner }, { start, start + count },
                std::move(fields), true, callback, data, request, tracks->Size());
        }

        auto read = std::make_shared<MixedPage>();
        read->context = context;
        read->owner = owner;
        read->output->names = std::move(fields);
        read->output->total = tracks->Size();
        read->output->rows.reserve(count);

        /* group by the exact handle. two handles for the same library can
        have different filters and caches. each map entry points to the
        latest batch for that handle so we can split long reads at the limit. */
        std::map<Library::Shared, size_t> groups;
        for (size_t i = 0; i < count; ++i) {
            auto library = tracks->LibraryAt(offset + i);
            auto& row = read->output->rows.emplace_back();
            row.id = tracks->ids[offset + i];
            if (library && !ffi::ContextRuntime::Accepts(*context->mainDispatcher, *library)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            if (!library || (library->Service() && !library->Matches(library->Service().get()))) {
                /* leave the fields empty until the library connects. dropping
                this row would shift every following track up one position. */
                row.fields.resize(read->output->names.size());
                continue;
            }

            auto [group, added] = groups.try_emplace(library, read->batches.size());
            if (added || read->batches[group->second].positions.size() == MC_TRACK_QUERY_MAX_LIMIT) {
                group->second = read->batches.size();
                read->batches.push_back({ .library = std::move(library), .positions = {} });
            }
            read->batches[group->second].positions.push_back(i);
        }

        /* Two handles can share a socket with a one-query limit. Chain their
        batches, but let unrelated connections and local reads run in parallel.
        Each completion frees a slot before it makes the next batch ready. */
        std::map<const LibraryService*, size_t> tails;
        read->ready.reserve(read->batches.size());
        for (size_t i = 0; i < read->batches.size(); ++i) {
            const auto& batch = read->batches[i];
            if (batch.library->Kind() == LibraryService::Type::Remote) {
                auto [it, first] = tails.try_emplace(batch.library->Service().get(), i);
                if (!first) {
                    read->batches[it->second].nextOnConnection = i;
                    it->second = i;
                    continue;
                }
            }
            read->ready.push_back(i);
        }

        auto start = [read](auto finish, std::stop_token stop) {
            /* plugins can request a page from another thread. run `Pump()` and
            `Complete()` on the same dispatcher so only one updates the page at a time. */
            return read->context->mainDispatcher->Post([read, finish = std::move(finish), stop]() mutable {
                if (!stop.stop_requested()) {
                    read->finish = std::move(finish);
                    read->cancelled = stop;
                    read->Pump(MC_OK);
                }
            });
        };
        auto completion = [read, callback, data](mc_result status) {
            read->Stop();
            const ffi::CompletionError error(status, "Read mixed queue metadata");
            callback(status, status == MC_OK ? read->output.release() : nullptr, error.Get(), data);
        };
        return context->mainDispatcher->Read(std::move(start), std::move(completion), request, owner);
    }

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
