#pragma once

#include "primitives.h"
#include <musikcore/library.h>
#include <musikcore/library/query/TrackReadQueries.h>
#include <map>
#include <set>

namespace musik { namespace core { namespace ffi {
    inline mc_result copyLibraryScope(const mc_library_scope* scope, library::query::LibraryQueryScope& value) {
        if (!scope) {
            value = {};
            return MC_OK;
        }
        if (scope->struct_size < sizeof(scope->struct_size)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (scope->struct_size > sizeof(*scope)) {
            return MC_ERROR_UNSUPPORTED;
        }
        const auto* filter = read_option(scope, &mc_library_scope::sources, offsetof(mc_library_scope, sources));
        if (filter) {
            if (filter->struct_size < sizeof(*filter) || filter->count > MC_LIBRARY_SCOPE_MAX_SOURCES ||
                (filter->count && !filter->ids))
            {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            if (filter->struct_size > sizeof(*filter)) {
                return MC_ERROR_UNSUPPORTED;
            }
            std::vector<int32_t> ids;
            for (size_t i = 0; i < filter->count; ++i) {
                if (filter->ids[i] < 0) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                ids.push_back(filter->ids[i]);
            }
            value = library::query::LibraryQueryScope::ForSources(std::move(ids));
        }
        else {
            value = {};
        }
        return MC_OK;
    }

    /* validate and own the common filter before either api submits a query. */
    inline mc_result copyLibraryFilter(const mc_library_filter& filter, std::string& text,
        std::vector<library::query::CategorySelection>& selections)
    {
        if (!valid_text(filter.track_filter) || filter.selection_count > MC_LIBRARY_FILTER_MAX_SELECTIONS ||
            (filter.selection_count && !filter.selections))
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (filter.track_match_mode > MC_TRACK_SEARCH_REGEX) {
            return MC_ERROR_UNSUPPORTED;
        }
        text.assign(filter.track_filter.data ? filter.track_filter.data : "", filter.track_filter.length);
        const auto first = text.find_first_not_of(" \t\n\r\f\v");
        text = first == std::string::npos ? "" : text.substr(first, text.find_last_not_of(" \t\n\r\f\v") - first + 1);
        std::map<std::string, std::set<int64_t>> seen;
        for (size_t i = 0; i < filter.selection_count; ++i) {
            const auto& selection = filter.selections[i];
            if (!valid_text(selection.field, false) || selection.key < 0) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            const std::string key(selection.field.data, selection.field.length);
            auto& keys = seen[key];
            if (seen.size() > MC_LIBRARY_FILTER_MAX_FIELDS) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            if (keys.insert(selection.key).second) {
                selections.push_back({ std::move(key), selection.key });
            }
        }
        return MC_OK;
    }

    inline mc_result copyTrackSearch(
        const mc_library_filter& filter, mc_track_search_order order, library::query::TrackSearchQuery& query)
    {
        if (order > MC_TRACK_SEARCH_DURATION) {
            return MC_ERROR_UNSUPPORTED;
        }
        const auto status = copyLibraryFilter(filter, query.filter, query.selections);
        if (status != MC_OK) {
            return status;
        }
        query.matchMode = filter.track_match_mode == MC_TRACK_SEARCH_REGEX
            ? library::query::TrackMatchMode::Regex
            : library::query::TrackMatchMode::Substring;
        query.order = static_cast<library::query::TrackSortType>(order);
        return MC_OK;
    }
} } }
