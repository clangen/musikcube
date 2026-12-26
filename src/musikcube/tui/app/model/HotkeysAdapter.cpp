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

#include <stdafx.h>
#include "HotkeysAdapter.h"
#include <musikcore/common/String.h>
#include <algorithm>
#include <cursespp/Colors.h>
#include <cursespp/SingleLineEntry.h>
#include <cursespp/Text.h>

using namespace cursespp;
using namespace musik::cube;

using Entry = IScrollAdapter::EntryPtr;

HotkeysAdapter::HotkeysAdapter() {
    this->Filter("");
}

void HotkeysAdapter::Filter(const std::string& text) {
    using musik::core::sdk::str::ToLowerCopy;
    auto term = ToLowerCopy(text);
    std::replace(term.begin(), term.end(), ' ', '_');

    this->matches.clear();
    for (size_t i = 0; i < Hotkeys::COUNT; ++i) {
        const auto id = static_cast<Hotkeys::Id>(i);
        if (term.empty() || Hotkeys::Name(id).find(term) != std::string::npos ||
            ToLowerCopy(key::Label(Hotkeys::Get(id))).find(term) != std::string::npos)
        {
            this->matches.push_back(id);
        }
    }
}

Hotkeys::Id HotkeysAdapter::IdAt(size_t index) const {
    return this->matches.at(index);
}

size_t HotkeysAdapter::GetEntryCount() {
    return this->matches.size();
}

Entry HotkeysAdapter::GetEntry(ScrollableWindow* window, size_t index) {
    const auto id = this->IdAt(index);
    auto name = Hotkeys::Name(id);
    const auto key = cursespp::key::Label(Hotkeys::Get(id));

    int width = window->GetContentWidth();
    int avail = std::max(0, width - int(u8cols(name)) - 1 - 1);

    auto value = " " + name + " " + text::Align(key + " ", text::AlignRight, avail);

    return IScrollAdapter::EntryPtr(new SingleLineEntry(value));
}
