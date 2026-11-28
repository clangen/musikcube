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

#include <musikcore/library/QueryBase.h>
#include "TrackReadQueries.h"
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

            const TrackSearchRows& GetResult() const noexcept { return this->result; }

            virtual void SetLimitAndOffset(int limit, int offset = 0) noexcept {
                this->limit = limit;
                this->offset = offset;
            }

        protected:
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
                std::vector<size_t> headers;
                for (size_t i = 0; i < result.albumStarts.size(); ++i) {
                    if (result.albumStarts[i]) {
                        headers.push_back(i);
                    }
                }
                return { { "result", {
                    { "headers", headers },
                    { "durations", serialization::DurationMapToJsonMap(result.albumDurations) },
                    { "trackList", result.ids },
                    { "playlistTrackIds", result.playlistTrackIds },
                } } };
            }

            void DecodeResult(const nlohmann::json& input) {
                result = {};
                result.ids = input.at("trackList").get<std::vector<int64_t>>();
                result.albumStarts.resize(result.ids.size());
                /* older remote playlists can omit grouping and durations. */
                if (const auto headers = input.find("headers"); headers != input.end()) {
                    for (const auto& header : *headers) {
                        const auto index = header.get<size_t>();
                        if (index >= result.ids.size()) {
                            throw std::invalid_argument("invalid album header index");
                        }
                        result.albumStarts[index] = true;
                    }
                }
                if (const auto durations = input.find("durations"); durations != input.end()) {
                    serialization::JsonMapToDuration(*durations, result.albumDurations);
                }
                result.playlistTrackIds = input.value("playlistTrackIds", std::vector<int64_t> {});
                if (!result.playlistTrackIds.empty() && result.playlistTrackIds.size() != result.ids.size()) {
                    throw std::invalid_argument("invalid playlist occurrence count");
                }
            }

            TrackSearchRows result;

        private:
            int limit, offset;

    };

} } } }
