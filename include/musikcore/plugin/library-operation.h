#ifndef MUSIKCORE_PLUGIN_LIBRARY_OPERATION_H
#define MUSIKCORE_PLUGIN_LIBRARY_OPERATION_H

#include <musikcore/library.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t mc_library_operation;
enum {
    MC_LIBRARY_OPERATION_TRACK_SEARCH = 1,
    MC_LIBRARY_OPERATION_QUERY_TRACKS = 2,
    MC_LIBRARY_OPERATION_READ_TRACKS = 3,
    MC_LIBRARY_OPERATION_QUERY_CATEGORIES = 4,
    MC_LIBRARY_OPERATION_LIST_CATEGORY_FIELDS = 5,
    MC_LIBRARY_OPERATION_LIST_ALBUMS = 6,
    MC_LIBRARY_OPERATION_READ_THUMBNAIL = 7,
    MC_LIBRARY_OPERATION_CATEGORY_TRACKS = 8,
    MC_LIBRARY_OPERATION_DIRECTORY_TRACKS = 9,
    MC_LIBRARY_OPERATION_READ_TRACK_LIST = 10,
    MC_LIBRARY_OPERATION_RESOLVE_EXTERNAL_IDS = 20,
    MC_LIBRARY_OPERATION_SAVE_PLAYLIST = 21,
    MC_LIBRARY_OPERATION_RENAME_PLAYLIST = 22,
    MC_LIBRARY_OPERATION_DELETE_PLAYLIST = 23,
    MC_LIBRARY_OPERATION_APPEND_PLAYLIST = 24,
    MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ENTRIES = 25,
    MC_LIBRARY_OPERATION_OPEN_PLAYLIST = 26,
    MC_LIBRARY_OPERATION_MOVE_PLAYLIST_ROWS = 27,
    MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ROWS = 28,
    MC_LIBRARY_OPERATION_SET_TRACK_RATING = 29,
    MC_LIBRARY_OPERATION_MARK_TRACK_PLAYED = 33,
    MC_LIBRARY_OPERATION_LIST_SOURCES = 30,
    MC_LIBRARY_OPERATION_READ_LYRICS = 31,
    MC_LIBRARY_QUERY_VERSION_1 = 1,
    MC_LIBRARY_MAX_THUMBNAIL_BYTES = 8 * 1024 * 1024,
};

/* a typed submission borrows the payload, its nested values, and scope until
   admission returns. the host binds the request to a library outside this envelope. */
typedef struct mc_library_request {
    uint32_t struct_size;
    uint32_t version;
    mc_library_operation operation;
    /* points to the operation's C payload, with its natural alignment. */
    const void* payload;
    size_t payload_size;
    /* for browsing, null inherits the host view's scope. an explicit scope with
       no source filter selects all sources, while a present empty filter selects none. */
    const mc_library_scope* scope;
} mc_library_request;

#define MC_LIBRARY_REQUEST_DEFAULT                                                                             \
    { sizeof(mc_library_request), MC_LIBRARY_QUERY_VERSION_1, 0, NULL, 0, NULL }

/* one terminal result. payload and its nested values remain owned by their
   producer and readable through the return of the host completion callback. */
typedef struct mc_library_result {
    uint32_t struct_size;
    uint32_t version;
    mc_library_operation operation;
    mc_result status;
    /* must be null with a zero payload_size when status is not MC_OK. */
    const void* payload;
    size_t payload_size;
} mc_library_result;

#define MC_LIBRARY_RESULT_DEFAULT                                                                              \
    { sizeof(mc_library_result), MC_LIBRARY_QUERY_VERSION_1, 0, MC_OK, NULL, 0 }

/* MC_LIBRARY_OPERATION_TRACK_SEARCH opens an ordered result. a positive limit
   selects a bounded range. -1 selects the complete result at zero offset. */
typedef struct mc_library_track_search {
    mc_track_search options;
    int32_t limit;
    int32_t offset;
} mc_library_track_search;

#define MC_LIBRARY_TRACK_SEARCH_DEFAULT { MC_TRACK_SEARCH_DEFAULT, -1, 0 }

typedef struct mc_library_album_duration {
    size_t position;
    uint64_t duration_seconds;
} mc_library_album_duration;

typedef struct mc_library_track_search_result {
    const int64_t* ids;
    size_t count;
    /* optional array of count flags (zero or one) for album grouping. */
    const uint8_t* album_starts;
    /* ordered album durations, each at an album start in this result. */
    const mc_library_album_duration* album_durations;
    size_t album_duration_count;
    /* optional array of count positive playlist entry IDs, in result order. */
    const int64_t* playlist_track_ids;
} mc_library_track_search_result;

