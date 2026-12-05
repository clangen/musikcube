#include "library-operations.h"
#include "library-category-backend.h"
#include "async-library-read.h"
#include "managed-query-submit.h"
#include "../common/library-filter.h"
#include <musikcore/db/Connection.h>
#include <musikcore/db/ScopedQueryCancellation.h>
#include <musikcore/library/query/AllCategoriesQuery.h>
#include <musikcore/library/query/CategoryListQuery.h>
#ifndef MUSIKCORE_ABI_TEST_WITHOUT_PLAYBACK
#include <musikcore/library/query/AlbumListQuery.h>
#include <musikcore/library/query/LyricsQuery.h>
#include <musikcore/library/query/SourceListQuery.h>
#endif
#include <deque>

using namespace musik::core;
using namespace musik::core::ffi;
using musik::core::library::Library;
namespace query = musik::core::library::query;

namespace {
    query::QueryBase::MatchType categoryMatch(mc_track_search_mode mode) {
        using Match = query::QueryBase::MatchType;
        return mode == MC_TRACK_SEARCH_REGEX ? Match::Regex : Match::Substring;
    }

    template<typename View, typename Entry> struct CategoryView {
        View view {};
        std::vector<Entry> rows;
        std::deque<std::string> strings;

        mc_string_view Copy(mc_string_view value) {
            const auto& stored = this->strings.emplace_back(value.data ? value.data : "", value.length);
            return { stored.data(), stored.size() };
        }
    };

    template<typename DTO, typename Convert>
    mc_result copyCategoryRows(DTO source, auto* rows, Convert convert, library::LibraryBackendResult& output) {
        using Entry = std::remove_cv_t<std::remove_pointer_t<decltype(rows)>>;
        if ((source.count && !rows) || source.count > static_cast<size_t>(PTRDIFF_MAX) / sizeof(Entry) ||
            (rows && reinterpret_cast<uintptr_t>(rows) % alignof(Entry)))
        {
            return MC_ERROR_PLUGIN;
        }
        auto owned = std::make_shared<CategoryView<DTO, Entry>>();
        owned->view = source;
        owned->rows.reserve(source.count);
        for (size_t i = 0; i < source.count; ++i) {
            auto entry = rows[i];
            if (!convert(entry, *owned)) {
                return MC_ERROR_PLUGIN;
            }
            owned->rows.push_back(entry);
        }
        if constexpr (std::is_same_v<DTO, mc_library_category_fields>) {
            owned->view.fields = owned->rows.data();
        }
        else {
            owned->view.entries = owned->rows.data();
        }
        output = std::shared_ptr<void>(owned, &owned->view);
        return MC_OK;
    }

    template<typename DTO> const DTO* categoryPayload(const auto& envelope) {
        if (!envelope.payload || envelope.payload_size != sizeof(DTO) ||
            reinterpret_cast<uintptr_t>(envelope.payload) % alignof(DTO))
        {
            return nullptr;
        }
        return static_cast<const DTO*>(envelope.payload);
    }

    mc_string_view categoryText(const std::string& value) {
        return { value.data(), value.size() };
    }

    template<typename Command, typename Convert>
    mc_result queueBrowseQuery(const Library& view, mc_context* context, std::shared_ptr<Command> command,
        Convert convert, library::LibraryBackendCompletion completion, mc_request_id* request,
        const mc_library_scope* explicitScope, const void* owner, bool scoped = true)
    {
        const auto scope = scoped ? view.GetScopeState() : nullptr;
        const auto snapshot = scope ? scope->Capture() : nullptr;
        if (explicitScope) {
            query::LibraryQueryScope requested;
            const auto status = copyLibraryScope(explicitScope, requested);
            if (status != MC_OK) {
                return status;
            }
            command->SetScope(requested);
        }
        else if (snapshot) {
            command->SetScope(*snapshot);
        }
        constexpr auto operation = "Read category data";
        using Result = library::LibraryBackendResult;
        const auto collect = [convert = std::move(convert)](Command& completed, std::unique_ptr<Result>& output) {
            output = std::make_unique<Result>();
            return convert(completed, *output);
        };
        auto deliver = [completion = std::move(completion)](mc_result status, Result* result, const mc_error* error, void*) {
            const std::unique_ptr<Result> owned(result);
            completion(status, result ? std::move(*result) : Result {}, error);
        };
        if (view.Service()) {
            return detail::submitManaged<Result>(view, context, operation, std::move(command), collect,
                std::move(deliver), nullptr, request, RequestEffect::Read, scope, owner, snapshot);
        }
        if (view.Kind() != musik::core::LibraryService::Type::Local) {
            return MC_ERROR_UNSUPPORTED;
        }
        return detail::submitAsyncLibraryRead<Result>(context, operation,
            [path = view.Locator() + "/musik.db", command = std::move(command), collect](
                auto& output, const std::atomic_bool& canceled) -> mc_result {
                if (canceled.load()) {
                    return MC_ERROR_CANCELLED;
                }
                db::Connection connection;
                if (connection.Open(path, db::Connection::ReadOnly) != db::Okay) {
                    return MC_ERROR_IO;
                }
                db::ScopedQueryCancellation interrupt(connection.NativeHandle(), canceled);
                return command->Run(connection) ? collect(*command, output) : MC_ERROR_IO;
            }, std::move(deliver), nullptr, request, owner, scope, snapshot);
    }

