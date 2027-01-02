#include <app/visualizer/Renderer.h>
#include <musikcore/visualizer.h>
#include "../../support/check.h"

#include <algorithm>
#include <limits>

using namespace musik::cube::visualizer;

namespace {
    using Spectrum = std::array<float, MC_VISUALIZER_SPECTRUM_BINS>;

    bool checkBarWidths() {
        Renderer view;
        const auto check = [&](int width, int bars, int barWidth) {
            const auto row = view.Draw(Mode::Spectrum, width, 1, 0, {}, 0);
            for (int x = 0; x < width; ++x) {
                const bool filled = x < bars * (barWidth + 1) && x % (barWidth + 1) < barWidth;
                if (!TEST_CHECK(row[x].glyph == (filled ? L'\u2586' : L' '))) {
                    return false;
                }
            }
            return true;
        };

        /* resizing by one column must not stretch individual bars.
        wider terminals still have only 64 frequency bands. */
        return check(79, 26, 2) && check(80, 27, 2) && check(81, 27, 2) && check(192, 64, 2) && check(240, 60, 3) &&
            check(1, 1, 1);
    }

    std::vector<uint32_t> frame(Renderer& renderer, Mode mode, double time, const Spectrum& bins) {
        std::vector<uint32_t> colors;
        for (const auto& cell : renderer.Draw(mode, 80, 24, time, bins, 48000)) {
            colors.push_back(cell.fg);
            colors.push_back(cell.bg);
        }
        return colors;
    }
}

int main() {
    if (!checkBarWidths()) {
        return 1;
    }
    Renderer view;
    Spectrum bins {};
    const auto idle = frame(view, Mode::Spectrum, 0, bins);
    if (!TEST_CHECK(view.Draw(Mode::Spectrum, 80, 24, 0, bins, 48000).front().glyph == 0x2586)) {
        return 1;
    }
    bins[1] = std::numeric_limits<float>::infinity();
    if (!TEST_CHECK(idle == frame(view, Mode::Spectrum, 0.1, bins))) {
        return 1;
    }

    /* the low end belongs on the left. bars and peaks both fall away
    when playback stops and the application has no more samples. */
    bins[1] = 80;
    const auto active = frame(view, Mode::Spectrum, 0.2, bins);
    const auto left = 2 * 80 * 23;
    const auto right = left + 2 * 79;
    if (!TEST_CHECK(active[left] != idle[left] && active[right] == idle[right])) {
        return 1;
    }
    /* a second after a loud hit, the bar should still fill about a
    third of the display and its peak should be above the midpoint. */
    for (int i = 3; i < 12; ++i) {
        view.Draw(Mode::Spectrum, 80, 24, i * 0.1, {}, 0);
    }
    const auto fading = view.Draw(Mode::Spectrum, 80, 24, 1.2, {}, 0);
    const int lowerThird = 80 * 16;
    if (!TEST_CHECK(fading[lowerThird].fg == active[2 * lowerThird]) ||
        !TEST_CHECK(std::any_of(fading.begin(), fading.begin() + 80 * 12, [](const Cell& cell) {
            return cell.glyph == 0x2582;
        })))
    {
        return 1;
    }
    for (int i = 13; i < 30; ++i) {
        view.Draw(Mode::Spectrum, 80, 24, i * 0.1, {}, 0);
    }
    bins.fill(0);
    if (!TEST_CHECK(idle == frame(view, Mode::Spectrum, 3, bins))) {
        return 1;
    }

    /* at 48 kHz these bins cover bass, midrange and treble. even a
    quiet isolated tone below the meter floor should move both traces. */
    bool responsive = true;
    for (auto mode : { Mode::Ridgeline, Mode::Phosphor }) {
        for (const int bin : { 1, 16, 64 }) {
            Renderer quiet, hit;
            Spectrum tone {};
            tone[bin] = 22;
            if (!TEST_CHECK(frame(quiet, mode, 1, bins) != frame(hit, mode, 1, tone))) {
                responsive = false;
            }
        }
    }
    if (!responsive) {
        return 1;
    }

    for (auto mode : { Mode::Ridgeline, Mode::Phosphor, Mode::Nightfall, Mode::Galleria }) {
        Renderer quiet, hit;
        if ((mode == Mode::Nightfall || mode == Mode::Galleria) &&
            !TEST_CHECK(quiet.Draw(mode, 80, 24, 0, bins, 48000).front().glyph == 0x2580))
        {
            return 1;
        }
        Spectrum signal {};
        signal[1] = 80;
        signal[9] = 75;
        if (!TEST_CHECK(frame(quiet, mode, 42, bins) != frame(hit, mode, 42, signal))) {
            return 1;
        }
        /* a resize at the same instant must not erase or advance the image. */
        const auto original = frame(hit, mode, 42.1, bins);
        if (!TEST_CHECK(hit.Draw(mode, 1, 1, 42.1, bins, 48000).size() == 1) ||
            !TEST_CHECK(frame(hit, mode, 42.1, bins) == original))
        {
            return 1;
        }
    }
    /* after the input matches again, the tunnel should still contain
    the turns drawn on the preceding beat. */
    Renderer straight, turn;
    Spectrum beat {};
    beat[1] = 80;
    frame(straight, Mode::Nightfall, 2, bins);
    frame(turn, Mode::Nightfall, 2, beat);
    if (!TEST_CHECK(frame(straight, Mode::Nightfall, 2.1, bins) != frame(turn, Mode::Nightfall, 2.1, bins))) {
        return 1;
    }
    return 0;
}
