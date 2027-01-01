#include "Library.h"
#include "LocalLibraryService.h"
#include "RemoteLibraryService.h"

namespace musik { namespace core { namespace library {
    Library::Library(const std::shared_ptr<LocalLibraryService>& local)
    : uuid(local->Uuid())
    , locator(local->GetLibraryDirectory())
    , kind(LibraryService::Type::Local)
    , service(local)
    , reader(local->Reader())
    , dispatcher(local, &local->Dispatcher())
    , owner(local->Owner())
    , hasIndexer(local->Indexer() != nullptr)
    , playlistEvents(true)
    {}

    Library::Library(const std::shared_ptr<RemoteLibraryService>& remote, StateVersion libraryVersion,
        std::string uuid, bool playlistEvents)
    : uuid(std::move(uuid))
    , kind(LibraryService::Type::Remote)
    , service(remote)
    , playlistEvents(playlistEvents)
    , libraryVersion(libraryVersion) {}

    StateVersion Library::ConnectionVersion() const {
        if (this->kind == LibraryService::Type::Local) {
            return {};
        }
        return std::static_pointer_cast<RemoteLibraryService>(this->service)
            ->WebSocketClient().ConnectionVersion(this->libraryVersion);
    }

    bool Library::Enqueue(LibraryService::QueryPtr query, LibraryService::Callback callback) const {
        if (this->kind == LibraryService::Type::Remote) {
            return std::static_pointer_cast<RemoteLibraryService>(this->service)->EnqueueForConnection(
                this->ConnectionVersion(), std::move(query), std::move(callback));
        }
        return this->service && this->service->Enqueue(std::move(query), std::move(callback));
    }

    bool Library::IsRetired() const {
        if (this->kind == LibraryService::Type::Local) {
            return false;
        }
        const auto& client = std::static_pointer_cast<RemoteLibraryService>(this->service)->WebSocketClient();
        return client.GetConnectionInfo().libraryVersion != this->libraryVersion;
    }

    bool Library::Matches(const LibraryService* selected) const {
        if (!selected || selected != this->service.get()) {
            return false;
        }
        return this->kind == LibraryService::Type::Local || this->ConnectionVersion() != StateVersion{};
    }

} } }
