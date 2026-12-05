#include "library-operations.h"
#include "library-operation-submit.h"
#include "library-category-backend.h"
#include <musikcore/library/QueryBase.h>
#include "library-track-reads.h"
#include "async-library-read.h"
#include "scoped-library-request.h"
#include "request.h"
#include "../common/library-filter.h"
#include "../common/error.h"
#include "../common/primitives.h"
#include <algorithm>
#include <future>

namespace query = musik::core::library::query;
using namespace musik::core::ffi;

namespace {
    using musik::core::library::Library;

    template<typename T, typename Envelope> const T* payloadOf(const Envelope& envelope) {
        if (!envelope.payload || envelope.payload_size != sizeof(T) ||
            reinterpret_cast<uintptr_t>(envelope.payload) % alignof(T) != 0)
        {
            return nullptr;
        }
        return static_cast<const T*>(envelope.payload);
    }

    /* the service serializes this read against other library operations. the
    caller keeps the borrowed query and output alive until execution returns. */
    template<typename Read> class TrackReadCommand final : public query::QueryBase {
    public:
        explicit TrackReadCommand(Read read) : read(std::move(read)) {
            this->SetOptions(SuppressCompletionBroadcast);
        }

        std::string Name() override { return "TrackReadCommand"; }

    private:
        bool OnRun(musik::core::db::Connection&) override { return this->read(); }

        Read read;
    };

    template<typename Read>
    bool runLocalRead(const Library& view, Read read) {
        if (const auto& backend = view.Service()) {
            const auto command = std::make_shared<TrackReadCommand<Read>>(std::move(read));
            return backend->EnqueueAndWait(command, musik::core::kWaitIndefinite) &&
                command->GetStatus() == musik::core::db::IQuery::Finished;
        }
        return read();
    }

    template<typename Result> auto completeRead(musik::core::library::LibraryBackendCompletion completion) {
        return [completion = std::move(completion)](mc_result status, Result* result, const mc_error* error, void*) {
            completion(status, std::unique_ptr<Result>(result), error);
        };
    }

    bool copyProjection(const mc_string_view* fields, size_t count, std::vector<std::string>& names) {
        if (count > MC_TRACK_QUERY_MAX_FIELDS || (count && !fields)) {
            return false;
        }
        for (size_t i = 0; i < count; ++i) {
            if (!valid_text(fields[i], false)) {
                return false;
            }
            names.emplace_back(fields[i].data, fields[i].length);
        }
        return true;
    }

