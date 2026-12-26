#include "localization.h"
#include "shared/text/encoding.h"
#include <musikcore/locale.hpp>
#include <filesystem>

#include "shared/text/localization.h"

void InitializeLocalization() {
    wchar_t executable[32768] {};
    DWORD length = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));

    if (!length || length >= std::size(executable)) {
        return;
    }

    auto directory = std::filesystem::path(executable).parent_path() / L"resources" / L"wtl" / L"locales";
    std::error_code error;

    if (std::filesystem::is_directory(directory, error)) {
        musik::core::api::LoadLocales(wtl::Utf8(directory.wstring()));
    }
}

std::wstring Localize(std::wstring_view key) {
    if (key.empty()) {
        return {};
    }

    return wtl::Wide(musik::core::api::Translate(wtl::Utf8(key)));
}

void LocalizeDialog(HWND dialog) {
    wtl::TranslateDialog(dialog, Localize);
}
