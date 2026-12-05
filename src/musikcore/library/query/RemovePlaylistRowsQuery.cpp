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
#include <musikcore/plugin/library_query_names.h>
#include <musikcore/db/ScopedTransaction.h>
#include <musikcore/db/Statement.h>
#include <musikcore/support/Messages.h>
#include <musikcore/message.hpp>
#include <algorithm>
#include <unordered_set>
#include <nlohmann/json.hpp>

using namespace musik::core;
using namespace musik::core::db;
using namespace musik::core::library::query;

#include "RemovePlaylistRowsQuery.h"

const std::string RemovePlaylistRowsQuery::kQueryName = MC_LIBRARY_QUERY_REMOVE_PLAYLIST_ROWS;

RemovePlaylistRowsQuery::RemovePlaylistRowsQuery(
    LibraryService::Shared library, int64_t playlistId, std::vector<size_t> rows)
: library(std::move(library))
, playlistId(playlistId)
, rows(std::move(rows)) {
}

bool RemovePlaylistRowsQuery::OnRun(Connection& db) {
    result = MC_ERROR_IO;
    ScopedTransaction transaction(db);
    Statement playlist("SELECT id FROM playlists WHERE id=?", db);
    playlist.BindInt64(0, playlistId);
    const auto playlistStatus = playlist.Step();
    if (playlistStatus != Row) {
        transaction.Cancel();
        if (playlistStatus == Done) {
            result = MC_ERROR_NOT_FOUND;
            return true;
        }
        return false;
    }
    std::vector<int64_t> visible;
    Statement displayed(
        "SELECT playlist_tracks.id FROM tracks,playlist_tracks "
        "WHERE tracks.external_id=playlist_tracks.track_external_id "
        "AND tracks.source_id=playlist_tracks.source_id AND tracks.visible=1 AND playlist_id=? "
        "ORDER BY sort_order,playlist_tracks.id",
        db);
    displayed.BindInt64(0, playlistId);
    int status;
    while ((status = displayed.Step()) == Row) {
        visible.push_back(displayed.ColumnInt64(0));
    }
    if (status != Done) {
        transaction.Cancel();
        return false;
    }
    auto positions = rows;
    std::sort(positions.begin(), positions.end());

    if (positions.empty() || positions.back() >= visible.size() ||
        std::adjacent_find(positions.begin(), positions.end()) != positions.end())
    {
        result = MC_ERROR_INVALID_ARGUMENT;
        transaction.Cancel();
        return true;
    }
    std::unordered_set<int64_t> selected;
    for (auto index : positions) {
        selected.insert(visible[index]);
    }
    if (selected.size() != positions.size()) {
        result = MC_ERROR_INVALID_ARGUMENT;
        transaction.Cancel();
        return true;
    }
    Statement remove("DELETE FROM playlist_tracks WHERE playlist_id=? AND id=?", db);
    for (auto id : selected) {
        remove.ResetAndUnbind();
        remove.BindInt64(0, playlistId);
        remove.BindInt64(1, id);
        if (remove.Step() != Done) {
            transaction.Cancel();
            return false;
        }
    }
    result = MC_OK;
    transaction.CommitAndRestart();
    library->GetMessageQueue().Broadcast(
        musik::core::runtime::Message::Create(nullptr, musik::core::message::PlaylistModified, playlistId));
    return true;
}
std::string RemovePlaylistRowsQuery::SerializeQuery() {
    // clang-format off
    nlohmann::json output = {
        { "name", kQueryName },
        { "options", {
            { "playlistId", playlistId },
            { "rows", rows }
        } }
    };
    // clang-format on
    return output.dump();
}

std::string RemovePlaylistRowsQuery::SerializeResult() {
    return nlohmann::json { { "result", result } }.dump();
}

void RemovePlaylistRowsQuery::DeserializeResult(const std::string& data) {
    result = nlohmann::json::parse(data).at("result").get<mc_result>();
    if (result == MC_OK) {
        library->GetMessageQueue().Broadcast(
            musik::core::runtime::Message::Create(nullptr, musik::core::message::PlaylistModified, playlistId));
    }
    SetStatus(result == MC_OK || result == MC_ERROR_INVALID_ARGUMENT || result == MC_ERROR_NOT_FOUND ? IQuery::Finished
                                                                                                     : IQuery::Failed);
}

std::shared_ptr<RemovePlaylistRowsQuery> RemovePlaylistRowsQuery::DeserializeQuery(
    LibraryService::Shared library, const nlohmann::json& request) {
    const auto& options = request.at("options");
    return std::make_shared<RemovePlaylistRowsQuery>(
        std::move(library), options.at("playlistId").get<int64_t>(), options.at("rows").get<std::vector<size_t>>());
}
