#include "Renderer.h"

#include <algorithm>
#include <cmath>

namespace {
    /* keep the feedback texture independent of the terminal. resizing
    must not erase the turns the listener has already passed. */
    constexpr int Width = 320;
    constexpr int Height = 180;
    constexpr int FrameRate = 30;

    uint32_t mix(uint32_t a, uint32_t b, float fraction) {
        const uint32_t w = uint32_t(256 * fraction + 0.5f);
        const uint32_t rb = (a & 0xff00ff) * (256 - w) + (b & 0xff00ff) * w;
        const uint32_t g = (a & 0xff00) * (256 - w) + (b & 0xff00) * w;
        return (((rb + 0x800080) >> 8) & 0xff00ff) | (((g + 0x8000) >> 8) & 0xff00);
    }

    float fade(float t) {
        t = std::clamp(t, 0.f, 1.f);
        return t * t * (3 - 2 * t);
    }

    uint32_t sample(const std::vector<uint32_t>& pixels, float x, float y) {
        const int floorX = int(std::floor(x));
        const int floorY = int(std::floor(y));
        const int left = (floorX + Width) % Width;
        const int right = (left + 1) % Width;
        const int row = (floorY + Height) % Height;
        const int top = row * Width;
        const int bottom = (row + 1) % Height * Width;
        const auto a = mix(pixels[top + left], pixels[top + right], x - floorX);
        const auto b = mix(pixels[bottom + left], pixels[bottom + right], x - floorX);
        return mix(a, b, y - floorY);
    }

    uint32_t display(const std::vector<uint32_t>& pixels, int i) {
        const auto a = mix(pixels[i], pixels[i + 1], 0.5f);
        const auto b = mix(pixels[i + Width], pixels[i + Width + 1], 0.5f);
        const auto rgb = mix(a, b, 0.5f);
        auto channel = [rgb](int shift) {
            const auto c = (rgb >> shift) & 255;
            return (c * (96 + c) / 351) << shift;
        };
        return channel(16) | channel(8) | std::max(5u, channel(0));
    }
}

