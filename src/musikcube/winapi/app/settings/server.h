#pragma once

#include <windows.h>
#include "shared/LibrarySettings.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using musik::cube::DefaultLocalLibrary;
using musik::cube::LibraryId;
using musik::cube::LibrarySettings;
using Server = musik::cube::SavedRemoteLibrary;
inline constexpr uint32_t StreamingBitratesKbps[] { 64, 96, 128, 192, 196, 256, 320 };

using Servers = std::vector<Server>;

const Server* FindServer(const Servers& profiles, LibraryId id);
std::wstring ValidateServers(const Servers& profiles);

std::optional<LibrarySettings> EditConnections(
    HWND parent, const LibrarySettings& settings, std::optional<LibraryId> selected);
