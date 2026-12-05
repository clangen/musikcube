#ifndef MUSIKCORE_LIBRARY_H
#define MUSIKCORE_LIBRARY_H

#include <musikcore/context.h>
#include <musikcore/replay_gain.h>
#include <stdbool.h>
#include <musikcore/subscriptions.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mc_track_page mc_track_page;
typedef struct mc_track_list mc_track_list;
typedef struct mc_track_ref mc_track_ref;
typedef struct mc_remote_session mc_remote_session;

enum {
    MC_REMOTE_DEFAULT_WEBSOCKET_PORT = 7905,
    MC_REMOTE_DEFAULT_HTTP_PORT = 7906
};

typedef void (MC_CALL *mc_library_completion_fn)(mc_result status, const mc_error* error, void* user_data);
enum { MC_TRACK_RATING_MAX = 5 };

/* Required handles/options/callbacks/output slots are non-null; user_data may be null.
   Library requests that take a context accept a null library to use its selection.
   They capture that identity at submission and return MC_ERROR_NOT_FOUND if empty.
   A pointer with a count may be null only when count is zero.
   New handle output slots must be initialized to null. Occupied slots are rejected
   without modification. Destroy accepts null slots and clears owned handles.
   Track IDs are positive and library-scoped; zero is the invalid/missing track ID.
   Text inputs must describe readable UTF-8 without embedded NUL. Byte lengths
   above PTRDIFF_MAX are rejected before reading storage. No UTF-8 normalization
   is performed. The caller is responsible for encoding validity.
   Accessors on null handles return zero, false, or a null view as appropriate.
   Views do not own storage and are valid until their parent is destroyed.
   Copy their bytes if they must outlive that parent.
   Async callbacks use status, payload, callback-scoped error, user_data order.
   Error details may be null on allocation failure; status is authoritative.
   Error is null on success and otherwise valid only during the callback. */

enum { MC_LIBRARY_SCOPE_MAX_SOURCES = 256 };

/* restrict browsing to any of the selected library sources. */
typedef struct mc_library_source_filter {
    /* supplied bytes; all fields must be present. */
    uint32_t struct_size;
    /* nonnegative library IDs, copied on update; zero identifies Files. */
    const int32_t* ids;
    /* at most MC_LIBRARY_SCOPE_MAX_SOURCES; zero matches no sources.
       ids may be NULL only when count is zero. duplicates are normalized. */
    size_t count;
} mc_library_source_filter;

#define MC_LIBRARY_SOURCE_FILTER_DEFAULT { sizeof(mc_library_source_filter), NULL, 0 }

/* replacement browsing selection; every non-NULL filter is applied. */
typedef struct mc_library_scope {
    /* supplied bytes; absent trailing fields default to NULL. larger structs
       are rejected so future filters cannot be silently ignored. */
    uint32_t struct_size;
    /* optional source restriction, copied on update. NULL means all sources,
       including newly added sources. a present empty filter matches nothing. */
    const mc_library_source_filter* sources;
} mc_library_scope;

#define MC_LIBRARY_SCOPE_DEFAULT { sizeof(mc_library_scope), NULL }

typedef struct mc_library_scope_snapshot mc_library_scope_snapshot;

/* notification for the subscribed instance, borrowed during the callback. */
typedef struct mc_library_scope_change {
    /* originating library alias; valid only during delivery. */
    const mc_library* library;
} mc_library_scope_change;

/* replace or clear the instance selection. aliases share updates. effective
   changes cancel pending browsing requests without waiting for backend replies.
   completion admission is ordered with scope replacement: a completion admitted
   first may finish its callback after the update; otherwise it is cancelled.
   delivered results retain their membership. observers run on the updating thread outside internal locks.
   unchanged or rejected selections publish nothing. */
MC_API mc_result MC_CALL mc_library_set_scope(mc_library* library, const mc_library_scope* scope);

MC_API mc_result MC_CALL mc_library_clear_scope(mc_library* library);

/* capture a caller-owned selection in an empty output slot. */
MC_API mc_result MC_CALL mc_library_get_scope(const mc_library* library, mc_library_scope_snapshot** out_scope);

/* return a snapshot-owned view, valid until snapshot destruction; NULL for NULL. */
MC_API const mc_library_scope* MC_CALL mc_library_scope_read(const mc_library_scope_snapshot* scope);

MC_API void MC_CALL mc_library_scope_destroy(mc_library_scope_snapshot** scope);

