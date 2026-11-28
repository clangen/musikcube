#pragma once

#include "LibraryBackend.h"
#include "LibraryScopeState.h"
#include "query/SqliteTrackReader.h"

namespace musik { namespace core { namespace library {
    class LocalLibraryBackend;
    class RemoteLibraryBackend;

    /* handles and results retain the catalog and source selection they were opened with.
    a remote view captures the connection generation so reconnecting cannot retarget old results. */
    class LibraryView final : public std::enable_shared_from_this<LibraryView> {
    public:
        using Shared = std::shared_ptr<const LibraryView>;

        LibraryView(std::string locator, LibraryBackend::Type kind)
        : locator(std::move(locator))
        , kind(kind)
        , reader(kind == LibraryBackend::Type::Local ? std::make_shared<query::SqliteTrackReader>(this->locator + "/musik.db")
                                                     : nullptr) {}
        explicit LibraryView(const std::shared_ptr<LocalLibraryBackend>& local);
        LibraryView(const std::shared_ptr<RemoteLibraryBackend>& remote, uint64_t generation);
        LibraryView(const LibraryView&) = delete;
        LibraryView& operator=(const LibraryView&) = delete;

        const std::string& Locator() const { return this->locator; }
        LibraryBackend::Type Kind() const { return this->kind; }
        const std::shared_ptr<LibraryScopeState>& GetScopeState() const { return this->scope; }
        const std::shared_ptr<LibraryBackend>& NativeBackend() const { return this->backend; }
        const std::shared_ptr<const query::SqliteTrackReader>& Reader() const { return this->reader; }
        uint64_t RemoteGeneration() const { return this->generation; }
        bool Matches(const LibraryBackend* selected) const;

    private:
        const std::string locator;
        const LibraryBackend::Type kind;
        const std::shared_ptr<LibraryBackend> backend;
        const std::shared_ptr<const query::SqliteTrackReader> reader;
        const uint64_t generation = 0;
        const std::shared_ptr<LibraryScopeState> scope = std::make_shared<LibraryScopeState>();
    };
} } }
