#pragma once

#include <musikcore/detail/state-version.hpp>
#include "LibraryService.h"
#include <musikcore/api-impl/library/LibraryOperationHandler.h>
#include "LibraryScopeState.h"
#include "TrackMetadataCache.h"
#include "query/SqliteTrackReader.h"

namespace musik { namespace core { namespace library {
    class LocalLibraryService;
    class RemoteLibraryService;

    /* handles and results retain the library and source selection they were opened with.
    a remote view captures the connection version so reconnecting cannot retarget old results. */
    class Library final : public std::enable_shared_from_this<Library> {
    public:
        using Shared = std::shared_ptr<const Library>;

        Library(std::string locator, LibraryService::Type kind)
        : locator(std::move(locator))
        , kind(kind)
        , operationHandler(DispatchBuiltinLibraryRequest)
        , reader(kind == LibraryService::Type::Local ? std::make_shared<query::SqliteTrackReader>(this->locator + "/musik.db")
                                                     : nullptr) {}
        Library(std::string locator, LibraryOperationHandler handler, std::shared_ptr<const std::atomic_bool> origin,
            std::string configuredId = {})
        : locator(std::move(locator))
        , kind(LibraryService::Type::Provider)
        , configuredId(std::move(configuredId))
        , operationHandler(std::move(handler))
        , providerOrigin(std::move(origin)) {}

        explicit Library(const std::shared_ptr<LocalLibraryService>& local, std::string configuredId = {});
        Library(const std::shared_ptr<RemoteLibraryService>& remote, StateVersion connectionVersion,
            std::string configuredId = {});
        Library(const Library&) = delete;
        Library& operator=(const Library&) = delete;

        const std::string& ConfiguredId() const { return this->configuredId; }
        const LibraryOperationHandler& OperationHandler() const { return this->operationHandler; }
        bool IsOpen() const {
            if (this->providerOrigin) {
                return this->providerOrigin->load();
            }
            return !this->service || this->Matches(this->service.get());
        }

        const std::string& Locator() const { return this->locator; }
        LibraryService::Type Kind() const { return this->kind; }
        const std::shared_ptr<LibraryScopeState>& GetScopeState() const { return this->scope; }
        const std::shared_ptr<LibraryService>& Service() const { return this->service; }
        const std::shared_ptr<const query::SqliteTrackReader>& Reader() const { return this->reader; }
        StateVersion ConnectionVersion() const { return this->connectionVersion; }
        bool SameLibrary(const Library& other) const {
            return this == &other || (this->providerOrigin && this->providerOrigin == other.providerOrigin) || (this->service && this->service == other.service &&
                this->connectionVersion == other.connectionVersion);
        }
        bool Matches(const LibraryService* selected) const;
        TrackMetadataCache& MetadataCache() const { return this->metadata; }

    private:
        mutable TrackMetadataCache metadata;
        const std::string locator;
        const LibraryService::Type kind;
        const std::string configuredId;
        const LibraryOperationHandler operationHandler;
        const std::shared_ptr<const std::atomic_bool> providerOrigin;
        const std::shared_ptr<LibraryService> service;
        const std::shared_ptr<const query::SqliteTrackReader> reader;
        const StateVersion connectionVersion = {};
        const std::shared_ptr<LibraryScopeState> scope = std::make_shared<LibraryScopeState>();
    };
} } }
