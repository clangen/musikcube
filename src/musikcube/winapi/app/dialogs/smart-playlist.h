#pragma once
#include <windows.h>
#include <musikcore/library.hpp>
#include <functional>

struct SavedPlaylist {
    int64_t id = 0;
    std::optional<int32_t> sourceId;
};

SavedPlaylist SmartPlaylistDialog(HWND parent, musik::core::api::Context& context,
    std::vector<std::pair<int32_t, std::wstring>> sources, int64_t id, std::optional<int32_t> source,
    std::function<bool()> current);
