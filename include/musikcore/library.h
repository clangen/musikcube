#ifndef MUSIKCORE_LIBRARY_H
#define MUSIKCORE_LIBRARY_H

#include <musikcore/context.h>
#include <musikcore/replay_gain.h>
#include <stdbool.h>
#include <musikcore/subscriptions.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_library
 * @{
 */

/** A page of track metadata in the requested field order. */
typedef struct mc_track_page mc_track_page;

/** An ordered list of tracks whose membership stays fixed while you read it. */
typedef struct mc_track_list mc_track_list;

/** Identifies one track in the library that supplied it. */
typedef struct mc_track_ref mc_track_ref;

/** A connection to a musikcube server. */
typedef struct mc_remote_session mc_remote_session;

enum {
    MC_REMOTE_DEFAULT_WEBSOCKET_PORT = 7905, /**< Default port for server commands and metadata. */
    MC_REMOTE_DEFAULT_HTTP_PORT = 7906 /**< Default HTTP port for audio. */
};

/** Receive the result of a library change. Error details are valid only during this callback. */
typedef void (MC_CALL *mc_library_completion_fn)(mc_result status, const mc_error* error, void* user_data);

enum {
    MC_TRACK_RATING_MAX = 5 /**< Highest track rating. */
};


enum {
    MC_LIBRARY_SCOPE_MAX_SOURCES = 256 /**< Maximum source IDs in a browsing filter. */
};

/** Restrict browsing to any of the selected library sources. */
typedef struct mc_library_source_filter {
    /** Nonnegative library IDs, copied on update; zero identifies Files. */
    const int32_t* ids;
    /**
     * At most MC_LIBRARY_SCOPE_MAX_SOURCES; zero matches no sources. ids may be NULL only when count
     * is zero. Duplicates are normalized.
     */
    size_t count;
} mc_library_source_filter;

#define MC_LIBRARY_SOURCE_FILTER_DEFAULT { NULL, 0 }

/** Replacement browsing selection; every non-NULL filter is applied. */
typedef struct mc_library_scope {
    /**
     * Supplied bytes; absent trailing fields default to NULL. Larger structs are rejected so future
     * filters cannot be silently ignored.
     */
    uint32_t struct_size;
    /**
     * Optional source restriction, copied on update. NULL means all sources, including newly added
     * sources. A present empty filter matches nothing.
     */
    const mc_library_source_filter* sources;
} mc_library_scope;

#define MC_LIBRARY_SCOPE_DEFAULT { sizeof(mc_library_scope), NULL }

/** A saved copy of the library’s browsing filters. */
typedef struct mc_library_scope_snapshot mc_library_scope_snapshot;

/** Notification for the subscribed instance, valid during the callback. */
typedef struct mc_library_scope_change {
    /** Originating library alias; valid only during delivery. */
    const mc_library* library;
} mc_library_scope_change;

/**
 * Replace the browsing filters for this library handle. Aliases from mc_context_get_library() share
 * the change. Independently opened handles keep their own filters. Pending reads for this
 * handle are cancelled unless their completion has already started delivery.
 * Track lists already returned keep their contents. Scope observers run on the thread that
 * changed the scope and receive an event only when the filters change.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_set_scope(mc_library* library, const mc_library_scope* scope);

/**
 * Remove the source filter so browsing includes every source.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_clear_scope(mc_library* library);

/**
 * Capture a caller-owned selection in an empty output slot.
 * @owner_caller{Saved scope, release with mc_library_scope_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_get_scope(const mc_library* library, mc_library_scope_snapshot** out_scope);

/**
 * Return a snapshot-owned view, valid until snapshot destruction; NULL for NULL.
 * @thread_any
 */
MC_API const mc_library_scope* MC_CALL mc_library_scope_read(const mc_library_scope_snapshot* scope);

/**
 * Release the saved scope and clear the handle.
 * @thread_any
 */
MC_API void MC_CALL mc_library_scope_destroy(mc_library_scope_snapshot** scope);

/**
 * Subscribe before capturing the initial selection to avoid missing changes. Callback receives
 * mc_library_scope_change. Use mc_subscription_destroy() to unsubscribe; the existing subscription
 * delivery/lifetime rules apply. Concurrent updates may deliver concurrently; requery the current
 * selection. Subscriptions belong to the library instance, independently of a context; context
 * shutdown does not destroy library-owned subscriptions.
 * @owner_caller{Subscription, release with mc_subscription_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_subscribe_scope(const mc_library* library, mc_event_fn callback,
    void* user_data, mc_subscription** out_subscription);

/** A library source available for selection, including sources with no tracks. */
typedef struct mc_library_source {
    /** Library-scoped nonnegative ID; zero identifies ordinary files. */
    int32_t id;
    /** UTF-8 display label valid until the callback returns. */
    mc_string_view label;
} mc_library_source;

/** Receive the available sources. Copy any labels needed after the callback. */
typedef void (MC_CALL *mc_library_sources_completion_fn)(mc_result status,
    const mc_library_source* sources, size_t count, const mc_error* error, void* user_data);

/**
 * Enumerate the complete library independently of its active scope. Entries and labels are valid
 * only during the callback; failure supplies NULL entries and zero count.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_list_sources_async(mc_context* context, const mc_library* library,
    mc_library_sources_completion_fn completion, void* user_data, mc_request_id* out_request);

/** Choose whether a local library can create or modify its database. */
typedef enum mc_library_access MC_ENUM_BASE {
    MC_LIBRARY_READ_ONLY, /**< Inspect an existing database without migrating it. */
    MC_LIBRARY_READ_WRITE, /**< Open or create the database and migrate older libraries. */
    MC_LIBRARY_READ_WRITE_EXISTING /**< Edit or migrate an existing library without creating one. */
} mc_library_access;
MC_CHECK_ENUM(mc_library_access);

/**
 * Open musik.db in a nonempty UTF-8 directory. Pass an empty output slot.
 * A context is required. Use the library and its results with the opening context.
 * MC_SERVICE_NONE supports reads and edits without starting the default engine.
 * The context owns each writer until shutdown. MC_SERVICE_INDEXER also starts
 * an indexer for each writable library. Read-only handles never start indexers.
 * Writable opens run on the context dispatcher when services are enabled and
 * on the calling thread otherwise. A duplicate writable database UUID in the
 * same context returns MC_ERROR_BUSY if the files differ.
 *
 * The caller owns directory and may release it on return. Opening does not select
 * the library. A writable open can restore saved queue entries for this file.
 * Use mc_context_set_library() to select the view.
 *
 * Read-only handles open the file on first read. Read-write opens are synchronous
 * and may perform disk I/O and migrations. A newer or unrecognized schema or a
 * file with multiple hard links returns MC_ERROR_UNSUPPORTED. Rejection preserves
 * the data and schema. SQLite may checkpoint its journal on close. A busy
 * database returns MC_ERROR_BUSY.
 *
 * Each open has independent browsing filters. Writable opens of the same file
 * share one writer in the opening context. Another context cannot open it for
 * writing until the opening context shuts down.
 * MC_LIBRARY_READ_WRITE_EXISTING never creates the directory or database. A
 * missing file returns MC_ERROR_NOT_FOUND and an empty database returns
 * MC_ERROR_UNSUPPORTED. Keep the database in place while open.
 * @owner_caller{Library handle, release with mc_library_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_open_local(
    mc_context* context, const char* directory, mc_library_access access, mc_library** out_library);

/**
 * Read this library's status inline without changing the context selection. A read-only
 * handle is connected before its first query verifies file access. A remote handle
 * reconnects with its session while the authenticated database stays the same.
 * @lifetime_callback{Status and its strings}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_read_status(
    const mc_library* library, mc_library_status_fn read, void* user_data);

/**
 * Return true when both handles accept IDs from the same library. Filters may differ.
 * Aliases and handles sharing a writer match. Remote handles match within a session
 * until it switches databases. Older handles never match new ones after a switch,
 * even if the session returns to the original database.
 * Independent read-only opens have separate identities. Null handles never match.
 * @thread_any
 */
MC_API bool MC_CALL mc_library_is_same(const mc_library* first, const mc_library* second);

/**
 * Release the handle. Accepted requests and derived identities retain their library.
 * @thread_any
 */
MC_API void MC_CALL mc_library_destroy(mc_library **library);

/**
 * Set a track's rating from zero through five in its originating library. Zero clears the rating.
 * Completion runs on the context dispatcher and reports MC_ERROR_NOT_FOUND if the track is missing.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_track_set_rating_async(mc_context* context, const mc_track_ref* track, uint32_t rating,
    mc_library_completion_fn completion, void* user_data, mc_request_id* out_request);

/** The current connection state of a remote session. */
typedef enum mc_remote_state MC_ENUM_BASE {
    MC_REMOTE_DISCONNECTED = 0, /**< The session is disconnected. */
    MC_REMOTE_CONNECTING = 1, /**< The session is connecting to the server. */
    MC_REMOTE_CONNECTED = 2, /**< The session is connected to the server. */
    MC_REMOTE_AUTHENTICATION_FAILED = 3, /**< The server rejected the login. */
    /** Connection rejected because server major/minor differs from this client. */
    MC_REMOTE_INCOMPATIBLE_VERSION = 4
} mc_remote_state;
MC_CHECK_ENUM(mc_remote_state);

/** Choose when the local playback service should request server-side transcoding. */
typedef enum mc_remote_transcode_mode MC_ENUM_BASE {
    MC_REMOTE_TRANSCODE_ORIGINAL = 0, /**< Stream the original file (default). */
    /**
     * Request transcoding if no installed decoder recognizes the original file extension.
     * A recognized extension does not guarantee that the decoder can play the contents.
     */
    MC_REMOTE_TRANSCODE_UNRECOGNIZED = 1,
    MC_REMOTE_TRANSCODE_ALWAYS = 2 /**< Request transcoding for every track. */
} mc_remote_transcode_mode;
MC_CHECK_ENUM(mc_remote_transcode_mode);

/** Audio encoding to request when streaming a remote track to the local playback service. */
typedef enum mc_remote_transcoder_format MC_ENUM_BASE {
    MC_REMOTE_TRANSCODER_MP3 = 0, /**< MP3 (default). */
    MC_REMOTE_TRANSCODER_OPUS = 1, /**< Opus. */
    MC_REMOTE_TRANSCODER_OGG = 2, /**< Ogg Vorbis. */
    MC_REMOTE_TRANSCODER_FLAC = 3, /**< Lossless FLAC. The encoder chooses the actual bitrate. */
    MC_REMOTE_TRANSCODER_AAC = 4 /**< AAC. */
} mc_remote_transcoder_format;
MC_CHECK_ENUM(mc_remote_transcoder_format);

/** Connection settings for one remote session. Creating a session does not save these settings. */
typedef struct mc_remote_session_options {
    /** Size of this struct in bytes. */
    uint32_t struct_size;
    /** Required nonempty NUL-terminated UTF-8 hostname or address. Copied. */
    const char *host;
    /** NUL-terminated UTF-8 server password. Copied. NULL or empty means no password. */
    const char *password;
    /** WebSocket port. Zero selects the default. */
    uint16_t websocket_port;
    /** Audio HTTP port. Zero selects the default. */
    uint16_t http_port;
    /** Enable TLS for the WebSocket connection. Defaults to false. */
    bool websocket_tls;
    /** Enable TLS for audio requests. Defaults to false. */
    bool http_tls;
    /**
     * Allow HTTPS audio and artwork from an untrusted or expired certificate. Hostname verification
     * remains enabled. Defaults to zero.
     */
    uint32_t http_tls_allow_untrusted_certificate;
    /** Maximum pending typed queries per connection. Zero selects the default of 64. */
    uint64_t max_pending_queries;
    /** When to transcode remote audio. Defaults to streaming original files. */
    mc_remote_transcode_mode transcode_mode;
    /** Server encoder to request when transcoding is enabled. Defaults to MP3. */
    mc_remote_transcoder_format transcoder_format;
    /**
     * Target bitrate in kilobits per second (1–9998). Zero selects the default of 128 kbps.
     * Transcoding requires a matching server encoder. This does not affect playback on the server.
     */
    uint32_t transcoder_bitrate_kbps;
} mc_remote_session_options;

/** Connect with default ports and stream original files. Set the host before connecting. */
#define MC_REMOTE_SESSION_OPTIONS_DEFAULT \
    { sizeof(mc_remote_session_options), NULL, NULL, 0, 0, false, false, 0, 0, \
      MC_REMOTE_TRANSCODE_ORIGINAL, MC_REMOTE_TRANSCODER_MP3, 0 }

/** Receive the result of a connection attempt and the resulting session state. */
typedef void (MC_CALL *mc_remote_connect_fn)(mc_result status, mc_remote_state state,
    const mc_error *error, void *user_data);

/** Identifies the notification sent to the listener. */
typedef enum mc_remote_session_event_type MC_ENUM_BASE {
    MC_REMOTE_SESSION_STATE_CHANGED /**< The remote session reported its connection state. */
} mc_remote_session_event_type;
MC_CHECK_ENUM(mc_remote_session_event_type);

/** Data for mc_remote_session_event. Check the event type before reading a field. */
typedef union mc_remote_session_event_payload {
    mc_remote_state state; /**< Current connection state. */
    uint64_t reserved; /**< Reserves storage and alignment for future event types. Do not read. */
} mc_remote_session_event_payload;

/**
 * The remote session reported its connection state.
 * Ignore unknown event types. Copy any data you need after the callback returns.
 * @lifetime_callback{Event and its payload}
 */
typedef struct mc_remote_session_event {
    uint32_t struct_size; /**< Size of this event in bytes. */
    mc_remote_session_event_type type; /**< Which change occurred. */
    mc_remote_session_event_payload payload; /**< Data for this event type. */
} mc_remote_session_event;

/** Initial values for mc_remote_session_event. */
#define MC_REMOTE_SESSION_EVENT_DEFAULT \
    { sizeof(mc_remote_session_event), MC_REMOTE_SESSION_STATE_CHANGED, { MC_REMOTE_DISCONNECTED } }

/** Receive an event on the context dispatcher. */
typedef void (MC_CALL *mc_remote_state_fn)(void* user_data, const mc_remote_session_event* event);

/**
 * Own a remote connection independently of app settings. Finish calls on the session before
 * destroying it. The ABI-only build returns MC_ERROR_UNSUPPORTED.
 * @owner_caller{Session, release with mc_remote_session_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_remote_session_create(const mc_remote_session_options *options, mc_remote_session **out_session);

/**
 * Disconnect and release the session. Its library handles stay disconnected.
 * @thread_any
 */
MC_API void MC_CALL mc_remote_session_destroy(mc_remote_session **session);

/**
 * Report the latest connection state.
 * @thread_any
 */
MC_API mc_remote_state MC_CALL mc_remote_session_state(const mc_remote_session *session);

/**
 * Receive the current connection state and subsequent changes, even while another library is selected.
 * The context dispatcher calls each listener independently. Pass the address of a null handle.
 * @owner_caller{Subscription, release with mc_unregister_listener()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_remote_session_register_listener(
    mc_context* context, mc_remote_session* session, mc_remote_state_fn callback, void* data, mc_subscription** out_subscription);

/**
 * Complete once on context dispatch when the connection attempt succeeds or fails.
 * After a network failure or a lost connection, the session retries automatically
 * with increasing delays. Observe later changes with `mc_remote_session_register_listener()`.
 * Authentication and version errors stop retries. A server major/minor
 * mismatch returns MC_ERROR_UNSUPPORTED, MC_REMOTE_INCOMPATIBLE_VERSION, and valid during the
 * callback details naming the server and required versions. Cancelling only delivery does not
 * disconnect the session. One connection attempt may be active.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_remote_session_connect_async(mc_context *context, mc_remote_session *session,
    mc_remote_connect_fn completion, void *user_data, mc_request_id *out_request);

/**
 * Disconnect the session and stop automatic retries until the next explicit connect.
 * Retained library handles keep their filters while offline.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_remote_session_disconnect(mc_remote_session *session);

/**
 * Open a library handle with its own filters. When this session reconnects to the same
 * database, keep using the handle, its filters, track lists and track references.
 * Connecting to a different database permanently disconnects this handle.
 * Open a new handle for that database. The SDK never replays interrupted requests.
 * If a write returns MC_ERROR_OUTCOME_UNKNOWN, check its effect before retrying.
 * @owner_caller{Library handle, release with mc_library_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_remote_session_open_library(const mc_remote_session *session, mc_library **out_library);

/** Choose substring or regular expression matching. */
typedef enum mc_track_search_mode MC_ENUM_BASE {
    MC_TRACK_SEARCH_SUBSTRING = 0, /**< Match text containing the search string. */
    MC_TRACK_SEARCH_REGEX = 1 /**< Match text using a regular expression. */
} mc_track_search_mode;
MC_CHECK_ENUM(mc_track_search_mode);

/** Choose the order of tracks in search results. */
typedef enum mc_track_search_order MC_ENUM_BASE {
    MC_TRACK_SEARCH_ALBUM = 0, /**< Sort by album. */
    MC_TRACK_SEARCH_TITLE = 1, /**< Sort by track title. */
    MC_TRACK_SEARCH_ARTIST = 2, /**< Sort by artist. */
    MC_TRACK_SEARCH_DATE_ADDED_ASC = 3, /**< Sort by date added in ascending order. */
    MC_TRACK_SEARCH_DATE_ADDED_DESC = 4, /**< Sort by date added in descending order. */
    MC_TRACK_SEARCH_DATE_UPDATED_ASC = 5, /**< Sort by date updated in ascending order. */
    MC_TRACK_SEARCH_DATE_UPDATED_DESC = 6, /**< Sort by date updated in descending order. */
    MC_TRACK_SEARCH_LAST_PLAYED_ASC = 7, /**< Sort by last played in ascending order. */
    MC_TRACK_SEARCH_LAST_PLAYED_DESC = 8, /**< Sort by last played in descending order. */
    MC_TRACK_SEARCH_RATING_ASC = 9, /**< Sort by rating in ascending order. */
    MC_TRACK_SEARCH_RATING_DESC = 10, /**< Sort by rating in descending order. */
    MC_TRACK_SEARCH_PLAY_COUNT_ASC = 11, /**< Sort by play count in ascending order. */
    MC_TRACK_SEARCH_PLAY_COUNT_DESC = 12, /**< Sort by play count in descending order. */
    MC_TRACK_SEARCH_GENRE = 13, /**< Sort by genre. */
    MC_TRACK_SEARCH_DURATION = 14 /**< Sort by track duration. */
} mc_track_search_order;
MC_CHECK_ENUM(mc_track_search_order);

/** Select a category value returned by a page to constrain subsequent queries. */
typedef struct mc_category_selection {
    /** Nonempty category field that produced the key; copied during submission. */
    const char* field;
    /** Opaque field-scoped key from the result; zero is valid. */
    int64_t key;
} mc_category_selection;

enum {
    MC_LIBRARY_FILTER_MAX_SELECTIONS = 65536, /**< Maximum category selections per filter. */
    MC_LIBRARY_FILTER_MAX_FIELDS = 64 /**< Maximum distinct category fields per filter. */
};

/** Select tracks for a track query or related-category query. */
typedef struct mc_library_filter {
    /** Title, artist, album, or genre text copied during submission. NULL or empty omits the text constraint. */
    const char* track_filter;
    /** Match mode for track_filter; defaults to substring. */
    mc_track_search_mode track_match_mode;
    /**
     * Selections for one field are alternatives; different fields intersect. Duplicate field/key pairs
     * are ignored. Copied during submission.
     */
    const mc_category_selection* selections;
    /**
     * Number of selections; zero omits category constraints. Bounded by
     * MC_LIBRARY_FILTER_MAX_SELECTIONS and MC_LIBRARY_FILTER_MAX_FIELDS.
     */
    size_t selection_count;
} mc_library_filter;

#define MC_LIBRARY_FILTER_DEFAULT { NULL, MC_TRACK_SEARCH_SUBSTRING, NULL, 0 }

/** Open a stable track result with a shared filter and ordering. */
typedef struct mc_track_search {
    /** Size of this struct in bytes. */
    uint32_t struct_size;
    /** Track text and category constraints; copied during submission. */
    mc_library_filter filter;
    /**
     * Ordering does not filter tracks; defaults to album. Missing values sort first ascending and last
     * descending, with track ID as a tie-breaker.
     */
    mc_track_search_order order;
} mc_track_search;

#define MC_TRACK_SEARCH_DEFAULT { sizeof(mc_track_search), MC_LIBRARY_FILTER_DEFAULT, MC_TRACK_SEARCH_ALBUM }

/** Choose the rows and metadata fields to read from a track list. */
typedef struct mc_track_range {
    /** First track position in the stable result. */
    size_t offset;
    /** Maximum tracks to read. Zero uses the context default. */
    size_t limit;
    /** Nonempty metadata keys in field order. The core copies each key during submission. */
    const char *const *fields;
    /** Number of keys. Zero requests the title. */
    size_t field_count;
} mc_track_range;

#define MC_TRACK_RANGE_DEFAULT { 0, 0, NULL, 0 }

/** Success transfers the result handle. Errors are valid only during the callback. */
typedef void (MC_CALL *mc_track_search_completion_fn)(
    mc_result result, mc_track_list *tracks, const mc_error *error, void *user_data);

/** Built-in metadata keys. Queries also accept keys from the library tag tables. */
#define MC_TRACK_FIELD_ID "id"
#define MC_TRACK_FIELD_TITLE "title"
#define MC_TRACK_FIELD_TRACK "track"
#define MC_TRACK_FIELD_DISC "disc"
#define MC_TRACK_FIELD_BPM "bpm"
#define MC_TRACK_FIELD_DURATION "duration"
#define MC_TRACK_FIELD_FILESIZE "filesize"
#define MC_TRACK_FIELD_FILENAME "filename"
#define MC_TRACK_FIELD_FILETIME "filetime"
#define MC_TRACK_FIELD_THUMBNAIL_ID "thumbnail_id"
#define MC_TRACK_FIELD_VISUAL_GENRE_ID "visual_genre_id"
#define MC_TRACK_FIELD_VISUAL_ARTIST_ID "visual_artist_id"
#define MC_TRACK_FIELD_ALBUM_ARTIST_ID "album_artist_id"
#define MC_TRACK_FIELD_ALBUM_ID "album_id"
#define MC_TRACK_FIELD_PATH_ID "path_id"
#define MC_TRACK_FIELD_SOURCE_ID "source_id"
#define MC_TRACK_FIELD_EXTERNAL_ID "external_id"
#define MC_TRACK_FIELD_RATING "rating"
#define MC_TRACK_FIELD_LYRICS "lyrics"
#define MC_TRACK_FIELD_LAST_PLAYED "last_played"
#define MC_TRACK_FIELD_PLAY_COUNT "play_count"
#define MC_TRACK_FIELD_DATE_ADDED "date_added"
#define MC_TRACK_FIELD_DATE_UPDATED "date_updated"
#define MC_TRACK_FIELD_ALBUM "album"
#define MC_TRACK_FIELD_ARTIST "artist"
#define MC_TRACK_FIELD_ALBUM_ARTIST "album_artist"
#define MC_TRACK_FIELD_GENRE "genre"
#define MC_TRACK_FIELD_DIRECTORY "directory"

/** Category key for browsing saved playlists. */
#define MC_LIBRARY_CATEGORY_PLAYLISTS "playlists"

/** Request one projected track page and its full matching count. */
typedef struct mc_track_query {
    /** Size of this struct in bytes. */
    uint32_t struct_size;
    /** Track text and category constraints. */
    mc_library_filter filter;
    /** Nonempty metadata keys in result order. The core copies each key during submission. */
    const char *const *fields;
    /** Number of keys, up to the context's field limit. Zero selects title. */
    size_t field_count;
    /** Number of matching rows to skip. */
    size_t offset;
    /** Maximum rows, up to the context's row limit. Zero selects its default. */
    size_t limit;
    /** Reserved. Must be zero. */
    uint32_t flags;
} mc_track_query;

#define MC_TRACK_QUERY_DEFAULT { sizeof(mc_track_query), MC_LIBRARY_FILTER_DEFAULT, NULL, 0, 0, 0, 0 }

/**
 * Success transfers the page to the callback. Release it with mc_track_page_destroy. Core owns
 * error details and message bytes; they are valid until the callback returns.
 */
typedef void (MC_CALL *mc_track_query_completion_fn)(
    mc_result result, mc_track_page *page, const mc_error *error, void *user_data);

/**
 * Open a search. Membership, sort order and album boundaries stay fixed.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_open_track_search_async(
    mc_context *context, const mc_library *library, const mc_track_search *search, mc_track_search_completion_fn completion,
    void *user_data, mc_request_id *out_request);

/**
 * Read a manual playlist in queue order, preserving duplicates, or evaluate a smart playlist
 * using its saved owner, rules, order and limit. The returned list is a stable snapshot.
 * Returns MC_ERROR_UNSUPPORTED when the library has no playlist backend.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_open_playlist_async(
    mc_context *context, const mc_library *library, int64_t playlist_id,
    mc_track_search_completion_fn completion, void *user_data, mc_request_id *out_request);

/**
 * Open a Browse category, including categories defined by metadata keys. id is a signed backend
 * library ID; zero can identify an uncategorized group.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_open_category_async(
    mc_context *context, const mc_library *library, const char* category, int64_t id,
    mc_track_search_order order, mc_track_search_completion_fn completion, void *user_data, mc_request_id *out_request);

/**
 * Open the ordered tracks below a directory using the library's directory query.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_open_directory_async(
    mc_context *context, const mc_library *library, const char* directory,
    mc_track_search_completion_fn completion, void *user_data, mc_request_id *out_request);

/**
 * Copy library-scoped IDs into a result. The caller owns the returned result.
 * @owner_caller{Track list, release with mc_track_list_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_make_track_list(
    const mc_library *library, const int64_t *ids, size_t count, mc_track_list **out_result);

/** Choose whether a playlist belongs to the whole library or to one source. */
typedef enum mc_playlist_ownership MC_ENUM_BASE {
    MC_PLAYLIST_GLOBAL = 0, /**< The playlist belongs to the whole library. */
    MC_PLAYLIST_SOURCE = 1 /**< The playlist belongs to the specified library source. */
} mc_playlist_ownership;
MC_CHECK_ENUM(mc_playlist_ownership);

/** Name and ownership for playlist creation and smart playlist edits. */
typedef struct mc_playlist_create_options {
    /** Nonempty UTF-8 name, copied on submission. */
    const char* name;
    /** MC_PLAYLIST_GLOBAL by default, or MC_PLAYLIST_SOURCE. */
    mc_playlist_ownership ownership;
    /** Nonnegative library source ID when ownership is SOURCE; zero means Files. */
    int32_t source_id;
} mc_playlist_create_options;

#define MC_PLAYLIST_CREATE_OPTIONS_DEFAULT { NULL, MC_PLAYLIST_GLOBAL, 0 }

/** How a playlist determines which tracks to play. */
typedef enum mc_playlist_kind MC_ENUM_BASE {
    MC_PLAYLIST_MANUAL = 0, /**< A saved sequence of track occurrences. */
    MC_PLAYLIST_SMART = 1 /**< A saved selection evaluated each time the playlist opens. */
} mc_playlist_kind;
MC_CHECK_ENUM(mc_playlist_kind);

/** One saved playlist and its owning source, if any. */
typedef struct mc_playlist_entry {
    /** ID scoped to the library used for the request. */
    int64_t id;
    /** UTF-8 name owned by core, valid only during the completion callback. */
    mc_string_view name;
    /** GLOBAL or SOURCE ownership; source zero is distinct from global. */
    mc_playlist_ownership ownership;
    /** Owning library source ID when ownership is SOURCE; otherwise zero. */
    int32_t source_id;
    /** Only manual playlists support direct edits to their track sequence. */
    mc_playlist_kind kind;
} mc_playlist_entry;

/** The kind of change made to a saved playlist. */
typedef enum mc_playlist_event_type MC_ENUM_BASE {
    MC_PLAYLIST_CONTENTS_CHANGED, /**< The tracks in a saved playlist changed. */
    MC_PLAYLIST_CREATED, /**< A playlist was created. */
    MC_PLAYLIST_RENAMED, /**< A playlist was renamed. */
    MC_PLAYLIST_DELETED /**< A playlist was deleted. */
} mc_playlist_event_type;
MC_CHECK_ENUM(mc_playlist_event_type);

/** Data for mc_playlist_event. Check the event type before reading a field. */
typedef union mc_playlist_event_payload {
    int64_t playlist_id; /**< ID of the affected playlist. */
} mc_playlist_event_payload;

/**
 * A saved playlist changed.
 * Ignore unknown event types. Copy any data you need after the callback returns.
 * @lifetime_callback{Event and its payload}
 */
typedef struct mc_playlist_event {
    uint32_t struct_size; /**< Size of this event in bytes. */
    mc_playlist_event_type type; /**< Which change occurred. */
    mc_playlist_event_payload payload; /**< Data for this event type. */
} mc_playlist_event;

/** Initial values for mc_playlist_event. */
#define MC_PLAYLIST_EVENT_DEFAULT \
    { sizeof(mc_playlist_event), MC_PLAYLIST_CONTENTS_CHANGED, { 0 } }

/** Receive an event on the context dispatcher. */
typedef void (MC_CALL *mc_playlist_changed_fn)(void* user_data, const mc_playlist_event* event);

/**
 * Watch for playlists being created, renamed, edited, or deleted. Pass a library
 * to keep receiving its events across selection changes. The subscription retains
 * the library until unregistered. A library without MC_LIBRARY_CAPABILITY_PLAYLIST_EVENTS
 * returns MC_ERROR_UNSUPPORTED. Pass NULL to follow the context selection instead.
 * Listeners receive changes published after registration. Unregistering skips pending
 * deliveries. The context dispatcher calls each listener independently. Pass the address
 * of a null handle.
 * @owner_caller{Subscription, release with mc_unregister_listener()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playlist_register_listener(
    mc_context* context, const mc_library* library, mc_playlist_changed_fn callback,
    void* user_data, mc_subscription** out_subscription);

/** One named category value, valid during a category callback. */
typedef struct mc_category_entry {
    /** Opaque key scoped to this library and category field; zero is valid. */
    int64_t key;
    /** UTF-8 category name, valid only during the completion callback. */
    mc_string_view value;
} mc_category_entry;

/** Entries are valid until the callback returns. */
typedef void (MC_CALL *mc_category_list_completion_fn)(mc_result status, const mc_category_entry* entries,
    size_t count, const mc_error* error, void* user_data);

/** Describe one category page during its completion callback. */
typedef struct mc_category_page {
    /** Entries valid until the callback returns. */
    const mc_category_entry* entries;
    /** Number of entries in this page. */
    size_t count;
    /** Exact number of matching values, including those outside this page. */
    size_t total;
    /** Full-result position of the requested anchor, or SIZE_MAX if absent. */
    size_t anchor_index;
} mc_category_page;

/** The page is null on failure; the page and diagnostic are valid during the callback. */
typedef void(MC_CALL* mc_category_page_completion_fn)(
    mc_result status, const mc_category_page* page, const mc_error* error, void* user_data);

/** Receive the available category field names. Copy names before returning. */
typedef void (MC_CALL *mc_category_fields_completion_fn)(mc_result status, const char* const* fields,
    size_t count, const mc_error* error, void* user_data);

/**
 * List available metadata fields. Entries live through the completion callback.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_list_category_fields_async(mc_context* context, const mc_library* library,
    mc_category_fields_completion_fn completion, void* user_data, mc_request_id* out_request);

enum {
    MC_CATEGORY_QUERY_DEFAULT_LIMIT = 100, /**< Default number of category values per page. */
    MC_CATEGORY_QUERY_MAX_LIMIT = 1000 /**< Maximum category values per page. */
};