/* subscribe before capturing the initial selection to avoid missing changes.
   callback receives mc_library_scope_change. use mc_subscription_destroy() to
   unsubscribe; the existing subscription delivery/lifetime rules apply.
   concurrent updates may deliver concurrently; requery the current selection.
   subscriptions belong to the library instance, independently of a context;
   context shutdown does not destroy library-owned subscriptions. */
MC_API mc_result MC_CALL mc_library_subscribe_scope(const mc_library* library, mc_event_fn callback,
    void* user_data, mc_subscription** out_subscription);

/* a library source available for selection, including sources with no tracks. */
typedef struct mc_library_source {
    /* library-scoped nonnegative ID; zero identifies ordinary files. */
    int32_t id;
    /* UTF-8 display label borrowed until the callback returns. */
    mc_string_view label;
} mc_library_source;

typedef void (MC_CALL *mc_library_sources_completion_fn)(mc_result status,
    const mc_library_source* sources, size_t count, const mc_error* error, void* user_data);

/* enumerate the complete library independently of its active scope. entries and
   labels are callback-borrowed; failure supplies NULL entries and zero count. */
MC_API mc_result MC_CALL mc_library_list_sources_async(mc_context* context, const mc_library* library,
    mc_library_sources_completion_fn completion, void* user_data, mc_request_id* out_request);

typedef struct mc_library_options {
    /* size of this struct in bytes. */
    uint32_t struct_size;
    /* A value from mc_library_kind. */
    uint32_t kind;
    /* UTF-8 local database directory or remote endpoint. Copied at creation. */
    mc_string_view locator;
} mc_library_options;

#define MC_LIBRARY_OPTIONS_DEFAULT { sizeof(mc_library_options), MC_LIBRARY_LOCAL, { NULL, 0 } }

/* Create a library instance. The output slot must be empty.
   Creating a remote handle by endpoint does not open a connection. Remote reads require a core-bound
   session. */
MC_API mc_result MC_CALL mc_library_create(const mc_library_options *options, mc_library **out_library);
/* Release the handle. Accepted requests and derived identities retain their library. */
MC_API void MC_CALL mc_library_destroy(mc_library **library);

/* Set a track's rating from zero through five in its originating library.
   Zero clears the rating. Completion runs on the context dispatcher. */
MC_API mc_result MC_CALL mc_track_set_rating_async(mc_context* context, const mc_track_ref* track, uint32_t rating,
    mc_library_completion_fn completion, void* user_data, mc_request_id* out_request);

typedef uint32_t mc_remote_state;
enum {
    MC_REMOTE_DISCONNECTED = 0,
    MC_REMOTE_CONNECTING = 1,
    MC_REMOTE_CONNECTED = 2,
    MC_REMOTE_AUTHENTICATION_FAILED = 3,
    /* connection rejected because server major/minor differs from this client. */
    MC_REMOTE_INCOMPATIBLE_VERSION = 4
};

typedef struct mc_remote_options {
    /* Size of this struct in bytes. */
    uint32_t struct_size;
    /* UTF-8 hostname or address. Copied. */
    mc_string_view host;
    /* UTF-8 server password. Copied. Empty means no password. */
    mc_string_view password;
    /* WebSocket port. Zero selects the default. */
    uint16_t websocket_port;
    /* Audio HTTP port. Zero selects the default. */
    uint16_t http_port;
    /* Enable TLS for the WebSocket connection. Defaults to false. */
    bool websocket_tls;
    /* Enable TLS for audio requests. Defaults to false. */
    bool http_tls;
    /* Allow HTTPS audio and artwork from an untrusted or expired certificate.
       Hostname verification remains enabled. Defaults to zero. */
    uint32_t http_tls_allow_untrusted_certificate;
    /* Maximum pending typed queries per connection. Zero selects the default of 64. */
    uint64_t max_pending_queries;
} mc_remote_options;

#define MC_REMOTE_OPTIONS_DEFAULT { sizeof(mc_remote_options), { NULL, 0 }, { NULL, 0 }, 0, 0, false, false, 0, 0 }

typedef void (MC_CALL *mc_remote_connect_fn)(mc_result status, mc_remote_state state,
    const mc_error *error, void *user_data);
typedef void (MC_CALL *mc_remote_state_fn)(void* user_data, mc_remote_state state);

/* Own a remote connection independently of app settings. Use session operations on one
   host thread. The ABI-only build returns MC_ERROR_UNSUPPORTED. */
