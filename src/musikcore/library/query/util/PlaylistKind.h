#pragma once

#include <musikcore/db/Statement.h>
#include <musikcore/library.h>
#include <optional>

namespace musik { namespace core { namespace library { namespace query {
    /* read the kind and optional source in the same transaction as the edit. */
    inline mc_result GetPlaylistKind(db::Connection& db, int64_t playlistId, mc_playlist_kind& kind,
        std::optional<int32_t>* sourceId = nullptr)
    {
        db::Statement playlist(
            "SELECT p.source_id,s.playlist_id FROM playlists p "
            "LEFT JOIN smart_playlists s ON s.playlist_id=p.id WHERE p.id=?",
            db);
        playlist.BindInt64(0, playlistId);
        const auto status = playlist.Step();
        if (status != db::Row) {
            return status == db::Done ? MC_ERROR_NOT_FOUND : MC_ERROR_IO;
        }
        kind = playlist.IsNull(1) ? MC_PLAYLIST_MANUAL : MC_PLAYLIST_SMART;
        if (sourceId) {
            *sourceId = playlist.IsNull(0) ? std::nullopt : std::optional<int32_t>(playlist.ColumnInt32(0));
        }
        return MC_OK;
    }
} } } }
