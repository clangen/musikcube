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

#include <app/window/TrackListView.h>
#include <app/util/AsyncCallbackScope.h>
#include <app/util/Messages.h>

namespace musik { namespace cube {
    class CategoryJump final : public core::runtime::Message {
    public:
        CategoryJump(core::api::Library library, int64_t category, int64_t id)
        : Message(nullptr, message::JumpToCategory, category, id)
        , library(std::move(library)) {}

        const core::api::Library library;
    };

    class PlayQueueOverlays {
    public:
        using AddToPlaylistCallback = TrackListView::AddToPlaylist;

        static void ShowQueueError(const core::api::Playback& playback, mc_result status);

        static void ShowAddTrackOverlay(musik::core::runtime::IMessageQueue& messageQueue,
            musik::core::api::Context& musikcore, AsyncCallbackScope::Token token, musik::core::api::TrackRef track,
            bool allowPlayNow, AddToPlaylistCallback addToPlaylist = {});

        static void ShowAddCategoryOverlay(musik::core::api::Context& musikcore, AsyncCallbackScope::Token token,
            const std::string& fieldColumn, const std::string& fieldValue, int64_t fieldId,
            AddToPlaylistCallback addToPlaylist = {});

        static void ShowAlbumDividerOverlay(musik::core::runtime::IMessageQueue& messageQueue,
            musik::core::api::Context& musikcore, AsyncCallbackScope::Token token,
            musik::core::api::TrackRef firstTrack, AddToPlaylistCallback addToPlaylist = {});

    private:
        PlayQueueOverlays() = delete;
    };
} }