/** Search category names for any metadata field and return a bounded page. */
typedef struct mc_category_name_query {
    /** Size of this struct in bytes. */
    uint32_t struct_size;
    /** Nonempty metadata category key; copied during submission. */
    const char* field;
    /** Category name copied during submission. NULL or empty matches all names. */
    const char* name_filter;
    /** Category-name match mode; defaults to substring. */
    mc_track_search_mode name_match_mode;
    /** Optional field-scoped anchor key; copied during submission, including zero. */
    const int64_t* anchor_key;
    /** Zero-based starting position. */
    size_t offset;
    /** Maximum rows; zero selects MC_CATEGORY_QUERY_DEFAULT_LIMIT. */
    size_t limit;
} mc_category_name_query;
#define MC_CATEGORY_NAME_QUERY_DEFAULT                                                                                 \
    { sizeof(mc_category_name_query), NULL, NULL, MC_TRACK_SEARCH_SUBSTRING, NULL, 0,                                 \
        MC_CATEGORY_QUERY_DEFAULT_LIMIT }

/** List distinct category values related to the supplied library filter. */
typedef struct mc_related_categories_query {
    /** Size of this struct in bytes. */
    uint32_t struct_size;
    /**
     * Nonempty category key copied during submission. Custom keys are allowed. Duration groups exact
     * seconds and rating groups exact values from 0 through MC_TRACK_RATING_MAX.
     */
    const char* field;
    /** Track text and category selections; copied during submission. */
    mc_library_filter filter;
    /** Optional field-scoped anchor key; copied during submission, including zero. */
    const int64_t* anchor_key;
    /** Zero-based starting position. */
    size_t offset;
    /** Maximum rows; zero selects MC_CATEGORY_QUERY_DEFAULT_LIMIT. */
    size_t limit;
    /** Substring copied during submission. NULL or empty matches all names. */
    const char* name_filter;
} mc_related_categories_query;
#define MC_RELATED_CATEGORIES_QUERY_DEFAULT                                                                            \
    { sizeof(mc_related_categories_query), NULL, MC_LIBRARY_FILTER_DEFAULT, NULL, 0,                                  \
        MC_CATEGORY_QUERY_DEFAULT_LIMIT, NULL }

