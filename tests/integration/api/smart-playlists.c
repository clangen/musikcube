#include <musikcore/musikcore.h>
#include "../../support/check.h"
#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>

#define REQUIRE(expression)                                                                                            \
    do {                                                                                                               \
        if (!TEST_CHECK(expression)) {                                                                                 \
            exit(EXIT_FAILURE);                                                                                        \
        }                                                                                                              \
    } while (0)
#define RUN(expected, call)                                                                                            \
    do {                                                                                                               \
        REQUIRE((call) == MC_OK);                                                                                      \
        REQUIRE(wait_for_completion(context) == (expected));                                                           \
    } while (0)

/* one request at a time on the dispatch thread. */
static mc_request_id request;
static mc_result result;
static unsigned calls;
static int64_t written;
static mc_track_list* tracks;
static int64_t smart_id;
static uint64_t revision;
static bool discovered;
static const mc_playlist_owner global = {
    .ownership = MC_PLAYLIST_GLOBAL,
};

static mc_result wait_for_completion(mc_context* context) {
    REQUIRE(request != 0 && mc_request_wait(context, request) == MC_OK && calls == 1);
    request = 0;
    calls = 0;
    return result;
}

static void prepare(const char* root) {
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_NONE;
    mc_context* context = NULL;
    REQUIRE(mc_context_create(&options, &context, NULL) == MC_OK);

    mc_library* library = NULL;
    REQUIRE(mc_library_open_local(context, root, MC_LIBRARY_READ_WRITE, &library) == MC_OK);
    mc_library_destroy(&library);
    REQUIRE(mc_context_destroy(&context) == MC_OK);

    char path[4096];
    const int length = snprintf(path, sizeof(path), "%s/musik.db", root);
    REQUIRE(length > 0 && (size_t) length < sizeof(path));
    sqlite3* db = NULL;
    REQUIRE(sqlite3_open(path, &db) == SQLITE_OK);
    /* start from a v15 library with a manual playlist and two sources. */
    REQUIRE(sqlite3_exec(db,
        "DROP TRIGGER delete_smart_playlist;"
        "DROP TABLE smart_playlists;"
        "UPDATE version SET version=15;"
        "INSERT INTO playlists(id,name) VALUES(1,'Manual');"
        "INSERT INTO tracks(id,title,external_id,source_id,rating,last_played,visible) VALUES"
        "(101,'First','one',0,5,NULL,1),"
        "(102,'Other','two',7,4,2459000,1),"
        "(103,'Last','three',0,4,2459100,1),"
        "(104,'Hidden','four',7,5,NULL,0),"
        "(105,'Unrated','five',0,0,NULL,1);"
        "INSERT INTO meta_keys(id,name) VALUES(1,'mood');"
        "INSERT INTO meta_values(id,meta_key_id,content) VALUES(1,1,'calm'),(2,1,'bright');"
        "INSERT INTO track_meta(track_id,meta_value_id) VALUES(102,1),(102,2);",
        NULL, NULL, NULL) == SQLITE_OK);
    REQUIRE(sqlite3_close(db) == SQLITE_OK);
}

static void complete(mc_result status, const mc_error* error) {
    REQUIRE((status == MC_OK) == (error == NULL));
    result = status;
    ++calls;
}

static void MC_CALL capabilities(void* data, const mc_library_status* status) {
    const uint32_t required = MC_LIBRARY_CAPABILITY_TRACK_PREDICATES | MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS |
        MC_LIBRARY_CAPABILITY_WRITE;
    REQUIRE((status->capabilities & required) == required);
    *(bool*) data = true;
}

static void MC_CALL schema_done(mc_result status, const mc_track_predicate_query_schema* schema,
    const mc_error* error, void* data)
{
    (void) data;
    complete(status, error);
    REQUIRE(schema && schema->order_count && schema->orders[0] == MC_TRACK_SEARCH_ALBUM);
    REQUIRE(schema->custom_tag_type == MC_PRED_FIELD_TEXT);
    discovered = false;
    bool text_test = false;
    for (size_t i = 0; i < schema->field_count; ++i) {
        if (strcmp(schema->fields[i].key, "tag:mood") == 0) {
            REQUIRE(!discovered && schema->fields[i].type == schema->custom_tag_type);
            discovered = true;
        }
    }
    for (size_t i = 0; i < schema->test_count; ++i) {
        const mc_predicate_test* test = &schema->tests[i];
        if (test->type == schema->custom_tag_type && test->op == MC_PRED_EQ) {
            REQUIRE(test->operand == MC_OPERAND_TEXT);
            text_test = true;
        }
    }
    REQUIRE(text_test);
}

