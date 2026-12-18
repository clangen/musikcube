#include "../../support/DispatchWorker.h"
#include "runtime-hardening-cases.h"
#include <musikcore/musikcore.hpp>
#include "../../support/check.h"
#include <musikcore/audio/Outputs.h>
#include <musikcore/audio/Dsp.h>
#include <musikcore/audio/Visualizer.h>
#include <musikcore/common/ServerSettings.h>
#include <musikcore/plugin/library.h>
#include <musikcore/plugin/media.h>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/support/Settings.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <exception>
#include <iterator>
#include <thread>
#include <future>
#include <barrier>

namespace runtime_tests {
    using namespace musik::core;

    bool checkServerPlaybackService() {
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLUGINS;
        api::Context context(options);
        const auto factory = plugin::FindPlaybackRemoteFactory(serverprefs::PluginGuid);
        if (!TEST_CHECK(static_cast<bool>(factory))) {
            return false;
        }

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
        auto services = factory.Services();
        services.library = &library;
        services.settings = &settings;
        services.playback = &playback;
        const auto result = factory.Invoke([&](const mc_playback_remote_factory& remote) -> mc_result {
            void* instance = nullptr;
            if (!TEST_CHECK(remote.create(remote.context, &services, &instance, nullptr) == MC_OK && instance)) {
                return MC_ERROR_INTERNAL;
            }
            const auto& api = *remote.instance_api;
            const auto started = api.start(instance, nullptr);
            api.request_stop(instance);
            if (!TEST_CHECK(api.join(instance, nullptr) == MC_OK)) {
                std::abort();
            }
            api.destroy(instance);
            return started;
        });
        return TEST_CHECK(result == MC_ERROR_UNSUPPORTED && !readSettings);
    }

#ifdef _WIN32
    bool checkWindowsPlugins() {
        const std::string_view modules[] = {
            "nullout.dll", "directsoundout.dll", "wasapiout.dll",
            "win32gdivis.dll", "win32globalhotkeys.dll", "cddadecoder.dll",
        };
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLUGINS;

        /* exercise actual DLL discovery and persisted state across plugin sessions. */
        const auto check = [&](bool enabled, bool nextEnabled) -> bool {
            api::Context context(options);
            const auto plugins = api::ListPlugins(context);
            /* Windows outputs and both remaining integrations use C factories. */
            {
                const auto outputs = audio::outputs::GetAllOutputs();
                if (!TEST_CHECK(outputs.size() == (enabled ? 3u : 0u))) {
                    return false;
                }
                if (enabled && !TEST_CHECK(std::string_view(outputs.front()->Name()) == "DirectSound" &&
                    std::string_view(outputs[1]->Name()) == "Null Output")) {
                    return false;
                }
                if (enabled && !TEST_CHECK(std::string_view(outputs.back()->Name()) == "WASAPI")) {
                    return false;
                }
                const auto providers = plugin::ListVisualizerCapabilities();
                const bool hasGdi = std::any_of(providers.begin(), providers.end(), [](const auto& provider) {
                    return provider.id == "4b0f37f7-96fe-438c-acf2-bbdd53ce1ddf";
                });
                if (!TEST_CHECK(hasGdi == enabled) ||
                    !TEST_CHECK(static_cast<bool>(plugin::FindPlaybackRemoteFactory(
                        "e2678930-ecd4-43b8-85e0-e41d634445b2")) == enabled)) {
                    return false;
                }
                const auto visualizers = api::ListVisualizers(context);
                if (!TEST_CHECK((std::find(visualizers.begin(), visualizers.end(), "GdiVis") != visualizers.end()) == enabled)) {
                    return false;
                }
            }
            for (const auto module : modules) {
                const auto matches = [module](const api::PluginInfo& item) {
                    return std::filesystem::path(item.filename).filename().string() == module;
                };
                const auto plugin = std::find_if(plugins.begin(), plugins.end(), matches);
                if (plugin == plugins.end() || plugin->id.empty() == enabled || plugin->name.empty() == enabled ||
                    plugin->version.empty() == enabled ||
                    plugin->enabled != enabled || std::count_if(plugins.begin(), plugins.end(), matches) != 1)
                {
                    std::fprintf(stderr, "Unexpected Windows plugin catalog entry for %s\n", module.data());
                    return false;
                }
                if (enabled != nextEnabled &&
                    !TEST_CHECK(api::SetPluginEnabled(context, plugin->filename, nextEnabled) == MC_OK))
                {
                    return false;
                }
            }
            return TEST_CHECK(context.Close() == MC_OK);
        };
        return check(true, false) && check(false, true) && check(true, true);
    }
#endif