/**
 * Pages contain exact total and anchor index; absent anchors use SIZE_MAX. Anchor_key is optional,
 * copied during submission, and may point to zero. Each page is a fresh snapshot and offsets can
 * shift after library changes.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_filter_categories_by_name_async(mc_context* context, const mc_library* library,
    const mc_category_name_query* query, mc_category_page_completion_fn completion, void* user_data,
    mc_request_id* out_request);

/**
 * List distinct values of a category among tracks matching the filter.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_get_related_categories_async(mc_context* context, const mc_library* library,
    const mc_related_categories_query* query, mc_category_page_completion_fn completion, void* user_data,
    mc_request_id* out_request);

/** An album and its cover artwork ID. */
typedef struct mc_album_entry {
    /** ID scoped to the library. */
    int64_t id;
    /** Album name valid until the callback returns. */
    mc_string_view title;
    /** Album artist valid until the callback returns. */
    mc_string_view artist;
    /** Library-scoped cover ID. Zero means no artwork. */
    int64_t thumbnail_id;
} mc_album_entry;

/** Receive matching albums. Copy any entries needed after the callback. */
typedef void (MC_CALL *mc_album_list_completion_fn)(mc_result status, const mc_album_entry* albums,
    size_t count, const mc_error* error, void* user_data);

