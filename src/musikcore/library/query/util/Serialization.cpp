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
#include "Serialization.h"
#include <musikcore/api-impl/sdk/track-page.h>
#include <set>
#include <string_view>
#include "ReplayGain.h"
#include "TrackQueryFragments.h"

using namespace musik::core;
using namespace musik::core::library::query;

namespace musik { namespace core { namespace library { namespace query {

    namespace serialization {
        mc_result DecodeResultCode(const nlohmann::json& value) {
            /* converting straight to the enum can turn a fractional or
            oversized status into a successful write. */
            if (!value.is_number_integer() || value.get<uint64_t>() > MC_ERROR_LIBRARY_MISMATCH) {
                throw std::invalid_argument("invalid library result code");
            }
            return value.get<mc_result>();
        }

        /* keep the boolean result on the wire. only an explicit missing
        target distinguishes a completed rejection from a failed query. */
        std::string EncodeWriteResult(mc_result result) {
            nlohmann::json output;
            output["result"] = result == MC_OK;
            if (result != MC_OK) {
                output["failure"] = result;
            }
            return output.dump();
        }

        mc_result DecodeWriteResult(const std::string& data) {
            const auto input = nlohmann::json::parse(data);
            if (input.at("result").get<bool>()) {
                return MC_OK;
            }
            const auto failure = input.find("failure");
            return failure != input.end() && failure->is_number_integer() && *failure == MC_ERROR_NOT_FOUND
                ? MC_ERROR_NOT_FOUND
                : MC_ERROR_IO;
        }

        TrackSortType DecodeTrackSort(const nlohmann::json& value) {
            if (!value.is_number_integer() || value < 0 || value > static_cast<int>(TrackSortType::Duration) ||
                !kTrackListSortOrderBy.contains(value.get<TrackSortType>()))
            {
                throw std::invalid_argument("invalid track sort order");
            }
            return value.get<TrackSortType>();
        }

        std::vector<CategorySelection> DecodeSelections(const nlohmann::json& selections) {
            if (!selections.is_array() || selections.size() > MC_LIBRARY_FILTER_MAX_SELECTIONS) {
                throw std::invalid_argument("invalid category selections");
            }
            std::vector<CategorySelection> result;
            std::set<std::string_view> fields;
            for (const auto& entry : selections) {
                if (!entry.is_array() || entry.size() != 2 || !entry[0].is_string() ||
                    !entry[1].is_number_integer() || entry[1].get<int64_t>() < 0)
                {
                    throw std::invalid_argument("invalid category selection");
                }
                const auto& field = entry[0].get_ref<const std::string&>();
                fields.insert(field);
                if (field.empty() || fields.size() > MC_LIBRARY_FILTER_MAX_FIELDS) {
                    throw std::invalid_argument("invalid category selection field");
                }
                result.push_back({
                    .field = field,
                    .key = entry[1].get<int64_t>(),
                });
            }
            return result;
        }

        nlohmann::json MetadataMapsToJson(const std::vector<AlbumRecord>& input) {
            nlohmann::json result;
            for (const auto& album : input) {
                nlohmann::json metadata;
                for (const auto& [key, value] : album.metadata) {
                    metadata[key] = value;
                }
                result.push_back({
                    { "id", album.id },
                    { "value", album.value },
                    { "type", album.type },
                    { "metadata", metadata },
                });
            }
            return result;
        }

        void MetadataMapsFromJson(const nlohmann::json& input, std::vector<AlbumRecord>& output) {
            output.clear();
            for (const auto& element : input) {
                AlbumRecord album {
                    .id = element.value("id", -1LL),
                    .value = element.value("value", "unknown"),
                    .type = element.value("type", "unknown"),
                };
                for (const auto& kv : element["metadata"].items()) {
                    album.metadata.emplace(kv.key(), kv.value().get<std::string>());
                }
                output.push_back(std::move(album));
            }
        }

        static nlohmann::json gainToJson(const mc_replay_gain_values& gain) {
            /* legacy readers interpret an omitted field as unity. the marker tells new readers
            that a transmitted unity value is a real tag. */
            nlohmann::json values = { { "explicitPresence", true } };
            const auto put = [&](const char* key, mc_replay_gain_value tag) {
                if (tag.present) {
                    values[key] = tag.value;
                }
            };
            put("albumGain", gain.album_gain);
            put("albumPeak", gain.album_peak);
            put("trackGain", gain.track_gain);
            put("trackPeak", gain.track_peak);
            return values;
        }

