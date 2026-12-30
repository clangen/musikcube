#pragma once

#include <windows.h>
#include "../../../shared/RemoteLibrarySettings.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using musik::cube::LocalLibrary;
using musik::cube::ServerId;
using musik::cube::RemoteLibrarySettings;
using Server = musik::cube::SavedRemoteLibrary;
inline constexpr uint32_t StreamingBitratesKbps[] { 64, 96, 128, 192, 196, 256, 320 };

using Servers = std::vector<Server>;

const Server* FindServer(const Servers& profiles, ServerId id);
std::wstring ValidateServers(const Servers& profiles);

std::optional<Servers> EditConnections(HWND parent, const Servers& profiles, ServerId selected, ServerId nextId);
