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
#include "TrackMetadataQuery.h"
#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/library/query/util/Serialization.h>
#include <musikcore/api-impl/sdk/track-page.h>
#include <musikcore/library/query/util/ReplayGain.h>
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

const std::string TrackMetadataQuery::kQueryName = "TrackMetadataQuery";

TrackMetadataQuery::TrackMetadataQuery(int64_t id) noexcept : id(id) {
}

static ProjectedTrackPage::Row readFields(Statement& statement, size_t fieldCount) {
    ProjectedTrackPage::Row row { statement.ColumnInt64(0), {} };
    row.fields.resize(fieldCount);
    for (size_t i = 0; i < fieldCount; ++i) {
        const auto value = statement.ColumnTextView(static_cast<int>(i + 1));
        if (value.data()) {
            row.fields[i].emplace_back(value);
        }
    }
    return row;
}

ProjectedTrackPage::Row tracks::ReadTrackRow(Statement& statement) {
    auto row = readFields(statement, std::size(kMetadataFields));
    row.replayGain = StoredReplayGain(ReadReplayGain(statement));
    return row;
}

bool TrackMetadataQuery::OnRun(Connection& db) {
    const bool byId = this->id != 0;
    if (!byId && this->externalId.empty()) {
        return false;
    }
    const auto& sql = this->type == Type::Full
        ? (byId ? tracks::kAllMetadataQueryById : tracks::kAllMetadataQueryByExternalId)
        : (byId ? tracks::kIdsOnlyQueryById : tracks::kIdsOnlyQueryByExternalId);
    Statement row(sql.c_str(), db);
    if (byId) {
        row.BindInt64(0, this->id);
    }
    else {
        row.BindText(0, this->externalId);
    }
    if (row.Step() != Row) {
        return false;
    }
    const auto fields = this->type == Type::Full
        ? std::span<const char* const>(tracks::kMetadataFields)
        : std::span<const char* const>(tracks::kIdentityFields);
    auto storage = std::make_unique<mc_track_page>();
    storage->names.assign(fields.begin(), fields.end());
    storage->rows.push_back(this->type == Type::Full ? tracks::ReadTrackRow(row) : readFields(row, fields.size()));
    storage->total = 1;
    api::TrackPage page(storage.release());
    this->result = page.Track(0);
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

std::shared_ptr<TrackMetadataQuery> TrackMetadataQuery::DeserializeQuery(const std::string& data) {
    const auto json = nlohmann::json::parse(data);
    const auto& options = json.at("options");
    const auto& track = options.at("track");
    auto query = std::make_shared<TrackMetadataQuery>(track.at("id").get<int64_t>());
    query->externalId = track.value(constants::Track::EXTERNAL_ID, "");
    query->type = options.at("type").get<Type>();
    return query;
}
