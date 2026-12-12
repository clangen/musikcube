#ifndef MUSIKCORE_OUTPUT_HPP
#define MUSIKCORE_OUTPUT_HPP

#include <musikcore/context.hpp>
#include <musikcore/output.h>

#include <vector>

namespace musik { namespace core { namespace api {

    /** @addtogroup cpp_output
     * @{
     */

    /** Owns a device identifier and display name. Copyable and movable. */
    struct OutputDevice {
        /** Device identifier within this driver. */
        std::string id;
        /** Device display name. */
        std::string name;
    };

    /** Owns a snapshot of the effective output configuration. Copyable and movable. */
    struct OutputConfiguration {
        /** Available driver names. */
        std::vector<std::string> drivers;
        /** The effective driver name. */
        std::string selectedDriver;
        /** Devices available on the effective driver. */
        std::vector<OutputDevice> devices;
        /** The selected device. An empty ID uses the system default. */
        OutputDevice selectedDevice;
        /** How playback moves between tracks. */
        mc_output_transport transport = MC_OUTPUT_GAPLESS;
    };

    /**
     * Return a copy of the output settings. An unavailable runtime returns an empty configuration.
     * Other failures throw Error.
     * @thread_any
     */
    inline OutputConfiguration ReadOutputConfiguration() {
        OutputConfiguration settings;
        const auto result = mc_output_read_configuration([](void* data, const mc_output_configuration* value) {
            auto& output = *static_cast<OutputConfiguration*>(data);
            output.selectedDriver = AsStringView(value->selected_driver);
            output.transport = value->transport;
            output.drivers.reserve(value->driver_count);
            for (size_t i = 0; i < value->driver_count; ++i) {
                output.drivers.emplace_back(AsStringView(value->drivers[i]));
            }

            output.devices.reserve(value->device_count);
            for (size_t i = 0; i < value->device_count; ++i) {
                const auto& device = value->devices[i];
                output.devices.push_back({ std::string(AsStringView(device.id)), std::string(AsStringView(device.name)) });
            }
            output.selectedDevice = {
                std::string(AsStringView(value->selected_device.id)),
                std::string(AsStringView(value->selected_device.name))
            };
        }, &settings);
        if (result != MC_OK && result != MC_ERROR_UNSUPPORTED) {
            throw Error(result);
        }
        return settings;
    }

    /**
     * Select an available driver by name.
     * @thread_any
     */
    inline mc_result SelectOutputDriver(std::string_view name) {
        return mc_output_select_driver({ name.data(), name.size() });
    }

    /**
     * Select a device on the active driver. An empty ID uses its default device.
     * @thread_any
     */
    inline mc_result SelectOutputDevice(std::string_view driver, std::string_view id) {
        return mc_output_select_device({ driver.data(), driver.size() }, { id.data(), id.size() });
    }

    /**
     * Apply the current output settings to local playback.
     * @thread_any
     */
    inline mc_result ReloadOutput() {
        return mc_output_reload();
    }

    /**
     * Choose gapless or crossfade playback for the next output reload.
     * @thread_any
     */
    inline mc_result SetOutputTransport(mc_output_transport transport) {
        return mc_output_set_transport(transport);
    }

    /** @} */
} } }

#endif