/** Receive encoded image bytes. Copy them before returning. */
typedef void (MC_CALL *mc_thumbnail_completion_fn)(mc_result status, mc_byte_view image,
    const mc_error* error, void* user_data);

/**
 * List albums and their cover IDs. The library and substring filter are captured at submission.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_list_albums_async(mc_context* context, const mc_library* library,
    const char* filter, mc_album_list_completion_fn completion, void* user_data, mc_request_id* out_request);

/**
 * Read encoded artwork by positive cover ID from the supplied library. Bytes are valid only during
 * completion. Missing artwork returns MC_ERROR_NOT_FOUND.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_read_thumbnail_async(mc_context* context, const mc_library* library,
    int64_t thumbnail_id, mc_thumbnail_completion_fn completion, void* user_data, mc_request_id* out_request);

/**
 * Core owns entries, names, and error; valid only during the callback. Failure yields null entries
 * and zero count.
 */
typedef void (MC_CALL *mc_playlist_list_completion_fn)(
    mc_result result, const mc_playlist_entry *entries, size_t count, const mc_error *error, void *user_data);

/**
 * Local writes report success and publish changes only after commit. On success,
 * playlist_id identifies the playlist. Older servers may return zero for creation.
 * Failure yields zero. Error details are valid only during the callback.
 */
