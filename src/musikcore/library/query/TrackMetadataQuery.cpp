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
#include "TrackMetadataQuery.h"
#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/library/query/util/Serialization.h>
#include <musikcore/api-impl/sdk/track-page.h>
#include <musikcore/library/query/util/TrackQueryFragments.h>
#include <musikcore/plugin/metadata.h>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <nlohmann/json.hpp>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

using namespace musik::core;
using namespace musik::core::db;
using namespace musik::core::library;
using namespace musik::core::library::query;
using namespace musik::core::library::query::serialization;

const std::string TrackMetadataQuery::kQueryName = MC_LIBRARY_QUERY_TRACK_METADATA;

TrackMetadataQuery::TrackMetadataQuery(int64_t id) noexcept : id(id) {
}

bool TrackMetadataQuery::OnRun(Connection& db) {
    auto id = this->id;
    if (!id) {
        if (this->externalId.empty()) {
            return false;
        }
        Statement identity("SELECT id FROM tracks WHERE external_id=? LIMIT 1", db);
        identity.BindText(0, this->externalId);
        if (identity.Step() != Row) {
            return false;
        }
        id = identity.ColumnInt64(0);
    }
    const auto projection = this->type == Type::Full
        ? std::span<const char* const>(tracks::kMetadataFields)
        : std::span<const char* const>(tracks::kIdentityFields);
    const std::vector<std::string> fields(projection.begin(), projection.end());
    ProjectedTrackPage page;
    /* playback and direct links can refer to hidden tracks. ordinary browsing
    applies visibility before producing the same projected metadata rows. */
    const TrackPageQuery query("", fields, 0, 1, &id, false, TrackVisibility::IncludeHidden);
    if (!query.Run(db.NativeHandle(), page) || page.rows.empty()) {
        return false;
    }
    auto metadata = AdoptTrackPage(std::move(page));
    this->result = metadata.Track(0);
    return true;
}

std::string TrackMetadataQuery::SerializeQuery() {
    // clang-format off
    nlohmann::json output = {
        { "name", kQueryName },
        { "options", {
            { "type", this->type },
            { "track", {
                { "id", this->id },
                { constants::Track::EXTERNAL_ID, this->externalId },
                { constants::Track::SOURCE_ID, "" },
            } },
        } },
    };
    // clang-format on
    return output.dump();
}

std::string TrackMetadataQuery::SerializeResult() {
    nlohmann::json output = {
        { "result", this->result ? TrackToJson(*this->result, this->type == Type::IdsOnly) : nlohmann::json(nullptr) },
    };
    return output.dump();
}

void TrackMetadataQuery::DeserializeResult(const std::string& data) {
    this->SetStatus(IQuery::Failed);
    auto input = nlohmann::json::parse(data);
    if (input.at("result").is_null()) {
        return;
    }
    this->result = TrackFromJson(input.at("result"), this->type == Type::IdsOnly);
    this->SetStatus(IQuery::Finished);
}

std::shared_ptr<TrackMetadataQuery> TrackMetadataQuery::DeserializeQuery(const nlohmann::json& request) {
    const auto& options = request.at("options");
    const auto& track = options.at("track");
    auto query = std::make_shared<TrackMetadataQuery>(track.at("id").get<int64_t>());
    query->externalId = track.value(constants::Track::EXTERNAL_ID, "");
    const auto& type = options.at("type");
    if (!type.is_number_integer() || (type != Type::Full && type != Type::IdsOnly)) {
        throw std::invalid_argument("invalid track metadata type");
    }
    query->type = type.get<Type>();
    return query;
}
