#pragma once

#include <windows.h>
#include <musikcore/library.h>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using ServerId = int32_t;
inline constexpr ServerId LocalLibrary = 0;

inline constexpr uint32_t StreamingBitratesKbps[] { 64, 96, 128, 196, 256, 320 };

struct Server {
    ServerId id = LocalLibrary;
    bool open = true;
    std::wstring name;
    std::wstring host;
    std::wstring password;
    UINT metadata = 7905;
    UINT audio = 7906;
    bool tls = false;
    bool allowUntrusted = false;
    bool controlPlaybackOnServer = false;
    mc_remote_transcode_mode transcodeMode = MC_REMOTE_TRANSCODE_ORIGINAL;
    mc_remote_transcoder_format encoder = MC_REMOTE_TRANSCODER_MP3;
    uint32_t bitrateKbps = 128;

    std::wstring Title() const;
    bool SameEndpoint(const Server& other) const;
    bool SameConnection(const Server& other) const;
    bool SameStreaming(const Server& other) const;
};

using Servers = std::vector<Server>;

const Server* FindServer(const Servers& profiles, ServerId id);
ServerId NextServerId(const Servers& profiles);
std::wstring ValidateServers(const Servers& profiles);

struct SavedConnections {
    Servers profiles;
    ServerId selected = LocalLibrary;
};

SavedConnections LoadConnections();
void SaveConnections(const Servers& profiles, ServerId selected);
void SaveSelectedConnection(ServerId selected);
std::vector<ServerId> LoadTabOrder();
void SaveTabOrder(const std::vector<ServerId>& order);

std::optional<Servers> EditConnections(HWND parent, const Servers& profiles, ServerId selected);
