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

#include <app/util/AsyncCallbackScope.h>
#include <musikcore/context.hpp>
#include <musikcore/library.hpp>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cursespp {
    class ListOverlay;
    class SimpleScrollAdapter;
}

namespace musik { namespace cube {
    /* keep each choice with its command when permissions change the visible rows. */
    class PlaylistMenu {
    public:
        enum class Style { Picker, Actions };

        explicit PlaylistMenu(Style style = Style::Picker);
        void Add(const std::string& label, std::function<void()> action);
        std::shared_ptr<cursespp::ListOverlay> Show(
            const std::string& title, AsyncCallbackScope::Token token, size_t selected = 0);

    private:
        Style style;
        std::shared_ptr<cursespp::SimpleScrollAdapter> adapter;
        std::vector<std::function<void()>> actions;
    };

    class PlaylistOverlays {
    public:
        enum class PickerPurpose { Load, Manage, WriteTracks };
        using PlaylistPickedCallback = std::function<void(const core::api::PlaylistEntry&)>;

        static void ShowPlaylistPicker(core::api::Context& musikcore, const core::api::Library& library,
            const std::string& title, PickerPurpose purpose, AsyncCallbackScope::Token token,
            PlaylistPickedCallback picked, int64_t preferredId = 0);

        static void ShowSavePlaylistOverlay(core::api::Context& musikcore,
            std::shared_ptr<const core::api::Library> library, AsyncCallbackScope::Token token,
            const core::api::PlaylistEntry& playlist, core::api::TrackList tracks,
            std::function<void(int64_t)> saved = {});

        static void ShowRenamePlaylistOverlay(core::api::Context& musikcore,
            std::shared_ptr<const core::api::Library> library, AsyncCallbackScope::Token token,
            const core::api::PlaylistEntry& playlist, std::function<void(int64_t)> renamed = {});

        static void ShowDeletePlaylistOverlay(core::api::Context& musikcore,
            std::shared_ptr<const core::api::Library> library, AsyncCallbackScope::Token token,
            const core::api::PlaylistEntry& playlist, std::function<void(int64_t)> deleted = {});

        static void ShowAddToPlaylistPicker(
            core::api::Context& musikcore, AsyncCallbackScope::Token token, core::api::TrackList tracks);

    private:
        PlaylistOverlays() = delete;

        static void ShowPlaylistNameOverlay(
            const std::string& title, const std::string& name, std::function<void(const std::string&)> accepted);

        static void ShowPlaylistConfirmation(
            const std::string& messageKey, const std::string& name, std::function<void()> accepted);
    };
} }
