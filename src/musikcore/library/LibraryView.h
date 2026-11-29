#pragma once

#include "LibraryService.h"
#include "LibraryScopeState.h"
#include "TrackMetadataCache.h"
#include "query/SqliteTrackReader.h"

namespace musik { namespace core { namespace library {
    class LocalLibraryService;
    class RemoteLibraryService;

    /* handles and results retain the catalog and source selection they were opened with.
    a remote view captures the connection generation so reconnecting cannot retarget old results. */
    class LibraryView final : public std::enable_shared_from_this<LibraryView> {
    public:
        using Shared = std::shared_ptr<const LibraryView>;

        LibraryView(std::string locator, LibraryService::Type kind)
        : locator(std::move(locator))
        , kind(kind)
        , reader(kind == LibraryService::Type::Local ? std::make_shared<query::SqliteTrackReader>(this->locator + "/musik.db")
                                                     : nullptr) {}
        explicit LibraryView(const std::shared_ptr<LocalLibraryService>& local);
        LibraryView(const std::shared_ptr<RemoteLibraryService>& remote, uint64_t generation);
        LibraryView(const LibraryView&) = delete;
        LibraryView& operator=(const LibraryView&) = delete;

        const std::string& Locator() const { return this->locator; }
        LibraryService::Type Kind() const { return this->kind; }
        const std::shared_ptr<LibraryScopeState>& GetScopeState() const { return this->scope; }
        const std::shared_ptr<LibraryService>& Service() const { return this->service; }
        const std::shared_ptr<const query::SqliteTrackReader>& Reader() const { return this->reader; }
        uint64_t RemoteGeneration() const { return this->generation; }
        bool Matches(const LibraryService* selected) const;
        TrackMetadataCache& MetadataCache() const { return this->metadata; }

    private:
        mutable TrackMetadataCache metadata;
        const std::string locator;
        const LibraryService::Type kind;
        const std::shared_ptr<LibraryService> service;
        const std::shared_ptr<const query::SqliteTrackReader> reader;
        const uint64_t generation = 0;
        const std::shared_ptr<LibraryScopeState> scope = std::make_shared<LibraryScopeState>();
    };
} } }
