#include <musikcore/musikcore.h>

#include <stdio.h>
#include <stdlib.h>

static void MC_CALL connected(
    mc_result result,
    mc_remote_state state,
    const mc_error* error,
    void* data)
{
    mc_result* outcome = data;
    *outcome = state == MC_REMOTE_CONNECTED ? result : MC_ERROR_IO;
}

static void MC_CALL searched(
    mc_result result,
    mc_track_list* tracks,
    const mc_error* error,
    void* data)
{
    mc_result* outcome = data;

    if (result == MC_OK) {
        printf("%zu tracks\n", mc_track_list_get_count(tracks));
    }

    mc_track_list_destroy(&tracks);
    *outcome = result;
}

int main(int argc, char** argv) {
    if (argc != 3) {
        fputs("Usage: remote_c HOST WEBSOCKET_PORT\n", stderr);
        return 1;
    }

    char* end = NULL;
    const unsigned long port = strtoul(argv[2], &end, 10);

    if (!port || port > UINT16_MAX || *end) {
        fputs("Expected a WebSocket port from 1 to 65535.\n", stderr);
        return 1;
    }

    mc_context_options host = MC_CONTEXT_OPTIONS_DEFAULT;
    host.services = MC_SERVICE_NONE;

    mc_remote_session_options endpoint = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
    endpoint.host = argv[1];
    endpoint.websocket_port = (uint16_t) port;

    const char* password = getenv("MUSIKCORE_REMOTE_PASSWORD");

    if (password) {
        endpoint.password = password;
    }

    mc_context* context = NULL;
    mc_remote_session* session = NULL;
    mc_library* library = NULL;

    mc_request_id request = 0;
    const mc_track_search search = MC_TRACK_SEARCH_DEFAULT;
    mc_result connection = MC_ERROR_INTERNAL;
    mc_result results = MC_ERROR_INTERNAL;

    const bool passed =
        mc_context_create(&host, &context, NULL) == MC_OK &&
        mc_remote_session_create(&endpoint, &session) == MC_OK &&
        mc_remote_session_connect_async(context, session, connected, &connection, &request) == MC_OK &&
        mc_request_wait(context, request) == MC_OK &&
        connection == MC_OK &&

        mc_remote_session_open_library(session, &library) == MC_OK &&
        mc_library_open_track_search_async(context, library, &search, searched, &results, &request) == MC_OK &&
        mc_request_wait(context, request) == MC_OK &&
        results == MC_OK;

    mc_library_destroy(&library);
    mc_remote_session_destroy(&session);

    if (context && mc_context_destroy(&context) != MC_OK) {
        return 1;
    }

    if (!passed) {
        fputs("Could not query the remote library. Check the endpoint and MUSIKCORE_REMOTE_PASSWORD.\n", stderr);
        return 1;
    }

    return 0;
}