MC_API mc_result MC_CALL mc_remote_session_create(const mc_remote_options *options, mc_remote_session **out_session);
/* Disconnect and release the session. Existing library handles retain their original generation. */
MC_API void MC_CALL mc_remote_session_destroy(mc_remote_session **session);
/* Report the latest connection state. */
MC_API mc_remote_state MC_CALL mc_remote_session_state(const mc_remote_session *session);
/* observe a session even when it is not the selected library. register/remove
on the context dispatcher thread (registration binds an unbound context).
the initial state and later changes arrive on
dispatch and may be coalesced to the latest state. null removes the observer.
replacement, session destruction, and context shutdown discard queued delivery.
callbacks may remove themselves. keep user_data alive until removal/shutdown. */
MC_API mc_result MC_CALL mc_remote_session_set_callback(mc_context* context, mc_remote_session* session,
    mc_remote_state_fn callback, void* user_data);
/* complete on context dispatch when the connection succeeds or fails. a server
major/minor mismatch returns MC_ERROR_UNSUPPORTED, MC_REMOTE_INCOMPATIBLE_VERSION,
and callback-scoped details naming the server and required versions. cancelling
only delivery does not disconnect the session. one connection attempt may be active. */
MC_API mc_result MC_CALL mc_remote_session_connect_async(mc_context *context, mc_remote_session *session,
    mc_remote_connect_fn completion, void *user_data, mc_request_id *out_request);
/* Disconnect and invalidate previously opened library handles for future requests. */
MC_API mc_result MC_CALL mc_remote_session_disconnect(mc_remote_session *session);
/* Open the currently connected library. Use the same library APIs as for a local library. */
MC_API mc_result MC_CALL mc_remote_session_open_library(const mc_remote_session *session, mc_library **out_library);

typedef uint32_t mc_track_search_mode;
enum {
    MC_TRACK_SEARCH_SUBSTRING = 0,
    MC_TRACK_SEARCH_REGEX = 1
};

typedef uint32_t mc_track_search_order;
enum {
    MC_TRACK_SEARCH_ALBUM = 0,
    MC_TRACK_SEARCH_TITLE = 1,
    MC_TRACK_SEARCH_ARTIST = 2,
    MC_TRACK_SEARCH_DATE_ADDED_ASC = 3,
    MC_TRACK_SEARCH_DATE_ADDED_DESC = 4,
    MC_TRACK_SEARCH_DATE_UPDATED_ASC = 5,
    MC_TRACK_SEARCH_DATE_UPDATED_DESC = 6,
    MC_TRACK_SEARCH_LAST_PLAYED_ASC = 7,
    MC_TRACK_SEARCH_LAST_PLAYED_DESC = 8,
    MC_TRACK_SEARCH_RATING_ASC = 9,
    MC_TRACK_SEARCH_RATING_DESC = 10,
    MC_TRACK_SEARCH_PLAY_COUNT_ASC = 11,
    MC_TRACK_SEARCH_PLAY_COUNT_DESC = 12,
    MC_TRACK_SEARCH_GENRE = 13,
    MC_TRACK_SEARCH_DURATION = 14
};

/* select a category value returned by a page to constrain subsequent queries. */
typedef struct mc_category_selection {
    /* category field that produced the key; copied during submission. */
    mc_string_view field;
    /* opaque field-scoped key from the result; zero is valid. */
    int64_t key;
} mc_category_selection;

enum { MC_LIBRARY_FILTER_MAX_SELECTIONS = 65536, MC_LIBRARY_FILTER_MAX_FIELDS = 64 };

/* select tracks for a track query or related-category query. */
typedef struct mc_library_filter {
    /* optional title, artist, album, or genre text; copied during submission. */
    mc_string_view track_filter;
    /* match mode for track_filter; defaults to substring. */
    mc_track_search_mode track_match_mode;
    /* selections for one field are alternatives; different fields intersect.
       duplicate field/key pairs are ignored. copied during submission. */
    const mc_category_selection* selections;
    /* number of selections; zero omits category constraints. bounded by
       MC_LIBRARY_FILTER_MAX_SELECTIONS and MC_LIBRARY_FILTER_MAX_FIELDS. */
    size_t selection_count;
} mc_library_filter;

#define MC_LIBRARY_FILTER_DEFAULT { { NULL, 0 }, MC_TRACK_SEARCH_SUBSTRING, NULL, 0 }

/* open a stable track result with a shared filter and ordering. */
typedef struct mc_track_search {
    /* Size of this struct in bytes. */
    uint32_t struct_size;
    /* track text and category constraints; copied during submission. */
    mc_library_filter filter;
    /* ordering does not filter tracks; defaults to album. missing values sort
       first ascending and last descending, with track ID as a tie-breaker. */
    uint32_t order;
} mc_track_search;

