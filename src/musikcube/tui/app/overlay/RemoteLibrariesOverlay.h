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

#include <app/layout/RemoteLibrarySettingsLayout.h>
#include <app/util/LibraryConnections.h>
#include <cursespp/OverlayBase.h>
#include <cursespp/SimpleScrollAdapter.h>
#include <sigslot/sigslot.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace musik { namespace cube {
    class RemoteLibrariesOverlay final :
        public cursespp::OverlayBase,
        public sigslot::has_slots<>
    {
    public:
        using BeforeLibraryChange = std::function<void(std::function<void()>)>;

        static void Show(LibraryConnections& connections, LibraryId editId, BeforeLibraryChange beforeLibraryChange);

        void Layout() override;
        bool KeyPress(const std::string& key) override;
        bool ProcessMouseEvent(const cursespp::IMouseHandler::Event& event) override;
        cursespp::IWindowPtr FocusFirst() override;
        cursespp::IWindowPtr FocusNext() override;
        cursespp::IWindowPtr FocusPrev() override;

    protected:
        void OnRedraw() override;

    private:
        RemoteLibrariesOverlay(LibraryConnections& connections, BeforeLibraryChange beforeLibraryChange);

        void Refresh(size_t index);
        void Preview(size_t index);
        void OnSelectionChanged(cursespp::ListWindow*, size_t index, size_t);
        void BeginEdit(bool add);
        bool HasChanges() const;
        void LeaveEditor(std::optional<size_t> next = {});
        void Save(std::optional<size_t> next = {});
        void ToggleTab(size_t index);
        void SaveRemote(SavedRemoteLibrary remote, bool visible, size_t selected);
        void ApplyChange(bool closesLibrary, std::function<void()> change, const std::string& prompt = {});
        void UpdateShortcuts(int width);

        LibraryConnections& connections;
        BeforeLibraryChange beforeLibraryChange;
        std::shared_ptr<cursespp::SimpleScrollAdapter> rows;
        std::shared_ptr<cursespp::ListWindow> list;
        std::shared_ptr<RemoteLibrarySettingsLayout> editor;
        std::shared_ptr<cursespp::TextLabel> message;
        std::shared_ptr<cursespp::ShortcutsWindow> shortcuts, extra;
        std::optional<size_t> editingFrom;
    };
} }
