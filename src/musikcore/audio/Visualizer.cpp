//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include "pch.hpp"
#include "Visualizer.h"

#include <musikcore/api-impl/common/error.h>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/api-impl/sdk/context-internal.h>
#include <musikcore/support/Common.h>
#include <musikcore/visualizer.h>
#include <musikcore/log.h>

#include <algorithm>
#include <kiss_fftr.h>
#include <cmath>

#define FFT_N (2 * MC_VISUALIZER_SPECTRUM_BINS)
#define PI 3.14159265358979323846
#include <atomic>
#include <array>
#include <cctype>
#include <string_view>
#include <stdexcept>

using namespace musik::core;
using namespace musik::core::audio;

namespace {
    /* Keep registry entries alive while playback workers use borrowed pointers. */
    struct Visualizer {
        using Factory = ffi::PluginRegistry::Capability<mc_visualizer_factory>;

        Visualizer(Factory factory, const std::string& pluginName)
        : factory(std::move(factory))
        , settings(plugin::SettingsService(pluginName))
        , directory(GetDataDirectory())
        , services(this->factory.Services()) {
            services.settings = &settings;
            services.media = &plugin::Media();
            services.audio_scratch = &plugin::AudioScratch();
            services.data_directory = directory.c_str();
            const auto status = this->factory.Invoke([&](const auto& table) {
                name.assign(table.name);
                inputs = table.inputs;
                api = table.instance_api;
                return table.create(table.context, &services, &instance, nullptr);
            });
            if (status != MC_OK || !instance) {
                if (instance && api) {
                    api->destroy(instance);
                    instance = nullptr;
                }
                throw std::runtime_error("visualizer creation failed");
            }
        }

        ~Visualizer() {
            if (instance) {
                factory.Invoke([&](const auto&) {
                    api->destroy(instance);
                    return MC_OK;
                });
            }
        }

        Factory factory;
        mc_plugin_settings_service settings = MC_PLUGIN_SETTINGS_SERVICE_DEFAULT;
        std::string directory;
        mc_plugin_services services = MC_PLUGIN_SERVICES_DEFAULT;
        std::string name;
        mc_visualizer_inputs inputs = 0;
        const mc_plugin_visualizer_vtable* api = nullptr;
        void* instance = nullptr;
    };

    std::vector<std::unique_ptr<Visualizer>> visualizers;
    std::atomic<Visualizer*> selectedVisualizer { nullptr };
    bool initialized = false;
    std::atomic<bool> spectrumEnabled { false };
    std::atomic<uint64_t> spectrumVersion { 0 };
    std::atomic<uint64_t> enabledVersion { 0 };
    std::atomic<uint32_t> spectrumSampleRate { 0 };
    std::array<std::atomic<float>, MC_VISUALIZER_SPECTRUM_BINS> spectrum {};
    static_assert(std::atomic<float>::is_always_lock_free);

    std::string normalizedName(const Visualizer& visualizer) {
        std::string name = visualizer.name;
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
            return std::tolower(c);
        });
        return name;
    }

    void initializeVisualizers() {
        if (initialized) {
            return;
        }

        std::vector<std::unique_ptr<Visualizer>> discovered;
        for (const auto& provider : plugin::ListVisualizerCapabilities()) {
            try {
                const auto& [factory] = provider.capabilities;
                discovered.push_back(std::make_unique<Visualizer>(factory, provider.name));
            }
            catch (const std::exception&) {
                /* one unavailable visualizer must not hide the others. */
            }
        }
        std::sort(discovered.begin(), discovered.end(), [](const auto& left, const auto& right) {
            return normalizedName(*left) < normalizedName(*right);
        });
        visualizers = std::move(discovered);
        initialized = true;
    }
}

namespace {
    /* whether the selected plugin needs FFT input in addition to raw PCM. */
    bool pluginNeedsSpectrum() {
        const auto* selected = selectedVisualizer.load();
        return selected && (selected->inputs & MC_VISUALIZER_INPUT_SPECTRUM);
    }

