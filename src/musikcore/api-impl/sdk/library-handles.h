#pragma once

#include "track-page.h"
#include <musikcore/library/Library.h>
#include <musikcore/runtime/Dispatcher.h>
#include <musikcore/library.h>
#include <algorithm>
#include <atomic>
#include <musikcore/library/TrackListData.h>
#include <stop_token>

struct mc_library {
    musik::core::library::Library::Shared instance;
};

class ScopedLibraryRequest;

namespace musik::core::ffi {
    /* a null C handle means "the selected library". a read for that library can
    be discarded after a switch. an explicit handle still addresses its library. */
    struct LibraryRequestContext {
        LibraryRequestContext(mc_context* context, const mc_library* handle);

        LibraryRequestContext(mc_context* context, library::Library::Shared library, std::stop_token plugin = {})
        : context(context), library(std::move(library)), plugin(plugin) {}

        LibraryRequestContext WithSourceFilter() const;

        bool IsCurrent() const;

        /* Submit the read and cancel it if its selected library or source filter changes. */
        mc_result Read(runtime::Dispatcher& worker, runtime::Dispatcher::Work read,
            runtime::Dispatcher::Completion completion, mc_request_id* id) const;

        mc_result Read(runtime::Dispatcher::Start start, runtime::Dispatcher::Completion completion,
            mc_request_id* id) const;

        mc_context* context;
        library::Library::Shared library;
        std::stop_token plugin = {};
        std::shared_ptr<ScopedLibraryRequest> sourceFilter;

    private:
        runtime::Dispatcher::Completion ReadCompletion(runtime::Dispatcher::Completion completion) const;
        void CancelOnLibraryChange(mc_request_id id) const;
        struct LibraryChangeSubscription;
        std::shared_ptr<LibraryChangeSubscription> libraryChangeSubscription;
    };
}

struct mc_track_list {
    /* check the caller's count before reading any ids or indices. the library
    pointers can take more space than the input array. */
    static constexpr bool ValidCount(size_t count) noexcept {
        constexpr auto width = std::max({ sizeof(int64_t), sizeof(size_t), sizeof(TrackListData::LibraryPtr) });
        return count <= PTRDIFF_MAX / width;
    }

    std::shared_ptr<const TrackListData> data;
};

struct mc_track_ref {
    musik::core::library::Library::Shared library;
    int64_t id;
};

struct mc_library_scope_snapshot {
    explicit mc_library_scope_snapshot(std::shared_ptr<const musik::core::library::LibraryScopeState::Value> value)
    : value(std::move(value)) {
        const auto& ids = this->value->SourceIds();
        this->sourceFilter.ids = ids && !ids->empty() ? ids->data() : nullptr;
        this->sourceFilter.count = ids ? ids->size() : 0;
        this->scope.sources = ids ? &this->sourceFilter : nullptr;
    }

    std::shared_ptr<const musik::core::library::LibraryScopeState::Value> value;
    mc_library_source_filter sourceFilter = MC_LIBRARY_SOURCE_FILTER_DEFAULT;
    mc_library_scope scope = MC_LIBRARY_SCOPE_DEFAULT;
};

namespace musik { namespace core { namespace ffi {
    struct LibraryStatus {
        mc_library_kind kind = MC_LIBRARY_NONE;
        mc_library_connection_state state = MC_LIBRARY_DISCONNECTED;
        mc_library_connection_error error = MC_LIBRARY_CONNECTION_OK;
        bool configured = false;
        std::string endpoint;
        std::string serverVersion;
    };

    library::Library::Shared context_library(const mc_context& context);
    mc_result set_context_library(mc_context& context, library::Library::Shared library, LibraryStatus status);
    mc_result publish_library_selection(
        mc_context& context, library::Library::Shared library, LibraryStatus status, bool selectionChanged);

    /* create the shared state behind a handle, choosing local or remote execution.
    existing results retain this instance when the app selects another library. */
    library::Library::Shared CreateLibrary(const std::shared_ptr<LibraryService>& library);

    /* read the selected library's current connection and configuration status. */
    LibraryStatus CaptureLibraryStatus(const std::shared_ptr<LibraryService>& library, bool configured);

    mc_result OpenWritableLibrary(mc_context& context, const char* directory, mc_library** out);

    /* open a consumer handle for a native library; also used by transport fixtures. */
#if defined(__GNUC__)
    __attribute__((visibility("default")))
#endif
    mc_result OpenLibraryHandle(const std::shared_ptr<LibraryService>& library, mc_library** out);
} } }
