#include <musikcore/equalizer.hpp>
#include <musikcore/output.hpp>
#include <musikcore/visualizer.hpp>

#include <iostream>

namespace api = musik::core::api;

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: audio_cpp PLUGIN_DIRECTORY\n";
        return 1;
    }

    try {
        /* open the local playback service to inspect the listener's audio setup. */
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLAYBACK;
        options.flags = MC_CONTEXT_START_LOCAL;
        options.plugin_directory = argv[1];
        api::Context context(options);

        const auto output = api::ReadOutputConfiguration();
        std::cout << "Output driver: " << output.selectedDriver << '\n';
        std::cout << "Device: " << (output.selectedDevice.id.empty()
            ? "System default" : output.selectedDevice.name) << '\n';

        /* each band includes its center frequency, so the app can label its sliders. */
        if (const auto equalizer = api::ReadEqualizer()) {
            std::cout << (equalizer->enabled ? "Equalizer enabled\n" : "Equalizer disabled\n");
            for (const auto& band : equalizer->bands) {
                std::cout << "  " << band.frequency << " Hz: " << band.gain << " dB\n";
            }
        }

        const auto visualizers = api::ListVisualizers();
        std::cout << "Available visualizers: " << visualizers.size() << '\n';
        for (const auto& name : visualizers) {
            std::cout << "  " << name << '\n';
        }

        return 0;
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
