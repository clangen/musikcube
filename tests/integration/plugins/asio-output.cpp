#include "../../support/plugins/TestHostDispatch.h"
#include <windows.h>
#include <musikcore/plugin.h>
#include <musikcore/plugin/services.h>
#include <plugins/OutputContract.h>

#include <string>
#include <string_view>

namespace {
    using output_contract::Require;
    const mc_output_factory* factory = nullptr;
    constexpr char MissingDriver[] = "musikcube-integration-test-no-such-ASIO-driver";
    constexpr mc_string_view missingDriver { MissingDriver, sizeof(MissingDriver) - 1 };

    mc_result MC_CALL registerCapability(void*, const mc_plugin_capability* capability) {
        const std::string_view id(capability->id);
        if (id == MC_PLUGIN_CAPABILITY_OUTPUT) {
            factory = static_cast<const mc_output_factory*>(capability->api);
        }
        return MC_OK;
    }

    void MC_CALL logMessage(void*, mc_log_level, mc_string_view, mc_string_view) {
    }
    mc_result MC_CALL createError(void*, mc_result, mc_string_view, mc_error**) {
        return MC_ERROR_INTERNAL;
    }
    void MC_CALL destroyError(void*, mc_error**) {
    }

    void MC_CALL readDevice(void*, const mc_output_device* device) {
        Require(device->id && *device->id && device->name && *device->name, "driver has a stable ID and label");
    }

    void checkDriver(const mc_plugin_services& services, const char* device, const mc_audio_format& format) {
        mc_output_options options = MC_OUTPUT_OPTIONS_DEFAULT;
        options.format = format;
        options.device_id = device;
        options.queue_capacity_frames = 1;
        output_contract::Check(*factory, &services, options);

        void* instance = nullptr;
        Require(factory->create(factory->context, &services, &instance, nullptr) == MC_OK, "create output");
        const auto& api = *factory->instance_api;
        output_contract::Completion completion;
        mc_output_callbacks callbacks = MC_OUTPUT_CALLBACKS_DEFAULT;
        callbacks.context = &completion;
        callbacks.completed = output_contract::Completed;
        callbacks.ready = output_contract::Ready;
        Require(api.prepare(instance, &options, &callbacks, nullptr) == MC_OK, "prepare output");
        Require(api.pause(instance) == MC_OK, "pause before queueing");
        float silence[2] {};
        mc_output_buffer buffer = MC_OUTPUT_BUFFER_DEFAULT;
        buffer.token = 1;
        buffer.pcm = {
            .data = silence,
            .frame_count = 1,
            .format = format,
        };
        Require(api.queue_audio_buffer(instance, &buffer) == MC_OK, "queue PCM while paused");
        buffer.token = 2;
        Require(api.queue_audio_buffer(instance, &buffer) == MC_ERROR_QUEUE_FULL, "enforce queue capacity");
        Require(api.drain(instance, nullptr) == MC_ERROR_IN_FLIGHT, "paused drain returns immediately");
        Require(api.flush(instance) == MC_OK, "flush paused stream");
        Require(completion.count == 1 && completion.token == 1 && completion.result == MC_ERROR_CANCELLED,
            "flush cancels exactly the accepted token");
        Require(api.queue_audio_buffer(instance, &buffer) == MC_OK, "queue after flush");
        Require(api.resume(instance) == MC_OK && api.drain(instance, nullptr) == MC_OK, "drain after resuming");
        Require(completion.count == 2 && completion.token == 2 && completion.result == MC_OK,
            "complete the resumed token once");
        Require(api.stop(instance) == MC_OK, "stop driver");
        options.device_id = MissingDriver;
        Require(api.prepare(instance, &options, &callbacks, nullptr) == MC_ERROR_NOT_FOUND,
            "an unknown driver does not reopen the previous device");
        Require(api.stop(instance) == MC_OK, "stop after failed prepare");
        api.destroy(instance);
    }
}

int main(int argc, char** argv) {
    Require(argc == 2 || argc == 3, "plugin path and optional driver name supplied");
    const auto library = LoadLibraryA(argv[1]);
    Require(library != nullptr, "load plugin");
    const auto entry = reinterpret_cast<mc_plugin_get_api_fn>(GetProcAddress(library, "mc_plugin_get_api"));
    Require(entry != nullptr, "find plugin entry point");
    mc_plugin_host host = MC_PLUGIN_HOST_DEFAULT;
    host.dispatch = &testHostDispatch;
    host.log = logMessage;
    host.create_error = createError;
    host.destroy_error = destroyError;
    host.register_plugin_capability = registerCapability;
    mc_plugin_api plugin = MC_PLUGIN_API_DEFAULT;
    Require(entry(MC_PLUGIN_ABI_VERSION, &host, &plugin, nullptr) == MC_OK, "negotiate ABI");
    void* state = nullptr;
    Require(plugin.initialize(&host, &state, nullptr) == MC_OK && factory, "register output");
    const std::string driver = argc == 3 ? argv[2] : "";
    Require(factory->visit_devices(factory->context, readDevice, nullptr) == MC_OK,
        "enumerate drivers without opening them");
    const auto defaultResult = factory->read_default_device(factory->context, readDevice, nullptr);
    Require(defaultResult == MC_OK || defaultResult == MC_ERROR_NOT_FOUND, "query default driver registration");

    mc_plugin_services services = MC_PLUGIN_SERVICES_DEFAULT;
    services.instance_dispatch = &testHostDispatch;
    void* instance = nullptr;
    Require(factory->create(factory->context, &services, &instance, nullptr) == MC_OK, "create unopened output");
    const auto& api = *factory->instance_api;
    mc_audio_format format = MC_AUDIO_FORMAT_DEFAULT;
    Require(api.get_default_format(instance, missingDriver, &format) == MC_ERROR_NOT_FOUND,
        "reject an unknown driver");
    const mc_string_view device { driver.data(), driver.size() };
    if (!driver.empty()) {
        const auto result = api.get_default_format(instance, device, &format);
        std::printf("probe %s: %d (%u Hz, %u channels)\n", driver.c_str(), result, format.sample_rate, format.channels);
        Require(result == MC_OK, "probe requested driver");
    }
    Require(api.stop(instance) == MC_OK, "stop unopened output");
    api.destroy(instance);
    if (!driver.empty()) {
        checkDriver(services, driver.c_str(), format);
    }
    plugin.shutdown(state);
    FreeLibrary(library);
}
