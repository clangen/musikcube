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
#include "musikcore/common/Filesystem.h"

#include <musikcore/library/IndexerTrackMetadata.h>

#include <musikcore/support/Common.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/db/Connection.h>
#include <musikcore/db/Statement.h>
#include <musikcore/debug.h>
#include <musikcore/common/Contract.h>

#include <chrono>
#include <cstring>
#include <set>
#include <unordered_map>

using musik::core::sdk::fs::pathToUtf8;

using namespace musik::core;
using namespace musik::core::sdk;

using namespace std::chrono;

#define GENRE_TRACK_COLUMN_NAME "genre"
#define GENRES_TABLE_NAME "genres"
#define GENRE_TRACK_JUNCTION_TABLE_NAME "track_genres"
#define GENRE_TRACK_FOREIGN_KEY "genre_id"

#define ARTIST_TRACK_COLUMN_NAME "artist"
#define ARTISTS_TABLE_NAME "artists"
#define ARTIST_TRACK_JUNCTION_TABLE_NAME "track_artists"
#define ARTIST_TRACK_FOREIGN_KEY "artist_id"

/* http://stackoverflow.com/a/2351171 */
static size_t hash32(const char* str) noexcept {
    unsigned int h;
    unsigned char *p;
    h = 0;
    for (p = (unsigned char*)str; *p != '\0'; p++) {
        h = 37 * h + *p;
    }
    h += (h >> 5);
    return h;
}

std::string mc_indexer_track_metadata::GetString(const char* key) const {
    const auto it = this->metadata.find(key);
    return it == this->metadata.end() ? std::string{} : it->second;
}

long long mc_indexer_track_metadata::GetInt64(const char* key, long long defaultValue) {
    try {
        std::string value = GetString(key);
        if (value.size()) {
            return std::stoll(GetString(key));
        }
    } catch (...) {
    }
    return defaultValue;
}

int mc_indexer_track_metadata::GetInt32(const char* key, unsigned int defaultValue) {
    try {
        std::string value = GetString(key);
        if (value.size()) {
            return std::stol(GetString(key));
        }
    }
    catch (...) {
    }
    return defaultValue;
}

void mc_indexer_track_metadata::SetValue(const char* metakey, const char* value) {
    if (metakey && value && strlen(value)) {
        this->metadata.insert(
            std::pair<std::string, std::string>(metakey,value));
    }
}

void mc_indexer_track_metadata::ClearValue(const char* key) {
    this->metadata.erase(key);
}

bool mc_indexer_track_metadata::Contains(const char* key) const {
    return this->metadata.find(key) != this->metadata.end();
}

void mc_indexer_track_metadata::SetThumbnail(const char* data, long size) {
    this->thumbnail.assign(data, data + size);
}

bool mc_indexer_track_metadata::NeedsToBeIndexed(
    const std::filesystem::path &file,
    db::Connection &dbConnection,
    bool refreshMetadata)
{
    try {
        const auto path = pathToUtf8(file);
        this->SetValue("path", path.c_str());
        this->SetValue("filename", path.c_str());

        size_t lastDot = pathToUtf8(file.filename()).find_last_of(".");
        if (lastDot != std::string::npos) {
            this->SetValue("extension", pathToUtf8(file.filename()).substr(lastDot + 1).c_str());
        }

        const size_t fileSize = (size_t) std::filesystem::file_size(file);
        const int64_t fileTime = (int64_t) duration_cast<milliseconds>(
            std::filesystem::last_write_time(file).time_since_epoch()).count();

        this->SetValue("filesize", std::to_string(fileSize).c_str());
        this->SetValue("filetime", std::to_string(fileTime).c_str());

        db::Statement stmt(
            "SELECT id, filename, filesize, filetime " \
            "FROM tracks t " \
            "WHERE filename=?", dbConnection);

        stmt.BindText(0, this->GetString("filename"));


        if (stmt.Step() == db::Row) {
            this->trackId = stmt.ColumnInt64(0);
            const int dbFileSize = stmt.ColumnInt32(2);
            const int64_t dbFileTime = stmt.ColumnInt64(3);

            if (!refreshMetadata && fileSize == dbFileSize && fileTime == dbFileTime) {
                return false;
            }
        }
    }
    catch (...) {
    }

    return true;
}

