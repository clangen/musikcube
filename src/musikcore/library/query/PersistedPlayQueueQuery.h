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
#include <vector>

namespace musik { namespace core { namespace library { namespace query {

    class PersistedPlayQueueQuery : public musik::core::library::query::QueryBase {
        public:
            static const std::string kQueryName;

            static PersistedPlayQueueQuery* Save(std::vector<int64_t> tracks) {
                return new PersistedPlayQueueQuery(Type::Save, std::move(tracks), -1);
            }

            static PersistedPlayQueueQuery* Restore(int savedIndex) {
                return new PersistedPlayQueueQuery(Type::Restore, {}, savedIndex);
            }

            const std::vector<int64_t>& Tracks() const noexcept { return tracks; }

            DELETE_CLASS_DEFAULTS(PersistedPlayQueueQuery)

            int RestoredIndex() const noexcept { return this->restoredIndex; }

            /* IQuery */
            std::string Name() override { return kQueryName; }

        protected:
            /* QueryBase */
            bool OnRun(musik::core::db::Connection &db) override;

        private:
            enum class Type { Save, Restore };

            PersistedPlayQueueQuery(Type type, std::vector<int64_t> tracks, int savedIndex) noexcept;
            std::vector<int64_t> tracks;
            Type type;
            int savedIndex;
            int restoredIndex = -1;
    };

} } } }
