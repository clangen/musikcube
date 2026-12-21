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
#include "GetPlaylistQuery.h"
#include "SmartPlaylistQuery.h"
#include "TrackPredicateQuery.h"

#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/library/query/util/Serialization.h>
#include <musikcore/db/Statement.h>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <nlohmann/json.hpp>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

using musik::core::db::Statement;
using musik::core::db::Row;
using musik::core::LibraryService;

using namespace musik::core::db;
using namespace musik::core::library::constants;
using namespace musik::core::library::query;
using namespace musik::core::library::query::serialization;

const std::string GetPlaylistQuery::kQueryName = "GetPlaylistQuery";

GetPlaylistQuery::GetPlaylistQuery(int64_t playlistId) {
    this->playlistId = playlistId;

}

bool GetPlaylistQuery::OnRun(Connection& db) {
    /* keep this statement active through evaluation so the definition,
    owner and track rows all come from one SQLite read snapshot. */
    Statement rules(
        "SELECT p.source_id,s.definition FROM smart_playlists s "
        "JOIN playlists p ON p.id=s.playlist_id WHERE s.playlist_id=?", db);
    rules.BindInt64(0, this->playlistId);
    const auto status = rules.Step();
    if (status == Row) {
        nlohmann::json definition;
        this->resultCode = ParseStoredPredicateQuery(rules.ColumnTextView(1), definition);
        if (this->resultCode == MC_OK) {
            const auto owner = rules.IsNull(0)
                ? LibraryQueryScope {}
                : LibraryQueryScope::ForSources({ rules.ColumnInt32(0) });
            this->resultCode = EvaluatePredicateQuery(db, definition, owner, this->GetLimit(), this->GetOffset(), this->result);
        }
        return true;
    }
    if (status != Done) {
        return false;
    }
    std::vector<int64_t> ids, playlistTrackIds;

    std::string query =
        "SELECT tracks.id, playlist_tracks.id "
        "FROM tracks, playlist_tracks "
        "WHERE tracks.external_id=playlist_tracks.track_external_id AND tracks.source_id=playlist_tracks.source_id AND tracks.visible=1 AND playlist_id=? "
        "ORDER BY sort_order,playlist_tracks.id " +
        this->GetLimitAndOffset();

    Statement trackQuery(query.c_str(), db);
    trackQuery.BindInt64(0, this->playlistId);

    auto step = trackQuery.Step();
    while (step == Row) {
        ids.push_back(trackQuery.ColumnInt64(0));
        playlistTrackIds.push_back(trackQuery.ColumnInt64(1));
        step = trackQuery.Step();
    }
    if (step != Done) {
        return false;
    }

    std::vector<bool> albumStarts(ids.size());
    this->result = std::make_shared<TrackListData>(std::move(ids), nullptr, std::move(albumStarts),
        std::map<size_t, uint64_t> {}, std::move(playlistTrackIds));
    return true;
}

/* ISerializableQuery */

std::string GetPlaylistQuery::SerializeQuery() {
    nlohmann::json output = {
        { "name", kQueryName },
        { "options", {
            { "playlistId", playlistId },
        } }
    };
    return FinalizeSerializedQueryWithLimitAndOffset(output);
}

std::string GetPlaylistQuery::SerializeResult() {
    return EncodeResult().dump();
}

void GetPlaylistQuery::DeserializeResult(const std::string& data) {
    this->SetStatus(IQuery::Failed);
    nlohmann::json result = nlohmann::json::parse(data)["result"];
    this->DecodeResult(result);
    this->SetStatus(IQuery::Finished);
}

std::shared_ptr<GetPlaylistQuery> GetPlaylistQuery::DeserializeQuery(const nlohmann::json& request)
{
    const auto& options = request.at("options");
    auto result = std::make_shared<GetPlaylistQuery>(
        options.at("playlistId").get<int64_t>());
    result->ExtractLimitAndOffsetFromDeserializedQuery(options);
    return result;
}
