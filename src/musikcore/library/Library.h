#pragma once

#include <musikcore/context.h>
#include <musikcore/detail/state-version.hpp>
#include <musikcore/common/Contract.h>
#include "LibraryService.h"
#include <musikcore/runtime/Dispatcher.h>
#include "LibraryScopeState.h"
#include "TrackMetadataCache.h"
#include "query/SqliteTrackReader.h"

namespace musik { namespace core { namespace library {
    class LocalLibraryService;
    class RemoteLibraryService;

    /* handles and results retain the library and source selection they were opened with.
    a remote library stays valid until its session authenticates a different database. */
    class Library final : public std::enable_shared_from_this<Library> {
    public:
        using Shared = std::shared_ptr<const Library>;

        Library(std::string directory, const std::shared_ptr<runtime::Dispatcher>& owner)
        : locator(std::move(directory))
        , kind(LibraryService::Type::Local)
        , reader(std::make_shared<query::SqliteTrackReader>(this->locator + "/musik.db"))
        , dispatcher(std::make_shared<runtime::Dispatcher>("library"))
        , owner(owner)
        {}

        explicit Library(const std::shared_ptr<LocalLibraryService>& local);
        Library(const std::shared_ptr<RemoteLibraryService>& remote, StateVersion libraryVersion,
            std::string uuid, bool playlistEvents);
        Library(const Library&) = delete;
        Library& operator=(const Library&) = delete;

        const std::string& Uuid() const { return this->uuid; }
        const std::string& Locator() const { return this->locator; }
        LibraryService::Type Kind() const { return this->kind; }
        const std::shared_ptr<LibraryScopeState>& GetScopeState() const { return this->scope; }
        const std::shared_ptr<LibraryService>& Service() const { return this->service; }
        const std::shared_ptr<const query::SqliteTrackReader>& Reader() const { return this->reader; }
        bool BelongsTo(const runtime::Dispatcher& context) const {
            return (this->service && this->service->IsShared()) || this->owner.lock().get() == &context;
        }
        bool IsLocalOpen() const {
            const auto context = this->owner.lock();
            return context && !context->IsStopping() && !this->dispatcher->IsStopping();
        }
        runtime::Dispatcher& Dispatcher() const {
            musik::contract::Assert(this->dispatcher != nullptr, "only local libraries run database queries on a dispatcher");
            return *this->dispatcher;
        }
        mc_library_capabilities Capabilities() const {
            if (!this->service) {
                return MC_LIBRARY_CAPABILITY_READ;
            }
            mc_library_capabilities flags = MC_LIBRARY_CAPABILITY_READ | MC_LIBRARY_CAPABILITY_WRITE |
                MC_LIBRARY_CAPABILITY_TRACK_PREDICATES | MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS;
            if (this->playlistEvents) {
                flags |= MC_LIBRARY_CAPABILITY_PLAYLIST_EVENTS;
            }
            if (this->hasIndexer) {
                flags |= MC_LIBRARY_CAPABILITY_INDEX;
            }
            return flags;
        }
        StateVersion ConnectionVersion() const;
        bool SameLibrary(const Library& other) const {
            return this == &other || (this->service && this->service == other.service &&
                this->libraryVersion == other.libraryVersion);
        }
        bool IsRetired() const;
        bool Matches(const LibraryService* selected) const;
        bool Enqueue(LibraryService::QueryPtr query, LibraryService::Callback callback = {}) const;
        TrackMetadataCache& MetadataCache() const { return this->metadata; }

    private:
        mutable TrackMetadataCache metadata;
        const std::string uuid;
        const std::string locator;
        const LibraryService::Type kind;
        const std::shared_ptr<LibraryService> service;
        const std::shared_ptr<const query::SqliteTrackReader> reader;
        /* the worker runs database queries. the opening context delivers results. */
        const std::shared_ptr<runtime::Dispatcher> dispatcher;
        const std::weak_ptr<runtime::Dispatcher> owner;
        const bool hasIndexer = false;
        const bool playlistEvents = false;
        const StateVersion libraryVersion = {};
        const std::shared_ptr<LibraryScopeState> scope = std::make_shared<LibraryScopeState>();
    };
} } }
