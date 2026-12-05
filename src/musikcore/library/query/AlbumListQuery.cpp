//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include "pch.hpp"
#include "AlbumListQuery.h"
#include <musikcore/plugin/library_query_names.h>
#include <musikcore/library.h>
#include "util/SourcePredicate.h"

#include <musikcore/db/Statement.h>
#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/library/query/util/Serialization.h>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <nlohmann/json.hpp>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

using namespace musik::core;
using namespace musik::core::db;
using namespace musik::core::library::query;
using namespace musik::core::library::query::serialization;
using namespace musik::core::library::constants;

const std::string AlbumListQuery::kQueryName = MC_LIBRARY_QUERY_ALBUMS;

AlbumListQuery::AlbumListQuery(const std::string& filter)
: AlbumListQuery(category::PredicateList(), filter)
{
}

AlbumListQuery::AlbumListQuery(
    const std::string& fieldIdName,
    int64_t fieldIdValue,
    const std::string& filter)
: AlbumListQuery(category::Predicate{ fieldIdName, fieldIdValue }, filter)
{
}

AlbumListQuery::AlbumListQuery(
    const category::Predicate predicate,
    const std::string& filter)
: AlbumListQuery(category::PredicateList { predicate }, filter)
{
}

AlbumListQuery::AlbumListQuery(
    const category::PredicateList predicates,
    const std::string& filter)
{
    this->result = std::make_shared<std::vector<AlbumRecord>>();

    this->filter = filter;

    category::SplitPredicates(predicates, this->regular, this->extended);
}

AlbumListQuery::~AlbumListQuery() {

}

std::shared_ptr<std::vector<AlbumRecord>> AlbumListQuery::GetResult() noexcept {
    return this->result;
}

bool AlbumListQuery::OnRun(Connection& db) {
    this->result = std::make_shared<std::vector<AlbumRecord>>();
    this->total = 0;
    if (this->scope.MatchesNoTracks()) {
        return true;
    }

    category::ArgumentList args;

    /* order of operations with args is important! otherwise bind params
    will be out of order! */
    std::string query = category::ALBUM_LIST_QUERY;
    std::string extended = InnerJoinExtended(this->extended, args);
    std::string regular = JoinRegular(this->regular, args, " AND ");
    std::string albumFilter;

    if (this->filter.size()) {
        albumFilter = category::ALBUM_LIST_FILTER;
        const auto pattern = category::SubstringPattern(this->filter);
        args.push_back(category::StringArgument(pattern));
        args.push_back(category::StringArgument(pattern));
    }

    category::ReplaceAll(query, "{{extended_predicates}}", extended);
    category::ReplaceAll(query, "{{regular_predicates}}", regular);
    category::ReplaceAll(query, "{{album_list_filter}}", albumFilter);

    category::ApplySourceScope(query, this->scope, "tracks.source_id", args);
    constexpr auto order = " ORDER BY album, album_id, album_artist_id";
    if (this->page) {
        /* count distinct album records in the same snapshot as the page. the left join
        preserves the total when the requested offset is past the last album. */
        query = "WITH matches AS MATERIALIZED (" + query +
            "), page AS (SELECT * FROM matches" + order + " LIMIT ? OFFSET ?)"
            " SELECT page.*, stats.total FROM (SELECT count(*) AS total FROM matches) stats"
            " LEFT JOIN page ON 1" + order;
        args.push_back(category::IdArgument(this->page->limit));
        args.push_back(category::IdArgument(this->page->offset));
    }
    else {
        query += order;
    }
    Statement stmt(query.c_str(), db);
    Apply(stmt, args);

    int status;
    while ((status = stmt.Step()) == Row) {
        if (this->page) {
            this->total = stmt.ColumnInt64(5);
            if (stmt.IsNull(0)) {
                continue;
            }
        }
        const int64_t albumId = stmt.ColumnInt64(0);
        std::string albumName = stmt.ColumnText(1);
        AlbumRecord row {
            .id = albumId,
            .value = albumName,
            .type = "album",
            .metadata = {
                { constants::Track::ALBUM_ID, stmt.ColumnText(0) },
                { constants::Track::ALBUM, albumName },
                { constants::Track::ALBUM_ARTIST_ID, stmt.ColumnText(2) },
                { constants::Track::ALBUM_ARTIST, stmt.ColumnText(3) },
                { constants::Track::THUMBNAIL_ID, stmt.ColumnText(4) },
            },
        };

        this->result->push_back(std::move(row));
    }

    return status == Done;
}

/* ISerializableQuery */

void AlbumListQuery::SetPage(size_t offset, size_t limit) {
    this->page = PageRange {
        .offset = static_cast<int64_t>(offset),
        .limit = static_cast<int64_t>(limit),
    };
}

std::string AlbumListQuery::SerializeQuery() {
    nlohmann::json query;
    query["name"] = kQueryName;
    query["options"] = {
        { "filter", this->filter },
        { "regularPredicateList", PredicateListToJson(this->regular) },
        { "extendedPredicateList", PredicateListToJson(this->extended) }
    };
    query["options"]["scope"] = EncodeScope(this->scope);
    if (this->page) {
        query["options"]["offset"] = this->page->offset;
        query["options"]["limit"] = this->page->limit;
    }
    return query.dump();
}

std::string AlbumListQuery::SerializeResult() {
    nlohmann::json result = {
        { "result", this->page && this->result->empty() ? nlohmann::json::array() : MetadataMapsToJson(*this->result) }
    };
    if (this->page) {
        result["total"] = this->total;
    }
    return result.dump();
}

void AlbumListQuery::DeserializeResult(const std::string& data) {
    this->SetStatus(IQuery::Failed);
    auto json = nlohmann::json::parse(data);
    const auto& rows = json.at("result");
    if (this->page) {
        const auto& total = json.at("total");
        if (!total.is_number_unsigned() || total.get<uint64_t>() > INT64_MAX || !rows.is_array()) {
            throw std::invalid_argument("invalid album page result");
        }
        const auto count = total.get<int64_t>();
        const auto remaining = std::max<int64_t>(0, count - this->page->offset);
        if (rows.size() != static_cast<uint64_t>(std::min(remaining, this->page->limit))) {
            throw std::invalid_argument("unexpected album page size");
        }
        this->total = count;
    }
    this->result = std::make_shared<std::vector<AlbumRecord>>();
    MetadataMapsFromJson(rows, *this->result);
    this->SetStatus(IQuery::Finished);
}

std::shared_ptr<AlbumListQuery> AlbumListQuery::DeserializeQuery(const nlohmann::json& request) {
    const auto& options = request.at("options");
    auto result = std::make_shared<AlbumListQuery>();
    result->filter = options.value("filter", "");
    DecodePredicates(options, result->regular, result->extended);
    if (options.contains("limit") || options.contains("offset")) {
        const auto offset = options.find("offset");
        const auto limit = options.find("limit");
        if (offset == options.end() || !offset->is_number_integer() || offset->get<uint64_t>() > INT64_MAX ||
            limit == options.end() || !limit->is_number_integer() || limit->get<uint64_t>() == 0 || limit->get<uint64_t>() > MC_CATEGORY_QUERY_MAX_LIMIT)
        {
            throw std::invalid_argument("invalid album page range");
        }
        result->SetPage(offset->get<size_t>(), limit->get<size_t>());
    }
    result->SetScope(DecodeScope(options));
    return result;
}
