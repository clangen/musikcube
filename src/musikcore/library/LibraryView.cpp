#include "LibraryView.h"
#include "LocalLibraryBackend.h"
#include "RemoteLibraryBackend.h"

namespace musik { namespace core { namespace library {
    LibraryView::LibraryView(const std::shared_ptr<LocalLibraryBackend>& local)
    : locator(local->GetLibraryDirectory())
    , kind(LibraryBackend::Type::Local)
    , backend(local)
    , reader(std::make_shared<query::SqliteTrackReader>(local->GetDatabaseFilename())) {}

    LibraryView::LibraryView(const std::shared_ptr<RemoteLibraryBackend>& remote, uint64_t generation)
    : kind(LibraryBackend::Type::Remote)
    , backend(remote)
    , generation(generation) {}

    bool LibraryView::Matches(const LibraryBackend* selected) const {
        if (!selected || selected != this->backend.get()) {
            return false;
        }
        return this->kind == LibraryBackend::Type::Local ||
            std::static_pointer_cast<RemoteLibraryBackend>(this->backend)->WebSocketClient().ConnectionGeneration() ==
            this->generation;
    }

} } }
