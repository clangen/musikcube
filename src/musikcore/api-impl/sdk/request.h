#ifndef MUSIKCORE_FFI_CONSUMER_REQUEST_H
#define MUSIKCORE_FFI_CONSUMER_REQUEST_H

#include <musikcore/context.h>
#include <musikcore/player.h>
#include <musikcore/media.h>
#include <musikcore/indexer.h>
#include <musikcore/library.h>
#include <functional>
#include <memory>
#include <atomic>
#include <string>
#include <stop_token>

namespace musik { namespace core {
    class LibraryService;
    namespace library { class Library; }
    namespace runtime { class Dispatcher; }
} }

namespace musik { namespace core { namespace ffi {

    /* Owns production services and their wakeup pump. Neither copyable nor movable. */
    class ContextRuntime {
    public:
        ContextRuntime() = default;
        ContextRuntime(const ContextRuntime&) = delete;
        ContextRuntime(ContextRuntime&&) = delete;

        virtual ~ContextRuntime() = default;

        ContextRuntime& operator=(const ContextRuntime&) = delete;
        ContextRuntime& operator=(ContextRuntime&&) = delete;

        static bool Accepts(const runtime::Dispatcher& dispatcher, const library::Library& library);

        virtual void Start(mc_context& context, const std::string& pluginDirectory,
            mc_services services, uint32_t flags, mc_log_fn log, void* logData) = 0;
        virtual mc_result CreatePlayer(mc_player**) { return MC_ERROR_UNSUPPORTED; }
        virtual mc_result CreateMediaStream(const char*, mc_media_open_flags, mc_media_stream**, mc_error**) {
            return MC_ERROR_UNSUPPORTED;
        }
        virtual mc_result ConfigurePlaybackDestination(mc_playback_destination,
            const std::shared_ptr<const musik::core::library::Library>&) { return MC_ERROR_UNSUPPORTED; }
        virtual mc_result OpenPlayback(mc_playback** out) = 0;
        virtual mc_result SelectLibrary(mc_library_kind kind) = 0;
        virtual mc_result SelectLibrary(const std::shared_ptr<const musik::core::library::Library>&) {
            return MC_ERROR_UNSUPPORTED;
        }
        virtual mc_result ReconnectRemote() = 0;
        virtual mc_result IndexerState(mc_indexer_state* state) const = 0;
        virtual mc_result IndexerPaths(mc_indexer_paths_fn callback, void* data) = 0;
        virtual mc_result AddIndexerPath(std::string path) = 0;
        virtual mc_result RemoveIndexerPath(std::string path) = 0;
        virtual mc_result ScheduleIndexer(mc_indexer_scan scan) = 0;
        virtual mc_result CancelIndexer() = 0;
        virtual void Stop() = 0;
    };

    std::unique_ptr<ContextRuntime> make_context_runtime();

    /* routes a coalesced external event to its context's dispatcher. publishers
    may outlive the context; deactivation discards queued delivery. */
    class ContextNotification {
    public:
        virtual ~ContextNotification() = default;
        virtual void Notify() = 0;
        virtual void Deactivate() = 0;
        virtual void Deliver() = 0;
    };

    mc_result create_context_notification(mc_context* context, std::function<void()> callback,
        std::shared_ptr<ContextNotification>& notification);

    struct LibraryStatus {
        mc_library_kind kind = MC_LIBRARY_NONE;
        mc_library_connection_state state = MC_LIBRARY_DISCONNECTED;
        mc_library_connection_error error = MC_LIBRARY_CONNECTION_OK;
        bool configured = false;
        std::string endpoint;
        std::string serverVersion;
    };

    std::shared_ptr<const musik::core::library::Library> context_library(const mc_context& context);
    mc_result set_context_library(mc_context& context, std::shared_ptr<const musik::core::library::Library> library,
        LibraryStatus status);
    void publish_indexer_event(mc_context& context, mc_indexer_event_type event, int updates);
    void publish_playlist_message(mc_context& context, const LibraryService* source, int type, int64_t playlistId);
    void publish_playlist_event(mc_context& context, const LibraryService* source,
        mc_playlist_event_type event, int64_t playlistId);
    void publish_equalizer_event(mc_context& context);
    mc_result publish_library_selection(mc_context& context, std::shared_ptr<const musik::core::library::Library> library,
        LibraryStatus status, bool selectionChanged);

    struct TrackQueryLimits {
        size_t default_limit;
        size_t max_limit;
        size_t max_fields;
    };

    const TrackQueryLimits &context_track_query_limits(const mc_context &context);

    /* use normal track projection with explicit plugin ownership and limits. */
    mc_result read_track_list_scoped(mc_context* context, const mc_track_list* tracks,
        const mc_track_range* range, mc_track_query_completion_fn completion, void* user_data,
        mc_request_id* request, std::stop_token owner);

} } }

#endif
