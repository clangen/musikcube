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

#include <app/util/LatestRequest.h>

#include <cursespp/LayoutBase.h>
#include <cursespp/TextInput.h>

#include <app/window/TrackListView.h>

#include <musikcore/context.h>
#include <app/util/LayoutSettings.h>
#include <musikcore/settings.hpp>

#include <sigslot/sigslot.h>

namespace musik { namespace core { namespace api {
    class Context;
    class Library;
} } }

namespace musik { namespace cube {
    class TrackSearchLayout : public cursespp::LayoutBase,
                              public sigslot::has_slots<>
    {
        public:
            DELETE_COPY_AND_ASSIGNMENT_DEFAULTS(TrackSearchLayout)

            TrackSearchLayout(
                std::shared_ptr<TrackListView> trackList,
                musik::core::api::Context& musikcore);

            virtual ~TrackSearchLayout();

            void CancelSearchRequests();
            void OnIndexerFinished(int);
            void SetAddToPlaylistCallback(TrackListView::AddToPlaylist callback) {
                this->trackList->SetAddToPlaylistCallback(std::move(callback));
            }

            void PlayFromTop();
            void FocusInput();
            void LoadLayoutSettings(const LayoutSettings::Search& settings);
            LayoutSettings::Search GetLayoutSettings() const;

            /* IWindow */
            void Hide() override;
            void OnVisibilityChanged(bool visible) override;
            bool KeyPress(const std::string& key) override;
            void ProcessMessage(musik::core::runtime::IMessage& message) override;
            void OnLayout() override;

        private:
            enum { RetrySearchMessage = 1010 };

            struct SearchQuery {
                musik::core::api::Library library;
                std::string filter;
                mc_track_search_mode mode;
                mc_track_search_order order;

                mc_request_id Open(musik::core::api::Context& context,
                    musik::core::api::TrackSearchCompletion completion) const;
            };

            void InitializeWindows();
            void Requery();
            void CancelSearch();
            void SetSearchTitle(const std::string& order);

            void OnWindowMouseEvent(
                cursespp::Window* window,
                const cursespp::IMouseHandler::Event* mouseEvent);

            void OnInputChanged(
                cursespp::TextInput* sender,
                std::string value);

            void OnEnterPressed(cursespp::TextInput* sender);

            void ToggleMatchType();
            void SetMatchType(mc_track_search_mode matchType);
            void ShowTrackSortOverlay();

            mc_track_search_mode matchType { MC_TRACK_SEARCH_SUBSTRING };
            musik::core::api::Settings prefs { MC_SETTINGS_APPLICATION };
            std::shared_ptr<TrackListView> trackList;
            std::shared_ptr<cursespp::TextInput> input;
            musik::core::api::Context& musikcore;
            LatestRequest<SearchQuery, musik::core::api::TrackList> search;
    };
} }
