#include "app/playback/mini-visual.h"
#include "app/tray-transition.h"
#include "shared/theme/theme.h"
#include <cmath>
#undef NDEBUG
#include <cassert>

namespace {
    using namespace Gdiplus;

    mini::Cover Solid(Color color) {
        Bitmap bitmap(32, 32, PixelFormat32bppPARGB);
        Graphics(&bitmap).Clear(color);
        return mini::Cover::From(bitmap);
    }

    void CheckTransition() {
        const tray::Transition show { true, 0 };
        const tray::Transition reverse { false, show.Opacity(.5) };
        assert(show.Duration() == 200 && show.Opacity(0) == 0 && show.Opacity(1) == 1);
        assert(reverse.Opacity(0) == .75 && reverse.Opacity(1) == 0 && reverse.Duration() < tray::Transition::HideMs);

        const auto red = Solid(Color::Red);
        const auto blue = Solid(Color::Blue);
        const auto missing = Solid(Color::Transparent);
        assert(missing.pixels.empty());

        mini::Cover frame;
        frame.Blend(red, blue, 0);
        assert(frame.pixels == red.pixels);
        frame.Blend(red, blue, .5f);
        assert(frame.pixels[frame.pixels.size() / 2] == 0xff800080);

        /* interrupt the fade, then lose the artwork. */
        mini::Cover interrupted;
        interrupted.Blend(frame, missing, 0);
        assert(interrupted.pixels == frame.pixels);
        interrupted.Blend(frame, missing, .5f);
        assert(interrupted.palette.cover == .5f);
        interrupted.Blend(frame, missing, 1);
        assert(interrupted.pixels.empty() && interrupted.palette.low.GetValue() == mini::Palette {}.low.GetValue());
    }