static int stringToInt(const std::string& str, const int defaultValue) {
    try {
        if (str.size()) {
            return std::stoi(str, 0, 10);
        }
    }
    catch (...) {
    }
    return defaultValue;
}

int64_t mc_indexer_track_metadata::WriteToTracksTable(db::Connection& dbConnection) {
    std::string externalId = this->GetString("external_id");
    int64_t id = this->trackId;

    if (externalId.size() == 0) {
        return 0;
    }

    const int sourceId = this->GetInt32("source_id", 0);

    /* if there's no ID specified, but we have an external ID, let's
    see if we can find the corresponding ID. this can happen when
    IInputSource plugins are reading/writing track data. */
    if (id == 0) {
        db::Statement stmt("SELECT id FROM tracks WHERE source_id=? AND external_id=?", dbConnection);
        stmt.BindInt32(0, sourceId);
        stmt.BindText(1, externalId);
        if (stmt.Step() == db::Row) {
            id = stmt.ColumnInt64(0);
            this->trackId = id;
        }
    }

    std::string query;

    if (id != 0) {
        query =
            "UPDATE tracks "
            "SET track=?, disc=?, bpm=?, duration=?, filesize=?, "
            "    title=?, rating=?, filename=?, filetime=?, path_id=?, "
            "    date_updated=julianday('now'), external_id=? "
            "WHERE id=?";
    }
    else {
        query =
            "INSERT INTO tracks "
            "(track, disc, bpm, duration, filesize, title, rating, filename, "
            " filetime, path_id, external_id, date_added, date_updated) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, julianday('now'), julianday('now'))";
    }

    db::Statement stmt(query.c_str(), dbConnection);

    int bindPos = 0;
    stmt.BindInt32(bindPos++, stringToInt(this->GetString("track"), 1));
    stmt.BindInt32(bindPos++, stringToInt(this->GetString("disc"), 1));
    stmt.BindText(bindPos++, this->GetString("bpm"));
    stmt.BindInt32(bindPos++, this->GetInt32("duration"));
    stmt.BindInt32(bindPos++, this->GetInt32("filesize"));
    stmt.BindText(bindPos++, this->GetString("title"));
    stmt.BindInt32(bindPos++, stringToInt(this->GetString("rating"), 0));
    stmt.BindText(bindPos++, this->GetString("filename"));
    stmt.BindInt64(bindPos++, this->GetInt64("filetime"));
    stmt.BindInt64(bindPos++, this->GetInt64("path_id"));
    stmt.BindText(bindPos++, this->GetString("external_id"));

    if (id != 0) {
        stmt.BindInt64(bindPos++, id);
    }

    if (stmt.Step() == db::Done) {
        if (id == 0) {
            return dbConnection.LastInsertedId();
        }
    }

    return id;
}

static void removeRelation(
    db::Connection& connection,
    const std::string& field,
    int64_t trackId)
{
    std::string query = u8fmt("DELETE FROM %s WHERE track_id=?", field.c_str());
    db::Statement stmt(query.c_str(), connection);
    stmt.BindInt64(0, trackId);
    stmt.Step();
}

static void removeKnownFields(std::multimap<std::string, std::string>& metadata) {
    metadata.erase("album_artist");
    metadata.erase("album");
    metadata.erase("artist");
    metadata.erase("bpm");
    metadata.erase("disc");
    metadata.erase("duration");
    metadata.erase("extension");
    metadata.erase("external_id");
    metadata.erase("filename");
    metadata.erase("filesize");
    metadata.erase("filetime");
    metadata.erase("genre");
    metadata.erase("path");
    metadata.erase("rating");
    metadata.erase("source_id");
    metadata.erase("title");
    metadata.erase("title");
    metadata.erase("track");
    metadata.erase("visible");
}

