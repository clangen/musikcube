#include "Library.h"
#include "LocalLibraryService.h"
#include "RemoteLibraryService.h"

namespace musik { namespace core { namespace library {
    Library::Library(const std::shared_ptr<LocalLibraryService>& local, std::string configuredId)
    : locator(local->GetLibraryDirectory())
    , kind(LibraryService::Type::Local)
    , configuredId(std::move(configuredId))
    , operationHandler(DispatchBuiltinLibraryRequest)
    , service(local)
    , reader(std::make_shared<query::SqliteTrackReader>(local->GetDatabaseFilename())) {}

    Library::Library(const std::shared_ptr<RemoteLibraryService>& remote, StateVersion connectionVersion, std::string configuredId)
    : kind(LibraryService::Type::Remote)
    , configuredId(std::move(configuredId))
    , operationHandler(DispatchBuiltinLibraryRequest)
    , service(remote)
    , connectionVersion(connectionVersion) {}

    bool Library::Matches(const LibraryService* selected) const {
        if (!selected || selected != this->service.get()) {
            return false;
        }
        if (this->kind == LibraryService::Type::Local) {
            return selected->GetConnectionState() == LibraryService::ConnectionState::Connected;
        }
        return
            std::static_pointer_cast<RemoteLibraryService>(this->service)->WebSocketClient().ConnectionVersion() ==
            this->connectionVersion;
    }

} } }
