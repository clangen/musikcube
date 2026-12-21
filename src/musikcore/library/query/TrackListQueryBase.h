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

#include <musikcore/common/LibraryQueryJson.h>
#include <musikcore/library/QueryBase.h>
#include "TrackReadQueries.h"
#include <musikcore/library.h>
#include <musikcore/db/Connection.h>
#include <vector>
#include <musikcore/library/query/util/Serialization.h>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <nlohmann/json.hpp>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <stdexcept>

namespace musik { namespace core { namespace library { namespace query {

    class TrackListQueryBase : public musik::core::library::query::QueryBase {
        public:
            DELETE_COPY_AND_ASSIGNMENT_DEFAULTS(TrackListQueryBase)

            TrackListQueryBase() {
                this->limit = -1;
                this->offset = 0;
            }

            const TrackListData& GetResult() const noexcept {
                static const TrackListData empty(std::vector<int64_t> {}, nullptr);
                return this->result ? *this->result : empty;
            }

            mc_result ResultCode() const noexcept { return this->resultCode; }

            virtual void SetLimitAndOffset(int limit, int offset = 0) noexcept {
                this->limit = limit;
                this->offset = offset;
            }

        protected:
            enum class RowSource { Tracks, Playlist };

            int GetLimit() const noexcept { return this->limit; }
            int GetOffset() const noexcept { return this->offset; }

            std::string GetLimitAndOffset() {
                if (this->limit > 0 && this->offset >= 0) {
                    return u8fmt("LIMIT %d OFFSET %d", this->limit, this->offset);
                }
                return "";
            }

            /* for ISerialization */

            const std::string FinalizeSerializedQueryWithLimitAndOffset(nlohmann::json &output) {
                auto& options = output["options"];
                options["limit"] = this->limit;
                options["offset"] = this->offset;
                return output.dump();
            }

            void ExtractLimitAndOffsetFromDeserializedQuery(const nlohmann::json& options) {
                this->limit = options.value("limit", -1);
                this->offset = options.value("offset", 0);
            }

            nlohmann::json EncodeResult() const {
                if (this->resultCode != MC_OK) {
                    return { { "result", { { "failure", this->resultCode } } } };
                }
                const auto& rows = this->GetResult();
                std::vector<size_t> headers;
                for (size_t i = 0; i < rows.albumStarts.size(); ++i) {
                    if (rows.albumStarts[i]) {
                        headers.push_back(i);
                    }
                }
                return { { "result", {
                    { "headers", headers },
                    { "durations", serialization::DurationMapToJsonMap(rows.albumDurations) },
                    { "trackList", rows.ids },
                    { "playlistTrackIds", rows.playlistTrackIds },
                } } };
            }

            void DecodeTrackListReply(const std::string& data, RowSource source) {
                this->SetStatus(db::IQuery::Failed);
                this->DecodeResult(ParseLibraryQueryJson(data).at("result"), source);
                this->SetStatus(db::IQuery::Finished);
            }

            void DecodeResult(const nlohmann::json& input, RowSource source) {
                if (const auto failure = input.find("failure"); failure != input.end()) {
                    this->resultCode = serialization::DecodeResultCode(*failure);
                    if (this->resultCode == MC_OK) {
                        throw std::invalid_argument("invalid track list failure");
                    }
                    this->result.reset();
                    return;
                }
                this->resultCode = MC_OK;
                auto ids = DecodeIds(input.at("trackList"));
                std::vector<bool> albumStarts(ids.size());
                std::map<size_t, uint64_t> albumDurations;
                /* older remote playlists can omit grouping and durations. */
                if (const auto headers = input.find("headers"); headers != input.end()) {
                    for (const auto& header : *headers) {
                        const auto index = header.get<size_t>();
                        if (index >= ids.size()) {
                            throw std::invalid_argument("invalid album header index");
                        }
                        albumStarts[index] = true;
                    }
                }
                if (const auto durations = input.find("durations"); durations != input.end()) {
                    serialization::JsonMapToDuration(*durations, albumDurations);
                }
                /* only a saved playlist can supply occurrence IDs. older servers
                and computed results may omit them or send an empty array. */
                std::vector<int64_t> playlistTrackIds;
                if (const auto entries = input.find("playlistTrackIds"); entries != input.end()) {
                    if (!entries->empty() && (source != RowSource::Playlist || entries->size() != ids.size())) {
                        throw std::invalid_argument("unexpected playlist occurrences");
                    }
                    playlistTrackIds = DecodeIds(*entries);
                }
                this->result = std::make_shared<TrackListData>(std::move(ids), nullptr, std::move(albumStarts),
                    std::move(albumDurations), std::move(playlistTrackIds));
            }

            mc_result resultCode = MC_OK;
            std::shared_ptr<const TrackListData> result;

        private:
            static std::vector<int64_t> DecodeIds(const nlohmann::json& input) {
                const auto& values = input.get_ref<const nlohmann::json::array_t&>();
                std::vector<int64_t> ids;
                ids.reserve(values.size());
                for (const auto& value : values) {
                    /* implicit numeric conversion can turn a fraction into a different track. */
                    if (!value.is_number_integer() || value.get<uint64_t>() > INT64_MAX || value == 0) {
                        throw std::invalid_argument("invalid track or playlist occurrence ID");
                    }
                    ids.push_back(value.get<int64_t>());
                }
                return ids;
            }

            int limit, offset;

    };

} } } }