typedef void (MC_CALL *mc_playlist_write_completion_fn)(
    mc_result result, int64_t playlist_id, const mc_error *error, void *user_data);

/**
 * List manual and smart playlists in the library.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_list_playlists_async(
    mc_context *context, const mc_library *library, mc_playlist_list_completion_fn completion,
    void *user_data, mc_request_id *out_request);

/** A Boolean group, explicit match or field comparison in a track predicate query. */
typedef enum mc_predicate_op MC_ENUM_BASE {
    MC_PRED_ALL = 0, /**< Every child matches. Requires at least one child. */
    MC_PRED_ANY = 1, /**< At least one child matches. Requires at least one child. */
    MC_PRED_NOT = 2, /**< Negate the result of exactly one child. */
    MC_PRED_MATCH_ALL = 3, /**< Match every track in scope. */
    MC_PRED_EQ = 4, /**< Equal to the operand. */
    MC_PRED_CONTAINS = 5, /**< Contains the literal text. */
    MC_PRED_STARTS_WITH = 6, /**< Starts with the literal text. */
    MC_PRED_IS_MISSING = 7, /**< No nonempty value, known duration or timestamp. */
    MC_PRED_LT = 8, /**< Less than the number. */
    MC_PRED_LE = 9, /**< Less than or equal to the number. */
    MC_PRED_GT = 10, /**< Greater than the number. */
    MC_PRED_GE = 11, /**< Greater than or equal to the number. */
    MC_PRED_BEFORE = 12, /**< Strictly before the given UTC timestamp. */
    MC_PRED_ON_OR_AFTER = 13, /**< At or after the given UTC timestamp. */
    MC_PRED_IN_LAST_DAYS = 14, /**< Between N days ago and now, inclusive. */
    MC_PRED_OLDER_THAN_DAYS = 15 /**< Strictly before N days ago. */
} mc_predicate_op;
MC_CHECK_ENUM(mc_predicate_op);

