#pragma once
#include <windows.h>
#include <string>
#include <string_view>

// WTL translations use snake_case keys. en_US supplies the English fallback.
void InitializeLocalization();
std::wstring Localize(std::wstring_view key);
void LocalizeDialog(HWND dialog);
