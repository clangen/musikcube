#include <musikcore_native/musikcore.h>
#include <stdio.h>
#include <string.h>

static void read_path(void* data, mc_string_view path) {
    const char suffix[] = "/Frameworks/";
    const size_t length = sizeof(suffix) - 1;
    *(bool*) data = path.length >= length && !memcmp(path.data + path.length - length, suffix, length);
}

static void read_plugin(void* data, const mc_plugin_info* plugin) {
    if (plugin->enabled && plugin->id && *plugin->id && plugin->filename && *plugin->filename &&
        !strchr(plugin->filename, '/'))
    {
        ++*(size_t*) data;
    }
}

int main(int argc, char** argv) {
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_PLUGINS;
    mc_context* context = NULL;
    bool read = false;
    if (mc_path_read(MC_PATH_PLUGINS, read_path, &read) != MC_OK || !read) {
        fprintf(stderr, "missing app Frameworks directory\n");
        return 1;
    }

    /* rejecting a missing override must leave the default directory available. */
    options.plugin_directory = "missing-directory";
    if (mc_context_create(&options, &context, NULL) != MC_ERROR_INVALID_ARGUMENT || context) {
        fprintf(stderr, "unexpected result for missing plugin directory\n");
        return 1;
    }

    size_t active = 0;
    options.plugin_directory = NULL;
    if (mc_context_create(&options, &context, NULL) != MC_OK) {
        fprintf(stderr, "could not start plugin frameworks\n");
        return 1;
    }
    const mc_result result = mc_plugins_list(context, read_plugin, &active);
    if (argc == 2 && !strcmp(argv[1], "--core-only")) {
        if (mc_context_destroy(&context) != MC_OK || result != MC_OK || active != 0) {
            fprintf(stderr, "unexpected plugins when only the core is installed\n");
            return 1;
        }
        return 0;
    }

    const mc_result disable = mc_plugin_set_enabled(context, "musikcore_plugin_ffmpegdecoder", false);
    if (mc_context_destroy(&context) != MC_OK || result != MC_OK || active != 3 || disable != MC_OK) {
        fprintf(stderr, "expected three plugin frameworks, got %zu\n", active);
        return 1;
    }
    /* the same key must select the same provider in a new session. */
    options.plugin_directory = "";
    if (mc_context_create(&options, &context, NULL) != MC_OK) {
        fprintf(stderr, "could not restart plugin frameworks\n");
        return 1;
    }
    active = 0;
    const mc_result restarted = mc_plugins_list(context, read_plugin, &active);
    if (mc_context_destroy(&context) != MC_OK || restarted != MC_OK || active != 2) {
        fprintf(stderr, "unexpected active plugin count after restart: %zu\n", active);
        return 1;
    }
    return 0;
}
