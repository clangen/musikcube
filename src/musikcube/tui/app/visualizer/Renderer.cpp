#include "Renderer.h"

#include <musikcore/visualizer.h>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace musik { namespace cube { namespace visualizer {
    std::span<const Cell> Renderer::Draw(
        Mode mode, int width, int height, double seconds, std::span<const float> bins, uint32_t sampleRate)
    {
        if (width <= 0 || height <= 0 || mode == Mode::Count) {
            return {};
        }
        this->width = width;
        this->height = height;
        this->cells.assign(static_cast<size_t>(width) * height, Cell {});

        const float elapsed = this->lastFrame < 0 ? 1.0f / 30 : std::clamp<float>(seconds - this->lastFrame, 0, 0.1f);
        if (seconds != this->lastFrame) {
            this->Update(bins, sampleRate, seconds);
            this->lastFrame = seconds;
        }

        switch (mode) {
            case Mode::Spectrum:
                this->Spectrum();
                break;
            case Mode::Ridgeline:
                this->Ridgeline();
                break;
            case Mode::Phosphor:
                this->Phosphor(seconds);
                break;
            case Mode::Nightfall:
                this->Nightfall(seconds);
                break;
            case Mode::Galleria:
                this->Galleria(seconds, elapsed);
                break;
            case Mode::Count:
                break;
        }
        return this->cells;
    }

    void Renderer::Update(std::span<const float> bins, uint32_t sampleRate, double seconds) {
        constexpr int count = MC_VISUALIZER_SPECTRUM_BINS;
        constexpr float barFallPerSecond = 0.55f;
        constexpr float peakFallPerSecond = 0.34f;
        constexpr float traceFallPerSecond = 3.5f;
        const float elapsed = std::max(0.0, seconds - this->lastFrame);
        const float dt = std::min(0.1f, elapsed);
        const bool active = sampleRate && bins.size() == count;
        const int upper = active ? std::clamp(int(11050.f * 2 * count / sampleRate), 65, count) : count;
        int start = 1;
        float bass = 0, mid = 0;

        /* keep the leading trace live between history samples. a short
        release lets the next hit stand out even on consecutive beats. */
        if (seconds - this->lastRow >= 0.05) {
            const auto next = (this->newest + 1) % this->history.size();
            this->history[next] = this->history[this->newest];
            this->newest = next;
            this->lastRow = seconds;
        }
        auto& trace = this->history[this->newest];

        /* reserve a bin for each remaining band, as in the desktop meter. */
        for (size_t i = 0; i < this->levels.size(); ++i) {
            const float fraction = float(i + 1) / this->levels.size();
            const int stop = std::clamp(
                int(std::round(std::pow(float(upper), fraction))), start + 1, upper - int(this->levels.size() - i - 1));
            float peak = 0;
            if (active) {
                for (int j = start; j < stop; ++j) {
                    if (std::isfinite(bins[j])) {
                        peak = std::max(peak, bins[j]);
                    }
                }
            }
            start = stop;
            /* the FFT reports dB above -80 dBFS. let the braille views
            pick up quieter sounds down to -68 dBFS. */
            const float signal = std::clamp((peak - 12) / 68, 0.f, 1.f);
            trace[i] = std::max(signal, trace[i] - traceFallPerSecond * elapsed);

            const float level = std::clamp((peak - 26) / 59, 0.f, 1.f);
            if (i < 4) {
                bass = std::max(bass, level);
            }
            else if (i < 32) {
                mid = std::max(mid, level);
            }
            this->levels[i] = std::max(level, this->levels[i] - dt);
            /* give the meter a longer tail without smearing the other views. */
            this->bars[i] = std::max(level, this->bars[i] - barFallPerSecond * elapsed);
            this->peaks[i] = std::max(level, this->peaks[i] - peakFallPerSecond * elapsed);
        }

        /* respond to rises. a sustained bass note shouldn't keep firing the portal. */
        this->kick = std::max(this->kick * std::exp(-8 * dt), std::min(1.f, 4 * (bass - this->previousBass)));
        this->accent = std::max(this->accent * std::exp(-6 * dt), std::min(1.f, 5 * (mid - this->previousMid)));
        this->previousBass = bass;
        this->previousMid = mid;
        if (this->kick > 0.55f && seconds - this->directionTime > 0.65) {
            this->directionTime = seconds;
        }
    }

    void Renderer::Spectrum() {
        constexpr uint32_t colors[] = { 0x39d272, 0x39d272, 0x39d272, 0xffcf36, 0xff9128, 0xff9128, 0xff564c,
            0xff564c };
        /* use two cells per bar and one for the gap. widen all bars
        together only when we run out of bands. the last bar needs no
        gap, and any spare cells stay blank at the right edge. */
        const int maxBars = int(this->levels.size());
        const int stride = std::max(3, (this->width + maxBars - 1) / maxBars);
        const int count = std::max(1, (this->width + 1) / stride);
        for (int i = 0; i < count; ++i) {
            const int from = i * this->levels.size() / count;
            const int to = (i + 1) * this->levels.size() / count;
            auto heightFor = [&](const Bands& bands) {
                return int(std::ceil(this->height * *std::max_element(bands.begin() + from, bands.begin() + to)));
            };
            const int lit = heightFor(this->bars);
            const int peak = heightFor(this->peaks);
            const int left = i * stride;
            const int right = std::min(left + stride - 1, this->width);
            for (int row = 0; row < this->height; ++row) {
                const auto color = colors[row * 8 / this->height];
                const bool cap = row >= lit && row + 1 == peak;
                const auto dim = 0x060910 + ((color >> 3) & 0x1f1f1f);
                for (int x = left; x < right; ++x) {
                    this->cells[(this->height - 1 - row) * this->width + x] = {
                        .glyph = cap ? L'\u2582' : L'\u2586',
                        .fg = row < lit || cap ? color : dim,
                    };
                }
            }
        }
    }

    void Renderer::Dot(int x, int y, uint32_t color) {
        if (x < 0 || y < 0 || x >= 2 * this->width || y >= 4 * this->height) {
            return;
        }
        constexpr int dots[] = { 1, 2, 4, 64, 8, 16, 32, 128 };
        auto& cell = this->cells[(y / 4) * this->width + x / 2];
        if (cell.glyph == L' ') {
            cell.glyph = 0x2800;
            cell.fg = color;
        }
        cell.glyph |= dots[(x % 2) * 4 + y % 4];
    }

    void Renderer::Ridgeline() {
        constexpr uint32_t colors[] = { 0xfffcd0, 0xffaa44, 0xff6941, 0xff3682, 0xc245df, 0x755def, 0x3b74ce,
            0x18284e };
        const int w = this->width * 2;
        const int h = this->height * 4;
        std::vector<int> horizon(w, h - 1);
        const int steps = std::clamp(this->height, 8, int(this->history.size()) - 1);
        /* work from front to back so a ridge can hide older peaks. */
        for (int row = 0; row <= steps; ++row) {
            const float age = float(row) / steps;
            const float scale = 1 / (1 + 0.55f * age);
            const float depth = age * scale * 1.55f;
            const float span = w * 0.95f * scale;
            const float left = w * (0.5f + depth * 0.05f) - span / 2;
            const size_t back = row * (this->history.size() - 1) / steps;
            const auto& bands = this->history[(this->newest + this->history.size() - back) % this->history.size()];
            int previous = -1;
            for (int x = int(std::ceil(left)); x < left + span && x < w; ++x) {
                const float u = (x - left) / span;
                const float pos = u * (bands.size() - 1);
                const int i = std::min(int(pos), int(bands.size()) - 2);
                /* taper gently so bass at the left edge still lifts the ridge. */
                const float taper = 0.65f + 0.35f * std::sqrt(std::max(0.f, 4 * u * (1 - u)));
                const float level = std::lerp(bands[i], bands[i + 1], pos - i) * taper;
                const int y = int(h * (0.91f - 0.55f * depth - scale * (0.5f * level + 0.065f * (u - 0.5f))));
                if (previous < 0) {
                    previous = y;
                }
                const int top = std::min(y, previous);
                const int bottom = std::min(horizon[x], std::max(y, previous));
                for (int dot = top; dot <= bottom; ++dot) {
                    this->Dot(x, dot, colors[std::clamp(int(depth * 8), 0, 7)]);
                }
                horizon[x] = std::min(horizon[x], top - 2);
                previous = y;
            }
        }
    }

    void Renderer::Phosphor(double seconds) {
        /* a single note can move the trace. broader sounds in the same
        range give it an extra push. */
        const auto strength = [](std::span<const float> bands) {
            float peak = 0, energy = 0;
            for (const auto level : bands) {
                peak = std::max(peak, level);
                energy += level * level;
            }
            return 0.65f * peak + 0.35f * std::sqrt(energy / bands.size());
        };
        constexpr uint32_t ink[] = { 0xe5ffff, 0x60ffec, 0x1ad8d5, 0x11aaca, 0x0c84b1, 0x0c6592, 0x114774, 0x103158 };
        const int radius = std::min(this->width, 2 * this->height);
        for (size_t sweep = 0; sweep < std::size(ink); ++sweep) {
            const std::span<const float> bands =
                this->history[(this->newest + this->history.size() - sweep) % this->history.size()];
            const auto low = strength(bands.first(4));
            const auto mid = strength(bands.subspan(4, 20));
            const auto high = strength(bands.subspan(24));
            const double t = seconds - sweep * 0.05;
            const double phase = 1.7 * std::sin(t * 0.7) + 1.6 * mid - 0.6 * low;
            const double size = 0.34 + 0.38 * low + 0.06 * mid;
            const double detail = 0.04 + 0.14 * high;
            for (int i = 0; i < 24 * radius; ++i) {
                const double p = i * std::numbers::pi / (12 * radius);
                const double x = size * std::sin(3 * p) + detail * std::cos(7 * p + t);
                const double y = size * std::sin(4 * p + phase) + detail * std::cos(9 * p - 0.8 * t);
                this->Dot(int(this->width + radius * x), int(2 * this->height - radius * y), ink[sweep]);
            }
        }
    }
} } }
