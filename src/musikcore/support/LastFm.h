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

#include <atomic>
#include <musikcore/runtime/Dispatcher.h>
#include <mutex>
#include <stop_token>
#include <vector>

#include <musikcore/library.hpp>

namespace musik { namespace core { namespace lastfm {
    struct Session {
        bool valid{ false };
        std::string username, token, sessionId;
    };

    using TokenCallback = std::function<void(std::string)>;
    using SessionCallback = std::function<void(Session)>;

    void CreateAccountLinkToken(std::stop_token cancelled, TokenCallback callback);
    const std::string CreateAccountLinkUrl(const std::string& token);
    void CreateSession(const std::string& token, std::stop_token cancelled, SessionCallback session);
    /* Owns playback reports until they finish or playback shuts down. */
    class PlaybackReports {
    public:
        ~PlaybackReports();

        void Scrobble(const api::Track& track);
        void UpdateNowPlaying(const api::Track& track);
        void Stop();

    private:
        void Submit(const api::Track& track, bool scrobble);

        runtime::Dispatcher lastFmReportsDispatcher{"lastfm-reports"};
        std::stop_source cancelled;
    };

    Session LoadSession();
    bool SaveSession(const Session& session);
    bool ClearSession();
} } }

