#include <musikcore/musikcore.hpp>
#include <cstdio>
#include <new>

void TestFailNextAllocation();

namespace {
    mc_category_fields_completion_fn fieldsCallback;
    mc_playlist_list_completion_fn playlistsCallback;
    mc_track_predicate_query_schema_fn schemaCallback;
    mc_smart_playlist_definition_fn definitionCallback;
    bool submitted = false;
    void* callbackData;
}

/* capture the callbacks installed by the public wrappers so the fault lands
inside result conversion, after the C request has been accepted. */
mc_result MC_CALL mc_library_list_category_fields_async(mc_context*, const mc_library*,
    mc_category_fields_completion_fn callback, void* data, mc_request_id* request)
{
    fieldsCallback = callback;
    callbackData = data;
    *request = 1;
    return MC_OK;
}

mc_result MC_CALL mc_library_list_playlists_async(mc_context*, const mc_library*,
    mc_playlist_list_completion_fn callback, void* data, mc_request_id* request)
{
    playlistsCallback = callback;
    callbackData = data;
    *request = 1;
    return MC_OK;
}

mc_result MC_CALL mc_library_get_track_predicate_query_schema_async(mc_context*, const mc_library*, const mc_playlist_owner*,
    mc_track_predicate_query_schema_fn callback, void* data, mc_request_id* request)
{
    schemaCallback = callback;
    callbackData = data;
    *request = 1;
    return MC_OK;
}

mc_result MC_CALL mc_library_read_smart_playlist_definition_async(mc_context*, const mc_library*, int64_t,
    mc_smart_playlist_definition_fn callback, void* data, mc_request_id* request)
{
    definitionCallback = callback;
    callbackData = data;
    *request = 1;
    return MC_OK;
}

