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

#pragma once

#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/api-impl/sdk/track-page.h>
#include <musikcore/library.hpp>
#include <span>
#include <musikcore/db/Statement.h>
#include <musikcore/db/Connection.h>
#include <musikcore/plugin/metadata.h>

namespace musik { namespace core { namespace library { namespace query {

    namespace tracks {
        static const std::string kColumns = "t.id, t.track, t.disc, t.bpm, t.duration, t.filesize, t.title, t.filename, t.thumbnail_id, al.name AS album, alar.name AS album_artist, gn.name AS genre, ar.name AS artist, t.filetime, t.visual_genre_id, t.visual_artist_id, t.album_artist_id, t.album_id, t.source_id, t.external_id, t.rating, replay_gain.album_gain, replay_gain.album_peak, replay_gain.track_gain, replay_gain.track_peak ";
        static const std::string kTables = "tracks t, albums al, artists alar, artists ar, genres gn";
        static const std::string kReplayGainJoin = "replay_gain ON t.id=replay_gain.track_id";
        static const std::string kPredicate = "t.album_id=al.id AND t.album_artist_id=alar.id AND t.visual_genre_id=gn.id AND t.visual_artist_id=ar.id";

        static const std::string kAllMetadataQueryById =
            "SELECT DISTINCT " + kColumns + " " +
            "FROM " + kTables + " " +
            "LEFT JOIN " + kReplayGainJoin + " " +
            "WHERE t.id=? AND " + kPredicate;

        static const std::string kAllMetadataQueryByIdBatch =
            "SELECT DISTINCT " + kColumns + " " +
            "FROM " + kTables + " " +
            "LEFT JOIN " + kReplayGainJoin + " " +
            "WHERE t.id IN ({{ids}}) AND " + kPredicate;

        static const std::string kAllMetadataQueryByExternalId =
            "SELECT DISTINCT " + kColumns + " " +
            "FROM " + kTables + " " +
            "LEFT JOIN " + kReplayGainJoin + " " +
            "WHERE t.external_id=? AND " + kPredicate;

        static const std::string kIdsOnlyQueryById =
            "SELECT DISTINCT id, external_id, source_id FROM tracks WHERE tracks.id=?";

        static const std::string kIdsOnlyQueryByExternalId =
            "SELECT DISTINCT id, external_id, source_id FROM tracks WHERE tracks.external_id=?";

        /* in SELECT column order, immediately after the track id. */
        inline const char* const kMetadataFields[] = {
            constants::Track::TRACK_NUM,
            constants::Track::DISC_NUM,
            constants::Track::BPM,
            constants::Track::DURATION,
            constants::Track::FILESIZE,
            constants::Track::TITLE,
            constants::Track::FILENAME,
            constants::Track::THUMBNAIL_ID,
            constants::Track::ALBUM,
            constants::Track::ALBUM_ARTIST,
            constants::Track::GENRE,
            constants::Track::ARTIST,
            constants::Track::FILETIME,
            constants::Track::GENRE_ID,
            constants::Track::ARTIST_ID,
            constants::Track::ALBUM_ARTIST_ID,
            constants::Track::ALBUM_ID,
            constants::Track::SOURCE_ID,
            constants::Track::EXTERNAL_ID,
            constants::Track::RATING,
        };
        inline const char* const kIdentityFields[] = {
            constants::Track::EXTERNAL_ID,
            constants::Track::SOURCE_ID,
        };

        inline mc_replay_gain_values ReadReplayGain(db::Statement& trackQuery) {
            mc_replay_gain_values gain = MC_REPLAY_GAIN_VALUES_DEFAULT;
            const auto read = [&](int column) -> mc_replay_gain_value {
                return { trackQuery.ColumnFloat(column), !trackQuery.IsNull(column) };
            };
            gain.album_gain = read(21);
            gain.album_peak = read(22);
            gain.track_gain = read(23);
            gain.track_peak = read(24);
            return gain;
        }

        template<typename Metadata>
        void ParseFullTrackMetadata(Metadata& result, db::Statement& trackQuery) {
            int column = 1;
            for (const auto* name : kMetadataFields) {
                result.SetValue(name, trackQuery.ColumnText(column++));
            }
            result.SetReplayGain(ReadReplayGain(trackQuery));
        }

        ProjectedTrackPage::Row ReadTrackRow(db::Statement& row);
    }

} } } }
