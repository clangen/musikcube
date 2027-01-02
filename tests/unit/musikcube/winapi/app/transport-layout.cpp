#include "app/playback/transport-layout.h"
#undef NDEBUG
#include <cassert>

namespace {
    RECT Bounds(HWND child) {
        RECT bounds {};
        assert(GetWindowRect(child, &bounds));
        MapWindowPoints(nullptr, GetParent(child), reinterpret_cast<POINT*>(&bounds), 2);
        return bounds;
    }

    bool Visible(HWND child) {
        return (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) != 0;
    }
}

int main() {
    const auto host = CreateWindowW(L"STATIC", nullptr, WS_POPUP, 0, 0, 1800, 600, nullptr, nullptr, nullptr, nullptr);
    assert(host);
    const auto child = [host] {
        return CreateWindowW(L"STATIC", nullptr, WS_CHILD, 0, 0, 0, 0, host, nullptr, nullptr, nullptr);
    };

    const auto cover = child();
    const auto visualizer = child();
    assert(cover && visualizer);
    PlaybackPanel panel;
    CWindow* controls[] = {
        &panel.shuffle,
        &panel.repeat,
        &panel.mute,
        &panel.previous,
        &panel.playPause,
        &panel.stop,
        &panel.next,
        &panel.volumeLabel,
        &panel.volume,
        &panel.volumePercent,
        &panel.nowPlaying,
        &panel.credits,
        &panel.elapsed,
        &panel.position,
        &panel.durationLabel,
    };
    for (auto control : controls) {
        control->Attach(child());
    }

    /* the floating pane changes height at the same logical width,
    regardless of the monitor or application zoom. */
    for (auto scale : { wtl::DisplayScale(96), wtl::DisplayScale(120, 110) }) {
        for (const int width : { 180, 299, 300, 900 }) {
            const bool compact = width < 300;
            const int header = scale.Pixels(24);
            const RECT bounds { 0, header, scale.Pixels(width), header + scale.Pixels(compact ? 115 : 62) };
            for (const bool flipped : { false, true }) {
                const auto arrange = [&](double reveal) {
                    wtl::ChildLayout layout(host);
                    TransportLayout::Arrange(layout, bounds, scale, cover, visualizer, panel, reveal, flipped);
                    layout.Apply();
                };

                panel.playingId = 0;
                arrange(0);
                assert(!Visible(cover) && !Visible(panel.credits) && Visible(panel.nowPlaying));
                const auto initial = Bounds(panel.shuffle);
                const auto label = Bounds(panel.nowPlaying);

                panel.loadingTrack = true;
                arrange(0.5);
                assert(Visible(cover) && Visible(panel.credits));
                const auto partial = Bounds(cover);

                panel.loadingTrack = false;
                panel.playingId = 1;
                arrange(1);
                const auto grid = Bounds(panel.shuffle);
                const auto artwork = Bounds(cover);
                const auto title = Bounds(panel.nowPlaying);
                const auto credits = Bounds(panel.credits);
                const auto seek = Bounds(panel.position);
                assert(artwork.right - artwork.left > partial.right - partial.left);
                assert(Visible(panel.credits) && title.bottom <= credits.top && credits.bottom <= seek.top);
                assert(title.right <= Bounds(panel.volumeLabel).left);
                assert(Bounds(panel.elapsed).right == seek.left && Bounds(panel.durationLabel).left == seek.right);
                assert(Bounds(panel.volumePercent).right == Bounds(panel.durationLabel).right);
                if (compact || !flipped) {
                    assert(bounds.right - Bounds(panel.durationLabel).right == scale.Pixels(4) + scale.Pixels(8));
                }
                assert(seek.right > seek.left && seek.bottom <= bounds.bottom);
                assert(
                    Bounds(panel.previous).left == grid.left && Bounds(visualizer).right == Bounds(panel.next).right);
                assert(flipped ? artwork.right <= grid.left : Bounds(visualizer).right <= artwork.left);

                /* only the wide layout slides its text beside the artwork. */
                if (compact) {
                    assert(title.top >= Bounds(panel.previous).bottom && title.left == label.left);
                }
                else {
                    assert(EqualRect(&grid, &initial) && title.left > label.left);
                    assert(title.top < Bounds(panel.previous).top);
                }
            }
        }
    }

    /* both clocks must fit the full duration even in a floating player.
    change the font as well as the available space at each scale. */
    panel.elapsed.SetWindowText(L"0:00");
    panel.volumeLabel.SetWindowText(L"Volume:");
    panel.volumePercent.SetWindowText(L"100%");
    const auto fits = [](HWND control, HWND sample) {
        const auto rect = Bounds(control);
        assert(rect.right - rect.left >= wtl::LinearLayout::Text(sample).Measure(1000).cx);
    };
    for (int dpi : { 96, 120, 144, 168, 192 }) {
        const wtl::DisplayScale scale(dpi);
        LOGFONTW font {};
        font.lfHeight = scale.FontHeight(8);
        wcscpy_s(font.lfFaceName, L"Tahoma");
        const auto face = CreateFontIndirectW(&font);
        assert(face);
        for (auto control : controls) {
            control->SetFont(face);
        }
        for (int width : { 270, 900 }) {
            panel.durationLabel.SetWindowText(width < TransportLayout::CompactThreshold ? L"100:00" : L"1000:00");
            wtl::ChildLayout layout(host);
            TransportLayout::Arrange(
                layout, { 0, 0, scale.Pixels(width), scale.Pixels(120) }, scale, cover, visualizer, panel, 0, false);
            layout.Apply();
            fits(panel.elapsed, panel.durationLabel);
            fits(panel.durationLabel, panel.durationLabel);
            fits(panel.volumeLabel, panel.volumeLabel);
            fits(panel.volumePercent, panel.volumePercent);
            assert(Bounds(panel.position).right > Bounds(panel.position).left);
        }
        for (auto control : controls) {
            control->SetFont(nullptr);
        }
        DeleteObject(face);
    }

    DestroyWindow(host);
}
