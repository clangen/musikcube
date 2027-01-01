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
    using ScanChanged = std::function<void(LibraryId, const mc_indexer_event&)>;
    using Failure = std::function<void(LibraryId, const std::wstring&)>;

    Connections(musik::core::api::Context& context, musik::core::api::Playback& playback, Changed tabsChanged,
        Changed libraryChanged, Failure failure, ScanChanged scanChanged);

    void Restore(const std::wstring& host = {});
    void OpenHost(const std::wstring& host);
    void Apply(LibrarySettings draft);
    void ApplyLocalLibraries(LibrarySettings& draft);
    std::vector<std::string> LocalFolders(LibraryId id);
    mc_result SetLocalFolders(LibraryId id, const std::vector<std::string>& paths);
    void Select(LibraryId id);
    void Close(LibraryId id);
    void ToggleServerPlayback(LibraryId id);
    void Disconnect(LibraryId id);
    void Reconnect(LibraryId id);
    void Move(LibraryId id, LibraryId destination);
    void Shutdown();

    const LibrarySettings& Settings() const { return this->saved; }
    bool ActiveIsLocal() const { return this->saved.IsLocal(this->active); }
    LibraryId Active() const { return this->active; }
    bool Ready() const { return this->IsOpen(this->active) && !this->IsConnecting(this->active); }
    musik::core::api::Playback* PlaybackForTab() const;
    musik::core::api::Library OpenRemoteLibrary() const;
    bool IsOpen(LibraryId id) const;
    bool IsConnecting(LibraryId id) const;
    std::optional<int> ScanUpdates(LibraryId id) const;
    std::wstring LibraryTitle(const musik::core::api::Library& trackLibrary);

private:
    enum class Status { Offline, Connecting, Connected, DisconnectedByUser };
    struct Tab {
        std::shared_ptr<musik::core::api::RemoteSession> session;
        std::optional<musik::core::api::Library> library;
        musik::core::api::Listener listener;
        uint64_t attempt = 0;
        Status status = Status::Offline;
    };

    struct Local {
        Local(musik::core::api::Library view, Connections& owner, LibraryId id);

        musik::core::api::Library view;
        std::optional<int> updates;
        musik::core::api::Listener listener;
    };

    enum class Selection { Background, WhenConnected, Immediate };
    void SaveTabs(LibrarySettings& draft);
    void SaveHost(const std::wstring& host);
    void Open(const Server& profile, Selection selection);
    void Activate(LibraryId id);
    void UseDefaultLocalLibrary();
    musik::core::api::Library& OpenLocalLibrary(LibraryId id);
    musik::core::api::Library OpenLocalView(const musik::cube::SavedLocalLibrary& local);
    void Remove(LibraryId id);
    void Disconnected(LibraryId id, std::wstring detail);
    void Failed(LibraryId id, std::wstring detail);
    void RememberSelection();

    musik::core::api::Context& context;
    musik::core::api::Playback& playback;
    Changed tabsChanged;
    Changed libraryChanged;
    Failure failure;
    LibrarySettings saved;
    ScanChanged scanChanged;
    std::map<LibraryId, Local> locals;
    std::map<LibraryId, Tab> tabs;
    LibraryId pending = DefaultLocalLibrary;
    LibraryId active = DefaultLocalLibrary;
};