void mc_indexer_track_metadata::SaveReplayGain(db::Connection& dbConnection)
{
    if (!replayGain) {
        return;
    }
    db::Statement removeOld("DELETE FROM replay_gain WHERE track_id=?", dbConnection);
    removeOld.BindInt64(0, trackId);
    removeOld.Step();

    if (replayGain->album_gain.present || replayGain->album_peak.present ||
        replayGain->track_gain.present || replayGain->track_peak.present)
    {
        db::Statement insert("INSERT INTO replay_gain (track_id,album_gain,album_peak,track_gain,track_peak) "
            "VALUES (?,?,?,?,?)", dbConnection);
        insert.BindInt64(0, trackId);
        const auto bind = [&](int column, mc_replay_gain_value tag) {
            if (tag.present) {
                insert.BindFloat(column, tag.value);
            }
            else {
                insert.BindNull(column);
            }
        };
        bind(1, replayGain->album_gain);
        bind(2, replayGain->album_peak);
        bind(3, replayGain->track_gain);
        bind(4, replayGain->track_peak);
        insert.Step();
    }
}

int64_t mc_indexer_track_metadata::SaveThumbnail(db::Connection& connection, const std::string& libraryDirectory,
    std::vector<std::filesystem::path>& newThumbnails)
{
    int64_t thumbnailId = 0;

    if (!this->thumbnail.empty()) {
        const int64_t sum = Checksum(this->thumbnail.data(), static_cast<int>(this->thumbnail.size()));

        db::Statement thumbs("SELECT id FROM thumbnails WHERE filesize=? AND checksum=?", connection);
        thumbs.BindInt32(0, static_cast<int>(this->thumbnail.size()));
        thumbs.BindInt64(1, sum);

        if (thumbs.Step() == db::Row) {
            thumbnailId = thumbs.ColumnInt64(0); /* thumbnail already exists */
        }

        if (thumbnailId == 0) { /* doesn't exist yet, let's insert the record and write the file */
            db::Statement insertThumb("INSERT INTO thumbnails (filesize,checksum) VALUES (?,?)", connection);
            insertThumb.BindInt32(0, static_cast<int>(this->thumbnail.size()));
            insertThumb.BindInt64(1, sum);

            if (insertThumb.Step() == db::Done) {
                thumbnailId = connection.LastInsertedId();

                const auto filename = musik::core::sdk::fs::pathFromUtf8(libraryDirectory) /
                    "thumbs" / (std::to_string(thumbnailId) + ".jpg");

                /* SQLite can roll back the row, but the indexer must remove its file. */
                newThumbnails.push_back(filename);
#ifdef WIN32
                FILE* thumbFile = _wfopen(filename.c_str(), L"wb");
#else
                FILE* thumbFile = fopen(filename.c_str(), "wb");
#endif
                bool written = false;
                if (thumbFile) {
                    const auto size = this->thumbnail.size();
                    const auto count = fwrite(this->thumbnail.data(), 1, size, thumbFile);
                    written = fclose(thumbFile) == 0 && count == size;
                    if (!written) {
                        std::error_code error;
                        std::filesystem::remove(filename, error);
                        if (error) {
                            musik::debug::warning("Indexer", "could not remove incomplete thumbnail " +
                                pathToUtf8(filename));
                        }
                    }
                }
                if (!written) {
                    /* never publish a thumbnail row for a missing or partial file. */
                    db::Statement removeThumb("DELETE FROM thumbnails WHERE id=?", connection);
                    removeThumb.BindInt64(0, thumbnailId);
                    musik::contract::Assert(removeThumb.Step() == db::Done,
                        "could not remove failed thumbnail record");
                    musik::debug::warning("Indexer", "could not write thumbnail " + pathToUtf8(filename));
                    thumbnailId = 0;
                }
            }
        }
    }

    return thumbnailId;
}