#define MC_TRACK_SEARCH_DEFAULT { sizeof(mc_track_search), MC_LIBRARY_FILTER_DEFAULT, MC_TRACK_SEARCH_ALBUM }

typedef struct mc_track_range {
    /* Size of this struct in bytes. */
    uint32_t struct_size;
    /* First track position in the stable result. */
    size_t offset;
    /* Maximum tracks to read. Zero uses the context default. */
    size_t limit;
    /* Requested keys in field order. Copied during submission. */
    const mc_string_view *fields;
    /* Number of keys. Zero requests the title. */
    size_t field_count;
} mc_track_range;

#define MC_TRACK_RANGE_DEFAULT { sizeof(mc_track_range), 0, 0, NULL, 0 }

/* Success transfers the result handle. Errors are valid only during the callback. */
typedef void (MC_CALL *mc_track_search_completion_fn)(
    mc_result result, mc_track_list *tracks, const mc_error *error, void *user_data);

/* Built-in metadata keys. Queries also accept keys from the library tag tables. */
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

/* Category key for browsing saved playlists. */
#define MC_LIBRARY_CATEGORY_PLAYLISTS "playlists"

/* request one projected track page and its full matching count. */
typedef struct mc_track_query {
    /* Size of this struct in bytes. */
    uint32_t struct_size;
    /* Track text and category constraints. */
    mc_library_filter filter;
    /* Requested UTF-8 metadata keys in result order. Copied during submission. */
    const mc_string_view *fields;
    /* Number of keys, up to the context's field limit. Zero selects title. */
    size_t field_count;
    /* Number of matching rows to skip. */
    size_t offset;
    /* Maximum rows, up to the context's row limit. Zero selects its default. */
    size_t limit;
    /* Reserved. Must be zero. */
    uint32_t flags;
} mc_track_query;

#define MC_TRACK_QUERY_DEFAULT { sizeof(mc_track_query), MC_LIBRARY_FILTER_DEFAULT, NULL, 0, 0, 0, 0 }

/* Success transfers the page to the callback. Release it with mc_track_page_destroy.
   Core owns error details and message bytes; they are valid until the callback returns. */
typedef void (MC_CALL *mc_track_query_completion_fn)(
    mc_result result, mc_track_page *page, const mc_error *error, void *user_data);

/* Open a search. Membership, sort order and album boundaries stay fixed. */
MC_API mc_result MC_CALL mc_library_open_track_search_async(
    mc_context *context, const mc_library *library, const mc_track_search *search, mc_track_search_completion_fn completion,
    void *user_data, mc_request_id *out_request);

/* Read the saved playlist in queue order, preserving duplicates. Uses the track-list completion contract.
   Returns MC_ERROR_UNSUPPORTED when the library has no playlist backend. */
MC_API mc_result MC_CALL mc_library_open_playlist_async(
    mc_context *context, const mc_library *library, int64_t playlist_id,
    mc_track_search_completion_fn completion, void *user_data, mc_request_id *out_request);

/* Open a Browse category, including categories defined by metadata keys.
   id is a signed backend library ID; zero can identify an uncategorized group. */
MC_API mc_result MC_CALL mc_library_open_category_async(
    mc_context *context, const mc_library *library, mc_string_view category, int64_t id,
    mc_track_search_order order, mc_track_search_completion_fn completion, void *user_data, mc_request_id *out_request);
/* Open the ordered tracks below a directory using the library's directory query. */
MC_API mc_result MC_CALL mc_library_open_directory_async(
    mc_context *context, const mc_library *library, mc_string_view directory,
    mc_track_search_completion_fn completion, void *user_data, mc_request_id *out_request);
/* Copy library-scoped IDs into a result. The caller owns the returned result. */
MC_API mc_result MC_CALL mc_library_make_track_list(
    const mc_library *library, const int64_t *ids, size_t count, mc_track_list **out_result);

enum { MC_PLAYLIST_GLOBAL = 0, MC_PLAYLIST_SOURCE = 1 };

/* explicit ownership for creating a playlist; existing entries are never filtered. */
typedef struct mc_playlist_create_options {
    /* supplied bytes; trailing absent fields use zero defaults. */
    uint32_t struct_size;
    /* UTF-8 name, copied on submission. */
    mc_string_view name;
    /* MC_PLAYLIST_GLOBAL by default, or MC_PLAYLIST_SOURCE. */
    uint32_t ownership;
    /* nonnegative library source ID when ownership is SOURCE; zero means Files. */
    int32_t source_id;
} mc_playlist_create_options;