/** Which input a field comparison requires. Numeric operands use mc_predicate_node::number. */
typedef enum mc_predicate_operand_kind MC_ENUM_BASE {
    MC_OPERAND_NONE = 0, /**< No input. */
    MC_OPERAND_TEXT = 1, /**< Nonempty UTF-8 text. */
    MC_OPERAND_INTEGER = 2, /**< Whole number. */
    MC_OPERAND_RATING = 3, /**< Stars from zero (unrated) through five. */
    MC_OPERAND_SECONDS = 4, /**< Duration in whole seconds. */
    MC_OPERAND_UTC_SECONDS = 5, /**< Whole seconds since the Unix epoch in UTC. */
    MC_OPERAND_DAYS = 6 /**< Positive count of 86,400-second days relative to evaluation time. */
} mc_predicate_operand_kind;
MC_CHECK_ENUM(mc_predicate_operand_kind);

/** The set of comparisons available to fields of the same type. */
typedef enum mc_predicate_field_type MC_ENUM_BASE {
    MC_PRED_FIELD_TEXT = 0, /**< One or more text values. */
    MC_PRED_FIELD_RATING = 1, /**< Rating, including zero for unrated tracks. */
    MC_PRED_FIELD_COUNT = 2, /**< Nonnegative count, including zero. */
    MC_PRED_FIELD_DURATION = 3, /**< Track length in seconds. */
    MC_PRED_FIELD_TIMESTAMP = 4 /**< Date and time in UTC. */
} mc_predicate_field_type;
MC_CHECK_ENUM(mc_predicate_field_type);

/** A field available when building a query in this library. */
typedef struct mc_predicate_field {
    const char* key; /**< Core-owned UTF-8 key valid during schema completion. */
    mc_predicate_field_type type; /**< Use tests with this type. */
} mc_predicate_field;

/** Choose which sources a playlist can match independently of the browsing scope. */
typedef struct mc_playlist_owner {
    mc_playlist_ownership ownership; /**< Global or source-owned. */
    int32_t source_id; /**< Zero for global. For a source, a nonnegative ID with zero meaning Files. */
} mc_playlist_owner;

/** One comparison supported by a field type, including its required input. */
typedef struct mc_predicate_test {
    mc_predicate_field_type type; /**< Type of field being tested. */
    mc_predicate_op op; /**< Leaf comparison. */
    mc_predicate_operand_kind operand; /**< Required input and unit. */
    int64_t minimum; /**< Inclusive numeric minimum, otherwise zero. */
    int64_t maximum; /**< Inclusive numeric maximum, otherwise zero. */
} mc_predicate_test;

/**
 * Discover fields, valid tests and sort orders before building a query.
 * @lifetime_callback{Schema and all arrays and strings it references}
 */
typedef struct mc_track_predicate_query_schema {
    const mc_predicate_field* fields; /**< Built-ins and visible custom tags. */
    size_t field_count; /**< Number of fields. */
    mc_predicate_field_type custom_tag_type; /**< Also applies to saved tags absent from fields. */
    const mc_predicate_test* tests; /**< Unique pairs of field type and comparison. */
    size_t test_count; /**< Number of pairs. */
    const mc_track_search_order* orders; /**< Supported sort orders, default first. */
    size_t order_count; /**< Number of orders. */
} mc_track_predicate_query_schema;

/**
 * Receive the available choices on the context dispatcher. Schema is NULL on failure.
 * @lifetime_callback{Schema and error}
 */
typedef void (MC_CALL *mc_track_predicate_query_schema_fn)(
    mc_result result, const mc_track_predicate_query_schema* schema, const mc_error* error, void* user_data);

/**
 * One group or test. Zero unused values. Text comparisons match any value, ignoring ASCII case
 * and comparing other UTF-8 characters literally. Comparisons on missing values are false
 * except for MC_PRED_IS_MISSING. Negation applies to that result.
 */
typedef struct mc_predicate_node {
    mc_predicate_op op; /**< Group or comparison. */
    uint32_t child_count; /**< Immediate children only. Zero for leaves. */
    const char* field; /**< UTF-8 built-in key or tag: followed by the exact key. NULL for groups and MATCH_ALL. */
    const char* text; /**< NUL-terminated UTF-8 text operand, otherwise NULL. */
    int64_t number; /**< Numeric operand in the units specified by the test, otherwise zero. */
} mc_predicate_node;

/** A single tree in preorder. Each child and all its descendants precede the next sibling. */
typedef struct mc_track_predicate {
    const mc_predicate_node* nodes; /**< Contiguous array owned by the caller on input and core during readback. */
    size_t node_count; /**< Total records including the required root. */
} mc_track_predicate;