void mc_indexer_track_metadata::ProcessNonStandardMetadata(db::Connection& connection) {
    MetadataMap unknownFields(this->metadata);
    removeKnownFields(unknownFields);

    if (unknownFields.empty()) {
        return;
    }
    std::set<int64_t> saved;
    db::Statement selectKey("SELECT id FROM meta_keys WHERE name=?", connection);
    db::Statement insertKey("INSERT INTO meta_keys (name) VALUES (?)", connection);
    db::Statement selectValue("SELECT id FROM meta_values WHERE meta_key_id=? AND content=?", connection);
    db::Statement insertValue("INSERT INTO meta_values (meta_key_id,content) VALUES (?,?)", connection);
    db::Statement attach("INSERT INTO track_meta (track_id,meta_value_id) VALUES (?,?)", connection);
    for (const auto& [key, value] : unknownFields) {
        selectKey.Reset();
        selectKey.BindText(0, key);
        int64_t keyId;
        if (selectKey.Step() == db::Row) {
            keyId = selectKey.ColumnInt64(0);
        }
        else {
            insertKey.Reset();
            insertKey.BindText(0, key);
            if (insertKey.Step() != db::Done) {
                continue;
            }
            keyId = connection.LastInsertedId();
        }

        selectValue.Reset();
        selectValue.BindInt64(0, keyId);
        selectValue.BindText(1, value);
        int64_t valueId;
        if (selectValue.Step() == db::Row) {
            valueId = selectValue.ColumnInt64(0);
        }
        else {
            insertValue.Reset();
            insertValue.BindInt64(0, keyId);
            insertValue.BindText(1, value);
            if (insertValue.Step() != db::Done) {
                continue;
            }
            valueId = connection.LastInsertedId();
        }

        if (saved.insert(valueId).second) {
            attach.Reset();
            attach.BindInt64(0, this->trackId);
            attach.BindInt64(1, valueId);
            attach.Step();
        }
    }
}

static std::string createTrackExternalId(mc_indexer_track_metadata& track) {
    size_t hash1 = hash32(track.GetString("filename").c_str());

    size_t hash2 = hash32(
        (track.GetString("title") +
        track.GetString("album") +
        track.GetString("artist") +
        track.GetString("album_artist") +
        track.GetString("filesize") +
        track.GetString("duration")).c_str());

    return std::string("local-") + std::to_string(hash1) + "-" + std::to_string(hash2);
}

int64_t mc_indexer_track_metadata::SaveAlbum(db::Connection& db, int64_t& thumbnailId) {
    const auto album = this->GetString("album");
    const auto albumId = hash32((album + "-" + this->GetString("album_artist")).c_str());
    db::Statement lookup("SELECT thumbnail_id FROM albums WHERE id=?", db);
    lookup.BindInt64(0, albumId);
    const bool exists = lookup.Step() == db::Row;
    const int64_t previous = exists ? lookup.ColumnInt64(0) : 0;
    if (!exists) {
        db::Statement insert("INSERT INTO albums (id, name, thumbnail_id) VALUES (?, ?, ?)", db);
        insert.BindInt64(0, albumId);
        insert.BindText(1, album);
        insert.BindInt64(2, thumbnailId);
        insert.Step();
    }
    else if (thumbnailId && thumbnailId != previous) {
        /* art can first appear on a later track. update earlier tracks in the
        same transaction so a failed scan rolls back the whole album change. */
        db::Statement update("UPDATE albums SET thumbnail_id=? WHERE id=?", db);
        update.BindInt64(0, thumbnailId);
        update.BindInt64(1, albumId);
        update.Step();
        db::Statement tracks("UPDATE tracks SET thumbnail_id=? WHERE album_id=?", db);
        tracks.BindInt64(0, thumbnailId);
        tracks.BindInt64(1, albumId);
        tracks.Step();
    }
    else if (!thumbnailId) {
        thumbnailId = previous;
    }
    return albumId;
}

int64_t mc_indexer_track_metadata::SaveSingleValueField(db::Connection& db,
    const std::string& key, const std::string& table)
{
    const auto value = this->GetString(key.c_str());
    db::Statement lookup(("SELECT id FROM " + table + " WHERE name=?").c_str(), db);
    lookup.BindText(0, value);
    if (lookup.Step() == db::Row) {
        return lookup.ColumnInt64(0);
    }
    db::Statement insert(("INSERT INTO " + table + " (name) VALUES (?)").c_str(), db);
    insert.BindText(0, value);
    return insert.Step() == db::Done ? db.LastInsertedId() : 0;
}

