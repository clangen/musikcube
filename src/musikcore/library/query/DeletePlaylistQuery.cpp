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
#include "DeletePlaylistQuery.h"
#include "util/Serialization.h"

#include <musikcore/db/ScopedTransaction.h>
#include <musikcore/db/Statement.h>
#include <musikcore/support/Messages.h>
#include <musikcore/message.hpp>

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
using namespace musik::core::runtime;

const std::string DeletePlaylistQuery::kQueryName = "DeletePlaylistQuery";

static std::string DELETE_PLAYLIST_TRACKS_QUERY =
    "DELETE FROM playlist_tracks WHERE playlist_id=?;";

static std::string DELETE_PLAYLIST_QUERY =
    "DELETE FROM playlists WHERE id=?;";

DeletePlaylistQuery::DeletePlaylistQuery(musik::core::LibraryService::Shared library, int64_t playlistId) noexcept {
    this->library = library;
    this->playlistId = playlistId;
}

bool DeletePlaylistQuery::OnRun(musik::core::db::Connection &db) {
    this->result = MC_ERROR_IO;
    ScopedTransaction transaction(db);
    Statement deleteTracks(DELETE_PLAYLIST_TRACKS_QUERY.c_str(), db);
    deleteTracks.BindInt64(0, this->playlistId);
    Statement deletePlaylist(DELETE_PLAYLIST_QUERY.c_str(), db);
    deletePlaylist.BindInt64(0, this->playlistId);
    if (deleteTracks.Step() != db::Done || deletePlaylist.Step() != db::Done) {
        return false;
    }
    if (!db.LastModifiedRowCount()) {
        this->result = MC_ERROR_NOT_FOUND;
        return true;
    }
    if (!transaction.Commit()) {
        return false;
    }
    this->result = MC_OK;
    this->SendPlaylistMutationBroadcast();
    return true;
}

void DeletePlaylistQuery::SendPlaylistMutationBroadcast() {
    this->library->Broadcast(
        Message::Create(nullptr, message::PlaylistDeleted, this->playlistId));
}

/* ISerializableQuery */

std::string DeletePlaylistQuery::SerializeQuery() {
    nlohmann::json output = {
    { "name", kQueryName },
        { "options", {
            { "playlistId", this->playlistId },
        } }
    };
    return output.dump();
}

std::string DeletePlaylistQuery::SerializeResult() {
    return serialization::EncodeWriteResult(this->result);
}

void DeletePlaylistQuery::DeserializeResult(const std::string& data) {
    this->result = serialization::DecodeWriteResult(data);
    this->SetStatus(this->result == MC_ERROR_IO ? IQuery::Failed : IQuery::Finished);
    if (this->result == MC_OK) {
        this->SendPlaylistMutationBroadcast();
    }
}

std::shared_ptr<DeletePlaylistQuery> DeletePlaylistQuery::DeserializeQuery(
    musik::core::LibraryService::Shared library, const nlohmann::json& request)
{
    const auto& options = request.at("options");
    return std::make_shared<DeletePlaylistQuery>(library, options.at("playlistId").get<int64_t>());
}
