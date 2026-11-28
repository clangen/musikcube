#include "library-operations.h"
#include "library-catalog-request.h"
#include "managed-query-submit.h"
#include <musikcore/db/Connection.h>
#include <musikcore/db/ScopedQueryCancellation.h>
#include <musikcore/library/query/AllCategoriesQuery.h>
#include <musikcore/library/query/CategoryListQuery.h>

using namespace musik::core;
using namespace musik::core::ffi;
using musik::core::library::LibraryView;
namespace query = musik::core::library::query;

namespace {
    query::QueryBase::MatchType categoryMatch(mc_track_search_mode mode) {
        using Match = query::QueryBase::MatchType;
        return mode == MC_TRACK_SEARCH_REGEX ? Match::Regex : Match::Substring;
    }

    template<typename Result, typename Command, typename Convert, typename Completion>
    mc_result submitCategoryRead(const LibraryView& view, mc_context* context, const char* operation,
        std::shared_ptr<Command> command, Convert convert, Completion completion, void* data, mc_request_id* request,
        std::shared_ptr<musik::core::library::LibraryScopeState> scope = {})
    {
        if (view.NativeBackend()) {
            return detail::submitManaged<Result>(view, context, operation, std::move(command), std::move(convert),
                std::move(completion), data, request, RequestEffect::Read, std::move(scope));
        }
        if (view.Kind() != musik::core::LibraryBackend::Type::Local) {
            return MC_ERROR_UNSUPPORTED;
        }

        const auto snapshot = scope ? scope->Capture() : nullptr;
        if (snapshot) {
            command->SetScope(*snapshot);
        }
        return detail::submitLibraryRequest<Result>(
            context, operation,
            [path = view.Locator() + "/musik.db", command, convert](
                auto& output, const std::atomic_bool& canceled) -> mc_result {
                if (canceled.load()) {
                    return MC_ERROR_CANCELLED;
                }
                db::Connection connection;
                if (connection.Open(path, db::Connection::ReadOnly) != db::Okay) {
                    return MC_ERROR_IO;
                }
                db::ScopedQueryCancellation interrupt(connection.NativeHandle(), canceled);
                if (!command->Run(connection)) {
                    return MC_ERROR_IO;
                }
                return convert(*command, output);
            },
            completion, data, request, nullptr, scope, snapshot);
    }

    /* keep the query strings alive while the callback borrows their C views. */
    template<typename Entry> struct CategoryResult {
        std::shared_ptr<const query::CategoryValues> values;
        std::vector<Entry> entries;
    };
}

namespace musik { namespace core { namespace library {
    mc_result ListCategoryFields(const LibraryView& view, mc_context* context,
        mc_category_fields_completion_fn completion, void* data, mc_request_id* request)
    {
        using Fields = CategoryResult<mc_string_view>;
        return submitCategoryRead<Fields>(
            view, context, "List category types", std::make_shared<query::AllCategoriesQuery>(),
            [](query::AllCategoriesQuery& command, std::unique_ptr<Fields>& output) {
                output = std::make_unique<Fields>();
                output->values = command.GetResult();
                output->entries.reserve(output->values->size());
                for (const auto& row : *output->values) {
                    output->entries.push_back({
                        .data = row.value.data(),
                        .length = row.value.size(),
                    });
                }
                return MC_OK;
            },
            [completion](mc_result status, Fields* fields, const mc_error* error, void* user) {
                const std::unique_ptr<Fields> owned(fields);
                completion(status, fields ? fields->entries.data() : nullptr, fields ? fields->entries.size() : 0,
                    error, user);
            },
            data, request);
    }

    mc_result QueryCategories(const LibraryView& view, mc_context* context, std::string field, std::string filter,
        mc_track_search_mode mode, std::string search, mc_track_search_mode trackMode,
        query::category::PredicateList selections, int64_t anchor, size_t offset, size_t limit,
        mc_category_page_completion_fn completion, void* data, mc_request_id* request)
    {
        using Entries = CategoryResult<mc_category_entry>;
        auto command =
            std::make_shared<query::CategoryListQuery>(categoryMatch(mode), field, std::move(selections), filter);
        command->SetTrackFilter(std::move(search), categoryMatch(trackMode));
        command->SetPage(anchor, offset, limit);
        return submitCategoryRead<Entries>(
            view, context, "List category page", command,
            [](query::CategoryListQuery& query, std::unique_ptr<Entries>& output) {
                output = std::make_unique<Entries>();
                output->values = query.GetResult();
                output->entries.reserve(output->values->size());
                for (const auto& row : *output->values) {
                    output->entries.push_back({
                        .key = row.id,
                        .value = {
                            .data = row.value.data(),
                            .length = row.value.size(),
                        },
                    });
                }
                return MC_OK;
            },
            [command, completion](mc_result status, Entries* entries, const mc_error* error, void* user) {
                const std::unique_ptr<Entries> owned(entries);
                if (!entries) {
                    completion(status, nullptr, error, user);
                    return;
                }
                const mc_category_page page {
                    .entries = entries->entries.data(),
                    .count = entries->entries.size(),
                    .total = command->GetTotal(),
                    .anchor_index = command->GetAnchorIndex(),
                };
                completion(status, &page, error, user);
            },
            data, request, view.GetScopeState());
    }
} } }
