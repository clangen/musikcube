#include <musikcore/musikcore.h>

#include "../../../support/check.h"
#include <string.h>

static void MC_CALL check_plugin(void* data, const mc_plugin_info* plugin) {
    const char name[] = "Null Output";
    if (strcmp(plugin->name, name) == 0) {
        *(bool*) data = true;
    }
}

static const char marker[] = "installed SDK ownership check";

static void MC_CALL observe_log(void* data, mc_log_level level, mc_string_view tag, mc_string_view text) {
    (void) level;
    (void) tag;
    if (text.length == sizeof(marker) - 1 && memcmp(text.data, marker, text.length) == 0) {
        *(bool*) data = true;
    }
}

static mc_result MC_CALL count_post(void* data) {
    ++*(unsigned*) data;
    return MC_OK;
}

int main(int argc, char** argv) {
    if (argc != 2) {
        return 1;
    }

    int result = 1;
    mc_context* tab = NULL;
    mc_context* engine = NULL;
    mc_context* duplicate = NULL;
    unsigned posts = 0;
    bool found = false;
    bool logged = false;
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    mc_context_options request = MC_CONTEXT_OPTIONS_DEFAULT;
    request.services = MC_SERVICE_NONE;
    if (!TEST_CHECK(mc_context_create(&request, &tab, NULL) == MC_OK) ||
        !TEST_CHECK(mc_context_post_async(tab, count_post, &posts) == MC_OK))
    {
        goto cleanup;
    }

    /* the executable is a file. discovery must fail after logging starts,
    release the engine reservation and leave the tab's queued work alone. */
    options.services = MC_SERVICE_ALL;
    options.flags = MC_CONTEXT_ENABLE_LOGGING;
    options.log = observe_log;
    options.log_user_data = &logged;
    options.plugin_directory = argv[0];
    if (!TEST_CHECK(mc_context_create(&options, &engine, NULL) == MC_ERROR_INVALID_ARGUMENT && !engine) ||
        !TEST_CHECK(posts == 0 && mc_context_dispatch(tab) == MC_OK && posts == 1))
    {
        goto cleanup;
    }

    /* closing the tab must leave the recovered engine and its logger usable. */
    options.plugin_directory = argv[1];
    if (!TEST_CHECK(mc_context_create(&options, &engine, NULL) == MC_OK) ||
        !TEST_CHECK(mc_plugins_list(tab, check_plugin, &found) == MC_ERROR_UNSUPPORTED && !found) ||
        !TEST_CHECK(mc_context_destroy(&tab) == MC_OK && !tab) ||
        !TEST_CHECK(mc_plugins_list(engine, check_plugin, &found) == MC_OK && found) ||
        !TEST_CHECK(mc_log_write(MC_LOG_INFO, "test", marker) == MC_OK))
    {
        goto cleanup;
    }
    while (!logged) {
        if (!TEST_CHECK(mc_context_wait_and_dispatch(engine) == MC_OK)) {
            goto cleanup;
        }
    }

    /* reverse the order. shutdown keeps the reservation until destruction. */
    if (!TEST_CHECK(mc_context_create(&request, &tab, NULL) == MC_OK) ||
        !TEST_CHECK(mc_context_post_async(tab, count_post, &posts) == MC_OK) ||
        !TEST_CHECK(mc_context_shutdown(engine) == MC_OK) ||
        !TEST_CHECK(mc_context_create(&options, &duplicate, NULL) == MC_ERROR_BUSY && !duplicate) ||
        !TEST_CHECK(mc_context_destroy(&engine) == MC_OK && !engine) ||
        !TEST_CHECK(posts == 1 && mc_context_dispatch(tab) == MC_OK && posts == 2) ||
        !TEST_CHECK(mc_context_destroy(&tab) == MC_OK && !tab))
    {
        goto cleanup;
    }
    result = 0;

cleanup:
    mc_context_destroy(&duplicate);
    mc_context_destroy(&engine);
    mc_context_destroy(&tab);
    return result;
}