    /* borrowed PCM goes directly to the selected plugin; no application PCM cache exists. */
    void deliverPluginPcm(const mc_pcm_view& pcm) noexcept {
        auto* selected = selectedVisualizer.load();
        if (selected && (selected->inputs & MC_VISUALIZER_INPUT_PCM)) {
            try {
                selected->factory.Invoke([&](const auto&) {
                    return selected->api->write_pcm(selected->instance, &pcm);
                });
            }
            catch (...) {
            }
        }
    }

    /* deliver FFT bins to the selected plugin, independently of the application meter. */
    void deliverPluginSpectrum(const float* bins, size_t count, uint32_t sampleRate) noexcept {
        auto* selected = selectedVisualizer.load();
        if (selected && (selected->inputs & MC_VISUALIZER_INPUT_SPECTRUM)) {
            try {
                selected->factory.Invoke([&](const auto&) {
                    return selected->api->write_spectrum(selected->instance, bins, count, sampleRate);
                });
            }
            catch (...) {
            }
        }
    }

    /* application opt-in for mc_visualizer_read_spectrum(), independent of plugins. */
    bool spectrumCaptureEnabled() {
        return spectrumEnabled.load(std::memory_order_acquire);
    }

    /* cache one FFT snapshot for application readers; this does not call a plugin. */
    void publishSpectrumMeter(const float* bins, uint32_t sampleRate) {
        auto version = spectrumVersion.load(std::memory_order_relaxed);
        /* Concurrent crossfade workers skip a frame when another writer is active. */
        if ((version & 1) || !spectrumVersion.compare_exchange_strong(version, version + 1, std::memory_order_acq_rel))
        {
            return;
        }
        spectrumSampleRate.store(sampleRate, std::memory_order_relaxed);
        for (size_t i = 0; i < spectrum.size(); ++i) {
            spectrum[i].store(bins[i], std::memory_order_relaxed);
        }
        spectrumVersion.store(version + 2, std::memory_order_release);
    }

}

mc_result MC_CALL mc_visualizer_set_spectrum_enabled(const mc_context* context, bool enabled) {
    return plugin::Call(context, [&]() -> mc_result {
        if (enabled && !spectrumCaptureEnabled()) {
            enabledVersion = spectrumVersion.load(std::memory_order_acquire);
        }
        spectrumEnabled.store(enabled, std::memory_order_release);
        return MC_OK;
    });
}

mc_result MC_CALL mc_visualizer_read_spectrum(
    const mc_context* context, float* bins, size_t capacity, uint32_t* sampleRate)
{
    if (!context || !bins || capacity < spectrum.size() || !sampleRate) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!(context->services & MC_SERVICE_PLUGINS)) {
        return MC_ERROR_UNSUPPORTED;
    }
    if (context->mainDispatcher->IsStopping()) {
        return MC_ERROR_BUSY;
    }

    /* a worker can copy the published frame while the host loop is idle. */
    const auto version = spectrumVersion.load(std::memory_order_acquire);
    if (!spectrumCaptureEnabled() || version == enabledVersion) {
        return MC_ERROR_NOT_FOUND;
    }
    if (version & 1) {
        return MC_ERROR_BUSY;
    }

    std::array<float, MC_VISUALIZER_SPECTRUM_BINS> snapshot;
    const auto rate = spectrumSampleRate.load(std::memory_order_relaxed);
    for (size_t i = 0; i < spectrum.size(); ++i) {
        snapshot[i] = spectrum[i].load(std::memory_order_relaxed);
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    if (spectrumVersion.load(std::memory_order_relaxed) != version) {
        return MC_ERROR_BUSY;
    }
    std::copy(snapshot.begin(), snapshot.end(), bins);
    *sampleRate = rate;
    return MC_OK;
}

