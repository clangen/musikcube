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
#include "SearchTrackListQuery.h"
#include <musikcore/plugin/library_query_names.h>

#include "TrackReadQueries.h"
#include <musikcore/library/query/util/Serialization.h>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <nlohmann/json.hpp>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

using musik::core::LibraryService;

using namespace musik::core;
using namespace musik::core::db;
using namespace musik::core::library::query;
using namespace musik::core::library::query::serialization;

const std::string SearchTrackListQuery::kQueryName = MC_LIBRARY_QUERY_SEARCH_TRACKS;

SearchTrackListQuery::SearchTrackListQuery(
    MatchType matchType,
    const std::string& filter,
    TrackSortType sort)
{
    this->matchType = matchType;
    this->sortType = sort;
    this->filter = filter;

}

bool SearchTrackListQuery::OnRun(Connection& db) {
    TrackSearchRows rows;
    TrackSearchQuery query(this->filter,
        this->matchType == MatchType::Regex ? TrackMatchMode::Regex : TrackMatchMode::Substring, this->sortType,
        this->GetLimit(), this->GetOffset());
    query.scope = this->scope;
    query.selections = this->selections;
    if (!query.Run(db.NativeHandle(), rows)) return false;

    this->result = std::move(rows);
    return true;
}

/* ISerializableQuery */

std::string SearchTrackListQuery::SerializeQuery() {
    // clang-format off
    nlohmann::json output = {
        { "name", kQueryName },
        { "options", {
            { "filter", filter },
            { "matchType", matchType },
            { "sortType", sortType },
            { "selections", EncodeSelections(selections) },
        } },
    };
    // clang-format on
    output["options"]["scope"] = EncodeScope(this->scope);
    return FinalizeSerializedQueryWithLimitAndOffset(output);
}

std::string SearchTrackListQuery::SerializeResult() {
    return EncodeResult().dump();
}

void SearchTrackListQuery::DeserializeResult(const std::string& data) {
    this->SetStatus(IQuery::Failed);
    nlohmann::json result = nlohmann::json::parse(data)["result"];
    this->DecodeResult(result);
    this->SetStatus(IQuery::Finished);
}

std::shared_ptr<SearchTrackListQuery> SearchTrackListQuery::DeserializeQuery(const std::string& data) {
    auto options = nlohmann::json::parse(data)["options"];
    auto result = std::make_shared<SearchTrackListQuery>(
        options.value("matchType", MatchType::Substring),
        options["filter"].get<std::string>(),
        options["sortType"].get<TrackSortType>());
    result->SetSelections(
        DecodeSelections(options.value("selections", std::vector<std::pair<std::string, int64_t>> {})));
    result->ExtractLimitAndOffsetFromDeserializedQuery(options);
    result->SetScope(DecodeScope(options));
    return result;
}