    /* rejecting a directory before first discovery must not pin the default
    directory as a side effect of rollback. a later valid custom root must work. */
    bool checkPluginDirectory() {
        const auto directory = std::filesystem::u8path(api::ReadPath(MC_PATH_DATA)) / "custom-plugins";
        const auto encoded = directory.u8string();
        const std::string path(reinterpret_cast<const char*>(encoded.data()), encoded.size());
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLUGINS;
        options.plugin_directory = path.c_str();
        mc_context* failed = nullptr;
        if (!TEST_CHECK(mc_context_create(&options, &failed, nullptr) == MC_ERROR_INVALID_ARGUMENT && !failed)) {
            return false;
        }
        std::filesystem::create_directories(directory);
        api::Context recovered(options);
        return TEST_CHECK(recovered.Services() == MC_SERVICE_PLUGINS) && TEST_CHECK(recovered.Close() == MC_OK);
    }

    /* public visualizer APIs work with Plugins alone. session shutdown must hide
    and release providers before a disabled replacement session rediscovers them. */
    bool checkVisualizerSession() {
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLUGINS;
        const auto marker = std::filesystem::u8path(api::ReadPath(MC_PATH_DATA)) / "visualizer-lifecycle.txt";
        std::filesystem::remove(marker);
        api::Context context(options);
        size_t count = 0;
        const auto read = [](void* data, const mc_string_view*, size_t size) {
            *static_cast<size_t*>(data) = size;
        };
        bool visible = true;
        if (!TEST_CHECK(mc_visualizer_is_visible(context.Get(), nullptr) == MC_ERROR_INVALID_ARGUMENT) ||
            !TEST_CHECK(mc_visualizer_is_visible(context.Get(), &visible) == MC_OK && !visible) ||
            !TEST_CHECK(mc_visualizer_list(context.Get(), read, &count) == MC_OK && count == 1) ||
            !TEST_CHECK(CallFromTestWorker(context.Get(), [&] { return mc_visualizer_show(context.Get(), 0); }) == MC_OK) ||
            !TEST_CHECK(mc_visualizer_is_visible(context.Get(), &visible) == MC_OK && visible))
        {
            return false;
        }
        /* visibility reads must finish while the owner waits, without an
        owner-thread dispatch, and may overlap normal show/hide controls. */
        std::promise<bool> queried;
        auto result = queried.get_future();
        std::thread query([&] {
            queried.set_value(audio::vis::HasAudioConsumers());
        });
        if (result.wait_for(std::chrono::seconds(2)) != std::future_status::ready) {
            std::abort();
        }
        query.join();
        if (!TEST_CHECK(result.get())) {
            return false;
        }
        std::barrier visibilityStep(2);
        std::thread reader([&] {
            for (unsigned i = 0; i < 64; ++i) {
                visibilityStep.arrive_and_wait();
                (void) audio::vis::HasAudioConsumers();
                visibilityStep.arrive_and_wait();
            }
        });
        bool controlsOk = true;
        for (unsigned i = 0; i < 64; ++i) {
            visibilityStep.arrive_and_wait();
            controlsOk = (mc_visualizer_hide(context.Get()) == MC_OK) && controlsOk;
            controlsOk = (mc_visualizer_show(context.Get(), 0) == MC_OK) && controlsOk;
            visibilityStep.arrive_and_wait();
        }
        reader.join();
        if (!TEST_CHECK(controlsOk) || !TEST_CHECK(mc_visualizer_is_visible(context.Get(), &visible) == MC_OK && visible)) {
            return false;
        }
        /* discard the stress-test hide events before checking final teardown. */
        std::ofstream(marker, std::ios::trunc).close();
        const float samples[1024] {};
        const mc_pcm_view pcm {
            .data = samples,
            .frame_count = 512,
            .format = {
                .sample_rate = 44100,
                .channels = 2,
                .channel_layout = 0,
            },
        };
        if (!TEST_CHECK(mc_visualizer_set_spectrum_enabled(context.Get(), true) == MC_OK)) {
            return false;
        }
        musik::core::audio::vis::DeliverAudio(pcm);

        /* the meter must read a published frame even when the host loop is idle. */
        std::array<float, MC_VISUALIZER_SPECTRUM_BINS> bins {};
        uint32_t rate = 0;
        const auto readSpectrum = [&](const mc_context* owner) {
            return mc_visualizer_read_spectrum(owner, bins.data(), bins.size(), &rate);
        };
        auto tabOptions = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        tabOptions.services = MC_SERVICE_NONE;
        api::Context tab(tabOptions);
        if (!TEST_CHECK(readSpectrum(nullptr) == MC_ERROR_INVALID_ARGUMENT) ||
            !TEST_CHECK(readSpectrum(tab.Get()) == MC_ERROR_UNSUPPORTED && rate == 0))
        {
            return false;
        }
        mc_result frame = MC_ERROR_INTERNAL;
        std::thread meter([&] { frame = readSpectrum(context.Get()); });
        meter.join();
        if (!TEST_CHECK(frame == MC_OK && rate == pcm.format.sample_rate)) {
            return false;
        }
        const auto plugins = api::ListPlugins(context);
        const auto plugin = std::find_if(plugins.begin(), plugins.end(), [](const auto& item) {
            return item.name == "RuntimeVisualizer";
        });
        if (!TEST_CHECK(plugin != plugins.end()) || !TEST_CHECK(api::SetPluginEnabled(context, plugin->filename, false) == MC_OK)) {
            return false;
        }
        if (!TEST_CHECK(musik::core::audio::vis::HasAudioConsumers()) ||
            !TEST_CHECK(context.Shutdown() == MC_OK) ||
            !TEST_CHECK([&] { std::ifstream in(marker); std::string events; in >> events; return events == "PSHR"; }()) ||
            !TEST_CHECK(readSpectrum(context.Get()) == MC_ERROR_BUSY) ||
            !TEST_CHECK(mc_visualizer_hide(context.Get()) == MC_ERROR_BUSY) ||
            !TEST_CHECK(mc_visualizer_is_visible(context.Get(), &visible) == MC_ERROR_BUSY) ||
            !TEST_CHECK(context.Close() == MC_OK))
        {
            return false;
        }
        api::Context reopened(options);
        count = 99;
        return TEST_CHECK(mc_visualizer_list(reopened.Get(), read, &count) == MC_OK && count == 0) &&
            TEST_CHECK(mc_visualizer_show(reopened.Get(), 0) == MC_ERROR_NOT_FOUND);
    }

