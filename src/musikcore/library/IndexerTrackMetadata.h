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

#include <musikcore/plugin/indexer.h>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace musik { namespace core {
    class Indexer;
    namespace db {
        class Connection;
    }
} }

/* Accumulates tags, artwork, and gain for one indexer write. */
struct mc_indexer_track_metadata {
    explicit mc_indexer_track_metadata(int64_t trackId = 0)
    : trackId(trackId) {}

    /* metadata writes. */
    void SetValue(const char* metakey, const char* value);
    void ClearValue(const char* metakey);
    bool Contains(const char* metakey) const;
    void SetThumbnail(const char* data, long size);
    bool ContainsThumbnail() const { return !this->thumbnail.empty(); }
    void SetReplayGain(const mc_replay_gain_values& gain) { this->replayGain = gain; }

    /* track data. */
    std::string GetString(const char* metakey) const;

private:
    friend class musik::core::Indexer;

    long long GetInt64(const char* key, long long defaultValue = 0LL);
    int GetInt32(const char* key, unsigned int defaultValue = 0);

    bool NeedsToBeIndexed(
        const std::filesystem::path& file, musik::core::db::Connection& dbConnection, bool refreshMetadata);

    bool Save(musik::core::db::Connection& dbConnection, const std::string& libraryDirectory,
        std::vector<std::filesystem::path>& newThumbnails);

    int64_t WriteToTracksTable(musik::core::db::Connection& connection);

    int64_t trackId;

    using MetadataMap = std::multimap<std::string, std::string>;
    MetadataMap metadata;
    std::optional<mc_replay_gain_values> replayGain;
    std::vector<char> thumbnail;

    int64_t SaveThumbnail(musik::core::db::Connection& connection, const std::string& libraryDirectory,
        std::vector<std::filesystem::path>& newThumbnails);

    int64_t SaveGenre(musik::core::db::Connection& connection);

    int64_t SaveArtist(musik::core::db::Connection& connection);

    int64_t SaveAlbum(musik::core::db::Connection& connection, int64_t& thumbnailId);

    int64_t SaveSingleValueField(musik::core::db::Connection& connection, const std::string& trackMetadataKeyName,
        const std::string& fieldTableName);

    int64_t SaveMultiValueField(musik::core::db::Connection& connection, const std::string& tracksTableColumnName,
        const std::string& fieldTableName, const std::string& junctionTableName,
        const std::string& junctionTableForeignKeyColumnName);

    int64_t SaveNormalizedFieldValue(musik::core::db::Connection& dbConnection, const std::string& tableName,
        const std::string& fieldValue, bool isAggregatedValue, const std::string& relationJunctionTableName = "",
        const std::string& relationJunctionTableColumn = "");

    void SaveDirectory(musik::core::db::Connection& dbConnection, const std::string& filename);

    void SaveReplayGain(musik::core::db::Connection& dbConnection);

    void ProcessNonStandardMetadata(musik::core::db::Connection& connection);
};