int64_t mc_indexer_track_metadata::SaveMultiValueField(
    db::Connection& connection,
    const std::string& tracksTableColumnName,
    const std::string& fieldTableName,
    const std::string& junctionTableName,
    const std::string& junctionTableForeignKeyColumnName)
{
    std::string aggregatedValue;
    int64_t fieldId = 0;
    int count = 0;

    std::set<std::string> processed; /* for deduping */

    auto values = this->metadata.equal_range(tracksTableColumnName);
    while (values.first != values.second) {
        if (processed.find(values.first->second) == processed.end()) {
            processed.insert(values.first->second);

            std::string value = values.first->second;

            fieldId = SaveNormalizedFieldValue(
                connection,
                fieldTableName,
                value,
                false,
                junctionTableName,
                junctionTableForeignKeyColumnName);

            if (count != 0) {
                aggregatedValue += ", ";
            }

            aggregatedValue += value;

            ++count;
        }

        ++values.first;
    }

    if (count > 1 || fieldId == 0) {
        fieldId = SaveNormalizedFieldValue(
            connection, fieldTableName, aggregatedValue, true);
    }

    return fieldId;
}

int64_t mc_indexer_track_metadata::SaveGenre(db::Connection& dbConnection) {
    return this->SaveMultiValueField(
        dbConnection,
        GENRE_TRACK_COLUMN_NAME,
        GENRES_TABLE_NAME,
        GENRE_TRACK_JUNCTION_TABLE_NAME,
        GENRE_TRACK_FOREIGN_KEY);
}

int64_t mc_indexer_track_metadata::SaveArtist(db::Connection& dbConnection) {
    return this->SaveMultiValueField(
        dbConnection,
        ARTIST_TRACK_COLUMN_NAME,
        ARTISTS_TABLE_NAME,
        ARTIST_TRACK_JUNCTION_TABLE_NAME,
        ARTIST_TRACK_FOREIGN_KEY);
}

void mc_indexer_track_metadata::SaveDirectory(db::Connection& db, const std::string& filename) {
    try {
        std::string dir = NormalizeDir(
            pathToUtf8(std::filesystem::path(musik::core::sdk::fs::pathFromUtf8(filename)).parent_path()));

        int64_t dirId = -1;
        db::Statement find("SELECT id FROM directories WHERE name=?", db);
        find.BindText(0, dir);
        if (find.Step() == db::Row) {
            dirId = find.ColumnInt64(0);
        }
        else {
            db::Statement insert("INSERT INTO directories (name) VALUES (?)", db);
            insert.BindText(0, dir);
            if (insert.Step() == db::Done) {
                dirId = db.LastInsertedId();
            }
        }

        if (dirId != -1) {
            db::Statement update("UPDATE tracks SET directory_id=? WHERE id=?", db);
            update.BindInt64(0, dirId);
            update.BindInt64(1, this->trackId);
            update.Step();
        }
    }
    catch (...) {
        /* not much we can do, but we don't want the app to die if we're
        unable to parse its directory. */
    }
}

