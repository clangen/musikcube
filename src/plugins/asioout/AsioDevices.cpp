/* SPDX-License-Identifier: BSD-3-Clause */

#include "AsioDevices.h"

#include <algorithm>
#include <iterator>
#include <memory>
#include <string_view>
#include <type_traits>

namespace asio {
    using Microsoft::WRL::ComPtr;

    namespace {
        template<typename Visitor> mc_result visitDevices(Visitor visit) {
            HKEY key = nullptr;
            const auto opened = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0, KEY_READ, &key);
            if (opened != ERROR_SUCCESS) {
                return opened == ERROR_FILE_NOT_FOUND ? MC_OK : MC_ERROR_IO;
            }
            const std::unique_ptr<std::remove_pointer_t<HKEY>, decltype(&RegCloseKey)> registry { key, RegCloseKey };
            for (DWORD index = 0;; ++index) {
                wchar_t name[256] {};
                DWORD length = static_cast<DWORD>(std::size(name));
                const auto result = RegEnumKeyExW(key, index, name, &length, nullptr, nullptr, nullptr, nullptr);
                if (result == ERROR_NO_MORE_ITEMS) {
                    return MC_OK;
                }
                if (result != ERROR_SUCCESS) {
                    return MC_ERROR_IO;
                }
                wchar_t clsidText[39] {};
                DWORD bytes = sizeof(clsidText);
                Device device {};
                if (RegGetValueW(key, name, L"CLSID", RRF_RT_REG_SZ, nullptr, clsidText, &bytes) != ERROR_SUCCESS ||
                    FAILED(CLSIDFromString(clsidText, &device.clsid)))
                {
                    continue;
                }
                const auto nameSize = WideCharToMultiByte(CP_UTF8, 0, name, length, nullptr, 0, nullptr, nullptr);
                if (!nameSize) {
                    continue;
                }
                device.name.resize(nameSize);
                WideCharToMultiByte(CP_UTF8, 0, name, length, device.name.data(), nameSize, nullptr, nullptr);
                if (!visit(device)) {
                    return MC_OK;
                }
            }
        }

        void readDevice(const Device& device, mc_output_device_fn read, void* context) {
            const mc_string_view name { device.name.data(), device.name.size() };
            const mc_output_device output {
                .id = name,
                .name = name,
            };
            read(context, &output);
        }
    }

    Apartment::~Apartment() {
        if (SUCCEEDED(this->result)) {
            CoUninitialize();
        }
    }

    bool Apartment::Available() const {
        return SUCCEEDED(this->result) || this->result == RPC_E_CHANGED_MODE;
    }

    mc_result FindDevice(mc_string_view id, Device& device) {
        bool found = false;
        const auto result = visitDevices([&](const Device& candidate) {
            if (id.length && std::string_view(id.data, id.length) != candidate.name) {
                return true;
            }
            device = candidate;
            found = true;
            return false;
        });
        return result == MC_OK && !found ? MC_ERROR_NOT_FOUND : result;
    }

    mc_result OpenDriver(const Device& device, ComPtr<IASIO>& driver) {
        const auto result = CoCreateInstance(
            device.clsid, nullptr, CLSCTX_INPROC_SERVER, device.clsid, reinterpret_cast<void**>(driver.GetAddressOf()));
        if (FAILED(result)) {
            return result == REGDB_E_CLASSNOTREG ? MC_ERROR_NOT_FOUND : MC_ERROR_IO;
        }
        return driver->init(GetDesktopWindow()) ? MC_OK : MC_ERROR_IO;
    }

    mc_result VisitDevices(mc_output_device_fn read, void* context) {
        return visitDevices([&](const Device& device) {
            readDevice(device, read, context);
            return true;
        });
    }

    mc_result ReadDefaultDevice(mc_output_device_fn read, void* context) {
        Device device;
        const auto result = FindDevice({}, device);
        if (result == MC_OK) {
            readDevice(device, read, context);
        }
        return result;
    }

    mc_result ProbeFormat(const Device& device, mc_audio_format& result) {
        Apartment apartment;
        if (!apartment.Available()) {
            return MC_ERROR_IO;
        }
        ComPtr<IASIO> driver;
        const auto opened = OpenDriver(device, driver);
        if (opened != MC_OK) {
            return opened;
        }
        double rate = 0;
        long inputs = 0;
        long outputs = 0;
        if (driver->getSampleRate(&rate) != ASE_OK || !(rate >= 1 && rate <= UINT32_MAX) ||
            driver->getChannels(&inputs, &outputs) != ASE_OK || outputs <= 0)
        {
            return MC_ERROR_IO;
        }
        result = {
            .struct_size = sizeof(result),
            .sample_rate = static_cast<uint32_t>(rate),
            .channels = static_cast<uint32_t>(std::min(outputs, 2L)),
            .channel_layout = 0,
        };
        return MC_OK;
    }
}
