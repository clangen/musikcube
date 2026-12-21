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
#include "AppendPlaylistQuery.h"
#include "util/PlaylistKind.h"
#include <musikcore/library/query/util/Serialization.h>
#include <musikcore/library/query/util/PlaylistOrder.h>
#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/message.hpp>
#include <musikcore/support/Messages.h>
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

using namespace musik::core;
using namespace musik::core::db;
using namespace musik::core::library::query;
using namespace musik::core::library::query::serialization;
using namespace musik::core::library::constants;
using namespace musik::core::sdk;
using namespace musik::core::runtime;

const std::string AppendPlaylistQuery::kQueryName = "AppendPlaylistQuery";

static std::string INSERT_PLAYLIST_TRACK_QUERY =
    "INSERT INTO playlist_tracks (track_external_id, source_id, playlist_id, sort_order) "
    "SELECT external_id, source_id, ?, ? FROM tracks WHERE id=? AND (? IS NULL OR source_id=?)";

AppendPlaylistQuery::AppendPlaylistQuery(
    musik::core::LibraryService::Shared library,
    const int64_t playlistId,
    std::vector<int64_t> tracks,
    const int offset) noexcept
: library(library)
, tracks(std::move(tracks))
, playlistId(playlistId)
, offset(offset) {

}

bool AppendPlaylistQuery::OnRun(musik::core::db::Connection &db) {
    this->result = false;

    if (tracks.size() > static_cast<size_t>(INT32_MAX)) {
        return false;
    }

    ScopedTransaction transaction(db);

    std::optional<int32_t> owner;
    mc_playlist_kind kind;
    const auto status = GetPlaylistKind(db, this->playlistId, kind, &owner);
    if (status != MC_OK) {
        this->failure = status;
        return status != MC_ERROR_IO;
    }
    if (kind == MC_PLAYLIST_SMART) {
        this->failure = MC_ERROR_UNSUPPORTED;
        return true;
    }

    if (tracks.empty()) {
        this->result = true;
        return true;
    }
    const auto first = ReservePlaylistPositions(db, playlistId, this->offset, tracks.size());
    if (!first) {
        return false;
    }

    int64_t sortOrder = *first;
    Statement insertTrack(INSERT_PLAYLIST_TRACK_QUERY.c_str(), db);

    for (const auto id : tracks) {
        insertTrack.ResetAndUnbind();
        insertTrack.BindInt64(0, playlistId);
        insertTrack.BindInt64(1, sortOrder++);
        insertTrack.BindInt64(2, id);
        if (owner) {
            insertTrack.BindInt32(3, *owner);
            insertTrack.BindInt32(4, *owner);
        }
        else {
            insertTrack.BindNull(3);
            insertTrack.BindNull(4);
        }
        if (insertTrack.Step() != db::Done || db.LastModifiedRowCount() != 1) {
            return false;
        }
    }

    if (!transaction.Commit()) {
        return false;
    }

    this->SendPlaylistMutationBroadcast();

    this->result = true;
    return true;
}

void AppendPlaylistQuery::SendPlaylistMutationBroadcast() {
    this->library->Broadcast(
        Message::Create(nullptr, message::PlaylistModified, playlistId));
}

/* ISerializableQuery */

std::string AppendPlaylistQuery::SerializeQuery() {
    nlohmann::json output = {
        { "name", kQueryName },
        { "options", {
            { "playlistId", this->playlistId },
            { "offset", this->offset },
            { "tracks", tracks }
        } }
    };
    return output.dump();
}

std::string AppendPlaylistQuery::SerializeResult() {
    nlohmann::json output = { { "result", this->result }, { "failure", this->failure } };
    return output.dump();
}

void AppendPlaylistQuery::DeserializeResult(const std::string& data) {
    auto input = nlohmann::json::parse(data);
    this->result = input["result"].get<bool>();
    this->failure = input.value("failure", MC_ERROR_IO);
    this->SetStatus(result || this->failure == MC_ERROR_UNSUPPORTED || this->failure == MC_ERROR_NOT_FOUND
        ? IQuery::Finished : IQuery::Failed);
    if (result) {
        SendPlaylistMutationBroadcast();
    }
}

std::shared_ptr<AppendPlaylistQuery> AppendPlaylistQuery::DeserializeQuery(
    musik::core::LibraryService::Shared library, const nlohmann::json& request)
{
    const auto& options = request.at("options");
    const auto& tracks = options.at("tracks");
    return std::make_shared<AppendPlaylistQuery>(
        library,
        options.at("playlistId").get<int64_t>(),
        tracks.is_null() ? std::vector<int64_t> {} : tracks.get<std::vector<int64_t>>(),
        options.at("offset").get<int>());
}
