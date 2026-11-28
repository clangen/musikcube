#pragma once

#include <musikcore/library.h>
#include "library-scope.h"
#include <musikcore/library/query/TrackReadBackend.h>
#include <stop_token>

namespace musik { namespace core {
    class LibraryBackend;
} }

struct mc_track_page : musik::core::library::query::ProjectedTrackPage {};

namespace musik { namespace core { namespace library {
    class LocalLibraryBackend;
    class RemoteLibraryBackend;

    /* handles and results retain the catalog and source selection they were opened with.
    a remote view captures the connection generation so reconnecting cannot retarget old results. */
    class LibraryView final : public std::enable_shared_from_this<LibraryView> {
    public:
        using Shared = std::shared_ptr<const LibraryView>;

        LibraryView(std::string locator, mc_library_kind kind)
        : locator(std::move(locator))
        , kind(kind)
        , reader(kind == MC_LIBRARY_LOCAL ? query::OpenTrackReadBackend(this->locator + "/musik.db") : nullptr) {}
        explicit LibraryView(const std::shared_ptr<LocalLibraryBackend>& local);
        LibraryView(const std::shared_ptr<RemoteLibraryBackend>& remote, uint64_t generation);
        LibraryView(const LibraryView&) = delete;
        LibraryView& operator=(const LibraryView&) = delete;

        const std::string& Locator() const { return this->locator; }
        mc_library_kind Kind() const { return this->kind; }
        const std::shared_ptr<LibraryScopeState>& GetScopeState() const { return this->scope; }
        const std::shared_ptr<LibraryBackend>& NativeBackend() const { return this->backend; }
        const std::shared_ptr<const query::TrackReadBackend>& Reader() const { return this->reader; }
        uint64_t RemoteGeneration() const { return this->generation; }
        bool Matches(const LibraryBackend* selected) const;

    private:
        const std::string locator;
        const mc_library_kind kind;
        const std::shared_ptr<LibraryBackend> backend;
        const std::shared_ptr<const query::TrackReadBackend> reader;
        const uint64_t generation = 0;
        const std::shared_ptr<LibraryScopeState> scope = std::make_shared<LibraryScopeState>();
    };
} } }

struct mc_library {
    musik::core::library::LibraryView::Shared instance;
};

struct TrackResultData : musik::core::library::query::TrackSearchRows {
    std::vector<int64_t> playlistTrackIds;
    musik::core::library::LibraryView::Shared library;
};

struct mc_track_result {
    std::shared_ptr<const TrackResultData> data;
};

struct mc_track_ref {
    musik::core::library::LibraryView::Shared library;
    int64_t id;
};

namespace musik { namespace core { namespace ffi {
    struct LibraryStatus;

    /* create the shared state behind a handle, choosing local or remote execution.
    existing results retain this instance when the app selects another library. */
    library::LibraryView::Shared CreateLibraryView(const std::shared_ptr<LibraryBackend>& library);

    /* read the selected library's current connection and configuration status. */
    LibraryStatus CaptureLibraryStatus(const std::shared_ptr<LibraryBackend>& library);

    /* open a consumer handle for a native library; also used by transport fixtures. */
#if defined(__GNUC__)
    __attribute__((visibility("default")))
#endif
    mc_result OpenLibraryHandle(const std::shared_ptr<LibraryBackend>& library, mc_library** out);
} } }
