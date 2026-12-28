#include "spectrum.h"
#include "../../../shared/spectrum-layout.h"
#include "shared/theme/theme.h"
#include "shared/drawing/panel.h"
#include "shared/drawing/rounded.h"
#include <musikcore/visualizer.h>
#include <algorithm>
#include <cmath>

namespace {
    constexpr int Rows = SpectrumLayout::Rows;

    int BandCount(int logicalWidth) {
        return std::clamp(logicalWidth / 12, 8, 64);
    }
}

bool SpectrumSample::Read(const mc_context* context) {
    const auto result = mc_visualizer_read_spectrum(context, this->bins, MC_VISUALIZER_SPECTRUM_BINS, &this->rate);
    if (result != MC_OK) {
        this->rate = 0;
    }
    return result != MC_ERROR_BUSY;
}

void Spectrum::Clear() {
    this->levels.clear();
    this->last = std::chrono::steady_clock::now();
}

bool Spectrum::Update(const SpectrumSample& sample, int logicalWidth, bool smooth) {
    auto now = std::chrono::steady_clock::now();
    float elapsed = std::chrono::duration<float>(now - last).count();
    last = now;
    const int count = BandCount(logicalWidth);
    levels.resize(count);
    const auto& bins = sample.bins;
    const auto rate = sample.rate;
    if (rate && (edges.size() != count + 1 || rate != sampleRate)) {
        sampleRate = rate;
        edges.resize(count + 1);
        edges.front() = 1;
        int upper = std::clamp(int(11050.f * 512 / rate), count + 1, 256);

        for (int band = 1; band < count; ++band) {
            int ideal = int(65.f * std::pow(170.f, float(band) / count) * 512 / rate);
            edges[band] = std::clamp(ideal, edges[band - 1] + 1, upper - (count - band));
        }

        edges.back() = upper;
    }

    bool active = false;
    constexpr float attackSeconds = .033f;
    constexpr float fallPerSecond = 0.044f / 0.045f;

    for (int band = 0; band < count; ++band) {
        float level = 0.f;

        if (rate) {
            for (int i = edges[band]; i < edges[band + 1]; ++i) {
                if (std::isfinite(bins[i])) {
                    level = std::max(level, std::clamp((bins[i] - 26.f) / 59.f, 0.f, 1.f));
                }
            }
        }

        auto& prior = this->levels[band];
        if (smooth && level > prior) {
            prior += (level - prior) * (1 - std::exp(-elapsed / attackSeconds));
        }
        else {
            prior = std::max(level, prior - elapsed * fallPerSecond);
        }
        active |= levels[band] > 0.f;
    }

    return active;
}

namespace {
    void DrawPeakMeter(HDC dc, RECT bounds, const SpectrumLayout& layout, int bands, const std::vector<float>& levels) {
        const int width = bounds.right - bounds.left;
        const bool dark = wtl::Theme::IsDark();
        const COLORREF green = dark ? RGB(57, 210, 114) : RGB(50, 157, 110);
        const COLORREF yellow = dark ? RGB(255, 207, 54) : RGB(209, 159, 36);
        const COLORREF orange = dark ? RGB(255, 145, 40) : RGB(221, 120, 47);
        const COLORREF red = dark ? RGB(255, 86, 76) : RGB(209, 76, 66);
        const COLORREF colors[Rows] { green, green, green, yellow, orange, orange, red, red };
        Gdiplus::Graphics graphics(dc);
        Gdiplus::SolidBrush brush(Gdiplus::Color::Transparent);

        for (int band = 0; band < bands; ++band) {
            const int left = bounds.left + band * width / bands;
            const int right = bounds.left + (band + 1) * width / bands - 2;
            const float level = band < static_cast<int>(levels.size()) ? levels[band] : 0.f;
            const int lit = static_cast<int>(std::ceil(level * Rows));

            for (int row = 0; row < Rows; ++row) {
                const int top = bounds.bottom - layout.Offset(row) - layout.rowHeight;
                brush.SetColor(wtl::Tint(colors[row], row < lit ? 255 : 33));
                graphics.FillRectangle(&brush, left, top, right - left, layout.rowHeight);
            }
        }
    }
}

bool Spectrum::Draw(HWND window, HDC dc, RECT rect, DrawMode mode) const {
    const bool active = std::any_of(this->levels.begin(), this->levels.end(), [](float level) {
        return level > 0.f;
    });

    if (!active && mode == DrawMode::Monochrome) {
        return false;
    }

    /* the spectrum timer sleeps before playback and after the bars decay.
    size the idle grid from the current window, even after a resize. */
    const int width = rect.right - rect.left;
    const SpectrumLayout layout(rect.bottom - rect.top);
    const int bands = active ? static_cast<int>(this->levels.size())
                             : BandCount(MulDiv(width, USER_DEFAULT_SCREEN_DPI, GetDpiForWindow(window)));

    if (width < 3 * bands || layout.rowHeight < 1) {
        return false;
    }

    if (mode == DrawMode::Colored) {
        DrawPeakMeter(dc, rect, layout, bands, this->levels);
        return true;
    }

    /* preserve alpha on acrylic so Windows can blend the caption into the bars. */
    const auto& palette = wtl::Theme::Current();
    const wtl::PanelBrush brush(window, palette.graphBackground, palette.background);
    for (int band = 0; band < bands; ++band) {
        const int lit = static_cast<int>(std::ceil(this->levels[band] * Rows));
        if (lit > 0) {
            const int top = rect.bottom - layout.Offset(lit - 1) - layout.rowHeight;
            brush.Fill(dc,
                { rect.left + band * width / bands, top, rect.left + (band + 1) * width / bands - 2,
                    rect.bottom - layout.inset });
        }
    }

    /* cut all bands at once to keep the number of acrylic fills small. */
    const wtl::PanelBrush background(window, palette.background);
    for (int row = 1; row < Rows; ++row) {
        const int y = rect.bottom - layout.Offset(row);
        background.Fill(dc, { rect.left, y, rect.right, y + 1 });
    }
    return true;
}
