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

#include <app/model/DirectoryAdapter.h>
#include <cursespp/OverlayBase.h>
#include <cursespp/SimpleScrollAdapter.h>
#include <app/util/LibraryConnections.h>
#include <functional>
#include <optional>

namespace musik { namespace cube {
    class LocalLibrarySettingsLayout : public cursespp::OverlayBase, public sigslot::has_slots<> {
    public:
        using BeforeLibraryChange = std::function<void(std::function<void()>)>;

        static void Show(LibraryConnections& connections, bool daemon, BeforeLibraryChange beforeLibraryChange);

        bool KeyPress(const std::string& key) override;
        void Layout() override;

    private:
        LocalLibrarySettingsLayout(
            LibraryConnections& connections, bool daemon, BeforeLibraryChange beforeLibraryChange);

        void OnSelectorActivated(cursespp::TextLabel*);
        void Select(LibraryId id);
        void EditName(std::optional<SavedLocalLibrary> addition = {});
        bool ApplyName(std::optional<SavedLocalLibrary>& addition, std::string name);
        void Remove();
        void Save();
        void Apply();
        void OnShowTabChanged(cursespp::Checkbox* control, bool visible);
        void OnScanOptionsChanged(cursespp::Checkbox*, bool);
        void OnDotfilesChanged(cursespp::Checkbox*, bool checked);
        void OnDirectoryActivated(cursespp::ListWindow*, size_t index);
        std::string SelectedDirectory() const;
        void OpenSelectedDirectory();
        void AddSelectedDirectory();
        void RemoveSelectedDirectory();
        void RefreshPaths();
        mc_result SavePreferences();

        LibraryConnections& connections;
        LibrarySettings draft;
        LibraryConnections::MusicPaths paths;
        LibraryId id = DefaultLocalLibrary;
        bool daemon;
        bool librariesEdited = false;
        BeforeLibraryChange beforeLibraryChange;
        std::shared_ptr<cursespp::TextLabel> selector;
        std::shared_ptr<cursespp::ShortcutsWindow> choose, actions;
        std::shared_ptr<DirectoryAdapter> browseAdapter;
        std::shared_ptr<cursespp::SimpleScrollAdapter> pathsAdapter;
        std::shared_ptr<cursespp::ListWindow> browseList, pathsList;
        std::shared_ptr<cursespp::Checkbox> dotfiles, showTab, sync, removeMissing, viaDaemon;
        std::shared_ptr<cursespp::TextLabel> notice;
        std::shared_ptr<cursespp::ShortcutsWindow> pathActions, buttons;
    };
} }