bool mc_indexer_track_metadata::Save(db::Connection& dbConnection, const std::string& libraryDirectory,
    std::vector<std::filesystem::path>& newThumbnails)
{
    const auto errors = dbConnection.ErrorCount();
    static bool disableAlbumArtistFallback =
        Settings::ForComponent("settings")
            ->GetBool(prefs::keys::DisableAlbumArtistFallback, false);

    if (!disableAlbumArtistFallback && this->GetString("album_artist") == "") {
        this->SetValue("album_artist", this->GetString("artist").c_str());
    }

    if (this->GetString("external_id") == "") {
        this->SetValue("external_id", createTrackExternalId(*this).c_str());
    }

    /* remove existing relations -- we're going to update them with fresh data */

    if (this->trackId != 0) {
        removeRelation(dbConnection, "track_genres", this->trackId);
        removeRelation(dbConnection, "track_artists", this->trackId);
        removeRelation(dbConnection, "track_meta", this->trackId);
    }

    /* write generic info to the tracks table */

    this->trackId = this->WriteToTracksTable(dbConnection);

    if (!this->trackId) {
        return false;
    }

    int64_t thumbnailId = this->SaveThumbnail(dbConnection, libraryDirectory, newThumbnails);
    const int64_t albumId = this->SaveAlbum(dbConnection, thumbnailId);
    const int64_t genreId = this->SaveGenre(dbConnection);
    const int64_t artistId = this->SaveArtist(dbConnection);
    int64_t albumArtistId = this->SaveSingleValueField(dbConnection, "album_artist", "artists");

    /* ensure we have a correct source id */
    int sourceId = 0;

    try {
        std::string source = this->GetString("source_id");
        if (source.size()) {
            sourceId = std::stoi(source.c_str());
        }
    }
    catch (...) {
        /* shouldn't happen... */
    }

    /* update all of the track foreign keys */

    {
        db::Statement stmt(
            "UPDATE tracks " \
            "SET album_id=?, visual_genre_id=?, visual_artist_id=?, album_artist_id=?, thumbnail_id=?, source_id=? " \
            "WHERE id=?", dbConnection);

        stmt.BindInt64(0, albumId);
        stmt.BindInt64(1, genreId);
        stmt.BindInt64(2, artistId);
        stmt.BindInt64(3, albumArtistId);
        stmt.BindInt64(4, thumbnailId);
        stmt.BindInt64(5, sourceId);
        stmt.BindInt64(6, this->trackId);
        stmt.Step();
    }

    ProcessNonStandardMetadata(dbConnection);

    /* sometimes indexer source plugins save the 'filename' field with a custom,
    encoded URI. in these cases the plugin can populate a 'directory' field
    with the actual directory, if one exists. otherwise, we'll just extract
    the directory from the 'filename'. */
    std::string path = this->GetString("directory").size() ?
        this->GetString("directory") : this->GetString("filename");

    SaveDirectory(dbConnection, path);

    SaveReplayGain(dbConnection);

    return dbConnection.ErrorCount() == errors;
}

int64_t mc_indexer_track_metadata::SaveNormalizedFieldValue(
    db::Connection &dbConnection,
    const std::string& tableName,
    const std::string& fieldValue,
    bool isAggregatedValue,
    const std::string& relationJunctionTableName,
    const std::string& relationJunctionTableColumn)
{
    int64_t fieldId = 0;

    std::string lookup = u8fmt("SELECT id FROM %s WHERE name=?", tableName.c_str());
    db::Statement select(lookup.c_str(), dbConnection);
    select.BindText(0, fieldValue);
    if (select.Step() == db::Row) {
        fieldId = select.ColumnInt64(0);
    }

    /* not found? insert. */

    if (fieldId == 0) {
        std::string query = u8fmt(
            "INSERT INTO %s (name, aggregated) VALUES (?, ?)", tableName.c_str());

        db::Statement stmt(query.c_str(), dbConnection);
        stmt.BindText(0, fieldValue);
        stmt.BindInt32(1, isAggregatedValue ? 1 : 0);

        if (stmt.Step() == db::Done) {
            fieldId = dbConnection.LastInsertedId();
        }
    }

    /* if this is a normalized value it may need to be inserted into a
    junction table. see if we were asked to do this... */

    if (relationJunctionTableName.size() && relationJunctionTableColumn.size()) {
        std::string query = u8fmt(
            "INSERT INTO %s (track_id, %s) VALUES (?, ?)",
            relationJunctionTableName.c_str(), relationJunctionTableColumn.c_str());

        db::Statement stmt(query.c_str(), dbConnection);
        stmt.BindInt64(0, this->trackId);
        stmt.BindInt64(1, fieldId);
        stmt.Step();
    }

    return fieldId;
}
