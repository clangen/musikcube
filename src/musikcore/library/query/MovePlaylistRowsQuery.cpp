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

#include "MovePlaylistRowsQuery.h"

const std::string MovePlaylistRowsQuery::kQueryName = MC_LIBRARY_QUERY_MOVE_PLAYLIST_ROWS;

MovePlaylistRowsQuery::MovePlaylistRowsQuery(
    LibraryService::Shared library, int64_t playlistId, std::vector<size_t> rows, size_t destination)
: library(std::move(library))
, playlistId(playlistId)
, rows(std::move(rows))
, destination(destination) {
}

bool MovePlaylistRowsQuery::OnRun(Connection& db) {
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

    if (positions.empty() || positions.back() >= visible.size() || destination > visible.size() ||
        std::adjacent_find(positions.begin(), positions.end()) != positions.end())
    {
        result = MC_ERROR_INVALID_ARGUMENT;
        transaction.Cancel();
        return true;
    }
    std::vector<int64_t> picked;
    for (auto index : positions) {
        picked.push_back(visible[index]);
    }
    std::unordered_set<int64_t> pickedSet(picked.begin(), picked.end());
    std::unordered_set<int64_t> visibleSet(visible.begin(), visible.end());
    if (pickedSet.size() != picked.size() || visibleSet.size() != visible.size()) {
        result = MC_ERROR_INVALID_ARGUMENT;
        transaction.Cancel();
        return true;
    }
    const size_t gap = destination -
        static_cast<size_t>(std::lower_bound(positions.begin(), positions.end(), destination) - positions.begin());
    std::vector<int64_t> remaining;
    remaining.reserve(visible.size() - picked.size());
    for (auto id : visible) {
        if (!pickedSet.count(id)) {
            remaining.push_back(id);
        }
    }
    remaining.insert(remaining.begin() + gap, picked.begin(), picked.end());

    std::vector<int64_t> all;
    Statement entries("SELECT id FROM playlist_tracks WHERE playlist_id=? ORDER BY sort_order,id", db);
    entries.BindInt64(0, playlistId);
    while ((status = entries.Step()) == Row) {
        all.push_back(entries.ColumnInt64(0));
    }
    if (status != Done) {
        transaction.Cancel();
        return false;
    }
    size_t next = 0;
    for (auto& id : all) {
        if (visibleSet.count(id)) {
            id = remaining[next++];
        }
    }
    Statement update("UPDATE playlist_tracks SET sort_order=? WHERE playlist_id=? AND id=?", db);
    for (size_t i = 0; i < all.size(); ++i) {
        update.ResetAndUnbind();
        update.BindInt64(0, static_cast<int64_t>(i));
        update.BindInt64(1, playlistId);
        update.BindInt64(2, all[i]);
        if (update.Step() != Done) {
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
std::string MovePlaylistRowsQuery::SerializeQuery() {
    // clang-format off
    nlohmann::json output = {
        { "name", kQueryName },
        { "options", {
            { "playlistId", playlistId },
            { "rows", rows },
            { "destination", destination }
        } }
    };
    // clang-format on
    return output.dump();
}

std::string MovePlaylistRowsQuery::SerializeResult() {
    return nlohmann::json { { "result", result } }.dump();
}

void MovePlaylistRowsQuery::DeserializeResult(const std::string& data) {
    result = nlohmann::json::parse(data).at("result").get<mc_result>();
    if (result == MC_OK) {
        library->GetMessageQueue().Broadcast(
            musik::core::runtime::Message::Create(nullptr, musik::core::message::PlaylistModified, playlistId));
    }
    SetStatus(result == MC_OK || result == MC_ERROR_INVALID_ARGUMENT || result == MC_ERROR_NOT_FOUND ? IQuery::Finished
                                                                                                     : IQuery::Failed);
}

std::shared_ptr<MovePlaylistRowsQuery> MovePlaylistRowsQuery::DeserializeQuery(
    LibraryService::Shared library, const nlohmann::json& request) {
    const auto& options = request.at("options");
    return std::make_shared<MovePlaylistRowsQuery>(std::move(library), options.at("playlistId").get<int64_t>(),
        options.at("rows").get<std::vector<size_t>>(), options.at("destination").get<size_t>());
}
