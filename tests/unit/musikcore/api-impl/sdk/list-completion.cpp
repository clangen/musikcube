#include <musikcore/musikcore.hpp>
#include <cstdio>
#include <new>

void TestFailNextAllocation();

namespace {
    mc_category_fields_completion_fn fieldsCallback;
    mc_playlist_list_completion_fn playlistsCallback;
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

mc_result MC_CALL mc_context_create(const mc_context_options*, mc_context**, mc_error**) { return MC_OK; }
mc_result MC_CALL mc_context_destroy(mc_context**) { return MC_OK; }
void MC_CALL mc_library_destroy(mc_library**) {}
void MC_CALL mc_error_destroy(mc_error**) {}
mc_string_view MC_CALL mc_error_get_message(const mc_error*) { return {}; }

int main() {
    namespace api = musik::core::api;
    api::Context context;
    api::Library library(static_cast<mc_library*>(nullptr));
    unsigned failures = 0;
    for (const bool fields : { true, false }) {
        unsigned calls = 0;
        bool reported = false;
        const auto complete = [&](mc_result status, auto entries, std::string_view diagnostic) {
            ++calls;
            reported = status == MC_ERROR_INTERNAL && entries.empty() && !diagnostic.empty();
        };
        if (fields) {
            api::ListCategoryFields(context, complete);
        }
        else {
            api::ListPlaylists(context, library, complete);
        }
        const mc_string_view name { "name", 4 };
        const mc_playlist_entry playlist { 1, name, MC_PLAYLIST_GLOBAL, 0 };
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
