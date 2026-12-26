#include "theme/menu.h"
#include "theme/theme.h"
#undef NDEBUG
#include <cassert>

namespace {
    bool checked = false;

    void CheckMenu(HWND popup) {
        // Capture the same client bitmap Windows uses for menu animations.
        // Reading the screen after a hover would hide a bad opening frame.
        RECT client {};
        GetClientRect(popup, &client);
        HDC target = GetDC(popup);
        HDC dc = CreateCompatibleDC(target);
        HBITMAP bitmap = CreateCompatibleBitmap(target, client.right, client.bottom);
        auto previous = SelectObject(dc, bitmap);
        SendMessageW(popup, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);

        const auto& palette = wtl::Theme::Current();
        const int gutter = MulDiv(20, GetDpiForWindow(popup), USER_DEFAULT_SCREEN_DPI);
        const int height = client.bottom / 4;
        for (int row = 0; row < 2; ++row) {
            const COLORREF expected = row ? palette.mutedForeground : palette.foreground;
            bool found = false;
            for (int y = row * height; y < (row + 1) * height; ++y) {
                for (int x = client.right - gutter; x < client.right; ++x) {
                    found |= GetPixel(dc, x, y) == expected;
                }
            }
            assert(found);
        }

        // Both shortcuts end in K. Their rightmost ink must line up even
        // though the command names and key combinations differ in length.
        auto rightEdge = [&](int row) {
            const auto background = GetPixel(dc, 0, row * height);
            for (int x = client.right - 1; x >= 0; --x) {
                for (int y = row * height; y < (row + 1) * height; ++y) {
                    if (GetPixel(dc, x, y) != background) {
                        return x;
                    }
                }
            }
            return -1;
        };
        const int edge = rightEdge(2);
        assert(edge > client.right - 2 * gutter && edge < client.right - gutter);
        assert(edge == rightEdge(3));

        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteDC(dc);
        ReleaseDC(popup, target);
    }

    LRESULT CALLBACK Owner(HWND window, UINT message, WPARAM w, LPARAM l) {
        if (message == WM_MEASUREITEM) {
            return wtl::Theme::MeasureMenu(*reinterpret_cast<MEASUREITEMSTRUCT*>(l));
        }
        if (message == WM_DRAWITEM) {
            return wtl::Theme::DrawMenu(*reinterpret_cast<DRAWITEMSTRUCT*>(l));
        }
        if (message == WM_ENTERIDLE && w == MSGF_MENU) {
            CheckMenu(reinterpret_cast<HWND>(l));
            checked = true;
            EndMenu();
            return 0;
        }
        if (message == WM_TIMER) {
            EndMenu();
            return 0;
        }
        return DefWindowProcW(window, message, w, l);
    }
}

int main() {
    wtl::Theme::Initialize(wtl::Theme::Mode::Dark);
    WNDCLASSW type {};
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpfnWndProc = Owner;
    type.lpszClassName = L"WtlMenuTest";
    assert(RegisterClassW(&type));
    HWND owner =
        CreateWindowW(type.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, type.hInstance, nullptr);
    assert(owner);
    HMENU menu = CreatePopupMenu();
    for (UINT flags : { MF_ENABLED, MF_GRAYED }) {
        HMENU submenu = CreatePopupMenu();
        assert(AppendMenuW(submenu, MF_STRING, 1, L"Item"));
        assert(AppendMenuW(menu, MF_POPUP | flags, reinterpret_cast<UINT_PTR>(submenu), L"Submenu"));
    }
    assert(AppendMenuW(menu, MF_STRING, 2, L"&Open\tCtrl+K"));
    assert(AppendMenuW(menu, MF_STRING | MF_GRAYED, 3, L"Open another window\tCtrl+Shift+K"));
    assert(SetTimer(owner, 1, 3000, nullptr));
    wtl::Theme::TrackMenu(menu, TPM_RETURNCMD | TPM_NOANIMATION, 0, 0, owner);
    KillTimer(owner, 1);
    DestroyMenu(menu);
    DestroyWindow(owner);
    assert(checked);
}
