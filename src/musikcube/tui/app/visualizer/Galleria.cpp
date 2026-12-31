#include "Renderer.h"

#include <algorithm>
#include <cmath>

namespace {
    float stripe(float position) {
        return std::exp(-9 * std::abs(position - std::round(position)));
    }

    /* map the rotated disc back onto the four edges of the terminal. */
    float square(float x, float y) {
        const float d = 2 + x * x - y * y;
        return 0.5f * (std::sqrt(std::max(0.f, d + 2.828427f * x)) - std::sqrt(std::max(0.f, d - 2.828427f * x)));
    }
}

namespace musik { namespace cube { namespace visualizer {
    /* avatar — After Hours at the Galleria. drive the walkway with the
    spectrum and widen the thin neon lines to a half character. */
    void Renderer::Galleria(double seconds, float elapsed) {
        const float time = float(seconds);
        const float drive = std::max(this->kick, this->accent);
        this->motor +=
            elapsed * (2.05f + 6.4f * this->kick + 2.2f * this->accent) * (std::sin(time * 1.87f) > 0 ? 1 : -1);
        this->distance += elapsed * (0.12f + 1.7f * drive);
        const float aim = 0.74f * std::sin(time * 1.28f) + 0.34f * std::sin(time * 2.66f + 1.9f) + 0.14f * drive;
        this->lean += (aim - this->lean) * (1 - std::exp(-4 * elapsed));
        constexpr uint32_t tints[] = { 0x950aff, 0xff0886, 0x04f4ff, 0xf8ff14 };
        const auto tint = tints[int(this->distance * 2) % 4];
        const float pixel = std::max(1.f / this->width, 0.5f / this->height);
        const float motion = float(this->motor);

        auto sample = [&](float u, float v) -> uint32_t {
            const float x = u - 0.5f;
            const float y = v - 0.43f;
            const float bx =
                2 * (x + 4 * u * (1 - u) * (0.035f * this->lean - 0.11f * x + 0.025f * std::sin(7 * y + time)));
            const float by =
                (y + 4 * v * (1 - v) * (0.46f * (x * x - 0.045f) * this->lean - 0.1f * y)) / (y < 0 ? 0.43f : 0.57f);
            const float ax = bx * std::sqrt(std::max(0.f, 1 - 0.5f * by * by));
            const float ay = by * std::sqrt(std::max(0.f, 1 - 0.5f * bx * bx));
            const float r = std::min(1.f, std::sqrt(ax * ax + ay * ay));
            const float angle = 1.36f * this->lean * r * r * (3 - 2 * r);
            const float rx = ax * std::cos(angle) - ay * std::sin(angle);
            const float ry = ay * std::cos(angle) + ax * std::sin(angle);
            const float px = square(rx, ry) * 0.5f;
            const float py = square(ry, rx) * (ry < 0 ? 0.43f : 0.57f);
            const float a = std::abs(px);
            const float depth = std::max(0.015f, py - 0.035f);
            const float wall = (py + 0.065f + 0.66f * a) / (0.1f + 1.07f * a);
            const float detail = std::clamp((std::max(std::abs(py) * 1.65f, a * 0.84f) - 0.05f) * 6, 0.f, 1.f);
            float pink = 0, blue = 0, grid = 0;

            if (py > 0.035f + 0.41f * a) {
                const float lane = std::clamp(0.41f * px / depth, -1.f, 1.f);
                const float crown = 1 - lane * lane;
                const float level = this->levels[int((lane + 1) * 0.5f * (this->levels.size() - 1))];
                const float rise =
                    crown * (0.27f + 0.32f * this->kick + 0.11f * std::sin(6 * std::log(depth) - 0.6f * motion));
                const float tread = depth * (1 + rise) / (1 + rise * depth / 0.535f);
                const float phase = 6.685f * std::log(tread) - motion;
                const float wave = phase + (level - 0.4f) * 1.15f * crown;
                pink = 0.19f + 0.16f * std::cos(wave) + 0.78f * std::exp(-5 * std::abs(std::sin(wave * 0.5f)));
                blue = 0.16f - 0.14f * std::cos(wave) + 0.83f * std::exp(-6 * std::abs(std::cos(wave * 0.5f)));
                grid = 0.32f * stripe(lane * 10) + 0.19f * stripe(phase * 1.05f);
            }
            else if (wall >= 0 && wall <= 1 && a > 0.086f) {
                const float pane = 8 * (std::log(a) - float(this->distance));
                const float light = 0.5f + 0.5f * std::cos(pane * 0.7f + (px < 0 ? 2 : 0) - time * 2);
                pink = 0.085f + std::pow(light, 4.f) * (0.34f + 0.45f * this->accent) +
                    0.35f * std::exp(-24 * std::abs(wall - 0.23f));
                blue = 0.28f * std::pow(1 - light, 5.f);
                grid = 0.48f * stripe(pane) + 0.22f * stripe(3 * wall + 0.84f);
            }
            else if (py < -0.065f) {
                const float rib = std::log(-py) - float(this->distance);
                grid = 0.29f * stripe(6 * rib) + 0.28f * stripe(3 * px / py);
                pink = 0.09f + 0.32f * stripe(1.4f * rib) * (1 + this->kick);
                blue = 0.16f * stripe(1.4f * rib + 0.5f);
            }

            const float rim = std::max(a / 0.119f, py < 0 ? -py / 0.088f : py / 0.064f);
            const float outline = std::exp(-9 * std::abs(rim * std::sqrt(drive) - 1));
            const float glow = drive * std::exp(-0.34f * rim * rim) * 2 + 0.58f * outline;
            blue += 0.53f * std::exp(-std::abs(py - 0.027f - 0.4f * a) / pixel);
            auto channel = [&](int shift, float light) {
                return uint32_t(std::min(255.f, detail * light + ((tint >> shift) & 255) * glow)) << shift;
            };
            return channel(16, 22 + 224 * pink + 76 * grid) | channel(8, 5 + 207 * blue + 99 * grid) |
                channel(0, 41 + 137 * pink + 206 * blue + 156 * grid);
        };

        for (int y = 0; y < this->height; ++y) {
            for (int x = 0; x < this->width; ++x) {
                const float u = (x + 0.5f) / this->width;
                this->cells[y * this->width + x] = {
                    .glyph = L'\u2580',
                    .fg = sample(u, (y + 0.25f) / this->height),
                    .bg = sample(u, (y + 0.75f) / this->height),
                };
            }
        }
    }
} } }
