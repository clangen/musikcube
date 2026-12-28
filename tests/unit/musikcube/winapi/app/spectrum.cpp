#include "app/playback/spectrum.h"
#include "app/playback/mini-visual.h"
#include "shared/drawing/rounded.h"
#include "shared/theme/theme.h"
#include <musikcore/visualizer.h>
#undef NDEBUG
#include <cassert>

static int reads = 0;

/* light every row without requiring a playback device. */
mc_result MC_CALL mc_visualizer_read_spectrum(const mc_context*, float* bins, size_t capacity, uint32_t* rate) {
    ++reads;
    std::fill_n(bins, capacity, 85.f);
    *rate = 48000;
    return MC_OK;
}

int main() {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    assert(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    wtl::Theme::Initialize(wtl::Theme::Mode::Dark);
    HWND host = CreateWindowW(L"STATIC", nullptr, WS_POPUP, 0, 0, 200, 100, nullptr, nullptr, nullptr, nullptr);
    HDC screen = GetDC(host);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, 200, 100);
    assert(host && screen && dc && bitmap);
    auto previous = SelectObject(dc, bitmap);
    const auto background = wtl::Theme::Current().background;
    Spectrum spectrum;
    SpectrumSample sample;
    assert(sample.Read(nullptr));
    assert(spectrum.Update(sample, 192));
    Spectrum popup;
    popup.Update(sample, mini::Width, true);
    assert(reads == 1 && popup.Levels().size() == mini::Bands);
    popup.Clear();
    assert(popup.Levels().empty());

    for (int height = 15; height <= 80; ++height) {
        const RECT bounds { 3, 5, 195, 5 + height };
        for (auto mode : { Spectrum::DrawMode::Colored, Spectrum::DrawMode::Monochrome }) {
            SetDCBrushColor(dc, background);
            FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            assert(spectrum.Draw(host, dc, bounds, mode));

            /* scan a column of the rendered bitmap, including both outer rows. */
            const int thickness = (height - 7) / 8;
            const int margin = (height - 8 * thickness - 7) / 2;
            for (int y = 0; y < height; ++y) {
                const int offset = y - margin;
                const bool lit = offset >= 0 && offset < 8 * (thickness + 1) && offset % (thickness + 1) < thickness;
                assert((GetPixel(dc, bounds.left + 1, bounds.bottom - 1 - y) != background) == lit);
            }
        }
    }
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(host, screen);
    DestroyWindow(host);
    Gdiplus::GdiplusShutdown(token);
}