#define MC_PLAYLIST_CREATE_OPTIONS_DEFAULT { sizeof(mc_playlist_create_options), { NULL, 0 }, MC_PLAYLIST_GLOBAL, 0 }

typedef struct mc_playlist_entry {
    /* ID scoped to the library used for the request. */
    int64_t id;
    /* UTF-8 name owned by core, valid only during the completion callback. */
    mc_string_view name;
    /* GLOBAL or SOURCE ownership; source zero is distinct from global. */
    uint32_t ownership;
    /* owning library source ID when ownership is SOURCE; otherwise zero. */
    int32_t source_id;
} mc_playlist_entry;

typedef uint32_t mc_playlist_event;
enum {
    MC_PLAYLIST_CONTENTS_CHANGED,
    MC_PLAYLIST_CREATED,
    MC_PLAYLIST_RENAMED,
    MC_PLAYLIST_DELETED
};

typedef void (MC_CALL *mc_playlist_changed_fn)(void* user_data, mc_playlist_event event, int64_t playlist_id);

/* Observe local playlist changes while the managed local library is selected.
   Register on the dispatcher thread. Dispatch delivers changes in order.
   Pass NULL to unsubscribe and discard queued changes. */
MC_API mc_result MC_CALL mc_context_set_playlist_changed_callback(
    mc_context* context, mc_playlist_changed_fn callback, void* user_data);

/* one named category value, valid during a category callback. */
typedef struct mc_category_entry {
    /* opaque key scoped to this library and category field; zero is valid. */
    int64_t key;
    /* UTF-8 category name, valid only during the completion callback. */
    mc_string_view value;
} mc_category_entry;

/* Entries are borrowed for the duration of the callback. */
typedef void (MC_CALL *mc_category_list_completion_fn)(mc_result status, const mc_category_entry* entries,
    size_t count, const mc_error* error, void* user_data);

/* describe one category page during its completion callback. */
typedef struct mc_category_page {
    /* entries borrowed until the callback returns. */
    const mc_category_entry* entries;
    /* number of entries in this page. */
    size_t count;
    /* exact number of matching values, including those outside this page. */
    size_t total;
    /* full-result position of the requested anchor, or SIZE_MAX if absent. */
    size_t anchor_index;
} mc_category_page;
/* the page is null on failure; the page and diagnostic are callback-borrowed. */
typedef void(MC_CALL* mc_category_page_completion_fn)(
    mc_result status, const mc_category_page* page, const mc_error* error, void* user_data);

typedef void (MC_CALL *mc_category_fields_completion_fn)(mc_result status, const mc_string_view* fields,
    size_t count, const mc_error* error, void* user_data);
/* List available metadata fields. Entries live through the completion callback. */
MC_API mc_result MC_CALL mc_library_list_category_fields_async(mc_context* context, const mc_library* library,
    mc_category_fields_completion_fn completion, void* user_data, mc_request_id* out_request);

enum { MC_CATEGORY_QUERY_DEFAULT_LIMIT = 100, MC_CATEGORY_QUERY_MAX_LIMIT = 1000 };

/* search category names for any metadata field and return a bounded page. */
typedef struct mc_category_name_query {
    /* size of this struct in bytes. */
    uint32_t struct_size;
    /* metadata category key; copied during submission. */
    mc_string_view field;
    /* optional category-name text; copied during submission. */
    mc_string_view name_filter;
    /* category-name match mode; defaults to substring. */
    mc_track_search_mode name_match_mode;
    /* optional field-scoped anchor key; copied during submission, including zero. */
    const int64_t* anchor_key;
    /* zero-based starting position. */
    size_t offset;
    /* maximum rows; zero selects MC_CATEGORY_QUERY_DEFAULT_LIMIT. */
    size_t limit;
} mc_category_name_query;
#define MC_CATEGORY_NAME_QUERY_DEFAULT                                                                                 \
    { sizeof(mc_category_name_query), { NULL, 0 }, { NULL, 0 }, MC_TRACK_SEARCH_SUBSTRING, NULL, 0,                    \
        MC_CATEGORY_QUERY_DEFAULT_LIMIT }