static void MC_CALL searched(mc_result status, mc_track_list* list, const mc_error* error, void* data) {
    (void) data;
    complete(status, error);
    REQUIRE(!tracks && (status == MC_OK) == (list != NULL));
    tracks = list;
}

static void check_tracks(size_t count, int64_t first, int64_t second) {
    REQUIRE(mc_track_list_get_count(tracks) == count);
    for (size_t i = 0; i < count; ++i) {
        REQUIRE(mc_track_list_get_id(tracks, i) == (i ? second : first));
        REQUIRE(!mc_track_list_starts_album(tracks, i));
        REQUIRE(mc_track_list_get_playlist_track_id(tracks, i) == 0);
    }
    mc_track_list_destroy(&tracks);
}

static void MC_CALL wrote(mc_result status, int64_t id, const mc_error* error, void* data) {
    (void) data;
    complete(status, error);
    REQUIRE(status == MC_OK ? id > 0 : id == 0);
    written = id;
}

static void MC_CALL listed(mc_result status, const mc_playlist_entry* entries, size_t count,
    const mc_error* error, void* data)
{
    (void) data;
    complete(status, error);
    REQUIRE(count == 2);
    const size_t index = entries[0].id == smart_id ? 0 : 1;
    REQUIRE(entries[index].id == smart_id && entries[index].kind == MC_PLAYLIST_SMART);
    REQUIRE(entries[1 - index].id == 1 && entries[1 - index].kind == MC_PLAYLIST_MANUAL);
}

static void MC_CALL read_definition(mc_result status, const mc_playlist_entry* entry,
    const mc_track_predicate_query* query, uint64_t version, const mc_error* error, void* data)
{
    complete(status, error);
    if (status != MC_OK) {
        REQUIRE(!entry && !query && !version);
        return;
    }
    const char* name = data;
    REQUIRE(entry && entry->id == smart_id && entry->kind == MC_PLAYLIST_SMART);
    REQUIRE(entry->name.length == strlen(name) && !memcmp(entry->name.data, name, entry->name.length));
    REQUIRE(entry->ownership == (version == 3 ? MC_PLAYLIST_SOURCE : MC_PLAYLIST_GLOBAL));
    REQUIRE(entry->source_id == (version == 3 ? 7 : 0));
    REQUIRE(query && query->order == MC_TRACK_SEARCH_LAST_PLAYED_ASC);
    REQUIRE(query->max_tracks == (version < 3 ? 2u : 1u));
    REQUIRE(query->predicate.node_count == 5);
    const mc_predicate_node* nodes = query->predicate.nodes;
    REQUIRE(nodes[0].op == MC_PRED_ALL && nodes[0].child_count == 2);
    REQUIRE(nodes[1].op == MC_PRED_GE && nodes[1].number == 4);
    REQUIRE(nodes[2].op == MC_PRED_ANY && nodes[2].child_count == 2);
    REQUIRE(nodes[3].op == MC_PRED_IS_MISSING);
    REQUIRE(nodes[4].op == MC_PRED_EQ && !strcmp(nodes[4].field, "tag:mood") && !strcmp(nodes[4].text, "calm"));
    revision = version;
}

static void check_selected_library(mc_context* context, mc_library* library,
    const mc_playlist_create_options* create, const mc_track_predicate_query* query)
{
    REQUIRE(mc_context_set_library(context, library) == MC_OK);
    RUN(MC_OK, mc_library_get_track_predicate_query_schema_async(context, NULL, NULL, schema_done, NULL, &request));
    REQUIRE(!discovered);
    RUN(MC_OK, mc_library_open_track_predicate_query_async(context, NULL, NULL, query, searched, NULL, &request));
    check_tracks(2, 101, 103);
    RUN(MC_OK, mc_library_read_smart_playlist_definition_async(
        context, NULL, smart_id, read_definition, "Smart", &request));
    REQUIRE(revision == 1);

    /* even with a selection, writes must name their target explicitly. */
    request = 99;
    REQUIRE(mc_library_create_smart_playlist_async(context, NULL, create, query, wrote, NULL, &request) ==
        MC_ERROR_INVALID_ARGUMENT);
    REQUIRE(!request && !calls);
    request = 99;
    REQUIRE(mc_library_update_smart_playlist_async(context, NULL, smart_id, revision, create, query, wrote, NULL,
        &request) == MC_ERROR_INVALID_ARGUMENT);
    REQUIRE(!request && !calls);

    /* a global owner overrides the source filter but still follows the selected library. */
    REQUIRE(mc_library_open_track_predicate_query_async(context, NULL, &global, query, searched, NULL, &request) ==
        MC_OK);
    REQUIRE(mc_context_set_library(context, NULL) == MC_OK);
    REQUIRE(wait_for_completion(context) == MC_ERROR_CANCELLED);
    REQUIRE(mc_library_read_smart_playlist_definition_async(
        context, NULL, smart_id, read_definition, NULL, &request) == MC_ERROR_NOT_FOUND);
    REQUIRE(!request && !calls);
}