void vis::Shutdown() {
    spectrumEnabled.store(false, std::memory_order_relaxed);
    if (auto* selected = selectedVisualizer.exchange(nullptr)) {
        selected->factory.Invoke([&](const auto&) {
            return selected->api->hide(selected->instance);
        });
    }
    /* worker users have stopped; the next session rediscovers enabled providers. */
    visualizers.clear();
    initialized = false;
}

mc_result MC_CALL mc_visualizer_list(const mc_context* context, mc_visualizer_list_fn read, void* data) {
    if (!read) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return plugin::Call(context, [&]() -> mc_result {
        initializeVisualizers();
        std::vector<mc_string_view> names;
        names.reserve(visualizers.size());
        for (const auto& visualizer : visualizers) {
            const std::string_view name(visualizer->name);
            names.push_back({ name.data(), name.size() });
        }
        read(data, names.data(), names.size());
        return MC_OK;
    });
}

mc_result MC_CALL mc_visualizer_show(const mc_context* context, size_t index) {
    return plugin::Call(context, [&]() -> mc_result {
        initializeVisualizers();
        if (index >= visualizers.size()) {
            return MC_ERROR_NOT_FOUND;
        }

        auto* visualizer = visualizers[index].get();
        auto* previous = selectedVisualizer.exchange(nullptr);
        if (previous && previous != visualizer) {
            const auto hidden = previous->factory.Invoke([&](const auto&) {
                return previous->api->hide(previous->instance);
            });
            if (hidden != MC_OK) {
                selectedVisualizer.store(previous);
                return hidden;
            }
        }
        const auto shown = visualizer->factory.Invoke([&](const auto&) {
            return visualizer->api->show(visualizer->instance);
        });
        if (shown != MC_OK) {
            if (previous == visualizer) {
                selectedVisualizer.store(previous);
            }
            return shown;
        }
        selectedVisualizer.store(visualizer);
        return MC_OK;
    });
}

mc_result MC_CALL mc_visualizer_hide(const mc_context* context) {
    return plugin::Call(context, [&]() -> mc_result {
        auto* selected = selectedVisualizer.exchange(nullptr);
        if (!selected) {
            return MC_ERROR_NOT_FOUND;
        }
        bool visible = false;
        const auto checked = selected->factory.Invoke([&](const auto&) {
            return selected->api->is_visible(selected->instance, &visible);
        });
        if (checked != MC_OK) {
            selectedVisualizer.store(selected);
            return checked;
        }
        if (!visible) {
            return MC_ERROR_NOT_FOUND;
        }
        return selected->factory.Invoke([&](const auto&) {
            return selected->api->hide(selected->instance);
        });
    });
}

mc_result MC_CALL mc_visualizer_is_visible(const mc_context* context, bool* outVisible) {
    if (!outVisible) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return plugin::Call(context, [&]() -> mc_result {
        *outVisible = false;
        auto* selected = selectedVisualizer.load();
        return selected ? selected->factory.Invoke([&](const auto&) {
            return selected->api->is_visible(selected->instance, outVisible);
        })
                        : MC_OK;
    });
}

namespace musik { namespace core { namespace audio {
    struct FftContext {
        FftContext()
        : cfg(kiss_fftr_alloc(FFT_N, false, nullptr, nullptr)) {}

        ~FftContext() { kiss_fftr_free(cfg); }

        kiss_fftr_cfg cfg;
        std::array<kiss_fft_scalar, FFT_N> input;
        std::array<kiss_fft_cpx, (FFT_N / 2) + 1> output;
        std::array<float, FFT_N / 2> spectrum;
    };
} } }

struct HammingWindow {
    std::array<float, FFT_N> values;
    double sum;
};

static const HammingWindow& getHammingWindow() {
    static const HammingWindow window = []() {
        HammingWindow result = {};
        for (int i = 0; i < FFT_N; i++) {
            result.values[i] = 0.54f - 0.46f * (float) cos((2 * PI * i) / (FFT_N - 1));
            result.sum += result.values[i];
        }
        return result;
    }();

    return window;
}

