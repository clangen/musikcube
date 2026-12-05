#pragma once

#include <musikcore/db/Connection.h>
#include <musikcore/db/Statement.h>
#include <cstdint>
#include <optional>

namespace musik { namespace core { namespace library { namespace query {

    /* compact existing playlists in display order by occurrence id. */
    inline int CompactPlaylistPositions(db::Connection& db) {
        return db.Execute(
            "WITH ranked AS MATERIALIZED ("
            " SELECT pt.id, row_number() OVER (PARTITION BY pt.playlist_id ORDER BY pt.sort_order,pt.id)-1 AS position"
            " FROM playlist_tracks pt JOIN playlists p ON p.id=pt.playlist_id"
            ") UPDATE playlist_tracks SET sort_order=ranked.position FROM ranked"
            " WHERE playlist_tracks.id=ranked.id AND playlist_tracks.sort_order IS NOT ranked.position");
    }

    /* reserve consecutive sort keys inside the caller's write transaction. offsets
    refer to displayed rows. hidden or unresolved occurrences keep their relative order. */
    inline std::optional<int64_t> ReservePlaylistPositions(
        db::Connection& db, int64_t playlistId, int visibleOffset, size_t count)
    {
        if (visibleOffset < -1 || count == 0 || count >= static_cast<uint64_t>(INT64_MAX)) {
            return std::nullopt;
        }
        const auto slots = static_cast<int64_t>(count);
        int64_t last;
        bool hasNull;
        {
            db::Statement bounds(
                "SELECT coalesce(max(sort_order),-1), EXISTS(SELECT 1 FROM playlist_tracks "
                "WHERE playlist_id=?1 AND sort_order IS NULL) FROM playlist_tracks WHERE playlist_id=?1",
                db);
            bounds.BindInt64(0, playlistId);
            if (bounds.Step() != db::Row) {
                return std::nullopt;
            }
            last = bounds.ColumnInt64(0);
            hasNull = bounds.ColumnInt32(1) != 0;
        }

        /* old playlists can have NULL keys or keys too large to shift. renumber
        in display order before doing arithmetic, preserving every occurrence id. */
        if (hasNull || last >= INT64_MAX - slots) {
            db::Statement compact(
                "WITH ordered AS MATERIALIZED (SELECT id,row_number() OVER (ORDER BY sort_order,id)-1 AS position "
                "FROM playlist_tracks WHERE playlist_id=?) "
                "UPDATE playlist_tracks SET sort_order=ordered.position FROM ordered WHERE playlist_tracks.id=ordered.id",
                db);
            compact.BindInt64(0, playlistId);
            if (compact.Step() != db::Done) {
                return std::nullopt;
            }
            db::Statement size("SELECT count(*) FROM playlist_tracks WHERE playlist_id=?", db);
            size.BindInt64(0, playlistId);
            if (size.Step() != db::Row || size.ColumnInt64(0) > INT64_MAX - slots) {
                return std::nullopt;
            }
            last = size.ColumnInt64(0) - 1;
        }

        if (visibleOffset == -1) {
            return last + 1;
        }

        int64_t key;
        int64_t occurrence;
        {
            db::Statement anchor(
                "SELECT p.sort_order,p.id FROM playlist_tracks p WHERE p.playlist_id=? AND EXISTS "
                "(SELECT 1 FROM tracks t WHERE t.external_id=p.track_external_id AND t.source_id=p.source_id AND t.visible=1) "
                "ORDER BY p.sort_order,p.id LIMIT 1 OFFSET ?",
                db);
            anchor.BindInt64(0, playlistId);
            anchor.BindInt32(1, visibleOffset);
            const auto status = anchor.Step();
            if (status == db::Done) {
                return last + 1;
            }
            if (status != db::Row) {
                return std::nullopt;
            }
            key = anchor.ColumnInt64(0);
            occurrence = anchor.ColumnInt64(1);
        }

        /* occurrences sharing a key are ordered by id. only the anchor and
        subsequent occurrences move to make room for the new rows. */
        db::Statement shift(
            "UPDATE playlist_tracks SET sort_order=sort_order+? WHERE playlist_id=? AND (sort_order,id)>=(?,?)", db);
        shift.BindInt64(0, slots);
        shift.BindInt64(1, playlistId);
        shift.BindInt64(2, key);
        shift.BindInt64(3, occurrence);
        if (shift.Step() != db::Done) {
            return std::nullopt;
        }
        return key;
    }

} } } }