    mc_result readPage(const Library& view, const query::TrackPageQuery& query,
        std::unique_ptr<mc_track_page>& output, const std::atomic_bool& canceled, bool onLibraryWorker = false)
    {
        auto page = std::unique_ptr<mc_track_page>(new mc_track_page);
        const auto read = [&] { return view.Reader()->Run(query, *page, canceled); };
        if (!(onLibraryWorker ? read() : runLocalRead(view, read))) {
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

    template<typename Read, typename Completion>
    mc_result enqueueLocalPageRead(const musik::core::LibraryService::Shared& service, mc_context* context, Read read,
        Completion completion, void* data, mc_request_id* request, const void* owner,
        std::shared_ptr<musik::core::library::LibraryScopeState> scope = {},
        std::shared_ptr<const query::LibraryQueryScope> snapshot = {})
    {
        /* a controller's context worker can be waiting for this server's queue
           response. let the library worker execute the page in that case. */
        struct Pending {
            std::unique_ptr<mc_track_page> page;
            mc_result status { MC_ERROR_IO };
        };
        const auto pending = std::make_shared<Pending>();
        const auto canceled = std::make_shared<std::atomic_bool>(false);
        const auto scopeRequest = scope ? ScopedLibraryRequest::Create(scope, snapshot) : nullptr;
        auto perform = [pending, canceled, scopeRequest, read = std::move(read)] {
            pending->status = exception_barrier(nullptr, [&] {
                if (canceled->load() || (scopeRequest && !scopeRequest->IsCurrent())) {
                    return static_cast<mc_result>(MC_ERROR_CANCELLED);
                }
                return read(pending->page, *canceled, true);
            });
            return true;
        };
        const auto command = std::make_shared<TrackReadCommand<decltype(perform)>>(std::move(perform));
        std::function<void(mc_result)> finish;
        const auto admitted = reserve_external_request(context, [pending, scopeRequest, completion = std::move(completion)](
            mc_result status, void* data) {
            status = scopeRequest ? scopeRequest->CompletionStatus(status) : status;
            const CompletionError error(status, "Read track details");
            completion(status, status == MC_OK ? pending->page.release() : nullptr, error.Get(), data);
        }, data, request, finish, RequestEffect::Read, canceled, owner);
        if (admitted != MC_OK) {
            return admitted;
        }
        if (scopeRequest) {
            scopeRequest->Bind(context, *request);
        }
        const auto queued = exception_barrier(nullptr, [&]() -> mc_result {
            return service->Enqueue(command, [pending, finish](const auto& command) {
                finish(command->GetStatus() == musik::core::db::IQuery::Finished ? pending->status : MC_ERROR_IO);
            }) ? MC_OK : MC_ERROR_IO;
        });
        if (queued != MC_OK) {
            finish(queued);
        }
        return MC_OK;
    }

    mc_result openSearch(const Library::Shared& library,
        const query::TrackSearchQuery& query,
        std::unique_ptr<mc_track_list>& output, const std::atomic_bool& canceled) {
        std::shared_ptr<const TrackListData> result;
        if (!runLocalRead(*library, [&] { return library->Reader()->Run(query, result, library, canceled); })) {
            return MC_ERROR_IO;
        }
        output.reset(new mc_track_list { std::move(result) });
        return MC_OK;
    }

}

namespace musik { namespace core { namespace library {
    mc_result ReadPageNow(const Library& view, const query::TrackPageQuery& query, query::ProjectedTrackPage& page,
        const std::atomic_bool& canceled)
    {
        if (!view.Service() || !view.Reader()) {
            return MC_ERROR_UNSUPPORTED;
        }
        return runLocalRead(view, [&] { return view.Reader()->Run(query, page, canceled); }) ? MC_OK : MC_ERROR_IO;
    }

    static mc_result queryTracks(const Library& view, mc_context* context, query::TrackPageQuery query,
        ffi::detail::TrackPageCompletion completion, void* data, mc_request_id* request,
        const mc_library_scope* requestedScope, const void* owner)
    {
        const auto scope = view.GetScopeState();
        const auto snapshot = scope->Capture();
        if (requestedScope) {
            const auto status = ffi::copyLibraryScope(requestedScope, query.scope);
            if (status != MC_OK) {
                return status;
            }
        }
        else {
            query.scope = *snapshot;
        }
        if (!view.Reader()) {
            if (!view.Service()) {
                return MC_ERROR_UNSUPPORTED;
            }
            return ffi::detail::QueryRemoteTracks(view.shared_from_this(), context, query, std::move(completion),
                data, request, snapshot, owner);
        }
        auto read = [instance = view.shared_from_this(), command = std::move(query)](
            auto& page, const auto& cancelled, bool onLibraryWorker) {
            return readPage(*instance, command, page, cancelled, onLibraryWorker);
        };
        if (owner && view.Service()) {
            return enqueueLocalPageRead(view.Service(), context, std::move(read), std::move(completion),
                data, request, owner, scope, snapshot);
        }
        return ffi::detail::submitAsyncLibraryRead<mc_track_page>(context, "Read track details",
            [read = std::move(read)](auto& page, const auto& cancelled) { return read(page, cancelled, false); },
            std::move(completion), data, request, owner, scope, snapshot);
    }

    mc_result HandleTrackRead(Library::Shared view, mc_context* context, const mc_library_request& envelope,
        LibraryBackendCompletion completion, mc_request_id* request, const void* owner)
    {
        switch (envelope.operation) {
        case MC_LIBRARY_OPERATION_QUERY_TRACKS: {
            const auto* input = payloadOf<mc_track_query>(envelope);
            std::vector<std::string> fields;
            if (!input || input->struct_size != sizeof(*input) || !input->field_count ||
                !copyProjection(input->fields, input->field_count, fields) ||
                input->offset > INT64_MAX || !input->limit || input->limit > MC_TRACK_QUERY_MAX_LIMIT)
            {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            if (input->flags) {
                return MC_ERROR_UNSUPPORTED;
            }
            query::TrackPageQuery command("", std::move(fields), input->offset, input->limit);
            const auto status = copyLibraryFilter(input->filter, command.search, command.selections);
            if (status != MC_OK) {
                return status;
            }
            command.includeTotal = true;
            command.matchMode = input->filter.track_match_mode == MC_TRACK_SEARCH_REGEX
                ? query::TrackMatchMode::Regex
                : query::TrackMatchMode::Substring;
            return queryTracks(*view, context, std::move(command), completeRead<mc_track_page>(std::move(completion)),
                nullptr, request, envelope.scope, owner);
        }
        case MC_LIBRARY_OPERATION_READ_TRACKS: {
            const auto* input = payloadOf<mc_library_read_tracks>(envelope);
            std::vector<std::string> fields;
            if (!input || !input->field_count || !copyProjection(input->fields, input->field_count, fields) ||
                !valid_ids(input->ids, input->count))
            {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            std::vector<int64_t> ids;
            if (input->count) {
                ids.assign(input->ids, input->ids + input->count);
            }
            if (!view->Reader()) {
                if (!view->Service() || input->include_hidden) {
                    return MC_ERROR_UNSUPPORTED;
                }
                const auto count = ids.size();
                auto callback = std::make_unique<LibraryBackendCompletion>(std::move(completion));
                const auto status = ReadPage(*view, context, std::move(ids), std::move(fields), input->keep_missing,
                    [](mc_result status, mc_track_page* output, const mc_error* error, void* userData) {
                        std::unique_ptr<LibraryBackendCompletion> callback(static_cast<LibraryBackendCompletion*>(userData));
                        completeRead<mc_track_page>(std::move(*callback))(status, output, error, nullptr);
                    }, callback.get(), request, owner, count);
                if (status == MC_OK) {
                    callback.release();
                }
                return status;
            }
            const auto visibility = input->include_hidden
                ? query::TrackVisibility::IncludeHidden
                : query::TrackVisibility::VisibleOnly;
            auto read = [view, ids = std::move(ids), fields = std::move(fields), visibility,
                keepMissing = input->keep_missing](auto& page, const auto& cancelled, bool onLibraryWorker) -> mc_result {
                if (ids.empty()) {
                    page = std::make_unique<mc_track_page>();
                    page->names = fields;
                    return MC_OK;
                }
                const auto status = readPage(*view, { "", fields, 0, ids.size(), ids.data(), keepMissing, visibility },
                    page, cancelled, onLibraryWorker);
                if (status == MC_OK) {
                    page->total = ids.size();
                }
                return status;
            };
            if (owner && view->Service()) {
                return enqueueLocalPageRead(view->Service(), context, std::move(read),
                    completeRead<mc_track_page>(std::move(completion)), nullptr, request, owner);
            }
            return ffi::detail::submitAsyncLibraryRead<mc_track_page>(context, "Read track details",
                [read = std::move(read)](auto& page, const auto& cancelled) { return read(page, cancelled, false); },
                completeRead<mc_track_page>(std::move(completion)), nullptr, request, owner);
        }
        case MC_LIBRARY_OPERATION_READ_TRACK_LIST: {
            const auto* input = payloadOf<mc_library_read_track_list>(envelope);
            if (!input || !input->tracks || !input->tracks->data || input->range.struct_size != sizeof(mc_track_range)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            const auto& data = *input->tracks->data;
            const auto& origin = data.library;
            if (input->include_hidden && (!origin || !origin->SameLibrary(*view))) {
                return MC_ERROR_UNSUPPORTED;
            }
            if (origin && origin->Kind() == LibraryService::Type::Provider &&
                (input->include_hidden || !data.readDisplayPage))
            {
                if (!input->include_hidden && input->range.limit > MC_TRACK_QUERY_MAX_LIMIT) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                const auto start = std::min(input->range.offset, data.ids.size());
                const auto available = data.ids.size() - start;
                const auto fallback = input->include_hidden ? available : size_t(MC_TRACK_QUERY_DEFAULT_LIMIT);
                const auto count = std::min(input->range.limit ? input->range.limit : fallback, available);
                const mc_string_view title { MC_TRACK_FIELD_TITLE, sizeof(MC_TRACK_FIELD_TITLE) - 1 };
                const mc_library_read_tracks payload {
                    .ids = count ? data.ids.data() + start : nullptr,
                    .count = count,
                    .fields = input->range.field_count ? input->range.fields : &title,
                    .field_count = input->range.field_count ? input->range.field_count : 1,
                    .keep_missing = true,
                    .include_hidden = input->include_hidden,
                };
                return SubmitOperation(origin, context, BackendRequest(MC_LIBRARY_OPERATION_READ_TRACKS, payload),
                    [completion = std::move(completion), total = data.ids.size()](mc_result status,
                        LibraryBackendResult result, const mc_error* error) {
                        if (status == MC_OK) {
                            std::get<std::unique_ptr<mc_track_page>>(result)->total = total;
                        }
                        completion(status, std::move(result), error);
                    }, request, {}, owner);
            }
            const auto callback = [](mc_result status, mc_track_page* output, const mc_error* error, void* userData) {
                std::unique_ptr<LibraryBackendCompletion> callback(static_cast<LibraryBackendCompletion*>(userData));
                completeRead<mc_track_page>(std::move(*callback))(status, output, error, nullptr);
            };
            auto pending = std::make_unique<LibraryBackendCompletion>(std::move(completion));
            mc_result status;
            if (input->include_hidden) {
                if (!origin->Reader()) {
                    return MC_ERROR_UNSUPPORTED;
                }
                std::vector<std::string> fields;
                if (!copyProjection(input->range.fields, input->range.field_count, fields)) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                if (fields.empty()) {
                    fields.emplace_back(MC_TRACK_FIELD_TITLE);
                }
                const auto& ids = input->tracks->data->ids;
                const auto start = std::min(input->range.offset, ids.size());
                const auto available = ids.size() - start;
                const auto count = input->range.limit ? std::min(input->range.limit, available) : available;
                status = ReadPage(*origin, context, { ids.begin() + start, ids.begin() + start + count }, std::move(fields),
                    true, callback, pending.get(), request, owner, ids.size(), query::TrackVisibility::IncludeHidden);
            }
            else {
                status = read_track_list_scoped(context, input->tracks, &input->range, callback, pending.get(), request, owner);
            }
            if (status == MC_OK) {
                pending.release();
            }
            return status;
        }
        case MC_LIBRARY_OPERATION_CATEGORY_TRACKS:
        case MC_LIBRARY_OPERATION_DIRECTORY_TRACKS:
            break;
        default:
            return MC_ERROR_UNSUPPORTED;
        }

        return HandleTrackListQuery(std::move(view), context, envelope, std::move(completion), request, owner);
    }

    mc_result DispatchBuiltinLibraryRequest(Library::Shared view, mc_context* context,
        const mc_library_request& requestEnvelope, LibraryBackendCompletion completion, mc_request_id* request, LibraryBackendCopy, const void* owner)
    {
        if (view->Reader() && view->Service() && !view->ConfiguredId().empty()) {
            if (!view->IsOpen()) return MC_ERROR_STALE_SNAPSHOT;
            /* close can run after the worker finishes and before dispatch delivers its result. */
            completion = [view, deliver = std::move(completion)](
                mc_result status, LibraryBackendResult result, const mc_error* error) {
                if (status == MC_OK && !view->IsOpen()) {
                    const ffi::CompletionError stale(MC_ERROR_STALE_SNAPSHOT, "Library closed");
                    deliver(MC_ERROR_STALE_SNAPSHOT, {}, stale.Get());
                }
                else {
                    deliver(status, std::move(result), error);
                }
            };
        }

        if (requestEnvelope.struct_size != sizeof(requestEnvelope)) return MC_ERROR_INVALID_ARGUMENT;
        if (requestEnvelope.version != MC_LIBRARY_QUERY_VERSION_1) return MC_ERROR_UNSUPPORTED;
        if (requestEnvelope.operation == MC_LIBRARY_OPERATION_READ_THUMBNAIL) {
            const auto* value = payloadOf<int64_t>(requestEnvelope);
            if (!value || *value <= 0) return MC_ERROR_INVALID_ARGUMENT;
            return QueueThumbnailRead(std::move(view), context, *value, std::move(completion), request, owner);
        }
        switch (requestEnvelope.operation) {
            case MC_LIBRARY_OPERATION_QUERY_TRACKS:
            case MC_LIBRARY_OPERATION_READ_TRACKS:
            case MC_LIBRARY_OPERATION_CATEGORY_TRACKS:
            case MC_LIBRARY_OPERATION_DIRECTORY_TRACKS:
            case MC_LIBRARY_OPERATION_READ_TRACK_LIST:
                return HandleTrackRead(std::move(view), context, requestEnvelope, std::move(completion), request, owner);
            case MC_LIBRARY_OPERATION_QUERY_CATEGORIES:
            case MC_LIBRARY_OPERATION_LIST_CATEGORY_FIELDS:
            case MC_LIBRARY_OPERATION_LIST_ALBUMS:
            case MC_LIBRARY_OPERATION_LIST_SOURCES:
            case MC_LIBRARY_OPERATION_READ_LYRICS:
                return HandleLibraryBrowse(std::move(view), context, requestEnvelope,
                    std::move(completion), request, owner);
            case MC_LIBRARY_OPERATION_TRACK_SEARCH:
                break;
            default:
                return HandleLibraryChangesAndLookups(std::move(view), context, requestEnvelope,
                    std::move(completion), request, owner);
        }
        query::TrackSearchQuery search("", query::TrackMatchMode::Substring, query::TrackSortType::Album);
        const auto* input = payloadOf<mc_library_track_search>(requestEnvelope);
        if (!input || input->options.struct_size != sizeof(input->options) || input->limit < -1 || input->limit == 0 ||
            input->offset < 0 || (input->limit == -1 && input->offset != 0)) return MC_ERROR_INVALID_ARGUMENT;
        search.limit = input->limit;
        search.offset = input->offset;
        const auto selection = ffi::copyLibraryScope(requestEnvelope.scope, search.scope);
        if (selection != MC_OK) return selection;
        const auto validation = ffi::copyTrackSearch(input->options.filter, input->options.order, search);
        if (validation != MC_OK) {
            return validation;
        }

        const auto scope = view->GetScopeState();
        const auto snapshot = scope->Capture();
        if (!requestEnvelope.scope) {
            search.scope = *snapshot;
        }
        auto deliver = [completion = std::move(completion)](
            mc_result status, mc_track_list* tracks, const mc_error* error, void*) {
            LibraryBackendResult result;
            if (tracks) {
                result = std::unique_ptr<mc_track_list>(tracks);
            }
            completion(status, std::move(result), error);
        };
        if (!view->Reader()) {
            if (!view->Service()) {
                return MC_ERROR_UNSUPPORTED;
            }
            return ffi::detail::SearchRemoteTracks(view, context, search, std::move(deliver), request, snapshot, owner);
        }
        if (!context) {
            std::unique_ptr<mc_track_list> tracks;
            const auto status = openSearch(view, search, tracks, std::atomic_bool{false});
            deliver(scope->IsCurrent(snapshot) ? status : MC_ERROR_CANCELLED, tracks.release(), nullptr, nullptr);
            return MC_OK;
        }
        return ffi::detail::submitAsyncLibraryRead<mc_track_list>(
            context, "Search library",
            [view, search = std::move(search)](auto& result, const auto& cancelled) {
                return openSearch(view, search, result, cancelled);
            },
            std::move(deliver), nullptr, request, owner, scope, snapshot);
    }

    LibraryBackendCopy CopyTrackBackendResult(const mc_library_request& envelope) {
        const mc_string_view* fields = nullptr;
        size_t fieldCount = 0, limit = 0;
        if (envelope.operation == MC_LIBRARY_OPERATION_QUERY_TRACKS) {
            if (const auto* input = payloadOf<mc_track_query>(envelope)) {
                fields = input->fields;
                fieldCount = input->field_count;
                limit = input->limit;
            }
        }
        else if (envelope.operation == MC_LIBRARY_OPERATION_READ_TRACKS) {
            if (const auto* input = payloadOf<mc_library_read_tracks>(envelope)) {
                fields = input->fields;
                fieldCount = input->field_count;
                limit = input->count;
            }
        }
        else {
            return {};
        }
        std::vector<std::string> names;
        if (!fieldCount || !copyProjection(fields, fieldCount, names)) {
            return [](const auto&, auto&) { return MC_ERROR_INVALID_ARGUMENT; };
        }
        return [names = std::move(names), limit](const auto& reply, auto& output) -> mc_result {
            const auto* page = payloadOf<mc_library_track_page>(reply);
            if (!page || page->count > limit || page->count > page->total || (page->count && !page->rows)) {
                return MC_ERROR_PLUGIN;
            }
            auto result = std::make_unique<mc_track_page>();
            result->names = names;
            result->total = page->total;
            for (size_t i = 0; i < page->count; ++i) {
                const auto& input = page->rows[i];
                if (input.id <= 0 || input.column_count != names.size() || !input.columns) {
                    return MC_ERROR_PLUGIN;
                }
                query::ProjectedTrackPage::Row row { .id = input.id };
                row.fields.resize(names.size());
                for (size_t column = 0; column < names.size(); ++column) {
                    const auto& source = input.columns[column];
                    if (source.count && !source.values) {
                        return MC_ERROR_PLUGIN;
                    }
                    for (size_t value = 0; value < source.count; ++value) {
                        const auto text = source.values[value];
                        if (!valid_text(text)) {
                            return MC_ERROR_PLUGIN;
                        }
                        row.fields[column].emplace_back(text.data ? text.data : "", text.length);
                    }
                }
                if (input.replay_gain) {
                    row.replayGain = *input.replay_gain;
                }
                result->rows.push_back(std::move(row));
            }
            output = std::move(result);
            return MC_OK;
        };
    }

    static LibraryBackendCopy typedReadCopy(Library::Shared origin, const mc_library_request& envelope) {
        if (auto copy = CopyTrackBackendResult(envelope)) {
            return copy;
        }
        int32_t limit = -1;
        if (envelope.operation == MC_LIBRARY_OPERATION_TRACK_SEARCH) {
            const auto* search = payloadOf<mc_library_track_search>(envelope);
            if (search) limit = search->limit;
        }
        return [origin = std::move(origin), limit](const mc_library_result& reply, LibraryBackendResult& output) -> mc_result {
            if (reply.operation == MC_LIBRARY_OPERATION_READ_THUMBNAIL) {
                const auto* image = payloadOf<mc_byte_view>(reply);
                if (!image || !image->data || !image->length || image->length > MC_LIBRARY_MAX_THUMBNAIL_BYTES) {
                    return MC_ERROR_PLUGIN;
                }
                output = std::vector<uint8_t>(image->data, image->data + image->length);
                return MC_OK;
            }
            switch (reply.operation) {
                case MC_LIBRARY_OPERATION_QUERY_CATEGORIES:
                case MC_LIBRARY_OPERATION_LIST_CATEGORY_FIELDS:
                case MC_LIBRARY_OPERATION_LIST_ALBUMS:
                case MC_LIBRARY_OPERATION_LIST_SOURCES:
                case MC_LIBRARY_OPERATION_READ_LYRICS:
                    return CopyBackendCategories(reply, output);
                case MC_LIBRARY_OPERATION_SAVE_PLAYLIST:
                case MC_LIBRARY_OPERATION_RENAME_PLAYLIST:
                case MC_LIBRARY_OPERATION_DELETE_PLAYLIST:
                case MC_LIBRARY_OPERATION_APPEND_PLAYLIST:
                case MC_LIBRARY_OPERATION_MOVE_PLAYLIST_ROWS:
                case MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ROWS:
                case MC_LIBRARY_OPERATION_SET_TRACK_RATING:
                case MC_LIBRARY_OPERATION_MARK_TRACK_PLAYED:
                case MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ENTRIES: {
                    const auto* value = payloadOf<int64_t>(reply);
                    if (!value || *value < 0 ||
                        (*value == 0 && reply.operation != MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ENTRIES))
                    {
                        return MC_ERROR_PLUGIN;
                    }
                    output = *value;
                    return MC_OK;
                }
                case MC_LIBRARY_OPERATION_TRACK_SEARCH:
                case MC_LIBRARY_OPERATION_CATEGORY_TRACKS:
                case MC_LIBRARY_OPERATION_DIRECTORY_TRACKS:
                case MC_LIBRARY_OPERATION_RESOLVE_EXTERNAL_IDS:
                case MC_LIBRARY_OPERATION_OPEN_PLAYLIST:
                    break;
                default:
                    return MC_ERROR_UNSUPPORTED;
            }
            const auto* page = payloadOf<mc_library_track_search_result>(reply);
            if (!page || !ffi::valid_ids(page->ids, page->count) || (limit >= 0 && page->count > size_t(limit)) ||
                page->album_duration_count > page->count || (page->album_duration_count && (!page->album_durations || !page->album_starts))) {
                return MC_ERROR_PLUGIN;
            }
            const auto& rows = *page;
            std::vector<int64_t> ids, playlistIds;
            if (rows.playlist_track_ids) {
                if ((reply.operation != MC_LIBRARY_OPERATION_OPEN_PLAYLIST &&
                    reply.operation != MC_LIBRARY_OPERATION_CATEGORY_TRACKS) ||
                    !ffi::valid_ids(rows.playlist_track_ids, rows.count))
                {
                    return MC_ERROR_PLUGIN;
                }
                playlistIds.assign(rows.playlist_track_ids, rows.playlist_track_ids + rows.count);
            }
            std::vector<bool> starts;
            std::map<size_t, uint64_t> durations;
            if (rows.count) {
                ids.assign(rows.ids, rows.ids + rows.count);
                if (rows.album_starts) {
                    if (std::any_of(rows.album_starts, rows.album_starts + rows.count, [](uint8_t flag) { return flag > 1; })) {
                        return MC_ERROR_PLUGIN;
                    }
                    starts.assign(rows.album_starts, rows.album_starts + rows.count);
                }
            }
            for (size_t i = 0; i < rows.album_duration_count; ++i) {
                const auto& album = rows.album_durations[i];
                if (album.position >= starts.size() || !starts[album.position] ||
                    (i && rows.album_durations[i - 1].position >= album.position)) {
                    return MC_ERROR_PLUGIN;
                }
                durations.emplace(album.position, album.duration_seconds);
            }
            auto tracks = std::make_unique<mc_track_list>();
            tracks->data = std::make_shared<TrackListData>(std::move(ids), origin,
                std::move(starts), std::move(durations), std::move(playlistIds));
            output = std::move(tracks);
            return MC_OK;
        };
    }

    static mc_result dispatchLibraryRequest(Library::Shared view, mc_context* context, const mc_library_request& envelope,
        LibraryBackendCompletion completion, mc_request_id* request, const void* owner) {
        if (!view) return MC_ERROR_NOT_FOUND;
        if (envelope.operation == MC_LIBRARY_OPERATION_READ_TRACK_LIST) {
            return HandleTrackRead(std::move(view), context, envelope, std::move(completion), request, owner);
        }
        if (view->Kind() != LibraryService::Type::Provider) {
            return view->OperationHandler()(view, context, envelope, std::move(completion), request, {}, owner);
        }
        auto copy = typedReadCopy(view, envelope);
        switch (envelope.operation) {
            case MC_LIBRARY_OPERATION_TRACK_SEARCH:
            case MC_LIBRARY_OPERATION_QUERY_TRACKS:
            case MC_LIBRARY_OPERATION_QUERY_CATEGORIES:
            case MC_LIBRARY_OPERATION_CATEGORY_TRACKS:
            case MC_LIBRARY_OPERATION_DIRECTORY_TRACKS:
            case MC_LIBRARY_OPERATION_LIST_ALBUMS:
                break;
            default:
                return view->OperationHandler()(view, context, envelope, std::move(completion), request, std::move(copy), owner);
        }
        const auto scope = view->GetScopeState();
        const auto snapshot = scope->Capture();
        const auto scoped = ScopedLibraryRequest::Create(scope, snapshot);
        mc_library_scope_snapshot captured(snapshot);
        auto search = envelope;
        if (!search.scope) search.scope = &captured.view;
        const auto status = view->OperationHandler()(view, context, search,
            [scoped, completion = std::move(completion)](mc_result status, LibraryBackendResult value, const mc_error* error) {
                const auto outcome = scoped->CompletionStatus(status);
                if (outcome == status) completion(status, std::move(value), error);
                else {
                    const ffi::CompletionError cancelled(outcome, "Search library");
                    completion(outcome, {}, cancelled.Get());
                }
            }, request, std::move(copy), owner);
        if (context && status == MC_OK) scoped->Bind(context, *request);
        return status;
    }

    mc_result SubmitOperation(Library::Shared view, mc_context* context, const mc_library_request& envelope,
        LibraryBackendCompletion completion, mc_request_id* request, LibraryBackendCopy copy, const void* owner)
    {
        if (!request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *request = 0;
        if (!context || !completion) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return ffi::exception_barrier(nullptr, [&]() -> mc_result {
            if (!view) {
                return MC_ERROR_NOT_FOUND;
            }
            if (copy) return view->OperationHandler()(view, context, envelope, std::move(completion), request, std::move(copy), owner);
            return dispatchLibraryRequest(view, context, envelope, std::move(completion), request, owner);
        });
    }

    mc_result ReadPage(const Library& view, mc_context* context, std::vector<int64_t> ids,
        std::vector<std::string> fields, bool keepMissing, mc_track_query_completion_fn completion, void* data,
        mc_request_id* request, const void* owner, size_t total, query::TrackVisibility visibility) {
        if (!view.Reader()) {
            if (!view.Service()) {
                return MC_ERROR_UNSUPPORTED;
            }
            return ffi::detail::ReadRemotePage(view.shared_from_this(), context, std::move(ids), std::move(fields),
                keepMissing, completion, data, request, owner, total);
        }
        auto read = [instance = view.shared_from_this(), ids = std::move(ids), fields = std::move(fields),
            keepMissing, total, visibility](auto& page, const auto& cancelled, bool onLibraryWorker) -> mc_result {
            if (ids.empty()) {
                page = std::make_unique<mc_track_page>();
                page->names = fields;
                page->total = total;
                return MC_OK;
            }
            const auto status = readPage(*instance, { "", fields, 0, ids.size(), ids.data(), keepMissing, visibility },
                page, cancelled, onLibraryWorker);
            if (status != MC_OK) {
                return status;
            }
            page->total = total;
            return !keepMissing && page->rows.empty() ? MC_ERROR_NOT_FOUND : MC_OK;
        };
        if (owner && view.Service()) {
            return enqueueLocalPageRead(view.Service(), context, std::move(read), completion, data, request, owner);
        }
        return ffi::detail::submitAsyncLibraryRead<mc_track_page>(context, "Read track details",
            [read = std::move(read)](auto& page, const auto& cancelled) { return read(page, cancelled, false); },
            completion, data, request, owner);
    }

    mc_result ExecuteLibraryOperation(Library::Shared view, const mc_library_request& envelope,
        LibraryBackendResult& result)
    {
        result = std::monostate {};
        return ffi::exception_barrier(nullptr, [&]() -> mc_result {
            std::promise<mc_result> done;
            auto finished = done.get_future();
            const auto status = dispatchLibraryRequest(view, nullptr, envelope,
                [&](mc_result outcome, LibraryBackendResult value, const mc_error*) {
                    if (outcome == MC_OK) result = std::move(value);
                    done.set_value(outcome);
                }, nullptr, nullptr);
            return status == MC_OK ? finished.get() : status;
        });
    }
} } }
