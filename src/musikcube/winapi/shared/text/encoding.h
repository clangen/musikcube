#pragma once

#include <windows.h>
#include <string>
#include <string_view>

namespace wtl {
    std::wstring Wide(std::string_view text);
    std::string Utf8(std::wstring_view text);
}