/**
 * Select tracks for search, preview or a saved playlist. The caller keeps the tree and strings
 * alive through submission. Core owns them during definition readback.
 * Oversized or deeply nested queries return MC_ERROR_REQUEST_TOO_LARGE.
 */
typedef struct mc_track_predicate_query {
    uint32_t struct_size; /**< Size in bytes. Initialize with MC_TRACK_PREDICATE_QUERY_DEFAULT. */
    mc_track_predicate predicate; /**< Required tree. Use MC_PRED_MATCH_ALL to select the whole scope. */
    mc_track_search_order order; /**< Order before limiting, defaulting to album order. */
    uint32_t max_tracks; /**< Maximum tracks after sorting, up to INT32_MAX. Zero disables the limit. */
} mc_track_predicate_query;

/** Initial values for mc_track_predicate_query. Supply a predicate before submission. */
#define MC_TRACK_PREDICATE_QUERY_DEFAULT \
    { sizeof(mc_track_predicate_query), { NULL, 0 }, MC_TRACK_SEARCH_ALBUM, 0 }

/**
 * Receive a smart playlist and its positive revision on the context dispatcher.
 * Failure yields NULL entry and query and a zero revision.
 * @lifetime_callback{Entry, query, all referenced data and error}
 */
typedef void (MC_CALL *mc_smart_playlist_definition_fn)(
    mc_result result, const mc_playlist_entry* entry, const mc_track_predicate_query* query,
    uint64_t revision, const mc_error* error, void* user_data);

/**
 * Discover query rules in the browsing scope (NULL owner) or for a proposed playlist owner.
 * Pass NULL for library to use the context selection. Changing that selection cancels the read.
 * Keep user_data alive through completion for every accepted request.
 * @lifetime_call{Owner}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_get_track_predicate_query_schema_async(
    mc_context* context, const mc_library* library, const mc_playlist_owner* owner,
    mc_track_predicate_query_schema_fn completion, void* user_data, mc_request_id* out_request);

/**
 * Open matching tracks without saving. Pass NULL for library to use the context selection.
 * Changing that selection cancels the read. Pass NULL for owner to use the browsing scope,
 * or the same owner used for schema discovery to query independently of the source filter.
 * @lifetime_call{Owner, query and referenced data}
 * @owner_caller{Track list delivered to completion, release with mc_track_list_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_open_track_predicate_query_async(
    mc_context* context, const mc_library* library, const mc_playlist_owner* owner,
    const mc_track_predicate_query* query, mc_track_search_completion_fn completion,
    void* user_data, mc_request_id* out_request);

/**
 * Save the query at revision one. Supply an explicit library.
 * Success returns a positive library-scoped playlist ID.
 * @lifetime_call{Options, query and referenced data}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_create_smart_playlist_async(
    mc_context* context, const mc_library* library, const mc_playlist_create_options* options,
    const mc_track_predicate_query* query, mc_playlist_write_completion_fn completion,
    void* user_data, mc_request_id* out_request);

/**
 * Read the saved rules and revision for editing. Manual playlists return MC_ERROR_UNSUPPORTED.
 * Pass NULL for library to use the context selection. Changing that selection cancels the read.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_read_smart_playlist_definition_async(
    mc_context* context, const mc_library* library, int64_t playlist_id,
    mc_smart_playlist_definition_fn completion, void* user_data, mc_request_id* out_request);

/**
 * Replace the name, ownership, rules, order and limit in one transaction.
 * Supply an explicit library and the revision from definition readback.
 * Renaming also advances this revision.
 * MC_ERROR_STALE_SNAPSHOT leaves the newer playlist intact.
 * @lifetime_call{Options, query and referenced data}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_update_smart_playlist_async(
    mc_context* context, const mc_library* library, int64_t playlist_id, uint64_t expected_revision,
    const mc_playlist_create_options* options, const mc_track_predicate_query* query,
    mc_playlist_write_completion_fn completion, void* user_data, mc_request_id* out_request);

/**
 * Create with explicit ownership. Source-owned playlists reject missing or mismatched tracks
 * atomically. IDs and options are copied before return.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_create_playlist_async(mc_context* context, const mc_library* library,
    const mc_playlist_create_options* options, const int64_t* track_ids, size_t track_count,
    mc_playlist_write_completion_fn completion, void* user_data, mc_request_id* out_request);

/**
 * Pass zero to create a named playlist, or a positive playlist ID to replace its tracks. Track IDs
 * are copied in order, including duplicates.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_save_playlist_async(
    mc_context *context, const mc_library *library, int64_t playlist_id, const char* name,
    const int64_t *track_ids, size_t track_count, mc_playlist_write_completion_fn completion,
    void *user_data, mc_request_id *out_request);

/**
 * Rename a playlist in the supplied library. A missing playlist completes with MC_ERROR_NOT_FOUND.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_rename_playlist_async(
    mc_context *context, const mc_library *library, int64_t playlist_id, const char* name,
    mc_playlist_write_completion_fn completion, void *user_data, mc_request_id *out_request);

/**
 * Delete the saved playlist with this ID. A missing playlist completes with
 * MC_ERROR_NOT_FOUND and produces no change event.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_delete_playlist_async(
    mc_context *context, const mc_library *library, int64_t playlist_id,
    mc_playlist_write_completion_fn completion, void *user_data, mc_request_id *out_request);

/**
 * Append track IDs in order to a saved playlist. IDs must belong to the supplied library.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_append_playlist_async(
    mc_context *context, const mc_library *library, int64_t playlist_id,
    const int64_t *track_ids, size_t track_count, mc_playlist_write_completion_fn completion,
    void *user_data, mc_request_id *out_request);

/**
 * Save the selected tracks in order. A zero playlist ID creates a playlist with the supplied name.
 * A positive ID replaces its tracks. An empty selection clears it. The tracks must belong to the
 * supplied library or the call returns MC_ERROR_NOT_FOUND.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_save_playlist_from_tracks_async(
    mc_context* context, const mc_library* library, int64_t playlist_id, const char* name,
    const mc_track_list* tracks, mc_playlist_write_completion_fn completion,
    void* user_data, mc_request_id* out_request);

/**
 * Append the selected tracks in order, preserving duplicates. The tracks must belong to the
 * supplied library or the call returns MC_ERROR_NOT_FOUND.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_append_tracks_to_playlist_async(
    mc_context* context, const mc_library* library, int64_t playlist_id,
    const mc_track_list* tracks, mc_playlist_write_completion_fn completion,
    void* user_data, mc_request_id* out_request);

/**
 * Move disjoint zero-based rows to a gap in the original visible playlist. Destination ranges from
 * zero through the original row count. Moved entries retain their original relative order. Rows
 * are copied before return. Concurrent edits can change what positions refer to; reread after an
 * unknown outcome.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_move_playlist_rows_async(
    mc_context *context, const mc_library *library, int64_t playlist_id,
    const size_t *rows, size_t row_count, size_t destination,
    mc_playlist_write_completion_fn completion, void *user_data, mc_request_id *out_request);

/**
 * Remove distinct zero-based visible playlist rows atomically. Rows are copied before return.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_remove_playlist_rows_async(
    mc_context *context, const mc_library *library, int64_t playlist_id,
    const size_t *rows, size_t row_count,
    mc_playlist_write_completion_fn completion, void *user_data, mc_request_id *out_request);

/**
 * Return the number of positions in the list, including repeated tracks.
 * @thread_any
 */
