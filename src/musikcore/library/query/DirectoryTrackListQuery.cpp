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
#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/library/query/util/Serialization.h>
#include <musikcore/i18n/Locale.h>
#include "DirectoryTrackListQuery.h"
#include <musikcore/plugin/library_query_names.h>
#include "util/SourcePredicate.h"
#include "CategoryTrackListQuery.h"

using musik::core::db::Statement;
using musik::core::db::Row;
using musik::core::LibraryService;

using namespace musik::core::db;
using namespace musik::core::library::query;
using namespace musik::core::library::query::serialization;
using namespace musik::core::library;

const std::string DirectoryTrackListQuery::kQueryName = MC_LIBRARY_QUERY_DIRECTORY_TRACKS;

DirectoryTrackListQuery::DirectoryTrackListQuery(
    const std::string& directory,
    const std::string& filter)
{
    this->directory = directory;
    this->filter = filter;
}

bool DirectoryTrackListQuery::OnRun(Connection& db) {

    if (this->scope.MatchesNoTracks()) {
        this->result.reset();
        return true;
    }

    std::string query =
        " SELECT t.id, t.duration, al.name "
        " FROM tracks t, albums al, artists ar, genres gn "
        " WHERE t.visible=1 AND directory_id IN ("
        "   SELECT id FROM directories WHERE name LIKE ?)"
        " AND t.album_id=al.id AND t.visual_genre_id=gn.id AND t.visual_artist_id=ar.id "
        " {{source_predicate}} ORDER BY al.name, disc, track, ar.name ";

    category::ArgumentList args { category::StringArgument(this->directory + "%") };
    category::ApplySourceScope(query, this->scope, "t.source_id", args);
    query += this->GetLimitAndOffset();

    Statement select(query.c_str(), db);
    category::Apply(select, args);

    std::vector<int64_t> ids;
    std::vector<bool> albumStarts;
    std::map<size_t, uint64_t> albumDurations;
    std::string lastAlbum;
    size_t lastHeaderIndex = 0;
    size_t trackDuration = 0;
    size_t runningDuration = 0;
    bool haveHeader = false;
    size_t index = 0;

    while (select.Step() == db::Row) {
        const int64_t id = select.ColumnInt64(0);
        trackDuration = select.ColumnInt32(1);
        std::string album = select.ColumnText(2);

        if (!album.size()) {
            album = _TSTR("tracklist_unknown_album");
        }

        if (album != lastAlbum) {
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

    if (haveHeader) {
        albumDurations[lastHeaderIndex] = runningDuration;
    }
    this->result = std::make_shared<TrackListData>(std::move(ids), nullptr, std::move(albumStarts), std::move(albumDurations));

    return true;
}

/* ISerializableQuery */

std::string DirectoryTrackListQuery::SerializeQuery() {
    nlohmann::json output = {
        { "name", kQueryName },
        { "options", {
            { "directory", directory },
            { "filter", filter },
        } }
    };
    output["options"]["scope"] = EncodeScope(this->scope);
    return FinalizeSerializedQueryWithLimitAndOffset(output);
}

std::string DirectoryTrackListQuery::SerializeResult() {
    return EncodeResult().dump();
}

void DirectoryTrackListQuery::DeserializeResult(const std::string& data) {
    this->SetStatus(IQuery::Failed);
    nlohmann::json result = nlohmann::json::parse(data)["result"];
    this->DecodeResult(result);
    this->SetStatus(IQuery::Finished);
}

std::shared_ptr<DirectoryTrackListQuery> DirectoryTrackListQuery::DeserializeQuery(const nlohmann::json& request)
{
    const auto& options = request.at("options");
    auto result = std::make_shared<DirectoryTrackListQuery>(
        options.at("directory").get<std::string>(),
        options.at("filter").get<std::string>());
    result->ExtractLimitAndOffsetFromDeserializedQuery(options);
    result->SetScope(DecodeScope(options));
    return result;
}
