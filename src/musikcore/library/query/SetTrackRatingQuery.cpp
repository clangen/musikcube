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
#include "SetTrackRatingQuery.h"
#include "util/Serialization.h"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <nlohmann/json.hpp>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

using namespace musik::core::db;
using namespace musik::core::library::query;
using namespace musik::core::sdk;

const std::string SetTrackRatingQuery::kQueryName = "SetTrackRatingQuery";

SetTrackRatingQuery::SetTrackRatingQuery(int64_t trackId, int rating) noexcept {
    this->trackId = trackId;
    this->rating = std::max(0, std::min(5, rating));
}

bool SetTrackRatingQuery::OnRun(musik::core::db::Connection &db) {
    Statement stmt("UPDATE tracks SET rating=? WHERE id=?", db);
    stmt.BindInt32(0, this->rating);
    stmt.BindInt64(1, this->trackId);
    if (stmt.Step() != db::Done) {
        this->result = MC_ERROR_IO;
        return false;
    }
    this->result = db.LastModifiedRowCount() ? MC_OK : MC_ERROR_NOT_FOUND;
    return true;
}

/* ISerializableQuery */

std::string SetTrackRatingQuery::SerializeQuery() {
    nlohmann::json output = {
        { "name", kQueryName },
        { "options", {
            { "trackId", this->trackId },
            { "rating", this->rating }
        }}
    };
    return output.dump();
}

std::string SetTrackRatingQuery::SerializeResult() {
    return serialization::EncodeWriteResult(this->result);
}

void SetTrackRatingQuery::DeserializeResult(const std::string& data) {
    this->result = serialization::DecodeWriteResult(data);
    this->SetStatus(this->result == MC_ERROR_IO ? IQuery::Failed : IQuery::Finished);
}

std::shared_ptr<SetTrackRatingQuery> SetTrackRatingQuery::DeserializeQuery(const nlohmann::json& request) {
    const auto& options = request.at("options");
    return std::make_shared<SetTrackRatingQuery>(
        options.at("trackId").get<int64_t>(),
        options.at("rating"));
}