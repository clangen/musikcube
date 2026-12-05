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
#include <nlohmann/json.hpp>
#include <optional>
#include <musikcore/library.h>

#include <musikcore/library/QueryBase.h>
#include <vector>
#include <musikcore/db/Connection.h>
#include <musikcore/library/LibraryService.h>
#include <memory>

namespace musik { namespace core { namespace library { namespace query {

    class SavePlaylistQuery : public musik::core::library::query::QueryBase {
        public:
            static const std::string kQueryName;

            static std::shared_ptr<SavePlaylistQuery> Save(
                musik::core::LibraryService::Shared library,
                const std::string& playlistName,
                std::vector<int64_t> tracks);

            static std::shared_ptr<SavePlaylistQuery> Save(
                musik::core::LibraryService::Shared library,
                const std::string& playlistName,
                const std::string& categoryType,
                int64_t categoryId,
                std::optional<int32_t> ownerSource = std::nullopt);

            static std::shared_ptr<SavePlaylistQuery> Replace(
                musik::core::LibraryService::Shared library,
                const int64_t playlistId,
                std::vector<int64_t> tracks);

            static std::shared_ptr<SavePlaylistQuery> Replace(
                musik::core::LibraryService::Shared library, int64_t playlistId,
                const std::string& categoryType, int64_t categoryId);

            static std::shared_ptr<SavePlaylistQuery> Rename(
                musik::core::LibraryService::Shared library,
                const int64_t playlistId,
                const std::string& playlistName);

            static std::shared_ptr<SavePlaylistQuery> Append(
                musik::core::LibraryService::Shared library,
                const int64_t playlistId,
                std::vector<int64_t> tracks);

            static std::shared_ptr<SavePlaylistQuery> Append(
                musik::core::LibraryService::Shared library,
                const int64_t playlistId,
                const std::string& categoryType,
                int64_t categoryId);

            DELETE_CLASS_DEFAULTS(SavePlaylistQuery)

            static std::shared_ptr<SavePlaylistQuery> CreateOwned(musik::core::LibraryService::Shared library,
                const std::string& name, std::vector<int64_t> tracks,
                std::optional<int32_t> source);
            mc_result ResultCode() const { return this->result ? MC_OK : this->failure; }

            int64_t GetPlaylistId() const noexcept;

            /* IQuery */
            std::string Name() override { return kQueryName; }

            /* ISerializableQuery */
            std::string SerializeQuery() override;
            std::string SerializeResult() override;
            void DeserializeResult(const std::string& data) override;
            static std::shared_ptr<SavePlaylistQuery> DeserializeQuery(
                musik::core::LibraryService::Shared library, const nlohmann::json& request);

        protected:
            /* QueryBase */
            bool OnRun(musik::core::db::Connection &db) override;

        private:
            SavePlaylistQuery(
                musik::core::LibraryService::Shared library,
                const std::string& playlistName,
                std::vector<int64_t> tracks);

            SavePlaylistQuery(
                musik::core::LibraryService::Shared library,
                const std::string& playlistName,
                const std::string& categoryType,
                int64_t categoryId);

            SavePlaylistQuery(
                musik::core::LibraryService::Shared library,
                const int64_t playlistId,
                std::vector<int64_t> tracks);

            SavePlaylistQuery(
                musik::core::LibraryService::Shared library,
                const int64_t playlistId,
                const std::string& categoryType,
                int64_t categoryId);

            SavePlaylistQuery(
                musik::core::LibraryService::Shared library,
                const int64_t playlistId,
                const std::string& newName);

            SavePlaylistQuery(musik::core::LibraryService::Shared library); /* for query (de)serialization */

            void SendPlaylistMutationBroadcast();

            enum class Operation: int {
                Create = 1,
                Rename = 2,
                Replace = 3,
                Append = 4
            };

            bool CreatePlaylist(musik::core::db::Connection &db);
            bool RenamePlaylist(musik::core::db::Connection &db);
            bool ReplacePlaylist(musik::core::db::Connection &db);
            bool AppendToPlaylist(musik::core::db::Connection &db);

            bool AddCategoryTracksToPlaylist(musik::core::db::Connection &db, int64_t playlistId);

            bool AddTracksToPlaylist(
                musik::core::db::Connection &db,
                int64_t playlistId,
                const std::vector<int64_t>& tracks);

            bool ValidateMembership(musik::core::db::Connection& db);
            std::optional<int32_t> ownerSource;
            mc_result failure { MC_ERROR_IO };
            bool result{ false };
            Operation op;
            musik::core::LibraryService::Shared library;
            std::string playlistName, categoryType;
            int64_t playlistId { 0 }, categoryId { -1 };
            std::optional<std::vector<int64_t>> tracks;
    };

} } } }
