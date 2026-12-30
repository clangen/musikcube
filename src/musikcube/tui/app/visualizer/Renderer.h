#pragma once

#include <cursespp/ColorCell.h>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace musik { namespace cube { namespace visualizer {
    enum class Mode { Spectrum, Ridgeline, Phosphor, Nightfall, Galleria, Count };

    using Cell = cursespp::ColorCell;

    class Renderer {
    public:
        /* colors are 0xRRGGBB. the next draw replaces the returned rows. */
        std::span<const Cell> Draw(
            Mode mode, int width, int height, double seconds, std::span<const float> bins, uint32_t sampleRate);

    private:
        using Bands = std::array<float, 64>;

        void Update(std::span<const float> bins, uint32_t sampleRate, double seconds);
        void Dot(int x, int y, uint32_t color);
        void Spectrum();
        void Ridgeline();
        void Phosphor(double seconds);
        void Nightfall(double seconds);
        void Galleria(double seconds, float elapsed);

        int width { 0 };
        int height { 0 };
        std::vector<Cell> cells;
        Bands levels {};
        Bands bars {};
        Bands peaks {};
        std::array<Bands, 48> history {};
        size_t newest { 0 };
        double lastRow { -1 };
        double lastFrame { -1 };
        float kick { 0 };
        float accent { 0 };
        float previousBass { 0 };
        float previousMid { 0 };

        std::vector<uint32_t> tunnel;
        std::vector<uint32_t> scratch;
        int64_t tunnelTick { -1 };
        double flashTime { -10 };
        unsigned flashCount { 0 };
        double directionTime { 0 };
        double motor { 0 };
        double distance { 0 };
        float lean { 0 };
    };
} } }
