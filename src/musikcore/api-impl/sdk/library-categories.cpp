#include "library-operations.h"
#include "async-library-read.h"
#include "managed-query-submit.h"
#include <musikcore/db/Connection.h>
#include <musikcore/db/ScopedQueryCancellation.h>
#include <musikcore/library/query/AllCategoriesQuery.h>
#include <musikcore/library/query/CategoryListQuery.h>

using namespace musik::core;
using namespace musik::core::ffi;
using musik::core::library::Library;
namespace query = musik::core::library::query;

namespace {
    query::QueryBase::MatchType categoryMatch(mc_track_search_mode mode) {
        using Match = query::QueryBase::MatchType;
        return mode == MC_TRACK_SEARCH_REGEX ? Match::Regex : Match::Substring;
    }

    template<typename Result, typename Command, typename Convert, typename Callback>
    mc_result readCategories(const LibraryRequestContext& requestContext, std::shared_ptr<Command> command,
        Convert convert, Callback callback, mc_request_id* request)
    {
        if (requestContext.library->Service()) {
            return detail::readQuery<Result>(requestContext, std::move(command), std::move(convert),
                std::move(callback), request);
        }
        if (requestContext.library->Kind() != musik::core::LibraryService::Type::Local) {
            return MC_ERROR_UNSUPPORTED;
        }
        if (requestContext.sourceFilter) {
            command->SetScope(requestContext.sourceFilter->Sources());
        }
        auto read = [path = requestContext.library->Locator() + "/musik.db", command, convert](
            auto& output, std::stop_token stop) -> mc_result
        {
            db::Connection connection;
            if (connection.Open(path, db::Connection::ReadOnly) != db::Okay) {
                return MC_ERROR_IO;
            }
            db::ScopedQueryCancellation interrupt(connection.NativeHandle(), stop);
            return command->Run(connection) ? convert(*command, output) : MC_ERROR_IO;
        };

        auto completion = std::move(callback);

        return detail::readLibrary<Result>(requestContext, read, completion, request);
    }

    /* keep the query strings alive while the callback borrows their C views. */
    template<typename Entry> struct CategoryResult {
        std::shared_ptr<const query::CategoryValues> values;
        std::vector<Entry> entries;
    };
}

namespace musik { namespace core { namespace library {
    mc_result ListCategoryFields(const LibraryRequestContext& requestContext,
        mc_category_fields_completion_fn callback, void* data, mc_request_id* request)
    {
        using Fields = CategoryResult<mc_string_view>;
        auto command = std::make_shared<query::AllCategoriesQuery>();
        auto collect = [](query::AllCategoriesQuery& command, std::unique_ptr<Fields>& output) {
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
        };

        auto receive = [callback](mc_result status, Fields* fields, const mc_error* error, void* user) {
                const std::unique_ptr<Fields> owned(fields);
                callback(status, fields ? fields->entries.data() : nullptr, fields ? fields->entries.size() : 0,
                    error, user);
            };
        auto completion = ffi::detail::libraryCompletion("List category types", receive, data);

        return readCategories<Fields>(requestContext, command, collect, completion, request);
    }

    mc_result QueryCategories(const LibraryRequestContext& requestContext, std::string field, std::string filter,
        mc_track_search_mode mode, std::string search, mc_track_search_mode trackMode,
        query::category::PredicateList selections, int64_t anchor, size_t offset, size_t limit,
        mc_category_page_completion_fn callback, void* data, mc_request_id* request)
    {
        using Entries = CategoryResult<mc_category_entry>;
        auto command =
            std::make_shared<query::CategoryListQuery>(categoryMatch(mode), field, std::move(selections), filter);
        command->SetTrackFilter(std::move(search), categoryMatch(trackMode));
        command->SetPage(anchor, offset, limit);
        auto collect = [](query::CategoryListQuery& query, std::unique_ptr<Entries>& output) {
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
        };

        auto receive = [command, callback](mc_result status, Entries* entries, const mc_error* error, void* user) {
                const std::unique_ptr<Entries> owned(entries);
                if (!entries) {
                    callback(status, nullptr, error, user);
                    return;
                }
                const mc_category_page page {
                    .entries = entries->entries.data(),
                    .count = entries->entries.size(),
                    .total = command->GetTotal(),
                    .anchor_index = command->GetAnchorIndex(),
                };
                callback(status, &page, error, user);
            };
        auto completion = ffi::detail::libraryCompletion("List category page", receive, data);

        return readCategories<Entries>(requestContext.WithSourceFilter(), command, collect, completion, request);
    }
} } }
