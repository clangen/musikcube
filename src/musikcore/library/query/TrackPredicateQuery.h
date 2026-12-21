#pragma once

#include "LibraryQueryScope.h"

#include <musikcore/library.h>
#include <musikcore/library/TrackListData.h>
#include <nlohmann/json.hpp>

namespace musik { namespace core { namespace db {
    class Connection;
} } }

namespace musik { namespace core { namespace library { namespace query {

    mc_result EncodePredicateQuery(const mc_track_predicate_query& query, nlohmann::json& out);

    /* decoded views borrow arrays from the caller's vectors and strings from the document. */
    mc_result DecodePredicateQuery(
        const nlohmann::json& definition, std::vector<mc_predicate_node>& nodes, mc_track_predicate_query& out);

    mc_result EvaluatePredicateQuery(db::Connection& db, const nlohmann::json& definition, const LibraryQueryScope& scope,
        int limit, int offset, std::shared_ptr<const TrackListData>& out, std::optional<int64_t> now = std::nullopt);

    mc_result DescribePredicateQuery(db::Connection& db, const LibraryQueryScope& scope, nlohmann::json& out);

    mc_result DecodeSchema(const nlohmann::json& description, std::vector<mc_predicate_field>& fields,
        std::vector<mc_predicate_test>& tests, std::vector<mc_track_search_order>& orders,
        mc_track_predicate_query_schema& out);

} } } }
