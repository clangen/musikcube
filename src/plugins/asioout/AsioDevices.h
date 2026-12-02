/* SPDX-License-Identifier: BSD-3-Clause */

#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wrl/client.h>
#include <iasiodrv.h>

#include <musikcore/plugin/output.h>
#include <string>

namespace asio {
    class Apartment {
    public:
        Apartment() = default;
        ~Apartment();

        Apartment(const Apartment&) = delete;
        Apartment& operator=(const Apartment&) = delete;

        bool Available() const;

    private:
        HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    };

    struct Device {
        std::string name;
        CLSID clsid {};
    };

    mc_result VisitDevices(mc_output_device_fn read, void* context);
    mc_result ReadDefaultDevice(mc_output_device_fn read, void* context);
    mc_result FindDevice(mc_string_view id, Device& device);
    mc_result OpenDriver(const Device& device, Microsoft::WRL::ComPtr<IASIO>& driver);
    mc_result ProbeFormat(const Device& device, mc_audio_format& result);
}