    void CheckThumbnail(int width, int height) {
        const auto art = Solid(Color::Red);
        Bitmap frame(width, height, PixelFormat32bppPARGB);
        mini::PaintThumbnail(frame, {}, art, {});

        Bitmap active(width, height, PixelFormat32bppPARGB);
        mini::PaintThumbnail(active, {}, art, std::vector<float>(mini::Bands, 1.f));

        /* sample across each band to avoid the gaps between cells. */
        const auto contrastAt = [&](int y) {
            int contrast = 0;
            for (int x = width / 2; x < width; ++x) {
                Color idle, lit;
                assert(frame.GetPixel(x, y, &idle) == Ok && active.GetPixel(x, y, &lit) == Ok);
                contrast = std::max(contrast, lit.GetR() - idle.GetR());
            }
            return contrast;
        };

        /* the last cell should still be visible, then disappear completely
        at the bottom edge without cutting the spectrum short. */
        constexpr int minimumContrast = 12;
        assert(contrastAt(0) >= minimumContrast);
        assert(contrastAt(height - 3) > 0);
        assert(contrastAt(height - 1) == 0);

        /* measure the sleeve itself. stretching the same bitmap into a
        taller Explorer preview used to stretch the artwork with it. */
        int left = width, right = 0, top = height, bottom = 0;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                Color pixel;
                assert(frame.GetPixel(x, y, &pixel) == Ok);
                if (pixel.GetR() > 240 && pixel.GetB() < 10) {
                    left = std::min(left, x);
                    right = std::max(right, x);
                    top = std::min(top, y);
                    bottom = std::max(bottom, y);
                }
            }
        }

        assert(right > left && bottom > top);
        assert(std::abs((right - left) - (bottom - top)) <= 1);
        assert(std::abs(top + bottom + 1 - height) <= 2);
    }

    void CheckTheme() {
        using wtl::Theme::Mode;
        const auto layout =
            mini::Layout::Place({ 100, 1040, 120, 1060 }, { 0, 0, 1920, 1080 }, { 0, 0, 1920, 1040 }, 96);
        const auto cover = Solid(Color::Red);
        Color artwork;
        for (auto mode : { Mode::Light, Mode::Dark, Mode::GruvboxDarkMedium }) {
            wtl::Theme::SetMode(mode);
            const auto& theme = wtl::Theme::Current();
            Bitmap frame(layout.size.cx, layout.size.cy, PixelFormat32bppPARGB);
            auto pixel = [&](int x, int y) {
                Color result;
                assert(frame.GetPixel(layout.body.x + x, layout.body.y + y, &result) == Ok);
                return result;
            };
            mini::Display display;
            display.available = true;
            display.title = L"A long title across the entire spectrum";
            mini::Paint(frame, layout, display, {}, {});
            assert(pixel(156, 132).ToCOLORREF() == theme.foreground);
            const auto idle = pixel(42, 19);
            mini::Paint(frame, layout, display, {}, std::vector<float>(mini::Bands, 1.f));
            const auto lit = pixel(42, 19);
            const int contrast = std::abs(lit.GetR() - idle.GetR()) + std::abs(lit.GetG() - idle.GetG()) +
                std::abs(lit.GetB() - idle.GetB());
            assert(contrast > 70);

            /* the taskbar preview shares the surface, even without a tray popup. */
            Bitmap preview(240, 135, PixelFormat32bppPARGB);
            mini::PaintThumbnail(preview, display, {}, {});
            Color bottom;
            assert(preview.GetPixel(120, 134, &bottom) == Ok);
            assert(std::abs(bottom.GetR() - GetRValue(theme.surface)) < 5 &&
                std::abs(bottom.GetG() - GetGValue(theme.surface)) < 5 &&
                std::abs(bottom.GetB() - GetBValue(theme.surface)) < 5);

            mini::Paint(frame, layout, display, cover, {});
            if (mode == Mode::Light) {
                artwork = pixel(210, 130);
            }
            assert(pixel(210, 130).GetValue() == artwork.GetValue());
        }
    }

    void CheckIdle(UINT dpi) {
        const RECT monitor { 0, 0, 1920, 1080 }, work { 0, 0, 1920, 1040 };
        const RECT icon { 720, 1042, 744, 1066 };
        const auto full = mini::Layout::Place(icon, monitor, work, dpi);
        mini::Display display;
        display.available = true;
        display.title = L"Nessun brano in riproduzione";
        const auto compact = mini::Layout::Place(icon, monitor, work, dpi, display.title);
        assert(compact.Idle() && compact.size.cy < full.size.cy);
        assert(compact.origin.y + compact.size.cy == full.origin.y + full.size.cy);
        const RECT slider = compact.Control(mini::Seek);
        assert(IsRectEmpty(&slider));
        const auto play = compact.Control(mini::Play);
        assert(compact.Control(mini::Open).bottom < play.top);
        assert(std::abs(compact.origin.y + play.top - full.origin.y - full.Control(mini::Play).top) <= 1);

        /* the hit target and painted button move together. a late cover
        and the meter decay must not cover the stopped status. */
        Bitmap frame(compact.size.cx, compact.size.cy, PixelFormat32bppPARGB);
        mini::Paint(frame, compact, display, Solid(Color::Red), std::vector<float>(mini::Bands, 1.f));
        Color pixel;
        assert(frame.GetPixel((play.left + play.right) / 2, play.top + std::lround(7 * compact.scale), &pixel) == Ok);
        assert(pixel.ToCOLORREF() == wtl::Theme::Current().foreground);

        const auto longer = mini::Layout::Place(icon, monitor, work, dpi, display.title + L" " + display.title);
        assert(longer.idleHeader > compact.idleHeader &&
            longer.Control(mini::Open).bottom < longer.Control(mini::Play).top);
        const auto side = mini::Layout::Place({ 0, 980, 24, 1000 }, monitor, monitor, dpi, display.title);
        assert(side.edge == mini::Edge::Left && side.tip < side.BodyHeight() - mini::CornerRadius);
    }

    void CheckGrid(UINT dpi) {
        const RECT monitor { -1920, 0, 0, 1080 }, work { -1920, 0, 0, 1040 };
        auto panel = mini::Layout::Place({ -24, 1041, -4, 1070 }, monitor, work, dpi);
        assert(panel.edge == mini::Edge::Bottom);
        assert(panel.origin.x + panel.body.x + std::lround(mini::Width * panel.scale) <= work.right);
        assert(panel.origin.y + panel.size.cy - panel.body.y <= work.bottom);
        assert(mini::Layout::Place({ -700, 0, -680, 24 }, monitor, monitor, dpi).edge == mini::Edge::Top);
        assert(mini::Layout::Place({ -1920, 500, -1900, 520 }, monitor, monitor, dpi).edge == mini::Edge::Left);
        assert(mini::Layout::Place({ -24, 500, -4, 520 }, monitor, monitor, dpi).edge == mini::Edge::Right);

        /* reserve enough room for the whole track before the clock rolls
        over. a longer duration should take space from both slider ends. */
        panel.MeasureTimes(L"0:00", L"4:02");
        const auto shortTrack = panel.Control(mini::Seek);
        panel.MeasureTimes(L"0:00", L"102:32");
        const auto longTrack = panel.Control(mini::Seek);
        assert(longTrack.left > shortTrack.left && longTrack.right < shortTrack.right);
        panel.MeasureTimes(L"100:01", L"102:32");
        const auto later = panel.Control(mini::Seek);
        assert(EqualRect(&longTrack, &later));
        panel.MeasureTimes(L"100:01", L"--:--");
        assert(panel.Control(mini::Seek).left >= longTrack.left);

        Bitmap idle(panel.size.cx, panel.size.cy, PixelFormat32bppPARGB);
        Bitmap full(panel.size.cx, panel.size.cy, PixelFormat32bppPARGB);
        mini::Paint(idle, panel, {}, {}, {});
        mini::Paint(full, panel, {}, {}, std::vector<float>(mini::Bands, 1.f));

        /* compare lit and idle frames in a column clear of the artwork
        and controls. the bottom third should be identical in both. */
        const int x = panel.body.x + std::lround(210 * panel.scale);
        const int height = std::lround(mini::Height * panel.scale);
        const int cutoff = std::lround(mini::Height * panel.scale * 2 / 3);
        int first = -1, last = -1;
        std::vector<int> cells, gaps;
        int run = 0;

        for (int y = 0; y < height; ++y) {
            Color a, b;
            assert(idle.GetPixel(x, panel.body.y + y, &a) == Ok && full.GetPixel(x, panel.body.y + y, &b) == Ok);
            if (a.GetValue() != b.GetValue()) {
                assert(y < cutoff);
                if (first < 0) {
                    first = y;
                }
                if (!run && last >= 0) {
                    gaps.push_back(y - last - 1);
                }
                last = y;
                ++run;
            }
            else if (run) {
                cells.push_back(run);
                run = 0;
            }
        }

        assert(first >= 0 && first < height / 6);
        assert(last > height / 2);
        assert(cells.size() >= mini::Rows - 2);
        for (int cell : cells) {
            assert(cell == cells.front());
        }
        for (int gap : gaps) {
            assert(gap == gaps.front() && gap > 0);
        }
    }
}

int main() {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    assert(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    CheckTransition();
    CheckTheme();
    CheckThumbnail(200, 148);
    CheckThumbnail(240, 135);
    CheckThumbnail(320, 100);

    for (UINT dpi : { 96, 120, 144, 168, 192 }) {
        CheckIdle(dpi);
        CheckGrid(dpi);
    }
    Gdiplus::GdiplusShutdown(token);
}