mc_result MC_CALL mc_library_update_smart_playlist_async(mc_context*, const mc_library*, int64_t id,
    uint64_t revision, const mc_playlist_create_options* options, const mc_track_predicate_query* draft,
    mc_playlist_write_completion_fn, void*, mc_request_id*)
{
    submitted = true;
    const auto* nodes = draft->predicate.nodes;
    const bool intact = id == 2 && revision == 7 && options && options->name &&
        std::string_view(options->name) == "Updated" && draft->max_tracks == 10 &&
        draft->order == MC_TRACK_SEARCH_LAST_PLAYED_ASC && draft->predicate.node_count == 4 &&
        nodes[0].op == MC_PRED_ALL && nodes[0].child_count == 2 &&
        nodes[1].op == MC_PRED_NOT && nodes[1].child_count == 1 &&
        nodes[2].op == MC_PRED_EQ && nodes[2].field && nodes[2].text &&
        std::string_view(nodes[2].field) == "tag:mood" && std::string_view(nodes[2].text) == "calm" &&
        nodes[3].op == MC_PRED_GE && !nodes[3].text && nodes[3].number == 4;
    return intact ? MC_ERROR_STALE_SNAPSHOT : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_context_create(const mc_context_options*, mc_context**, mc_error**) { return MC_OK; }
mc_result MC_CALL mc_context_destroy(mc_context**) { return MC_OK; }
void MC_CALL mc_library_destroy(mc_library**) {}
void MC_CALL mc_error_destroy(mc_error**) {}
mc_string_view MC_CALL mc_error_get_message(const mc_error*) { return {}; }

namespace api = musik::core::api;

static bool checkSmartPlaylists(api::Context& context, const api::Library& library) {
    char name[] = "favorites";
    const mc_playlist_entry playlists[] {
        { 1, { "manual", 6 }, MC_PLAYLIST_GLOBAL, 0, MC_PLAYLIST_MANUAL },
        { 2, { name, 9 }, MC_PLAYLIST_SOURCE, 0, MC_PLAYLIST_SMART },
    };
    std::vector<api::PlaylistEntry> entries;
    library.ListPlaylists(context, [&](mc_result, auto result, std::string_view) {
        entries = std::move(result);
    });
    playlistsCallback(MC_OK, playlists, 2, nullptr, callbackData);

    char key[] = "tag:mood";
    const mc_predicate_field fields[] { { key, MC_PRED_FIELD_TEXT } };
    const mc_predicate_test tests[] { { MC_PRED_FIELD_TEXT, MC_PRED_EQ, MC_OPERAND_TEXT, 0, 0 } };
    const mc_track_search_order orders[] { MC_TRACK_SEARCH_ALBUM };
    const mc_track_predicate_query_schema available { fields, 1, MC_PRED_FIELD_TEXT, tests, 1, orders, 1 };
    api::TrackPredicateQuerySchema schema;
    library.GetTrackPredicateQuerySchema(context, nullptr, [&](mc_result, auto result, std::string_view) {
        schema = std::move(result);
    });
    schemaCallback(MC_OK, &available, nullptr, callbackData);

    char text[] = "calm";
    const mc_predicate_node rules[] {
        { MC_PRED_ALL, 2, nullptr, nullptr, 0 },
        { MC_PRED_NOT, 1, nullptr, nullptr, 0 },
        { MC_PRED_EQ, 0, key, text, 0 },
        { MC_PRED_GE, 0, MC_TRACK_FIELD_RATING, nullptr, 4 },
    };
    const mc_track_predicate_query query { sizeof(mc_track_predicate_query), { rules, 4 }, MC_TRACK_SEARCH_LAST_PLAYED_ASC, 10 };
    api::SmartPlaylistDefinition saved;
    library.ReadSmartPlaylistDefinition(context, 2, [&](mc_result, auto result, std::string_view) {
        saved = std::move(result);
    });
    definitionCallback(MC_OK, &playlists[1], &query, 7, nullptr, callbackData);
    name[0] = key[0] = text[0] = '\0';
    if (entries.size() != 2 || entries[0].kind != MC_PLAYLIST_MANUAL || entries[0].sourceId ||
        entries[1].kind != MC_PLAYLIST_SMART || entries[1].sourceId != 0 || entries[1].name != "favorites" ||
        saved.entry.name != "favorites" || saved.entry.kind != MC_PLAYLIST_SMART ||
        schema.fields.size() != 1 || schema.fields[0].key != "tag:mood" ||
        schema.orders.size() != 1 || schema.orders.front() != MC_TRACK_SEARCH_ALBUM ||
        schema.TestsFor("tag:absent").size() != 1 || !schema.FindTest("tag:mood", MC_PRED_EQ) ||
        schema.FindTest("tag:", MC_PRED_EQ) || schema.FindTest("unknown", MC_PRED_EQ))
    {
        return false;
    }

    const auto update = [&] {
        submitted = false;
        try {
            const mc_playlist_create_options options { "Updated", MC_PLAYLIST_GLOBAL, 0 };
            library.UpdateSmartPlaylist(context, saved.entry.id, saved.revision, options, saved.query,
                [](mc_result, int64_t, std::string_view) {});
        }
        catch (const api::Error& error) {
            return error.Result();
        }
        return MC_OK;
    };
    if (update() != MC_ERROR_STALE_SNAPSHOT || !submitted) {
        return false;
    }
    /* an empty text operand must not become numeric zero during submission. */
    try {
        api::Predicate::Equals("rating", "");
        std::fputs("empty text accepted as rating zero\n", stderr);
        return false;
    }
    catch (const api::Error& error) {
        if (error.Result() != MC_ERROR_INVALID_ARGUMENT) {
            return false;
        }
    }
    saved.query.predicate = api::Predicate::Not(
        api::Predicate::Equals("tag:mood", std::string("x\0y", 3)));
    return update() == MC_ERROR_INVALID_ARGUMENT && !submitted;
}

int main() {
    api::Context context;
    api::Library library(static_cast<mc_library*>(nullptr));
    unsigned failures = 0;
    if (!checkSmartPlaylists(context, library)) {
        std::fprintf(stderr, "smart playlist wrapper failed to retain or submit a query\n");
        ++failures;
    }
    for (const bool fields : { true, false }) {
        unsigned calls = 0;
        bool reported = false;
        const auto complete = [&](mc_result status, auto entries, std::string_view diagnostic) {
            ++calls;
            reported = status == MC_ERROR_INTERNAL && entries.empty() && !diagnostic.empty();
        };
        if (fields) {
            context.ListCategoryFields(complete);
        }
        else {
            library.ListPlaylists(context, complete);
        }
        const char* name = "name";
        const mc_playlist_entry playlist { 1, { name, 4 }, MC_PLAYLIST_GLOBAL, 0, MC_PLAYLIST_MANUAL };
        TestFailNextAllocation();
        try {
            if (fields) {
                fieldsCallback(MC_OK, &name, 1, nullptr, callbackData);
            }
            else {
                playlistsCallback(MC_OK, &playlist, 1, nullptr, callbackData);
            }
        }
        catch (const std::bad_alloc&) {
            /* the host catches callback exceptions at the C boundary. */
        }
        if (calls != 1 || !reported) {
            std::fprintf(stderr, "%s allocation failure: %u completions, error reported=%d\n",
                fields ? "category fields" : "playlists", calls, reported);
            ++failures;
        }
    }
    return failures ? 1 : 0;
}