namespace musik { namespace cube { namespace visualizer {
    /* Rovastar & avatar — A Million Miles From Earth (Wormhole Nightfall Mix). */
    void Renderer::Nightfall(double seconds) {
        constexpr float starts[] = { 22, 36, 62, 76, 88, 115 };
        constexpr float ends[] = { 27, 47, 67, 81, 93, 120 };
        constexpr uint32_t edges[] = { 0xffac19, 0xb63a11, 0x6222ac, 0x541297, 0x292067, 0xdf732d };
        constexpr uint32_t waves[] = { 0xffef74, 0xffb230, 0xe54aff, 0xba42ff, 0x6a4cd7, 0xffcc87 };
        constexpr float zoom[] = { 0.015f, 0.013f, 0.012f, 0.020f, 0.013f, 0.011f };
        constexpr uint32_t accents[] = { 0x29ff1c, 0xff2414, 0xb21dff, 0x144aff, 0xff1994 };

        const auto tick = int64_t(seconds * FrameRate);
        if (this->tunnel.empty()) {
            this->tunnel.resize(Width * Height, 0x040218);
            this->scratch.resize(Width * Height);
            this->tunnelTick = tick - FrameRate;
        }
        /* simulate at a fixed rate. skip the gap when returning from another view. */
        else if (tick - this->tunnelTick > FrameRate / 2) {
            this->tunnelTick = tick - 1;
        }
        while (this->tunnelTick < tick) {
            const float time = float(++this->tunnelTick) / FrameRate;
            const float phase = std::fmod(time + 27, 120.f);
            const auto stage = std::upper_bound(std::begin(ends), std::end(ends), phase) - std::begin(ends);
            const auto next = (stage + 1) % std::size(ends);
            const float blend = fade((phase - starts[stage]) / (ends[stage] - starts[stage]));
            const float night = fade((phase - 62) / 5) - fade((phase - 88) / 5);
            const float hush = fade((phase - 62) / 3.5f) - fade((phase - 66) / 0.4f);
            const float shadow = fade((phase - 76) / 5) - fade((phase - 88) / 5);
            const float kick = this->tunnelTick == tick ? this->kick : 0;
            if (night > 0 && phase >= 65.5f && kick > 0.45f && time - this->flashTime > 1.6) {
                this->flashTime = time;
                ++this->flashCount;
            }
            const float flash = night * fade(float(0.95 - (time - this->flashTime)) / 0.8f);
            const float light = (1 - 0.75f * hush) * (1 - 0.77f * shadow * (1 - flash)) * (0.87f + 0.13f * kick);
            const float brightness = std::min(1.f, light + 0.2f * flash);
            const auto wave = mix(waves[stage], waves[next], blend);
            const auto edgeColor = mix(edges[stage], edges[next], blend);
            const auto neon = mix(edgeColor, accents[this->flashCount % std::size(accents)], flash);
            const auto inner = mix(0x040219, neon, brightness);
            const auto post = mix(inner, wave, kick * light * (1 - flash));
            const auto trace = mix(0x040219, mix(wave, 0xfffbff, flash), brightness);
            const auto dark = mix(0x030215, inner, 0.12f + 0.77f * flash);

            /* carry the previous frame sideways on a bass hit. the wrapped
            edge becomes a new wall while the old one recedes. */
            const float travel = 1 - 0.78f * hush;
            const float onset = float(this->directionTime) + 0.16f;
            const float dx = Width * travel * std::sin(onset * 5) * (0.006f + (0.085f - 0.04f * night) * kick * kick);
            const float dy = Width * travel * std::sin(onset * 3.6f) * (0.006f + 0.005f * kick);
            const float speed = (std::lerp(zoom[stage], zoom[next], blend) + 0.004f * kick) * travel * 2;
            const float twist =
                (0.0015f + 0.007f * night) * std::sin(time * 0.63f) + 0.002f * night * std::sin(time * 1.19f);
            const float turn = travel * (twist + 0.004f * kick * std::sin(onset * 5));
            const int line = 2 + int(std::round(4 * flash + kick * (1 - flash)));
            for (int y = 0; y < Height; ++y) {
                const float py = float(y - Height / 2);
                const int edgeY = std::min(y, Height - 1 - y);
                for (int x = 0; x < Width; ++x) {
                    auto& color = this->scratch[y * Width + x];
                    const int edge = std::min({ x, Width - 1 - x, edgeY });
                    if (edge < line) {
                        color = edge == 0 ? dark : (edgeY == edge ? inner : post);
                        continue;
                    }
                    const float px = float(x - Width / 2);
                    const float radius = 2 * std::sqrt(px * px + py * py) / Width;
                    const float scale = speed * radius * (0.96f + 0.25f * radius * radius);
                    const float angle = turn + twist * radius * radius;
                    color = sample(this->tunnel, x + px * scale - py * angle - dx, y + py * scale + px * angle - dy);
                }
            }
            for (int x = line; x < Width - line; ++x) {
                const float offset = (0.7f + 1.5f * this->accent) * std::sin(17.f * x / Width + time * 13);
                const int row = std::max(line, int(std::round(4 + offset)));
                this->scratch[row * Width + x] = trace;
                this->scratch[(Height - row - 1) * Width + x] = trace;
            }
            this->tunnel.swap(this->scratch);
        }

        for (int y = 0; y < this->height; ++y) {
            const int top = int(std::round((y + 0.25) * (Height - 2) / this->height)) * Width;
            const int bottom = int(std::round((y + 0.75) * (Height - 2) / this->height)) * Width;
            for (int x = 0; x < this->width; ++x) {
                const int col = int(std::round((x + 0.5) * (Width - 2) / this->width));
                this->cells[y * this->width + x] = {
                    .glyph = L'\u2580',
                    .fg = display(this->tunnel, top + col),
                    .bg = display(this->tunnel, bottom + col),
                };
            }
        }
    }
} } }