/* MC_LIBRARY_OPERATION_QUERY_TRACKS uses mc_track_query. its projection and limit
   are explicit, with application defaults resolved by the caller. */

/* MC_LIBRARY_OPERATION_READ_TRACKS projects a bounded page of ordered IDs.
   when keeping missing rows, their IDs are retained and metadata is empty. */
typedef struct mc_library_read_tracks {
    const int64_t* ids;
    size_t count;
    const mc_string_view* fields;
    size_t field_count;
    bool keep_missing;
    /* include hidden rows for direct legacy metadata lookups. */
    bool include_hidden;
} mc_library_read_tracks;

/* inspect a range of an SDK-owned track list, including playback display lists. */
typedef struct mc_library_read_track_list {
    /* borrowed through submission. */
    const mc_track_list* tracks;
    /* zero limit uses the default for display lists and all rows for hidden reads. */
    mc_track_range range;
    /* use the hosted library and permit hidden rows for direct catalog reads. */
    bool include_hidden;
} mc_library_read_track_list;

/* open tracks matching category predicates. the result uses the track search shape. */
typedef struct mc_library_category_tracks {
    mc_library_filter filter;
    mc_track_search_order order;
    int32_t limit;
    int32_t offset;
} mc_library_category_tracks;

/* open tracks below a directory. the result uses the track search shape. */
typedef struct mc_library_directory_tracks {
    mc_string_view directory;
    mc_string_view filter;
    int32_t limit;
    int32_t offset;
} mc_library_directory_tracks;

typedef struct mc_library_track_values {
    const mc_string_view* values;
    size_t count;
} mc_library_track_values;

typedef struct mc_library_track_row {
    int64_t id;
    /* one column per projected field, in the request's field order. */
    const mc_library_track_values* columns;
    size_t column_count;
    const mc_replay_gain_values* replay_gain;
} mc_library_track_row;

/* result for QUERY_TRACKS and READ_TRACKS. query pages report the exact size of
   the full match. reads by ID report the number of requested IDs. */
typedef struct mc_library_track_page {
    const mc_library_track_row* rows;
    size_t count;
    size_t total;
} mc_library_track_page;

/* MC_LIBRARY_OPERATION_QUERY_CATEGORIES lists matching category values.
   limit zero requests all matches. a positive limit requests a page. */
typedef struct mc_library_category_query {
    /* category field to browse. */
    mc_string_view field;
    /* track text and category selections restricting the result. */
    mc_library_filter filter;
    /* category-name query and match mode. */
    mc_string_view name_filter;
    mc_track_search_mode name_match_mode;
    /* optional key to locate in the full ordered result. */
    const int64_t* anchor_key;
    /* zero-based offset and maximum result count. */
    size_t offset;
    size_t limit;
} mc_library_category_query;

typedef struct mc_library_category_entry {
    int64_t key;
    mc_string_view value;
    mc_string_view type;
    /* source owning a playlist, or -1 for a global or ordinary category. */
    int32_t source_id;
} mc_library_category_entry;

/* result of MC_LIBRARY_OPERATION_QUERY_CATEGORIES. */
typedef struct mc_library_category_page {
    const mc_library_category_entry* entries;
    size_t count;
    size_t total;
    /* zero-based position in the full result, or SIZE_MAX if absent. */
    size_t anchor_index;
} mc_library_category_page;

/* result of MC_LIBRARY_OPERATION_LIST_CATEGORY_FIELDS, which takes an empty request payload. */
typedef struct mc_library_category_fields {
    const mc_string_view* fields;
    size_t count;
} mc_library_category_fields;

/* MC_LIBRARY_OPERATION_LIST_ALBUMS lists albums matching name and category filters. */
typedef struct mc_library_album_query {
    /* substring to find in the album title. */
    mc_string_view name_filter;
    /* category selections restricting the result. */
    const mc_category_selection* selections;
    size_t selection_count;
    /* zero-based offset and maximum count. limit zero requests all albums. */
    size_t offset;
    size_t limit;
} mc_library_album_query;

typedef struct mc_library_album_entry {
    int64_t id;
    mc_string_view title;
    int64_t artist_id;
    mc_string_view artist;
    int64_t thumbnail_id;
} mc_library_album_entry;

