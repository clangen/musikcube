#include "LibraryView.h"
#include "LocalLibraryService.h"
#include "RemoteLibraryService.h"

namespace musik { namespace core { namespace library {
    LibraryView::LibraryView(const std::shared_ptr<LocalLibraryService>& local)
    : locator(local->GetLibraryDirectory())
    , kind(LibraryService::Type::Local)
    , service(local)
    , reader(std::make_shared<query::SqliteTrackReader>(local->GetDatabaseFilename())) {}

    LibraryView::LibraryView(const std::shared_ptr<RemoteLibraryService>& remote, uint64_t generation)
    : kind(LibraryService::Type::Remote)
    , service(remote)
    , generation(generation) {}

    bool LibraryView::Matches(const LibraryService* selected) const {
        if (!selected || selected != this->service.get()) {
            return false;
        }
        return this->kind == LibraryService::Type::Local ||
            std::static_pointer_cast<RemoteLibraryService>(this->service)->WebSocketClient().ConnectionGeneration() ==
            this->generation;
    }

} } }