MC_API size_t MC_CALL mc_track_list_get_count(const mc_track_list *tracks);

/**
 * Zero for an invalid index or a queue occurrence without an accessible library.
 * @thread_any
 */
MC_API int64_t MC_CALL mc_track_list_get_id(const mc_track_list *tracks, size_t track_index);

/**
 * Copy a nonempty selection of positions, retaining each row's library and preserving order and duplicates.
 * The result has no playlist entry IDs or album grouping. No library I/O is performed.
 * @param source List containing the selected positions.
 * @param indices Keep the array of zero-based positions valid until this call returns.
 * @param count Number of positions.
 * @param out_tracks Empty output slot. Left unchanged on failure.
 * @retval MC_ERROR_INVALID_ARGUMENT Invalid pointers, occupied output slot, zero count or overflowing count.
 * @retval MC_ERROR_NOT_FOUND A position is out of bounds, unresolved or display-only.
 * @owner_caller{Track list, release with mc_track_list_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_track_list_copy_rows(
    const mc_track_list *source, const size_t *indices, size_t count, mc_track_list **out_tracks);

/**
 * Stable ID of this entry when the tracks came from opening a manual playlist. Zero for smart
 * playlists, other results, an invalid index, or a remote server that does not provide entry IDs.
 * Replacing a manual playlist removes its existing entries and creates new IDs.
 * @thread_any
 */
MC_API int64_t MC_CALL mc_track_list_get_playlist_track_id(const mc_track_list *tracks, size_t track_index);

/**
 * True when a grouped sort starts a new album at this track position.
 * @thread_any
 */
MC_API bool MC_CALL mc_track_list_starts_album(const mc_track_list *tracks, size_t track_index);

/**
 * Total seconds for the album group starting at this index. Other positions return zero.
 * @thread_any
 */
MC_API uint64_t MC_CALL mc_track_list_get_album_duration(const mc_track_list *tracks, size_t track_index);

/**
 * Read current metadata. Removed tracks retain their IDs and have no values. A missing field and an empty string
 * remain distinguishable in the result. The submitted request
 * retains the result data after the caller releases the handle.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_track_list_read_async(
    mc_context *context, const mc_track_list *tracks, const mc_track_range *range,
    mc_track_query_completion_fn completion, void *user_data, mc_request_id *out_request);

/**
 * Return last-read metadata for a list entry without disk or network I/O. The bounded cache is
 * shared by results from the same library handle. Entries may be stale or evicted. Use
 * mc_track_list_read_async() to refresh values. Pass zero fields to request the title. At most MC_TRACK_QUERY_MAX_FIELDS fields are accepted. A hit transfers an
 * owned single-track page into an empty output slot. A missing track or field returns
 * MC_ERROR_NOT_FOUND. Cached values remain available after disconnecting from the originating
 * library. Thread-safe; not suitable for audio callbacks.
 * @owner_caller{Track page, release with mc_track_page_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_track_list_get_cached_track(
    const mc_track_list *tracks, size_t track_index, const char *const *fields,
    size_t field_count, mc_track_page **out_page);

/**
 * Release the track list and clear the handle.
 * @thread_any
 */
MC_API void MC_CALL mc_track_list_destroy(mc_track_list **tracks);

/**
 * Create an owned identity for a list entry. The output slot must be empty. Display-only queue
 * rows have no identity and return MC_ERROR_NOT_FOUND.
 * @owner_caller{Track reference, release with mc_track_ref_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_track_list_get_ref(
    const mc_track_list *tracks, size_t track_index, mc_track_ref **out_track);

/**
 * The ID is scoped to the originating library. Null returns zero.
 * @thread_any
 */
MC_API int64_t MC_CALL mc_track_ref_get_id(const mc_track_ref *track);

/**
 * Return an owned handle to the track's originating library in an empty output slot.
 * The handle remains usable when the session reconnects to the same database.
 * @owner_caller{Library handle, release with mc_library_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_track_ref_get_library(const mc_track_ref* track, mc_library** out_library);

/**
 * Release the track reference and clear the handle.
 * @thread_any
 */
MC_API void MC_CALL mc_track_ref_destroy(mc_track_ref **track);

/**
 * Resolve against the originating library. Missing tracks return MC_ERROR_NOT_FOUND. Local reads
 * also treat hidden tracks as missing. Remote reads return the requested fields. The accepted
 * request copies the identity and all requested fields.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_track_ref_read_async(mc_context *context, const mc_track_ref *track,
    const char *const *fields, size_t field_count, mc_track_query_completion_fn completion,
    void *user_data, mc_request_id *out_request);

/**
 * Callers own query input storage and may release it on return. Local libraries read musik.db in
 * their locator directory.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_query_tracks_async(
    mc_context *context, const mc_library *library, const mc_track_query *query, mc_track_query_completion_fn completion,
    void *user_data, mc_request_id *out_request);

/**
 * Return the number of tracks on this page.
 * @thread_any
 */
MC_API size_t MC_CALL mc_track_page_get_count(const mc_track_page *page);

/**
 * Read the total number of matching rows or the size of the originating result.
 * @thread_any
 */
MC_API size_t MC_CALL mc_track_page_get_total(const mc_track_page* page);

/**
 * The requested ID is preserved for a removed track. Zero indicates an invalid index, an unresolved
 * queue row or display-only metadata from a server queue. IDs belong to each row's originating library.
 * @thread_any
 */
MC_API int64_t MC_CALL mc_track_page_get_id(const mc_track_page *page, size_t track_index);

/**
 * Returns a view into page-owned storage, valid until page destruction. Null data means missing.
 * @thread_any
 */
MC_API mc_string_view MC_CALL mc_track_page_get_string(const mc_track_page *page, size_t track_index, size_t field);

/**
 * Counts fields in the original request order. Null pages return zero.
 * @thread_any
 */
MC_API size_t MC_CALL mc_track_page_get_field_count(const mc_track_page *page);

/**
 * Returns a page-owned field name, valid until page destruction. Invalid indices return a null
 * view.
 * @thread_any
 */
MC_API mc_string_view MC_CALL mc_track_page_get_field_name(const mc_track_page *page, size_t field);

/**
 * Returns zero for missing values and invalid indices.
 * @thread_any
 */
MC_API size_t MC_CALL mc_track_page_get_value_count(const mc_track_page *page, size_t track_index, size_t field);

/**
 * Returns a page-owned value, valid until page destruction. Invalid indices return a null view.
 * @thread_any
 */
MC_API mc_string_view MC_CALL mc_track_page_get_string_at(
    const mc_track_page *page, size_t track_index, size_t field, size_t value);

/**
 * Copy this track's stored gain and peaks. Initialize out_gain with MC_REPLAY_GAIN_VALUES_DEFAULT.
 * Returns MC_ERROR_NOT_FOUND for a missing track or absent values. Only writes output on success.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_track_page_get_replay_gain(const mc_track_page* page, size_t track_index,
    mc_replay_gain_values* out_gain);

/**
 * Consumes the page and clears the slot. Null is accepted.
 * @thread_any
 */
MC_API void MC_CALL mc_track_page_destroy(mc_track_page **page);

#ifdef __cplusplus
}
#endif

/** @} */

#endif
