#include <musikcore/equalizer.hpp>
#include <musikcore/output.hpp>
#include <musikcore/plugins.hpp>
#include <musikcore/visualizer.hpp>

#include <algorithm>
#include <iomanip>
#include <iostream>

namespace api = musik::core::api;

namespace {
    void printSetting(const api::SettingField& field) {
        std::cout << "    " << field.key << " = ";

        if (const auto* text = std::get_if<std::string>(&field.value)) {
            std::cout << std::quoted(*text);

            if (!field.choices.empty()) {
                std::cout << "  (choices";

                for (const auto& choice : field.choices) {
                    std::cout << " " << std::quoted(choice);
                }

                std::cout << ")";
            }
            else if (!field.allowEmpty) {
                std::cout << "  (required)";
            }
        }
        else if (const auto* enabled = std::get_if<bool>(&field.value)) {
            std::cout << (*enabled ? "true" : "false");
        }
        else {
            const auto precision = std::cout.precision();
            std::cout << std::fixed << std::setprecision(field.precision);
            std::visit([](const auto& value) { std::cout << value; }, field.value);
            std::cout << "  (range " << field.minimum << " to " << field.maximum << ")";
            std::cout << std::defaultfloat << std::setprecision(precision);
        }

        std::cout << '\n';
    }

    void printSettings(api::Context& context, const std::string& driver, const std::vector<api::PluginInfo>& plugins) {
        /* output drivers use their plugin's display name. settings are read by plugin ID. */
        const auto plugin = std::find_if(plugins.begin(), plugins.end(), [&](const auto& item) {
            return !item.id.empty() && item.name == driver;
        });

        if (plugin == plugins.end()) {
            std::cout << "  Settings    Plugin unavailable\n";
            return;
        }

        const auto settings = api::ReadPluginSettings(context, plugin->id);

        if (!settings || settings->empty()) {
            std::cout << "  Settings    None exposed\n";
            return;
        }

        std::cout << "  Settings    " << settings->size() << '\n';

        for (const auto& field : *settings) {
            printSetting(field);
        }
    }

    void MC_CALL printDevices(void*, const mc_output_configuration* output) {
        const auto& selected = output->selected_device;
        std::cout << "  Selection   " << (*selected.id ? selected.name : "System default") << '\n';
        std::cout << "  Devices     " << output->device_count << '\n';

        for (size_t i = 0; i < output->device_count; ++i) {
            const auto& device = output->devices[i];
            std::cout << "    " << i + 1 << ". " << device.name << "  [" << device.id << "]\n";
        }
    }

    void printOutputs(api::Context& context) {
        const auto output = api::ReadOutputConfiguration(context);
        const auto plugins = api::ListPlugins(context);

        std::cout << "AUDIO OUTPUT  /  " << output.drivers.size() << " drivers\n"
                  << "Transport     " << (output.transport == MC_OUTPUT_CROSSFADE ? "Crossfade" : "Gapless") << '\n';

        for (const auto& driver : output.drivers) {
            std::cout << "\n" << driver << (driver == output.selectedDriver ? "  [active]" : "") << '\n';

            /* inspect even inactive drivers without changing the listener's selection. */
            const auto status = mc_output_read_driver_configuration(context.Get(), driver.c_str(), printDevices, nullptr);

            if (status != MC_OK) {
                std::cout << "  Devices     Unavailable (" << api::Error(status).what() << ")\n";
            }

            try {
                printSettings(context, driver, plugins);
            }
            catch (const api::Error& error) {
                std::cout << "  Settings    Unavailable (" << error.what() << ")\n";
            }
        }
    }

    void printEqualizer(api::Context& context) {
        const auto equalizer = api::ReadEqualizer(context);

        if (!equalizer) {
            std::cout << "\nEQUALIZER  /  unavailable\n";
            return;
        }

        std::cout << "\nEQUALIZER  /  " << (equalizer->enabled ? "enabled" : "disabled") << '\n';

        for (size_t i = 0; i < MC_EQUALIZER_BAND_COUNT; ++i) {
            const auto& band = equalizer->bands[i];
            std::cout << std::setw(6) << band.frequency << " Hz " << std::setw(5) << band.gain << " dB";

            if ((i + 1) % 3 == 0 || i + 1 == MC_EQUALIZER_BAND_COUNT) {
                std::cout << '\n';
            }
            else {
                std::cout << "   |";
            }
        }
    }
}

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

        printOutputs(context);
        printEqualizer(context);

        const auto visualizers = api::ListVisualizers(context);
        std::cout << "\nVISUALIZERS  /  " << visualizers.size() << '\n';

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