    mc_result makePredicates(const mc_library_filter& filter, std::string& term,
        query::category::PredicateList& predicates)
    {
        std::vector<query::CategorySelection> selections;
        const auto status = copyLibraryFilter(filter, term, selections);
        if (status != MC_OK) {
            return status;
        }
        for (auto& selection : selections) {
            predicates.emplace_back(std::move(selection.field), selection.key);
        }
        return MC_OK;
    }

    bool validCategoryRange(size_t offset, size_t limit) {
        return offset <= static_cast<size_t>(INT64_MAX) && limit <= MC_CATEGORY_QUERY_MAX_LIMIT && (limit || !offset);
    }

    std::shared_ptr<void> ownLyrics(std::string text) {
        struct Lyrics {
            std::string text;
            mc_string_view view;
        };
        auto owned = std::make_shared<Lyrics>();
        owned->text = std::move(text);
        owned->view = categoryText(owned->text);
        return std::shared_ptr<void>(owned, &owned->view);
    }
}

namespace musik { namespace core { namespace library {
    mc_result CopyBackendCategories(const mc_library_result& result, LibraryBackendResult& output) {
        const auto copyText = [](mc_string_view& value, auto& owner) {
            if (!valid_text(value)) {
                return false;
            }
            value = owner.Copy(value);
            return true;
        };
        if (result.operation == MC_LIBRARY_OPERATION_LIST_CATEGORY_FIELDS) {
            const auto* fields = categoryPayload<mc_library_category_fields>(result);
            return fields ? copyCategoryRows(*fields, fields->fields, copyText, output) : MC_ERROR_PLUGIN;
        }
        if (result.operation == MC_LIBRARY_OPERATION_QUERY_CATEGORIES) {
            const auto* page = categoryPayload<mc_library_category_page>(result);
            if (!page || page->count > page->total ||
                (page->anchor_index != SIZE_MAX && page->anchor_index >= page->total))
            {
                return MC_ERROR_PLUGIN;
            }
            return copyCategoryRows(*page, page->entries, [&](auto& entry, auto& owner) {
                return entry.key >= 0 && entry.source_id >= -1 &&
                    copyText(entry.value, owner) && copyText(entry.type, owner);
            }, output);
        }
        if (result.operation == MC_LIBRARY_OPERATION_LIST_ALBUMS) {
            const auto* albums = categoryPayload<mc_library_album_list>(result);
            if (!albums || albums->count > albums->total) {
                return MC_ERROR_PLUGIN;
            }
            return copyCategoryRows(*albums, albums->entries, [&](auto& entry, auto& owner) {
                return entry.id >= 0 && copyText(entry.title, owner) && copyText(entry.artist, owner);
            }, output);
        }
        if (result.operation == MC_LIBRARY_OPERATION_LIST_SOURCES) {
            const auto* sources = categoryPayload<mc_library_source_list>(result);
            return sources ? copyCategoryRows(*sources, sources->entries, [&](auto& entry, auto& owner) {
                return entry.id >= 0 && entry.label.length && copyText(entry.label, owner);
            }, output) : MC_ERROR_PLUGIN;
        }
        if (result.operation == MC_LIBRARY_OPERATION_READ_LYRICS) {
            const auto* lyrics = categoryPayload<mc_string_view>(result);
            if (!lyrics || !valid_text(*lyrics)) {
                return MC_ERROR_PLUGIN;
            }
            output = ownLyrics(std::string(lyrics->data ? lyrics->data : "", lyrics->length));
            return MC_OK;
        }
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result HandleLibraryBrowse(Library::Shared view, mc_context* context,
        const mc_library_request& request, LibraryBackendCompletion completion,
        mc_request_id* id, const void* owner)
    {
        if (request.operation == MC_LIBRARY_OPERATION_LIST_CATEGORY_FIELDS) {
            if (request.payload || request.payload_size) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            return queueBrowseQuery(*view, context, std::make_shared<query::AllCategoriesQuery>(),
                [](auto& query, auto& result) {
                    const auto values = query.GetResult();
                    std::vector<mc_string_view> fields;
                    fields.reserve(values->size());
                    for (const auto& value : *values) {
                        fields.push_back(categoryText(value.value));
                    }
                    const mc_library_category_fields output { fields.data(), fields.size() };
                    return CopyBackendCategories({
                        sizeof(mc_library_result), MC_LIBRARY_QUERY_VERSION_1,
                        MC_LIBRARY_OPERATION_LIST_CATEGORY_FIELDS, MC_OK, &output, sizeof(output)
                    }, result);
                }, std::move(completion), id, request.scope, owner, false);
        }
        if (request.operation == MC_LIBRARY_OPERATION_QUERY_CATEGORIES) {
            const auto* input = categoryPayload<mc_library_category_query>(request);
            if (!input || !valid_text(input->field, false) || !valid_text(input->name_filter) ||
                input->name_match_mode > MC_TRACK_SEARCH_REGEX || !validCategoryRange(input->offset, input->limit) ||
                (input->anchor_key && (*input->anchor_key < 0 || !input->limit)))
            {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            std::string term;
            query::category::PredicateList predicates;
            const auto status = makePredicates(input->filter, term, predicates);
            if (status != MC_OK) {
                return status;
            }
            auto command = std::make_shared<query::CategoryListQuery>(categoryMatch(input->name_match_mode),
                std::string(input->field.data, input->field.length), std::move(predicates),
                std::string(input->name_filter.data ? input->name_filter.data : "", input->name_filter.length));
            const auto& trackFilter = input->filter.track_filter;
            command->SetTrackFilter(std::string(trackFilter.data ? trackFilter.data : "", trackFilter.length),
                categoryMatch(input->filter.track_match_mode));
            const bool paged = input->limit > 0;
            if (paged) {
                command->SetPage(input->anchor_key ? *input->anchor_key : -1, input->offset, input->limit);
            }
            return queueBrowseQuery(*view, context, command, [paged](auto& query, auto& result) {
                const auto values = query.GetResult();
                std::vector<mc_library_category_entry> entries;
                entries.reserve(values->size());
                for (const auto& row : *values) {
                    entries.push_back({
                        .key = row.id,
                        .value = categoryText(row.value),
                        .type = categoryText(row.type),
                        .source_id = row.sourceId.value_or(-1),
                    });
                }
                const mc_library_category_page output {
                    .entries = entries.data(),
                    .count = entries.size(),
                    .total = paged ? query.GetTotal() : entries.size(),
                    .anchor_index = query.GetAnchorIndex(),
                };
                return CopyBackendCategories({
                    sizeof(mc_library_result), MC_LIBRARY_QUERY_VERSION_1,
                    MC_LIBRARY_OPERATION_QUERY_CATEGORIES, MC_OK, &output, sizeof(output)
                }, result);
            }, std::move(completion), id, request.scope, owner);
        }
#ifndef MUSIKCORE_ABI_TEST_WITHOUT_PLAYBACK
        if (request.operation == MC_LIBRARY_OPERATION_LIST_SOURCES) {
            if (request.payload || request.payload_size) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            return queueBrowseQuery(*view, context, std::make_shared<query::SourceListQuery>(view->Service()),
                [](auto& query, auto& result) {
                    const auto& values = query.GetResult();
                    std::vector<mc_library_source> entries;
                    entries.reserve(values.size());
                    for (const auto& row : values) {
                        entries.push_back({ .id = row.id, .label = categoryText(row.label) });
                    }
                    const mc_library_source_list output { entries.data(), entries.size() };
                    return CopyBackendCategories({
                        sizeof(mc_library_result), MC_LIBRARY_QUERY_VERSION_1,
                        MC_LIBRARY_OPERATION_LIST_SOURCES, MC_OK, &output, sizeof(output)
                    }, result);
                }, std::move(completion), id, request.scope, owner, false);
        }
        if (request.operation == MC_LIBRARY_OPERATION_READ_LYRICS) {
            const auto* input = categoryPayload<mc_string_view>(request);
            if (!input || !valid_text(*input)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto command = std::make_shared<query::LyricsQuery>(std::string(input->data ? input->data : "", input->length));
            return queueBrowseQuery(*view, context, command, [](auto& query, auto& result) {
                result = ownLyrics(query.GetResult());
                return MC_OK;
            }, std::move(completion), id, request.scope, owner, false);
        }
        if (request.operation == MC_LIBRARY_OPERATION_LIST_ALBUMS) {
            const auto* input = categoryPayload<mc_library_album_query>(request);
            if (!input || !valid_text(input->name_filter) || !validCategoryRange(input->offset, input->limit)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto filter = mc_library_filter MC_LIBRARY_FILTER_DEFAULT;
            filter.selections = input->selections;
            filter.selection_count = input->selection_count;
            std::string unused;
            query::category::PredicateList predicates;
            const auto status = makePredicates(filter, unused, predicates);
            if (status != MC_OK) {
                return status;
            }
            auto command = std::make_shared<query::AlbumListQuery>(std::move(predicates),
                std::string(input->name_filter.data ? input->name_filter.data : "", input->name_filter.length));
            const bool paged = input->limit > 0;
            if (paged) {
                command->SetPage(input->offset, input->limit);
            }
            return queueBrowseQuery(*view, context, command, [paged](auto& command, auto& result) {
                const auto values = command.GetResult();
                std::vector<mc_library_album_entry> entries;
                entries.reserve(values->size());
                for (const auto& row : *values) {
                    const auto artist = row.metadata.find(MC_TRACK_FIELD_ALBUM_ARTIST);
                    entries.push_back({
                        .id = row.id,
                        .title = categoryText(row.value),
                        .artist_id = query::AlbumInteger(row, MC_TRACK_FIELD_ALBUM_ARTIST_ID),
                        .artist = artist != row.metadata.end() ? categoryText(artist->second) : mc_string_view {},
                        .thumbnail_id = query::AlbumInteger(row, MC_TRACK_FIELD_THUMBNAIL_ID),
                    });
                }
                const mc_library_album_list output {
                    .entries = entries.data(),
                    .count = entries.size(),
                    .total = paged ? command.GetTotal() : entries.size(),
                };
                return CopyBackendCategories({
                    sizeof(mc_library_result), MC_LIBRARY_QUERY_VERSION_1,
                    MC_LIBRARY_OPERATION_LIST_ALBUMS, MC_OK, &output, sizeof(output)
                }, result);
            }, std::move(completion), id, request.scope, owner);
        }
#endif
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ListCategoryFields(const Library& view, mc_context* context,
        mc_category_fields_completion_fn completion, void* data, mc_request_id* request)
    {
        auto envelope = mc_library_request MC_LIBRARY_REQUEST_DEFAULT;
        envelope.operation = MC_LIBRARY_OPERATION_LIST_CATEGORY_FIELDS;
        return SubmitOperation(view.shared_from_this(), context, envelope,
            [completion, data](mc_result status, LibraryBackendResult value, const mc_error* error) {
                const auto* fields = status == MC_OK ? static_cast<const mc_library_category_fields*>(
                    std::get<std::shared_ptr<void>>(value).get()) : nullptr;
                completion(status, fields ? fields->fields : nullptr, fields ? fields->count : 0, error, data);
            }, request);
    }

    mc_result QueryCategories(const Library& view, mc_context* context, std::string field, std::string filter,
        mc_track_search_mode mode, std::string search, mc_track_search_mode trackMode,
        query::category::PredicateList selections, int64_t anchor, size_t offset, size_t limit,
        mc_category_page_completion_fn completion, void* data, mc_request_id* request)
    {
        std::vector<mc_category_selection> predicates;
        predicates.reserve(selections.size());
        for (const auto& [key, id] : selections) {
            predicates.push_back({ categoryText(key), id });
        }
        const mc_library_category_query query {
            .field = categoryText(field),
            .filter = {
                .track_filter = categoryText(search),
                .track_match_mode = trackMode,
                .selections = predicates.data(),
                .selection_count = predicates.size(),
            },
            .name_filter = categoryText(filter),
            .name_match_mode = mode,
            .anchor_key = anchor >= 0 ? &anchor : nullptr,
            .offset = offset,
            .limit = limit,
        };
        return SubmitOperation(view.shared_from_this(), context,
            BackendRequest(MC_LIBRARY_OPERATION_QUERY_CATEGORIES, query),
            [completion, data](mc_result status, LibraryBackendResult value, const mc_error* error) {
                if (status != MC_OK) {
                    completion(status, nullptr, error, data);
                    return;
                }
                const auto& result = *static_cast<const mc_library_category_page*>(
                    std::get<std::shared_ptr<void>>(value).get());
                std::vector<mc_category_entry> entries;
                entries.reserve(result.count);
                for (size_t i = 0; i < result.count; ++i) {
                    entries.push_back({ .key = result.entries[i].key, .value = result.entries[i].value });
                }
                const mc_category_page page {
                    .entries = entries.data(),
                    .count = entries.size(),
                    .total = result.total,
                    .anchor_index = result.anchor_index,
                };
                completion(MC_OK, &page, nullptr, data);
            }, request);
    }
} } }
