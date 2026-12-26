#include "encoding.h"

namespace wtl {
    std::wstring Wide(std::string_view text) {
        if (text.empty()) {
            return {};
        }

        int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int) text.size(), nullptr, 0);
        std::wstring result(count, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), (int) text.size(), result.data(), count);

        return result;
    }

    std::string Utf8(std::wstring_view text) {
        if (text.empty()) {
            return {};
        }

        int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int) text.size(), nullptr, 0, nullptr, nullptr);
        std::string result(count, '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), (int) text.size(), result.data(), count, nullptr, nullptr);

        return result;
    }
}