/* list distinct category values related to the supplied library filter. */
typedef struct mc_related_categories_query {
    /* size of this struct in bytes. */
    uint32_t struct_size;
    /* category key, including custom metadata; duration groups exact seconds
       and rating groups exact values from 0 through MC_TRACK_RATING_MAX. */
    mc_string_view field;
    /* track text and category selections; copied during submission. */
    mc_library_filter filter;
    /* optional field-scoped anchor key; copied during submission, including zero. */
    const int64_t* anchor_key;
    /* zero-based starting position. */
    size_t offset;
    /* maximum rows; zero selects MC_CATEGORY_QUERY_DEFAULT_LIMIT. */
    size_t limit;
    /* Optional substring to match category names. */
    mc_string_view name_filter;
} mc_related_categories_query;
#define MC_RELATED_CATEGORIES_QUERY_DEFAULT                                                                            \
    { sizeof(mc_related_categories_query), { NULL, 0 }, MC_LIBRARY_FILTER_DEFAULT, NULL, 0,                            \
        MC_CATEGORY_QUERY_DEFAULT_LIMIT, { NULL, 0 } }

/* Pages contain exact total and anchor index; absent anchors use SIZE_MAX.
   anchor_key is optional, copied during submission, and may point to zero.
   Each page is a fresh snapshot and offsets can shift after library changes. */
MC_API mc_result MC_CALL mc_library_filter_categories_by_name_async(mc_context* context, const mc_library* library,
    const mc_category_name_query* query, mc_category_page_completion_fn completion, void* user_data,
    mc_request_id* out_request);
MC_API mc_result MC_CALL mc_library_get_related_categories_async(mc_context* context, const mc_library* library,
    const mc_related_categories_query* query, mc_category_page_completion_fn completion, void* user_data,
    mc_request_id* out_request);

typedef struct mc_album_entry {
    /* ID scoped to the library. */
    int64_t id;
    /* Album name borrowed until the callback returns. */
    mc_string_view title;
    /* Album artist borrowed until the callback returns. */
    mc_string_view artist;
    /* Library-scoped cover ID. Zero means no artwork. */
    int64_t thumbnail_id;
} mc_album_entry;

typedef void (MC_CALL *mc_album_list_completion_fn)(mc_result status, const mc_album_entry* albums,
    size_t count, const mc_error* error, void* user_data);
typedef void (MC_CALL *mc_thumbnail_completion_fn)(mc_result status, mc_byte_view image,
    const mc_error* error, void* user_data);

/* List albums and their cover IDs. The library and substring filter are captured at submission. */
MC_API mc_result MC_CALL mc_library_list_albums_async(mc_context* context, const mc_library* library,
    mc_string_view filter, mc_album_list_completion_fn completion, void* user_data, mc_request_id* out_request);
/* Read encoded artwork by positive cover ID from the supplied library. Bytes
   are valid only during completion. Missing artwork returns MC_ERROR_NOT_FOUND. */
MC_API mc_result MC_CALL mc_library_read_thumbnail_async(mc_context* context, const mc_library* library,
    int64_t thumbnail_id, mc_thumbnail_completion_fn completion, void* user_data, mc_request_id* out_request);

/* Core owns entries, names, and error; valid only during the callback. Failure yields null
   entries and zero count. */
typedef void (MC_CALL *mc_playlist_list_completion_fn)(
    mc_result result, const mc_playlist_entry *entries, size_t count, const mc_error *error, void *user_data);
/* On success, playlist_id identifies the playlist. Older servers may return zero for creation.
   Failure yields zero. Error details are valid only during the callback. */
typedef void (MC_CALL *mc_playlist_write_completion_fn)(
    mc_result result, int64_t playlist_id, const mc_error *error, void *user_data);

MC_API mc_result MC_CALL mc_library_list_playlists_async(
    mc_context *context, const mc_library *library, mc_playlist_list_completion_fn completion,
    void *user_data, mc_request_id *out_request);
/* Playlist mutations require an explicit library handle. If a remote write
   returns MC_ERROR_OUTCOME_UNKNOWN, reread the playlist before retrying. */
/* Zero playlist_id creates a playlist using name. A positive ID overwrites its tracks.
   IDs belong to library. Core copies their order, including duplicates, before returning. */
/* create with explicit ownership. source-owned playlists reject missing or
   mismatched tracks atomically. IDs and options are copied before return. */
MC_API mc_result MC_CALL mc_library_create_playlist_async(mc_context* context, const mc_library* library,
    const mc_playlist_create_options* options, const int64_t* track_ids, size_t track_count,
    mc_playlist_write_completion_fn completion, void* user_data, mc_request_id* out_request);