static void check_guards(mc_context* context, mc_library* library) {
    const int64_t id = 101;
    const size_t row = 0;
    mc_track_list* source = NULL;
    REQUIRE(mc_library_make_track_list(library, &id, 1, &source) == MC_OK);
    RUN(MC_ERROR_UNSUPPORTED,
        mc_library_save_playlist_async(context, library, smart_id, "", &id, 1, wrote, NULL, &request));
    RUN(MC_ERROR_UNSUPPORTED,
        mc_library_append_playlist_async(context, library, smart_id, &id, 1, wrote, NULL, &request));
    RUN(MC_ERROR_UNSUPPORTED,
        mc_library_append_playlist_async(context, library, smart_id, NULL, 0, wrote, NULL, &request));
    RUN(MC_ERROR_UNSUPPORTED,
        mc_library_save_playlist_from_tracks_async(context, library, smart_id, "", source, wrote, NULL, &request));
    RUN(MC_ERROR_UNSUPPORTED,
        mc_library_append_tracks_to_playlist_async(context, library, smart_id, source, wrote, NULL, &request));
    RUN(MC_ERROR_UNSUPPORTED,
        mc_library_move_playlist_rows_async(context, library, smart_id, &row, 1, 2, wrote, NULL, &request));
    RUN(MC_ERROR_UNSUPPORTED,
        mc_library_remove_playlist_rows_async(context, library, smart_id, &row, 1, wrote, NULL, &request));
    mc_track_list_destroy(&source);
}

static void check_predicate_query(mc_context* context, mc_library* library, mc_track_predicate_query* query) {
    bool capable = false;
    REQUIRE(mc_library_read_status(library, capabilities, &capable) == MC_OK && capable);
    const int32_t files = 0;
    const mc_library_source_filter filter = {
        .ids = &files,
        .count = 1,
    };
    mc_library_scope scope = MC_LIBRARY_SCOPE_DEFAULT;
    scope.sources = &filter;
    REQUIRE(mc_library_set_scope(library, &scope) == MC_OK);

    RUN(MC_OK, mc_library_get_track_predicate_query_schema_async(context, library, NULL, schema_done, NULL, &request));
    REQUIRE(!discovered);
    RUN(MC_OK, mc_library_get_track_predicate_query_schema_async(context, library, &global, schema_done, NULL, &request));
    REQUIRE(discovered);

    mc_track_predicate_query malformed = *query;
    --malformed.predicate.node_count;
    request = 99;
    REQUIRE(mc_library_open_track_predicate_query_async(context, library, NULL, &malformed, searched, NULL, &request) ==
        MC_ERROR_INVALID_ARGUMENT);
    REQUIRE(!request && !calls);
    malformed = *query;
    ++malformed.struct_size;
    REQUIRE(mc_library_open_track_predicate_query_async(context, library, NULL, &malformed, searched, NULL, &request) ==
        MC_ERROR_UNSUPPORTED);
    REQUIRE(!request && !calls);

    RUN(MC_OK, mc_library_open_track_predicate_query_async(context, library, NULL, query, searched, NULL, &request));
    check_tracks(2, 101, 103);
    RUN(MC_OK, mc_library_open_track_predicate_query_async(
        context, library, &global, query, searched, NULL, &request));
    check_tracks(2, 101, 102);
    const mc_playlist_owner owner = {
        .ownership = MC_PLAYLIST_SOURCE,
        .source_id = 7,
    };
    const mc_playlist_owner invalid = { .ownership = MC_PLAYLIST_SOURCE, .source_id = -1 };
    REQUIRE(mc_library_open_track_predicate_query_async(context, library, &invalid, query, searched, NULL, &request) ==
        MC_ERROR_INVALID_ARGUMENT);
    REQUIRE(!request && !calls);

    /* a scope change before dispatch cancels a search but leaves an explicit owner alone. */
    REQUIRE(mc_library_open_track_predicate_query_async(context, library, NULL, query, searched, NULL, &request) == MC_OK);
    REQUIRE(mc_library_clear_scope(library) == MC_OK);
    REQUIRE(wait_for_completion(context) == MC_ERROR_CANCELLED);
    REQUIRE(mc_library_open_track_predicate_query_async(
        context, library, &owner, query, searched, NULL, &request) == MC_OK);
    REQUIRE(mc_library_set_scope(library, &scope) == MC_OK);
    REQUIRE(wait_for_completion(context) == MC_OK);
    check_tracks(1, 102, 0);
}

