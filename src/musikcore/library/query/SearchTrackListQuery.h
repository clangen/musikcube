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
#include "TrackReadQueries.h"
#include "TrackListQueryBase.h"
#include <musikcore/library/query/util/TrackSort.h>

namespace musik { namespace core { namespace library { namespace query {

    class SearchTrackListQuery : public TrackListQueryBase {
        public:
            static const std::string kQueryName;

            DELETE_CLASS_DEFAULTS(SearchTrackListQuery)

            SearchTrackListQuery(
                MatchType matchType,
                const std::string& filter,
                TrackSortType sort);

            void SetSelections(std::vector<CategorySelection> value) { this->selections = std::move(value); }

            /* IQuery */
            std::string Name() override { return kQueryName; }

            /* TrackListQueryBase */

            /* ISerializableQuery */
            std::string SerializeQuery() override;
            std::string SerializeResult() override;
            void DeserializeResult(const std::string& data) override;
            static std::shared_ptr<SearchTrackListQuery> DeserializeQuery(
                const nlohmann::json& request);

        protected:
            /* QueryBase */
            bool OnRun(musik::core::db::Connection &db) override;

        private:
            MatchType matchType;

            /* serialized query fields */
            std::string filter;
            TrackSortType sortType;
            std::vector<CategorySelection> selections;

            /* serialized result fields */

    };

    /* use the same native search shape for plugin and managed remote requests. */
    inline std::shared_ptr<SearchTrackListQuery> MakeTrackSearchQuery(const TrackSearchQuery& request) {
        const auto match = request.matchMode == TrackMatchMode::Regex
            ? SearchTrackListQuery::MatchType::Regex
            : SearchTrackListQuery::MatchType::Substring;
        auto query = std::make_shared<SearchTrackListQuery>(match, request.filter, request.order);
        query->SetSelections(request.selections);
        if (request.limit >= 0) {
            query->SetLimitAndOffset(request.limit, request.offset);
        }
        return query;
    }
} } } }
