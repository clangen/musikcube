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
#include <musikcore/library/LibraryService.h>
#include <musikcore/library.h>
#include <vector>

namespace musik { namespace core { namespace library { namespace query {

    /* Moves visible rows to a gap in the original playlist. For example, rows {0, 2} and gap 3 move the first and third entries after the second. */
    class MovePlaylistRowsQuery final : public QueryBase {
    public:
        static const std::string kQueryName;
        MovePlaylistRowsQuery(
            LibraryService::Shared library, int64_t playlistId, std::vector<size_t> rows, size_t destination);
        std::string Name() override { return kQueryName; }
        mc_result ResultCode() const noexcept { return result; }
        int64_t PlaylistId() const noexcept { return playlistId; }
        std::string SerializeQuery() override;
        std::string SerializeResult() override;
        void DeserializeResult(const std::string& data) override;
        static std::shared_ptr<MovePlaylistRowsQuery> DeserializeQuery(
            LibraryService::Shared library, const nlohmann::json& request);

    protected:
        bool OnRun(db::Connection& database) override;

    private:
        LibraryService::Shared library;
        int64_t playlistId;
        std::vector<size_t> rows;
        size_t destination;
        mc_result result = MC_ERROR_IO;
    };

}}}}
