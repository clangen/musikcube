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
#include "PersistedPlayQueueQuery.h"
#include <musikcore/db/Statement.h>
#include <unordered_set>

using namespace musik::core;
using namespace musik::core::library::query;

bool PersistedPlayQueueQuery::OnRun(db::Connection& db) {
    /* one read snapshot for the whole queue, including repeated occurrences. */
    db::Statement visible("SELECT id FROM tracks WHERE visible = 1 AND id IN (SELECT value FROM json_each(?))", db);
    visible.BindText(0, nlohmann::json(this->tracks).dump());
    std::unordered_set<int64_t> available;
    int result;
    while ((result = visible.Step()) == db::Row) {
        available.insert(visible.ColumnInt64(0));
    }
    if (result != db::Done) {
        return false;
    }
    size_t kept = 0;
    const auto saved = this->index;
    this->index = SIZE_MAX;
    for (size_t i = 0; i < this->tracks.size(); ++i) {
        if (available.contains(this->tracks[i])) {
            if (i == saved) {
                this->index = kept;
            }
            this->tracks[kept++] = this->tracks[i];
        }
    }
    this->tracks.resize(kept);
    return true;
}
