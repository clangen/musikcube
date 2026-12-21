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

#include "CategoryTrackListQuery.h"
#include <musikcore/plugin/library_query_names.h>
#include "util/SourcePredicate.h"
#include "GetPlaylistQuery.h"

#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/library/query/util/Serialization.h>
#include <musikcore/common/String.h>

using musik::core::db::Statement;
using musik::core::db::Row;
using musik::core::LibraryService;

using namespace musik::core::db;
using namespace musik::core::library::query;
using namespace musik::core::library::query::serialization;
using namespace musik::core::library::constants;

const std::string CategoryTrackListQuery::kQueryName = MC_LIBRARY_QUERY_CATEGORY_TRACKS;

CategoryTrackListQuery::CategoryTrackListQuery(
    const std::string& filter,
    TrackSortType sortType)
: CategoryTrackListQuery(category::PredicateList(), filter, sortType)
{
}

CategoryTrackListQuery::CategoryTrackListQuery(
    const std::string& column,
    int64_t id,
    const std::string& filter,
    TrackSortType sortType)
: CategoryTrackListQuery({ column, id }, filter, sortType)
{
}

CategoryTrackListQuery::CategoryTrackListQuery(
    const category::Predicate predicate,
    const std::string& filter,
    TrackSortType sortType)
: CategoryTrackListQuery(category::PredicateList { predicate }, filter, sortType)
{
}

CategoryTrackListQuery::CategoryTrackListQuery(
    const category::PredicateList predicates,
    const std::string& filter,
    TrackSortType sortType)
{
    this->sortType = sortType;
    this->filter = filter;

    category::SplitPredicates(predicates, this->regular, this->extended);
    this->ScanPredicateListsForQueryType();

    this->orderBy = "ORDER BY " + kTrackListSortOrderBy.find(sortType)->second;
    this->parseHeaders = kTrackSortTypeWithAlbumGrouping.find(sortType) != kTrackSortTypeWithAlbumGrouping.end();
}

void CategoryTrackListQuery::ScanPredicateListsForQueryType() {
    if (this->extended.size() == 1 && this->extended.at(0).first == Playlists::TABLE_NAME) {
        this->type = Type::Playlist;
    }
    else {
        this->type = Type::Regular;
    }
}

bool CategoryTrackListQuery::PlaylistQuery(musik::core::db::Connection& db) {
    /* playlists are a special case. we already have a query for this, so
    delegate to that. */
    GetPlaylistQuery query(this->extended.at(0).second);
    query.SetLimitAndOffset(this->GetLimit(), this->GetOffset());
    if (!query.Run(db)) {
        return false;
    }
    this->resultCode = query.ResultCode();
    if (this->resultCode == MC_OK) {
        this->result = std::make_shared<TrackListData>(query.GetResult());
    }
    return true;
}

void CategoryTrackListQuery::RegularQuery(musik::core::db::Connection &db) {
    category::ArgumentList args;

    /* order of operations with args is important! otherwise bind params
    will be out of order! */
    std::string query = category::CATEGORY_TRACKLIST_QUERY;
    std::string extended = InnerJoinExtended(this->extended, args);
    std::string regular = JoinRegular(this->regular, args, " AND ");
    std::string trackFilterClause, trackFilterValue;
    std::string limitAndOffset = this->GetLimitAndOffset();

    if (this->filter.size()) {
        trackFilterValue = "%" + sdk::str::Trim(sdk::str::ToLowerCopy(filter)) + "%";
        trackFilterClause = category::CATEGORY_TRACKLIST_FILTER;
        args.push_back(category::StringArgument(trackFilterValue));
        args.push_back(category::StringArgument(trackFilterValue));
        args.push_back(category::StringArgument(trackFilterValue));
        args.push_back(category::StringArgument(trackFilterValue));
    }

    category::ReplaceAll(query, "{{extended_predicates}}", extended);
    category::ReplaceAll(query, "{{regular_predicates}}", regular);
    category::ReplaceAll(query, "{{tracklist_filter}}", trackFilterClause);
    category::ReplaceAll(query, "{{order_by}}", this->orderBy);
    category::ReplaceAll(query, "{{limit_and_offset}}", limitAndOffset);

    category::ApplySourceScope(query, this->scope, "tracks.source_id", args);
    Statement stmt(query.c_str(), db);
    category::Apply(stmt, args);
    this->ProcessResult(stmt);
}

void CategoryTrackListQuery::ProcessResult(musik::core::db::Statement& trackQuery) {
    std::vector<int64_t> ids;
    std::vector<bool> albumStarts;
    std::map<size_t, uint64_t> albumDurations;
    std::string lastAlbum;
    size_t index = 0;
    size_t lastHeaderIndex = 0;
    size_t trackDuration = 0;
    size_t runningDuration = 0;
    bool haveHeader = false;

    while (trackQuery.Step() == Row) {
        const int64_t id = trackQuery.ColumnInt64(0);
        trackDuration = trackQuery.ColumnInt32(1);
        std::string album = trackQuery.ColumnText(2);

        if (this->parseHeaders && album != lastAlbum) {
            if (haveHeader) {
                albumDurations[lastHeaderIndex] = runningDuration;
                lastHeaderIndex = index;
                runningDuration = 0;
            }

            if (albumStarts.size() <= index) { albumStarts.resize(index + 1); }
            albumStarts[index] = true;
            haveHeader = true;
            lastAlbum = album;
        }

        runningDuration += trackDuration;

        ids.push_back(id);
        albumStarts.resize(ids.size());
        ++index;
    }

    if (this->parseHeaders && haveHeader) {
        albumDurations[lastHeaderIndex] = runningDuration;
    }
    this->result = std::make_shared<TrackListData>(std::move(ids), nullptr, std::move(albumStarts), std::move(albumDurations));
}

bool CategoryTrackListQuery::OnRun(Connection& db) {
    if (this->scope.MatchesNoTracks() && this->type != Type::Playlist) {
        this->result.reset();
        return true;
    }

    switch (this->type) {
        case Type::Playlist: return this->PlaylistQuery(db);
        case Type::Regular: this->RegularQuery(db); break;
    }

    return true;
}

/* ISerializableQuery */

std::string CategoryTrackListQuery::SerializeQuery() {
    nlohmann::json output = {
        { "name", kQueryName },
        { "options", {
            { "filter", filter },
            { "regularPredicateList", PredicateListToJson(regular) },
            { "extendedPredicateList", PredicateListToJson(extended) },
            { "sortType", sortType }
        } }
    };
    output["options"]["scope"] = EncodeScope(this->scope);
    return FinalizeSerializedQueryWithLimitAndOffset(output);
}

std::string CategoryTrackListQuery::SerializeResult() {
    return EncodeResult().dump();
}

void CategoryTrackListQuery::DeserializeResult(const std::string& data) {
    this->SetStatus(IQuery::Failed);
    nlohmann::json result = nlohmann::json::parse(data)["result"];
    this->DecodeResult(result);
    this->SetStatus(IQuery::Finished);
}

std::shared_ptr<CategoryTrackListQuery> CategoryTrackListQuery::DeserializeQuery(
    const nlohmann::json& request)
{
    const auto& options = request.at("options");
    auto result = std::make_shared<CategoryTrackListQuery>(
        options.at("filter").get<std::string>(),
        DecodeTrackSort(options.at("sortType")));
    result->ExtractLimitAndOffsetFromDeserializedQuery(options);
    DecodePredicates(options, result->regular, result->extended);
    result->ScanPredicateListsForQueryType();
    result->SetScope(DecodeScope(options));
    return result;
}
