#include "Library.h"
#include "LocalLibraryService.h"
#include "RemoteLibraryService.h"

namespace musik { namespace core { namespace library {
    Library::Library(const std::shared_ptr<LocalLibraryService>& local)
    : locator(local->GetLibraryDirectory())
    , kind(LibraryService::Type::Local)
    , service(local)
    , reader(local->Reader())
    , dispatcher(local, &local->Dispatcher())
    , hasIndexer(local->Indexer() != nullptr)
    {}

    Library::Library(const std::shared_ptr<RemoteLibraryService>& remote, StateVersion connectionVersion)
    : kind(LibraryService::Type::Remote)
    , service(remote)
    , connectionVersion(connectionVersion) {}

    bool Library::Matches(const LibraryService* selected) const {
        if (!selected || selected != this->service.get()) {
            return false;
        }
        return this->kind == LibraryService::Type::Local ||
            std::static_pointer_cast<RemoteLibraryService>(this->service)->WebSocketClient().ConnectionVersion() ==
            this->connectionVersion;
    }

} } }
