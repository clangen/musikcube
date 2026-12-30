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

#include <stdafx.h>

namespace musik {
    namespace cube {
        namespace message {
            static const int First = 5120;

            namespace category { /* User1 */
                static const int Album = 0;
                static const int AlbumArtist = 1;
                static const int Artist = 2;
                static const int Genre = 3;
            }

            static const int JumpToCategory         = First + 1;
            static const int IndexerProgress        = First + 3;
            static const int RequeryTrackList       = First + 5;
            static const int RequeryCategoryList    = First + 6;
            static const int RefreshTransport       = First + 7;
            static const int RefreshLogs            = First + 9;
            static const int UpdateCheckFinished    = First + 10;
            static const int JumpToConsole          = First + 11;
            static const int JumpToLibrary          = First + 12;
            static const int JumpToSettings         = First + 13;
            static const int JumpToLyrics           = First + 14;
            static const int JumpToHotkeys          = First + 15;
            static const int JumpToPlayQueue        = First + 16;
            static const int FocusBrowseFilter      = First + 21;
            static const int DispatchCoreRequests    = First + 22;
            static const int RefreshIndexerProgress  = First + 23;
            static const int TogglePause             = First + 24;
            static const int RetryPause              = First + 25;
            static const int JumpToPlaylist          = First + 26;
            static const int SelectLibrary           = First + 27;
            static const int ConfigureLocalLibrary    = First + 28;
            static const int ConfigureRemoteLibraries = First + 29;
            static const int SetDaemonMode            = First + 30;
            static const int HotkeysChanged           = First + 31;
            static const int JumpToVisualizer         = First + 32;

        }
    }
}