/* result of MC_LIBRARY_OPERATION_LIST_ALBUMS. */
typedef struct mc_library_album_list {
    const mc_library_album_entry* entries;
    size_t count;
    size_t total;
} mc_library_album_list;

/* result of MC_LIBRARY_OPERATION_LIST_SOURCES, which takes an empty request payload. */
typedef struct mc_library_source_list {
    /* catalog sources in ascending ID order. */
    const mc_library_source* entries;
    size_t count;
} mc_library_source_list;

/* MC_LIBRARY_OPERATION_READ_LYRICS takes an mc_string_view external track ID.
   the result is an mc_string_view containing the lyrics, or an empty view. */

/* MC_LIBRARY_OPERATION_READ_THUMBNAIL uses an int64_t positive cover ID.
   the result uses mc_byte_view for nonempty encoded artwork. */

/* resolve external IDs in input order, dropping missing IDs. the result uses
   mc_library_track_search_result. */
typedef struct mc_library_external_ids {
    const mc_string_view* ids;
    size_t count;
} mc_library_external_ids;

/* create a named playlist at id zero, or replace an existing playlist's tracks.
   the result is an int64_t playlist ID. */
typedef struct mc_library_save_playlist {
    int64_t id;
    mc_string_view name;
    const int64_t* tracks;
    size_t count;
    /* optional legacy category selection, used when tracks are omitted. */
    mc_string_view category;
    int64_t category_id;
    /* optional source for a newly created playlist. */
    const int32_t* owner_source;
    /* add membership at the end of an existing playlist. */
    bool append;
} mc_library_save_playlist;

/* rename an existing playlist. delete takes just an int64_t playlist ID.
   both operations return an int64_t playlist ID. */
typedef struct mc_library_rename_playlist {
    int64_t id;
    mc_string_view name;
} mc_library_rename_playlist;

/* insert track IDs into a playlist at offset, or append at -1.
   the result is an int64_t playlist ID. */
typedef struct mc_library_append_playlist {
    int64_t id;
    const int64_t* tracks;
    size_t count;
    int32_t offset;
} mc_library_append_playlist;

/* identify a playlist entry by external track ID and zero-based position. */
typedef struct mc_library_playlist_entry {
    mc_string_view external_id;
    int32_t position;
} mc_library_playlist_entry;

/* remove selected playlist entries. the result is an int64_t count removed. */
typedef struct mc_library_remove_playlist_entries {
    int64_t id;
    const mc_library_playlist_entry* entries;
    size_t count;
} mc_library_remove_playlist_entries;

/* open a playlist in playback order, optionally taking a bounded range.
   the result uses mc_library_track_search_result. */
typedef struct mc_library_open_playlist {
    int64_t id;
    int32_t limit;
    int32_t offset;
} mc_library_open_playlist;

/* move or remove playlist rows by zero-based position. destination is used
   only for move. both operations return an int64_t playlist ID. */
typedef struct mc_library_playlist_rows {
    int64_t id;
    const size_t* rows;
    size_t count;
    size_t destination;
} mc_library_playlist_rows;

/* change a track's rating. marking a track played takes just an int64_t ID.
   both operations return the int64_t track ID. */
typedef struct mc_library_track_rating {
    int64_t id;
    int32_t rating;
} mc_library_track_rating;

/* an SDK result for a typed library request. the envelope expires when the
   callback returns. track list and track page payloads are owned SDK handles.
   release them with mc_track_list_destroy() or mc_track_page_destroy().
   all other payloads borrow their operation-specific value through callback return. */
typedef struct mc_library_query_result {
    /* available bytes. initialize with MC_LIBRARY_QUERY_RESULT_DEFAULT. */
    uint32_t struct_size;
    /* operation that produced the payload. */
    mc_library_operation operation;
    /* operation-specific result value or owned SDK handle. */
    void* payload;
} mc_library_query_result;

#define MC_LIBRARY_QUERY_RESULT_DEFAULT { sizeof(mc_library_query_result), 0, NULL }

typedef void (MC_CALL* mc_library_query_completion_fn)(
    mc_result status, const mc_library_query_result* result, const mc_error* error, void* user_data);

/* submit a typed request to library. inputs are borrowed through admission.
   accepted requests complete once on the dispatcher, including during shutdown.
   rejected requests never complete. */
MC_API mc_result MC_CALL mc_library_submit_operation_async(mc_context* context, const mc_library* library,
    const mc_library_request* request,
    mc_library_query_completion_fn completion, void* user_data, mc_request_id* out_request);

#ifdef __cplusplus
}
#endif
#endif
