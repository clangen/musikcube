#include "../../support/check.h"
#include "../../support/plugins/TestHostDispatch.h"
#include <musikcore/plugin/library.h>
#include <musikcore/plugin/playback-remote.h>
#include <musikcore/plugin/settings.h>

#include <cstdlib>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {
    bool checkServerPlaybackService(const mc_plugin_host& host, const mc_playback_remote_factory& remote) {
        /* a host that offers playback access but no audio controls must be
        rejected before the server reads either network listener's settings. */
        bool readSettings = false;
        mc_plugin_settings_service settings = MC_PLUGIN_SETTINGS_SERVICE_DEFAULT;
        settings.context = &readSettings;
        settings.read_boolean = [](void* data, const char*, bool, bool* enabled) -> mc_result {
            *static_cast<bool*>(data) = true;
            *enabled = false;
            return MC_OK;
        };
        mc_plugin_library_service library = MC_PLUGIN_LIBRARY_SERVICE_DEFAULT;
        library.library_uuid = "dac09388-9324-4c63-af33-c297f4d47af9";
        mc_plugin_playback_service playback = MC_PLUGIN_PLAYBACK_SERVICE_DEFAULT;
        playback.with_playback_async = [](void*, mc_playback_remote_access_fn, void*) -> mc_result {
            return MC_ERROR_UNSUPPORTED;
        };
        auto services = mc_plugin_services MC_PLUGIN_SERVICES_DEFAULT;
        services.host = &host;
        services.instance_dispatch = &testHostDispatch;
        services.library = &library;
        services.settings = &settings;
        services.playback = &playback;
        void* instance = nullptr;
        if (!TEST_CHECK(remote.create(remote.context, &services, &instance, nullptr) == MC_OK && instance)) {
            return false;
        }
        const auto& api = *remote.instance_api;
        const auto started = api.start(instance, nullptr);
        api.request_stop(instance);
        if (!TEST_CHECK(api.join(instance, nullptr) == MC_OK)) {
            std::abort();
        }
        api.destroy(instance);
        return TEST_CHECK(started == MC_ERROR_UNSUPPORTED && !readSettings);
    }
}

int main(int argc, char** argv) {
    if (!TEST_CHECK(argc == 2)) {
        return 1;
    }
#ifdef _WIN32
    const auto image = LoadLibraryA(argv[1]);
    const auto entry = image
        ? reinterpret_cast<mc_plugin_get_api_fn>(GetProcAddress(image, "mc_plugin_get_api"))
        : nullptr;
#else
    const auto image = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    const auto entry = image ? reinterpret_cast<mc_plugin_get_api_fn>(dlsym(image, "mc_plugin_get_api")) : nullptr;
#endif
    const mc_playback_remote_factory* factory = nullptr;
    auto host = mc_plugin_host MC_PLUGIN_HOST_DEFAULT;
    host.host_context = &factory;
    host.dispatch = &testHostDispatch;
    host.log = [](void*, mc_log_level, mc_string_view, mc_string_view) {};
    host.create_error = [](void*, mc_result, mc_string_view, mc_error**) -> mc_result {
        return MC_ERROR_INTERNAL;
    };
    host.destroy_error = [](void*, mc_error** error) {
        mc_error_destroy(error);
    };
    host.register_plugin_capability = [](void* data, const mc_plugin_capability* capability) -> mc_result {
        if (std::string_view(capability->id) == MC_PLUGIN_CAPABILITY_PLAYBACK_REMOTE) {
            *static_cast<const mc_playback_remote_factory**>(data) =
                static_cast<const mc_playback_remote_factory*>(capability->api);
        }
        return MC_OK;
    };

    auto plugin = mc_plugin_api MC_PLUGIN_API_DEFAULT;
    if (!TEST_CHECK(entry && entry(MC_PLUGIN_ABI_VERSION, &host, &plugin, nullptr) == MC_OK) ||
        !TEST_CHECK(
            plugin.required_application_abi == MC_ABI_VERSION && plugin.application_abi_version == mc_abi_version))
    {
        return 1;
    }
    void* state = nullptr;
    const bool passed = TEST_CHECK(plugin.initialize(&host, &state, nullptr) == MC_OK && factory) &&
        checkServerPlaybackService(host, *factory);
    plugin.shutdown(state);
#ifdef _WIN32
    FreeLibrary(image);
#else
    dlclose(image);
#endif
    return passed ? 0 : 1;
}