static inline bool performFft(const mc_pcm_view& pcm, FftContext* fft, float* output, int outputSize) {
    if (!fft || !fft->cfg || !output || outputSize != FFT_N / 2) {
        return false;
    }

    long samples = static_cast<long>(pcm.frame_count * pcm.format.channels);
    int channels = static_cast<int>(pcm.format.channels);
    if (channels <= 0 || samples <= 0 || !pcm.data) {
        return false;
    }

    const long samplesPerChannel = samples / channels;
    const long windowsPerChannel = samplesPerChannel / FFT_N;
    if (windowsPerChannel == 0) {
        return false;
    }

    memset(output, 0, outputSize * sizeof(float));

    const float* input = pcm.data;
    const HammingWindow& window = getHammingWindow();
    std::array<double, FFT_N / 2> accumulatedPower = {};

    for (int channel = 0; channel < channels; channel++) {
        for (long block = 0; block < windowsPerChannel; block++) {
            const long firstFrame = block * FFT_N;
            for (int i = 0; i < FFT_N; i++) {
                const long source = ((firstFrame + i) * channels) + channel;
                fft->input[i] = input[source] * window.values[i];
            }

            kiss_fftr(fft->cfg, fft->input.data(), fft->output.data());

            for (int bin = 0; bin < outputSize; bin++) {
                const double real = fft->output[bin].r;
                const double imaginary = fft->output[bin].i;
                accumulatedPower[bin] += (real * real) + (imaginary * imaginary);
            }
        }
    }

    /*
     * Convert average power to a single-sided, window-normalized amplitude.
     * The visualizer API historically expects positive bar heights, so expose
     * decibels above an -80 dBFS display floor: 0 is at/below the floor and 80
     * represents 0 dBFS. DC is not doubled; the omitted Nyquist bin would use
     * the same treatment.
     */
    constexpr double floorDb = -80.0;
    const double iterations = (double) (channels * windowsPerChannel);
    for (int bin = 0; bin < outputSize; bin++) {
        const double averagePower = accumulatedPower[bin] / iterations;
        const double singleSidedScale = (bin == 0) ? 1.0 : 2.0;
        const double amplitude = singleSidedScale * sqrt(averagePower) / window.sum;

        if (amplitude > 0.0) {
            const double dbfs = 20.0 * log10(amplitude);
            output[bin] = (float) std::clamp(dbfs - floorDb, 0.0, -floorDb);
        }
    }

    return true;
}

bool vis::HasAudioConsumers() {
    return spectrumCaptureEnabled() || selectedVisualizer.load() != nullptr;
}

void vis::DeliverAudio(const mc_pcm_view& pcm) {
    if (!spectrumCaptureEnabled()) {
        auto* selected = selectedVisualizer.load();
        bool visible = false;
        if (!selected || selected->factory.Invoke([&](const auto&) {
            return selected->api->is_visible(selected->instance, &visible);
        }) != MC_OK || !visible) {
            return;
        }
    }
    deliverPluginPcm(pcm);
    const bool renderSpectrum = pluginNeedsSpectrum();
    const bool captureSpectrum = spectrumCaptureEnabled();
    if (renderSpectrum || captureSpectrum) {
        thread_local FftContext fft;
        if (performFft(pcm, &fft, fft.spectrum.data(), FFT_N / 2)) {
            if (renderSpectrum) {
                deliverPluginSpectrum(fft.spectrum.data(), FFT_N / 2, pcm.format.sample_rate);
            }
            if (captureSpectrum) {
                publishSpectrumMeter(fft.spectrum.data(), pcm.format.sample_rate);
            }
        }
    }
}

void vis::ReportCaptureFailure(mc_result result) noexcept {
    const char* message = result == MC_ERROR_IO
        ? "visualization worker unavailable; audio continues"
        : "visualization capture allocation failed; audio continues";
    (void) mc_log_write(MC_LOG_WARNING, "Visualizer", message);
}
