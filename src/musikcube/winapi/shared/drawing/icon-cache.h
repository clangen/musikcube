#pragma once
#include <windows.h>

namespace wtl {
    // Returns a borrowed icon for the requested pixel size, shared by the WTL UI thread.
    HICON LoadThemedIcon(const wchar_t* name, int size, bool selectedTab = false);
}
