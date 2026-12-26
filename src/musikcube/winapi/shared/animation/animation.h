#pragma once
#include <windows.h>
#include <functional>
#include <memory>

namespace wtl {
    enum class Easing { Linear, Smooth, EaseOut };

    // One interruptible transition on a window's UI thread. The owner can
    // run independent animations on the same HWND without reserving timer IDs.
    class Animation {
    public:
        Animation() = default;
        ~Animation() { Stop(); }
        Animation(const Animation&) = delete;
        Animation& operator=(const Animation&) = delete;

        // Progress starts at zero and finishes at one. With animations disabled
        // or no timer available, only the final value is delivered.
        // Set maxStepMs to keep a busy UI thread from skipping most of a short
        // transition in one tick. By default the clock follows elapsed time.
        void Start(HWND owner, UINT durationMs, Easing easing, std::function<void(double)> update, UINT maxStepMs = 0);
        void Stop();
        bool Running() const { return window != nullptr; }
        static double Progress(ULONGLONG elapsedMs, UINT durationMs, Easing easing);

    private:
        static LRESULT CALLBACK Input(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
        HWND window = nullptr;
        UINT_PTR Id() const { return reinterpret_cast<UINT_PTR>(this); }
        ULONGLONG lastTick = 0, elapsed = 0;
        UINT duration = 0, maxStep = 0;
        Easing curve = Easing::Linear;
        using Callback = std::function<void(double)>;
        std::shared_ptr<Callback> tick;
    };
}