MC_API mc_result MC_CALL mc_library_save_playlist_async(
    mc_context *context, const mc_library *library, int64_t playlist_id, mc_string_view name,
    const int64_t *track_ids, size_t track_count, mc_playlist_write_completion_fn completion,
    void *user_data, mc_request_id *out_request);
/* Rename or delete a playlist in the supplied library. */
MC_API mc_result MC_CALL mc_library_rename_playlist_async(
    mc_context *context, const mc_library *library, int64_t playlist_id, mc_string_view name,
    mc_playlist_write_completion_fn completion, void *user_data, mc_request_id *out_request);
MC_API mc_result MC_CALL mc_library_delete_playlist_async(
    mc_context *context, const mc_library *library, int64_t playlist_id,
    mc_playlist_write_completion_fn completion, void *user_data, mc_request_id *out_request);
/* Append track IDs in order to a saved playlist. IDs must belong to the supplied library. */
MC_API mc_result MC_CALL mc_library_append_playlist_async(
    mc_context *context, const mc_library *library, int64_t playlist_id,
    const int64_t *track_ids, size_t track_count, mc_playlist_write_completion_fn completion,
    void *user_data, mc_request_id *out_request);
/* save the selected tracks in order. a zero playlist ID creates a playlist with the
supplied name. a positive ID replaces its tracks. an empty selection clears it.
the tracks must belong to the supplied library or the call returns MC_ERROR_NOT_FOUND. */
MC_API mc_result MC_CALL mc_library_save_playlist_from_tracks_async(
    mc_context* context, const mc_library* library, int64_t playlist_id, mc_string_view name,
    const mc_track_list* tracks, mc_playlist_write_completion_fn completion,
    void* user_data, mc_request_id* out_request);

/* append the selected tracks in order, preserving duplicates. the tracks must
belong to the supplied library or the call returns MC_ERROR_NOT_FOUND. */
MC_API mc_result MC_CALL mc_library_append_tracks_to_playlist_async(
    mc_context* context, const mc_library* library, int64_t playlist_id,
    const mc_track_list* tracks, mc_playlist_write_completion_fn completion,
    void* user_data, mc_request_id* out_request);

/* Move disjoint zero-based rows to a gap in the original visible playlist.
   destination ranges from zero through the original row count. Moved entries
   retain their original relative order. Rows are copied before return.
   Concurrent edits can change what positions refer to; reread after an unknown outcome. */
MC_API mc_result MC_CALL mc_library_move_playlist_rows_async(
    mc_context *context, const mc_library *library, int64_t playlist_id,
    const size_t *rows, size_t row_count, size_t destination,
    mc_playlist_write_completion_fn completion, void *user_data, mc_request_id *out_request);
/* Remove distinct zero-based visible playlist rows atomically. Rows are copied before return. */
MC_API mc_result MC_CALL mc_library_remove_playlist_rows_async(
    mc_context *context, const mc_library *library, int64_t playlist_id,
    const size_t *rows, size_t row_count,
    mc_playlist_write_completion_fn completion, void *user_data, mc_request_id *out_request);
MC_API size_t MC_CALL mc_track_list_get_count(const mc_track_list *tracks);

/* zero for an invalid index or a queue occurrence without an accessible library. */
/* compare a result's origin with a library without requesting metadata. */
MC_API bool MC_CALL mc_track_list_belongs_to(const mc_track_list* tracks, const mc_library* library);
MC_API bool MC_CALL mc_track_ref_belongs_to(const mc_track_ref* track, const mc_library* library);

MC_API int64_t MC_CALL mc_track_list_get_id(const mc_track_list *tracks, size_t track_index);
/* stable ID of this entry when the tracks came from opening a playlist. zero for other results,
   an invalid index, or a remote server that does not provide entry IDs. Replacing
   a playlist removes its existing entries and creates new IDs. */
MC_API int64_t MC_CALL mc_track_list_get_playlist_track_id(const mc_track_list *tracks, size_t track_index);
/* True when a grouped sort starts a new album at this track position. */
MC_API bool MC_CALL mc_track_list_starts_album(const mc_track_list *tracks, size_t track_index);
/* Total seconds for the album group starting at this index. Other positions return zero. */
MC_API uint64_t MC_CALL mc_track_list_get_album_duration(const mc_track_list *tracks, size_t track_index);
/* Read current metadata. Removed tracks retain their IDs and have no values.
   Local and remote reads preserve missing and empty values through a typed projection.
   The submitted request retains the result data after the caller releases the handle. */
