#include <musikcore/musikcore.h>
#include "../../../support/check.h"
#include <stdlib.h>

static void MC_CALL connected(mc_result result, mc_remote_state state, const mc_error* error, void* data) {
    (void) error;
    *(bool*) data = result == MC_OK && state == MC_REMOTE_CONNECTED;
}

/* control the server without creating a local playback engine. */
int main(int argc, char** argv) {
    if (argc != 2) {
        return 1;
    }
    char* end = NULL;
    const unsigned long port = strtoul(argv[1], &end, 10);
    if (*end || !port || port > UINT16_MAX) {
        return 1;
    }

    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_NONE;
    mc_remote_session_options endpoint = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
    endpoint.host = "127.0.0.1";
    endpoint.websocket_port = (uint16_t) port;
    endpoint.password = getenv("MUSIKCORE_REMOTE_PASSWORD");

    int result = 1;
    mc_context* context = NULL;
    mc_remote_session* session = NULL;
    mc_library* library = NULL;
    mc_playback* playback = NULL;
    mc_request_id request = 0;
    bool ready = false;
    mc_playback_status status = MC_PLAYBACK_STATUS_DEFAULT;
    mc_playback_state state = MC_PLAYBACK_STATE_DEFAULT;
    if (!TEST_CHECK(mc_context_create(&options, &context, NULL) == MC_OK) ||
        !TEST_CHECK(mc_remote_session_create(&endpoint, &session) == MC_OK) ||
        !TEST_CHECK(mc_remote_session_connect_async(context, session, connected, &ready, &request) == MC_OK) ||
        !TEST_CHECK(mc_request_wait(context, request) == MC_OK && ready) ||
        !TEST_CHECK(mc_remote_session_open_library(session, &library) == MC_OK) ||
        !TEST_CHECK(mc_context_set_library(context, library) == MC_OK) ||
        !TEST_CHECK(
            mc_context_configure_playback_destination(context, MC_PLAYBACK_DESTINATION_REMOTE, NULL) == MC_OK) ||
        !TEST_CHECK(mc_context_get_playback(context, &playback) == MC_OK))
    {
        goto cleanup;
    }
    do {
        if (!TEST_CHECK(mc_playback_get_status(playback, &status) == MC_OK) ||
            !TEST_CHECK(status.destination == MC_PLAYBACK_DESTINATION_REMOTE) ||
            !TEST_CHECK(status.availability != MC_PLAYBACK_UNAVAILABLE))
        {
            goto cleanup;
        }
    } while (status.availability == MC_PLAYBACK_CONNECTING && mc_context_wait_and_dispatch(context) == MC_OK);

    if (!TEST_CHECK(status.availability == MC_PLAYBACK_READY) ||
        !TEST_CHECK(mc_playback_get_state(playback, &state) == MC_OK && state.volume == 0.75) ||
        !TEST_CHECK(mc_playback_set_volume(playback, 0.25) == MC_OK))
    {
        goto cleanup;
    }
    while (state.volume != 0.25) {
        if (!TEST_CHECK(mc_context_wait_and_dispatch(context) == MC_OK) ||
            !TEST_CHECK(mc_playback_get_state(playback, &state) == MC_OK))
        {
            goto cleanup;
        }
    }
    result = 0;

cleanup:
    mc_playback_destroy(&playback);
    mc_library_destroy(&library);
    mc_remote_session_destroy(&session);
    return mc_context_destroy(&context) == MC_OK ? result : 1;
}
