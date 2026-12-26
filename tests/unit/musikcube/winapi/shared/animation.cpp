#include "animation/animation.h"
#include "animation/bitmap-fade.h"
#undef NDEBUG
#include <cassert>

int main() {
    using wtl::Animation;
    using wtl::Easing;
    assert(Animation::Progress(0, 0, Easing::Linear) == 1);
    assert(Animation::Progress(25, 100, Easing::Smooth) == 0.15625);
    assert(Animation::Progress(50, 100, Easing::EaseOut) == 0.75);
    assert(Animation::Progress(200, 100, Easing::Smooth) == 1);

    // Crossfade over a fully visible background, then fade to empty.
    wtl::BitmapFade fade { 0.5, 1 };
    int layers = 0;
    fade.PaintLayers(1, 2, [&](int image, BYTE alpha) {
        assert(image == ++layers);
        assert(alpha == (image == 1 ? 255 : 128));
    });
    assert(layers == 2);
    fade.PaintLayers(1, 0, [&](int image, BYTE alpha) {
        assert(image == 1 && alpha == 128);
        ++layers;
    });
    assert(layers == 3);

    HWND host = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 32, 32, nullptr, nullptr, nullptr, nullptr);
    assert(host);
    Animation first, second;
    double a = -1, b = -1;
    first.Start(host, 0, Easing::Linear, [&](double t) {
        a = t;
    });
    assert(a == 1 && !first.Running());

    // The same test runs with Windows animations disabled. In that case
    // both phases complete immediately, without installing timers.
    int done = 0;
    int tickCount = 0;
    first.Start(host, 20, Easing::Smooth, [&](double t) {
        a = t;
        if (t == 1) {
            ++done;
            first.Start(host, 20, Easing::Linear, [&](double p) {
                if (p == 1) {
                    ++done;
                }
            });
        }
    });
    // Even a late first timer must deliver the intermediate steps.
    const auto countSteps = [&, calls = 0](double t) mutable {
        b = t;
        tickCount = ++calls;
    };
    second.Start(host, 20, Easing::EaseOut, countSteps, 5);
    const bool stepped = second.Running();
    const auto deadline = GetTickCount64() + 3000;
    while ((first.Running() || second.Running()) && GetTickCount64() < deadline) {
        MSG message {};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            DispatchMessageW(&message);
        }
        Sleep(1);
    }
    assert(a == 1 && b == 1 && done == 2);
    assert(!stepped || tickCount >= 5);
    first.Start(host, 500, Easing::Smooth, [&](double) {
    });
    second.Start(host, 500, Easing::Linear, [&](double) {
    });
    first.Stop();
    assert(!first.Running());
    DestroyWindow(host);
    assert(!second.Running());
}