MC_API mc_result MC_CALL mc_track_list_read_async(
    mc_context *context, const mc_track_list *tracks, const mc_track_range *range,
    mc_track_query_completion_fn completion, void *user_data, mc_request_id *out_request);
/* return last-read metadata for a list entry without disk or network I/O. the
   bounded cache is shared by results from the same library handle/view; entries
   may be stale or evicted. use mc_track_list_read_async() to refresh values.
   fields follow the read projection rules; zero fields requests title. at most
   MC_TRACK_QUERY_MAX_FIELDS fields are accepted. a hit transfers an owned single-track
   page into an empty output slot. a missing track or field returns MC_ERROR_NOT_FOUND.
   cached values remain available after disconnecting from the originating library.
   thread-safe; not suitable for audio callbacks. */
MC_API mc_result MC_CALL mc_track_list_get_cached_track(
    const mc_track_list *tracks, size_t track_index, const mc_string_view *fields,
    size_t field_count, mc_track_page **out_page);

MC_API void MC_CALL mc_track_list_destroy(mc_track_list **tracks);

/* create an owned identity for a list entry. the output slot must be empty.
   display-only queue rows have no identity and return MC_ERROR_NOT_FOUND. */
MC_API mc_result MC_CALL mc_track_list_get_ref(
    const mc_track_list *tracks, size_t track_index, mc_track_ref **out_track);
/* The ID is scoped to the originating library. Null returns zero. */
MC_API int64_t MC_CALL mc_track_ref_get_id(const mc_track_ref *track);
/* Return an owned handle to the track's originating library in an empty output slot. */
MC_API mc_result MC_CALL mc_track_ref_get_library(const mc_track_ref* track, mc_library** out_library);
MC_API void MC_CALL mc_track_ref_destroy(mc_track_ref **track);
/* Resolve against the originating library. Missing tracks return MC_ERROR_NOT_FOUND.
   Local reads also treat hidden tracks as missing. Remote reads use the range projection above.
   The accepted request copies the identity and all requested fields. */
MC_API mc_result MC_CALL mc_track_ref_read_async(mc_context *context, const mc_track_ref *track,
    const mc_string_view *fields, size_t field_count, mc_track_query_completion_fn completion,
    void *user_data, mc_request_id *out_request);

/* Callers own query input storage and may release it on return.
   Local libraries read musik.db in their locator directory. */
MC_API mc_result MC_CALL mc_library_query_tracks_async(
    mc_context *context, const mc_library *library, const mc_track_query *query, mc_track_query_completion_fn completion,
    void *user_data, mc_request_id *out_request);
MC_API size_t MC_CALL mc_track_page_get_count(const mc_track_page *page);
/* Read the total number of matching rows or the size of the originating result. */
MC_API size_t MC_CALL mc_track_page_get_total(const mc_track_page* page);
/* zero for a missing track or display-only metadata from a server queue. */
MC_API int64_t MC_CALL mc_track_page_get_id(const mc_track_page *page, size_t track_index);
/* Returns a view into page-owned storage, valid until page destruction. Null data means missing. */
MC_API mc_string_view MC_CALL mc_track_page_get_string(const mc_track_page *page, size_t track_index, size_t field);
/* Counts fields in the original request order. Null pages return zero. */
MC_API size_t MC_CALL mc_track_page_get_field_count(const mc_track_page *page);
/* Returns a page-owned field name, valid until page destruction. Invalid indices return a null view. */
MC_API mc_string_view MC_CALL mc_track_page_get_field_name(const mc_track_page *page, size_t field);
/* Returns zero for missing values and invalid indices. */
MC_API size_t MC_CALL mc_track_page_get_value_count(const mc_track_page *page, size_t track_index, size_t field);
/* Returns a page-owned value, valid until page destruction. Invalid indices return a null view. */
MC_API mc_string_view MC_CALL mc_track_page_get_string_at(
    const mc_track_page *page, size_t track_index, size_t field, size_t value);

/* copy this track's stored gain and peaks. initialize out_gain with MC_REPLAY_GAIN_VALUES_DEFAULT.
returns MC_ERROR_NOT_FOUND for a missing track or absent values. only writes output on success. */
MC_API mc_result MC_CALL mc_track_page_get_replay_gain(const mc_track_page* page, size_t track_index,
    mc_replay_gain_values* out_gain);

/* Consumes the page and clears the slot. Null is accepted. */
MC_API void MC_CALL mc_track_page_destroy(mc_track_page **page);

#ifdef __cplusplus
}
#endif

#endif
