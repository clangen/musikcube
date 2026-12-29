#include "mini-backdrop.h"
#include <dwmapi.h>
#include <DispatcherQueue.h>
#include <windows.ui.composition.interop.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <commctrl.h>

#include <memory>

namespace mini {
    namespace {
        using namespace winrt::Windows::UI::Composition;

        struct Backdrop {
            winrt::Windows::System::DispatcherQueueController queue { nullptr };
            Compositor compositor { nullptr };
            Desktop::DesktopWindowTarget target { nullptr };

            void Create(HWND window, const Layout& bounds) {
                const BOOL enable = TRUE;
                winrt::check_hresult(
                    DwmSetWindowAttribute(window, DWMWA_USE_HOSTBACKDROPBRUSH, &enable, sizeof(enable)));

                /* the WTL message loop also pumps the compositor's queue.
                reuse the thread's queue when another component owns it. */
                if (!winrt::Windows::System::DispatcherQueue::GetForCurrentThread()) {
                    DispatcherQueueOptions options { sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE };
                    winrt::check_hresult(CreateDispatcherQueueController(
                        options, reinterpret_cast<PDISPATCHERQUEUECONTROLLER*>(winrt::put_abi(this->queue))));
                }

                this->compositor = Compositor();
                auto desktop = this->compositor.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();
                winrt::check_hresult(desktop->CreateDesktopWindowTarget(window, FALSE,
                    reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(
                        winrt::put_abi(this->target))));

                /* the blur stops inside the rim. the layered surface
                extends the tint over the caret and paints the shadow. */
                const float radius = CornerRadius * bounds.scale;
                auto shape = this->compositor.CreateRoundedRectangleGeometry();
                shape.Size({ Width * bounds.scale, bounds.BodyHeight() * bounds.scale });
                shape.CornerRadius({ radius, radius });

                auto panel = this->compositor.CreateSpriteVisual();
                panel.Size(shape.Size());
                panel.Offset({ float(bounds.body.x), float(bounds.body.y), 0.f });
                panel.Brush(this->compositor.CreateHostBackdropBrush());
                panel.Clip(this->compositor.CreateGeometricClip(shape));
                this->target.Root(panel);
            }
        };

        LRESULT CALLBACK Lifetime(HWND window, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
            if (msg == WM_NCDESTROY) {
                RemoveWindowSubclass(window, Lifetime, id);
                delete reinterpret_cast<Backdrop*>(data);
            }
            return DefSubclassProc(window, msg, w, l);
        }
    }

    bool AttachBackdrop(HWND window, const Layout& bounds) {
        try {
            auto sheet = std::make_unique<Backdrop>();
            sheet->Create(window, bounds);

            /* the subclass releases the composition target before Windows
            destroys its host. until attachment succeeds we own the sheet. */
            if (SetWindowSubclass(window, Lifetime, 1, reinterpret_cast<DWORD_PTR>(sheet.get()))) {
                sheet.release();
                return true;
            }
        }
        catch (const winrt::hresult_error&) {
            /* fall back to the opaque gradient if composition is unavailable. */
        }
        return false;
    }
}
