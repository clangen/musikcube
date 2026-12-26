#pragma once
#include <windows.h>
#include <string>
#include <string_view>

namespace wtl {
    using Translate = std::wstring (*)(std::wstring_view key);

    // Only translate captions and labels. Editable text belongs to the user.
    void TranslateDialog(HWND dialog, Translate translate);
}
