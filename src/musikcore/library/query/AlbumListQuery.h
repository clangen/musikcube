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
#include <musikcore/library/QueryBase.h>
#include <musikcore/library/query/util/CategoryQueryUtil.h>
#include <musikcore/library/query/AlbumRecord.h>
#include <optional>
#include <vector>
#include <musikcore/db/Connection.h>
#include <musikcore/common/DeleteDefaults.h>

namespace musik { namespace core { namespace library { namespace query {

    class AlbumListQuery : public musik::core::library::query::QueryBase {
        public:
            static const std::string kQueryName;

            DELETE_COPY_AND_ASSIGNMENT_DEFAULTS(AlbumListQuery)

            AlbumListQuery(
                const std::string& filter = "");

            AlbumListQuery(
                const std::string& fieldIdName,
                int64_t fieldIdValue,
                const std::string& filter = "");

            AlbumListQuery(
                const category::Predicate predicate,
                const std::string& filter = "");

            AlbumListQuery(
                const category::PredicateList predicates,
                const std::string& filter = "");

            virtual ~AlbumListQuery();

            /* IQuery */
            std::string Name() override { return kQueryName; }
            std::shared_ptr<std::vector<AlbumRecord>> GetResult() noexcept;
            void SetPage(size_t offset, size_t limit);
            size_t GetTotal() const noexcept { return this->total; }

            /* ISerializableQuery */
            std::string SerializeQuery() override;
            std::string SerializeResult() override;
            void DeserializeResult(const std::string& data) override;
            static std::shared_ptr<AlbumListQuery> DeserializeQuery(const nlohmann::json& request);


        protected:
            /* QueryBase */
            bool OnRun(musik::core::db::Connection &db) override;

        private:
            struct PageRange {
                int64_t offset;
                int64_t limit;
            };

            std::optional<PageRange> page;
            int64_t total = 0;
            std::string filter;
            category::PredicateList regular, extended;
            std::shared_ptr<std::vector<AlbumRecord>> result;
    };

} } } }
