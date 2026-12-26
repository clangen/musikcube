#pragma once
#include <windows.h>
#include <functional>

namespace wtl {
    // One per top-level window. Attach before creating children, then Show
    // after the initial layout. Solid and acrylic frames share the same API.
    class Frame {
    public:
        Frame() = default;
        ~Frame();
        Frame(const Frame&) = delete;
        Frame& operator=(const Frame&) = delete;

        bool Attach(HWND window, std::function<void(HDC, RECT)> paintBackground = {});
        void Show(int command);
        void SetAcrylic(bool enabled);
        bool AcrylicAvailable() const { return available; }
        bool AcrylicActive() const { return active; }

        // Opt native controls into a separate surface whenever their host
        // uses acrylic. Custom panels and drag overlays don't need this.
        static void Opaque(HWND child);
        static bool IsOpaqueLayer(HWND child);
        static void ExcludeLayeredChildren(HWND window, HDC dc);

        // Window drags are automatic. Bracket a custom splitter drag with
        // these calls so ChildLayout can use the same resize preview.
        static void BeginResize(HWND window);
        static void EndResize(HWND window);

        // Keep the old layout visible while a command changes both the
        // contents and positions of native controls.
        class ScopedUpdate {
        public:
            explicit ScopedUpdate(Frame& frame);
            ~ScopedUpdate();
            ScopedUpdate(const ScopedUpdate&) = delete;
            ScopedUpdate& operator=(const ScopedUpdate&) = delete;

        private:
            Frame* owner = nullptr;
        };

    private:
        friend class ChildLayout;
        static Frame* Find(HWND window);
        static RECT* Preview(HWND window);
        static LRESULT CALLBACK Input(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
        void Detach();

        HWND window = nullptr;
        std::function<void(HDC, RECT)> background;
        bool active = false;
        bool available = false;
        bool initialized = false;
        bool resizing = false;
        RECT preview {};
    };
}