        static std::optional<mc_replay_gain_values> gainFromJson(const nlohmann::json& row) {
            const auto values = row.find("replayGain");
            if (values == row.end() || values->is_null()) {
                return std::nullopt;
            }
            mc_replay_gain_values gain = MC_REPLAY_GAIN_VALUES_DEFAULT;
            const bool explicitPresence = values->value("explicitPresence", false);
            const auto get = [&](const char* key) -> mc_replay_gain_value {
                const auto tag = values->find(key);
                if (tag == values->end()) {
                    return {};
                }
                const float value = tag->get<float>();
                return { value, explicitPresence || value != 1.0f };
            };
            gain.album_gain = get("albumGain");
            gain.album_peak = get("albumPeak");
            gain.track_gain = get("trackGain");
            gain.track_peak = get("trackPeak");
            return StoredReplayGain(gain);
        }

        nlohmann::json ProjectedRowToJson(const ProjectedTrackPage::Row& row) {
            nlohmann::json output = {
                { "id", row.id },
                { "values", row.fields },
            };
            if (row.replayGain) {
                output["replayGain"] = gainToJson(*row.replayGain);
            }
            return output;
        }

        ProjectedTrackPage::Row ProjectedRowFromJson(const nlohmann::json& input) {
            return {
                .id = input.at("id").get<int64_t>(),
                .fields = input.at("values").get<std::vector<std::vector<std::string>>>(),
                .replayGain = gainFromJson(input),
            };
        }

        /* older readers expect a gain object even for untagged tracks. */
        static void writeGain(nlohmann::json& output, const std::optional<mc_replay_gain_values>& gain) {
            const mc_replay_gain_values defaults = MC_REPLAY_GAIN_VALUES_DEFAULT;
            output["replayGain"] = gainToJson(gain.value_or(defaults));
        }

        nlohmann::json TrackToJson(const api::Track& track, bool onlyIds) {
            nlohmann::json output = { { "id", track.Id() } };
            const auto fields = onlyIds
                ? std::span<const char* const>(tracks::kIdentityFields)
                : std::span<const char* const>(tracks::kMetadataFields);
            /* older readers default missing keys to "". preserve explicit empty strings. */
            for (const auto* field : fields) {
                const auto value = track.Value(field);
                if (value.data()) {
                    output[field] = std::string(value);
                }
            }
            if (!onlyIds) {
                writeGain(output, track.ReplayGain());
            }
            return output;
        }

        nlohmann::json FullTrackRowToJson(const ProjectedTrackPage::Row& row) {
            nlohmann::json output = { { "id", row.id } };
            for (size_t i = 0; i < std::size(tracks::kMetadataFields); ++i) {
                if (!row.fields[i].empty()) {
                    output[tracks::kMetadataFields[i]] = row.fields[i].front();
                }
            }
            writeGain(output, row.replayGain);
            return output;
        }

        static ProjectedTrackPage::Row readTrackRow(const nlohmann::json& input,
            std::span<const char* const> fields)
        {
            ProjectedTrackPage::Row row { input.at("id").get<int64_t>(), {} };
            row.fields.resize(fields.size());
            for (size_t i = 0; i < fields.size(); ++i) {
                const auto value = input.find(fields[i]);
                if (value != input.end()) {
                    row.fields[i].push_back(value->get<std::string>());
                }
            }
            return row;
        }

        ProjectedTrackPage::Row FullTrackRowFromJson(const nlohmann::json& input) {
            auto row = readTrackRow(input, tracks::kMetadataFields);
            row.replayGain = gainFromJson(input);
            return row;
        }

        api::Track TrackFromJson(const nlohmann::json& input, bool onlyIds) {
            const auto fields = onlyIds
                ? std::span<const char* const>(tracks::kIdentityFields)
                : std::span<const char* const>(tracks::kMetadataFields);
            ProjectedTrackPage rows;
            rows.names.assign(fields.begin(), fields.end());
            rows.rows.push_back(onlyIds ? readTrackRow(input, fields) : FullTrackRowFromJson(input));
            rows.total = 1;
            auto page = AdoptTrackPage(std::move(rows));
            return page.Track(0);
        }

        nlohmann::json DurationMapToJsonMap(const std::map<size_t, uint64_t>& input) {
            nlohmann::json output;
            for (auto kv : input) {
                output[std::to_string(kv.first)] = kv.second;
            }
            return output;
        }

        void JsonMapToDuration(const nlohmann::json& input, std::map<size_t, uint64_t>& output) {
            for (const auto& item : input.items()) {
                output[static_cast<size_t>(std::stoull(item.key()))] = item.value().get<uint64_t>();
            }
        }

    }

} } } }