int main(int argc, char** argv) {
    REQUIRE(argc == 2);
    prepare(argv[1]);
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_NONE;
    mc_context* context = NULL;
    mc_library* library = NULL;
    REQUIRE(mc_context_create(&options, &context, NULL) == MC_OK);
    REQUIRE(mc_library_open_local(context, argv[1], MC_LIBRARY_READ_WRITE, &library) == MC_OK);

    char value[] = "calm";
    mc_predicate_node nodes[] = {
        {
            .op = MC_PRED_ALL,
            .child_count = 2,
        },
        {
            .op = MC_PRED_GE,
            .field = MC_TRACK_FIELD_RATING,
            .number = 4,
        },
        {
            .op = MC_PRED_ANY,
            .child_count = 2,
        },
        {
            .op = MC_PRED_IS_MISSING,
            .field = "tag:mood",
        },
        {
            .op = MC_PRED_EQ,
            .field = "tag:mood",
            .text = value,
        },
    };
    mc_track_predicate_query query = MC_TRACK_PREDICATE_QUERY_DEFAULT;
    query.predicate.nodes = nodes;
    query.predicate.node_count = sizeof(nodes) / sizeof(nodes[0]);
    query.order = MC_TRACK_SEARCH_LAST_PLAYED_ASC;
    query.max_tracks = 2;
    check_predicate_query(context, library, &query);

    mc_playlist_create_options create = MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
    create.name = "Smart";
    REQUIRE(mc_library_create_smart_playlist_async(context, library, &create, &query, wrote, NULL, &request) == MC_OK);
    value[0] = 'x';
    nodes[1].number = 5;
    REQUIRE(wait_for_completion(context) == MC_OK);
    smart_id = written;
    nodes[1].number = 4;
    value[0] = 'c';
    check_selected_library(context, library, &create, &query);
    REQUIRE(mc_library_clear_scope(library) == MC_OK);
    RUN(MC_OK, mc_library_list_playlists_async(context, library, listed, NULL, &request));
    RUN(MC_OK, mc_library_read_smart_playlist_definition_async(
        context, library, smart_id, read_definition, "Smart", &request));
    REQUIRE(revision == 1);
    check_guards(context, library);
    RUN(MC_OK, mc_library_rename_playlist_async(context, library, smart_id, "Edited", wrote, NULL, &request));
    RUN(MC_OK, mc_library_read_smart_playlist_definition_async(
        context, library, smart_id, read_definition, "Edited", &request));
    REQUIRE(revision == 2);
    RUN(MC_ERROR_STALE_SNAPSHOT, mc_library_update_smart_playlist_async(
        context, library, smart_id, 1, &create, &query, wrote, NULL, &request));
    RUN(MC_OK, mc_library_open_playlist_async(context, library, smart_id, searched, NULL, &request));

    /* editing does not replace a list already handed to the caller. */
    query.max_tracks = 1;
    create.name = "Scoped";
    create.ownership = MC_PLAYLIST_SOURCE;
    create.source_id = 7;
    RUN(MC_OK, mc_library_update_smart_playlist_async(
        context, library, smart_id, revision, &create, &query, wrote, NULL, &request));
    REQUIRE(written == smart_id);
    check_tracks(2, 101, 102);
    query.max_tracks = 3;
    create.name = "Stale";
    create.ownership = MC_PLAYLIST_GLOBAL;
    create.source_id = 0;
    RUN(MC_ERROR_STALE_SNAPSHOT, mc_library_update_smart_playlist_async(
        context, library, smart_id, revision, &create, &query, wrote, NULL, &request));
    RUN(MC_ERROR_UNSUPPORTED, mc_library_update_smart_playlist_async(
        context, library, 1, revision, &create, &query, wrote, NULL, &request));
    RUN(MC_ERROR_UNSUPPORTED, mc_library_read_smart_playlist_definition_async(
        context, library, 1, read_definition, NULL, &request));

    mc_library_destroy(&library);
    REQUIRE(mc_library_open_local(context, argv[1], MC_LIBRARY_READ_WRITE, &library) == MC_OK);
    RUN(MC_OK, mc_library_read_smart_playlist_definition_async(
        context, library, smart_id, read_definition, "Scoped", &request));
    REQUIRE(revision == 3);
    RUN(MC_OK, mc_library_open_playlist_async(context, library, smart_id, searched, NULL, &request));
    check_tracks(1, 102, 0);
    RUN(MC_OK, mc_library_delete_playlist_async(context, library, smart_id, wrote, NULL, &request));
    RUN(MC_ERROR_NOT_FOUND, mc_library_read_smart_playlist_definition_async(
        context, library, smart_id, read_definition, NULL, &request));
    mc_library_destroy(&library);
    REQUIRE(mc_context_destroy(&context) == MC_OK);
    return EXIT_SUCCESS;
}
