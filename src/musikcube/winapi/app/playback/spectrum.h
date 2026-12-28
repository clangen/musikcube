#pragma once
#include <windows.h>
#include <musikcore/visualizer.h>
#include <vector>
#include <chrono>

struct SpectrumSample {
    float bins[MC_VISUALIZER_SPECTRUM_BINS] {};
    uint32_t rate = 0;
    bool Read(const mc_context* context);
};

class Spectrum {
public:
    enum class DrawMode { Monochrome, Colored };

    bool Update(const SpectrumSample& sample, int logicalWidth, bool smooth = false);
    const std::vector<float>& Levels() const { return this->levels; }
    void Clear();
    bool Draw(HWND window, HDC dc, RECT rect, DrawMode mode) const;

private:
    std::vector<float> levels;
    std::vector<int> edges;
    unsigned sampleRate = 0;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
};
