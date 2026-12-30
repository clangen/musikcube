#pragma once

#include "app/settings/server.h"
#include <musikcore/musikcore.hpp>
#include <functional>
#include <map>
#include <memory>

// Active identifies the selected tab, including during a connection attempt.
// Only a ready tab has a library that the UI can query.
class Connections {
public:
    using Changed = std::function<void()>;
    using Failure = std::function<void(ServerId, const std::wstring&)>;

    Connections(musik::core::api::Context& context, musik::core::api::Playback& playback, Changed tabsChanged,
        Changed libraryChanged, Failure failure);

    void Restore(const std::wstring& host = {});
    void OpenHost(const std::wstring& host);
    void Apply(Servers updated);
    void Select(ServerId id);
    void Close(ServerId id);
    void ToggleServerPlayback(ServerId id);
    void Disconnect(ServerId id);
    void Reconnect(ServerId id);
    void Move(ServerId id, ServerId destination);
    void Shutdown();

    const Servers& Profiles() const { return this->saved.profiles; }
    const std::vector<ServerId>& TabOrder() const { return this->saved.order; }
    ServerId NextId() const { return this->saved.NextId(); }
    ServerId Active() const { return active; }
    bool Ready() const { return active == LocalLibrary || (IsOpen(active) && !IsConnecting(active)); }
    musik::core::api::Playback* PlaybackForTab() const;
    musik::core::api::Library OpenRemoteLibrary() const;
    bool IsOpen(ServerId id) const;
    bool IsConnecting(ServerId id) const;
    std::wstring ServerTitle(const musik::core::api::Library& trackLibrary);

private:
    enum class Status { Offline, Connecting, Connected, DisconnectedByUser };
    struct Tab {
        std::shared_ptr<musik::core::api::RemoteSession> session;
        std::optional<musik::core::api::Library> library;
        musik::core::api::Listener listener;
        uint64_t attempt = 0;
        Status status = Status::Offline;
    };

    enum class Selection { Background, WhenConnected, Immediate };
    void SaveHost(const std::wstring& host);
    void Open(const Server& profile, Selection selection);
    void Activate(ServerId id);
    void UseLocalLibrary();
    void Remove(ServerId id);
    void Disconnected(ServerId id, std::wstring detail);
    void Failed(ServerId id, std::wstring detail);
    void RememberSelection();

    musik::core::api::Context& context;
    musik::core::api::Playback& playback;
    Changed tabsChanged;
    Changed libraryChanged;
    Failure failure;
    RemoteLibrarySettings saved;
    std::map<ServerId, Tab> tabs;
    ServerId pending = LocalLibrary;
    ServerId active = LocalLibrary;
};
