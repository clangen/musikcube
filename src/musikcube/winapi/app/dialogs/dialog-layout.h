#pragma once
#include <windows.h>
#include <string>

namespace DialogLayout {
    void Audio(HWND dialog);
    void Folders(HWND dialog);
    void Uri(HWND dialog);
    void Message(HWND dialog, const std::wstring& text);
    void Equalizer(HWND dialog);
}