    /* validate the SDK break through actual module discovery, then exercise
    create-before-open ownership through the environment and shared core path. */
    bool checkStreamSdkContract() {
        const auto directory = api::ReadPath(MC_PATH_DATA);
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLUGINS;
        api::Context context(options);

        const auto path = std::filesystem::u8path(directory) / "not-opened-yet.bin";
        const auto encoded = path.u8string();
        const std::string filename(reinterpret_cast<const char*>(encoded.data()), encoded.size());
        const auto& media = musik::core::plugin::Media();
        /* invalid encoder requests must fail before any factory can create one. */
        mc_encoder invalid = MC_ENCODER_DEFAULT;
        if (!TEST_CHECK(media.create_encoder(media.context, nullptr, &invalid, nullptr) ==
                MC_ERROR_INVALID_ARGUMENT) ||
            !TEST_CHECK(media.create_encoder(media.context, ".mp3", nullptr, nullptr) ==
                MC_ERROR_INVALID_ARGUMENT) ||
            !TEST_CHECK(media.create_encoder(media.context, nullptr, &invalid, nullptr) ==
                MC_ERROR_INVALID_ARGUMENT))
        {
            return false;
        }
        const char* pathView = filename.c_str();
        const auto writeFlags = MC_STREAM_OPEN_WRITE | MC_STREAM_OPEN_CREATE | MC_STREAM_OPEN_TRUNCATE;
        mc_stream source = MC_STREAM_DEFAULT;
        if (!TEST_CHECK(media.create_stream(media.context, pathView, &source, nullptr) == MC_OK)) {
            return false;
        }
        /* Stop before open must prevent side effects even for writable media. */
        source.api->interrupt(source.instance);
        auto status = source.api->open(source.instance, pathView, writeFlags, nullptr);
        source.api->destroy(source.instance);
        if (!TEST_CHECK(status == MC_ERROR_CANCELLED && !std::filesystem::exists(path))) {
            return false;
        }

        source = MC_STREAM_DEFAULT;
        if (!TEST_CHECK(media.create_stream(media.context, pathView, &source, nullptr) == MC_OK)) {
            return false;
        }
        const char bytes[] = "media";
        size_t written = 0;
        /* an encoder's writable sink must not be probed as a decoder input. */
        mc_decoder codec = MC_DECODER_DEFAULT;
        const bool saved = source.api->open(source.instance, pathView, writeFlags, nullptr) == MC_OK &&
            media.create_decoder(media.context, &source, &codec, nullptr) == MC_ERROR_UNSUPPORTED &&
            !codec.instance && source.api->write(source.instance, bytes, sizeof(bytes), &written, nullptr) == MC_OK &&
            written == sizeof(bytes) && source.api->close(source.instance) == MC_OK;
        source.api->destroy(source.instance);
        if (!TEST_CHECK(saved && std::filesystem::file_size(path) == sizeof(bytes))) {
            return false;
        }

        /* exercise nested factory selection and interruption before child open;
        a local-file fallback cannot open the virtual subsong URI. */
        const auto checkNested = [&](const char* prefix, const char* name) -> bool {
            const auto child = std::filesystem::u8path(directory) / name;
            std::filesystem::copy_file(path, child);
            const auto childEncoded = child.u8string();
            const std::string uri = std::string(prefix) + "://0/" +
                std::string(reinterpret_cast<const char*>(childEncoded.data()), childEncoded.size());
            const char* view = uri.c_str();
            for (bool cancel : { false, true }) {
                mc_stream nested = MC_STREAM_DEFAULT;
                if (!TEST_CHECK(media.create_stream(media.context, view, &nested, nullptr) == MC_OK)) {
                    return false;
                }
                if (cancel) {
                    nested.api->interrupt(nested.instance);
                }
                const auto opened = nested.api->open(nested.instance, view, MC_STREAM_OPEN_READ, nullptr);
                nested.api->destroy(nested.instance);
                if (!TEST_CHECK(opened == (cancel ? MC_ERROR_CANCELLED : MC_OK))) {
                    return false;
                }
            }
            return true;
        };
#ifdef TEST_STREAM_gmedecoder
        if (!TEST_CHECK(bool(musik::core::plugin::FindIndexerSourceFactory("org.musikcube.decoder.gme"))) ||
            !checkNested("gme", "nested.spc")) {
            return false;
        }
#endif
#ifdef TEST_STREAM_openmptdecoder
        if (!TEST_CHECK(bool(musik::core::plugin::FindIndexerSourceFactory("org.musikcube.decoder.openmpt"))) ||
            !checkNested("libopenmpt", "nested.mod")) {
            return false;
        }
#endif
        return TEST_CHECK(context.Close() == MC_OK);
    }

    /* shutdown retires pending work and invalidates handles before reopening. */
    bool checkCaches() {
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_ALL;
        unsigned completions = 0;
        mc_result completed = MC_ERROR_BUSY;
        api::Context context(options);
        auto playback = context.GetPlayback();
        const auto& media = musik::core::plugin::Media();
        mc_encoder encoder = MC_ENCODER_DEFAULT;
        constexpr char format[] = "runtime-fixture-unsupported-codec";
        if (!TEST_CHECK(media.create_encoder(media.context, format, &encoder,
                nullptr) == MC_ERROR_UNSUPPORTED)) {
            return false;
        }
        context.OpenTrackSearch({}, [&](mc_result status, api::TrackList, std::string_view) {
            ++completions;
            completed = status;
        });
        if (!TEST_CHECK(context.Shutdown() == MC_OK) ||
            !TEST_CHECK(completions == 1 && (completed == MC_OK || completed == MC_ERROR_CANCELLED)) ||
            !TEST_CHECK(!playback.State()) || !TEST_CHECK(context.Close() == MC_OK))
        {
            return false;
        }
        api::Context reopened(options);
        return TEST_CHECK(reopened.Shutdown() == MC_OK) && TEST_CHECK(reopened.Close() == MC_OK);
    }
}
