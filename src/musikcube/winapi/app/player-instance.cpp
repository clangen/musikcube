#include "app/player-instance.h"
#include "app/main-window.h"

namespace {
    constexpr wchar_t StartupMutex[] = LR"(Local\musikcube.winapi.startup)";
    constexpr wchar_t PrimaryFrame[] = L"musikcube.winapi.primary";
    constexpr DWORD StartupTimeoutMs = 15000;
    constexpr DWORD ActivateTimeoutMs = 3000;
    constexpr ULONG_PTR ShowPlayer = 0x4d430001;
    constexpr ULONG_PTR ShowFolders = 0x4d430002;

    HWND FindPlayer() {
        HWND frame = nullptr;
        while ((frame = FindWindowExW(nullptr, frame, MainWindow::FrameClass, nullptr))) {
            if (GetPropW(frame, PrimaryFrame)) {
                return frame;
            }
        }
        return nullptr;
    }

    bool Activate(HWND frame, bool indexer, const std::wstring& host) {
        DWORD process = 0;
        if (!GetWindowThreadProcessId(frame, &process)) {
            return false;
        }

        /* the process launched by Explorer can pass its foreground permission
        to the player. only the player knows how to unwind its tray fade. */
        AllowSetForegroundWindow(process);
        COPYDATASTRUCT request {};
        request.dwData = indexer ? ShowFolders : ShowPlayer;
        request.cbData = static_cast<DWORD>(host.size() * sizeof(wchar_t));
        request.lpData = host.empty() ? nullptr : const_cast<wchar_t*>(host.data());
        DWORD_PTR accepted = 0;
        return SendMessageTimeoutW(frame, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&request),
                   SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, ActivateTimeoutMs, &accepted) &&
            accepted;
    }
}

PlayerInstance::~PlayerInstance() {
    this->Unlock();
}

void PlayerInstance::Unlock() {
    if (this->startup) {
        ReleaseMutex(this->startup);
        CloseHandle(this->startup);
        this->startup = nullptr;
    }
}

PlayerInstance::Result PlayerInstance::Start(bool indexer, const std::wstring& host) {
    const auto mutex = CreateMutexW(nullptr, FALSE, StartupMutex);
    if (!mutex) {
        return Result::Failed;
    }

    const auto wait = WaitForSingleObject(mutex, StartupTimeoutMs);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        CloseHandle(mutex);
        return Result::Failed;
    }

    this->startup = mutex;
    if (const HWND frame = FindPlayer()) {
        this->Unlock();
        return Activate(frame, indexer, host) ? Result::Redirected : Result::Failed;
    }

    return Result::Start;
}

bool PlayerInstance::Publish(HWND frame) {
    if (!this->startup) {
        return true;
    }
    const bool published = SetPropW(frame, PrimaryFrame, frame) != FALSE;
    this->Unlock();
    return published;
}

void PlayerInstance::Remove(HWND frame) {
    RemovePropW(frame, PrimaryFrame);
}

LRESULT MainWindow::OnLaunch(UINT, WPARAM, LPARAM data, BOOL&) {
    const auto* request = reinterpret_cast<const COPYDATASTRUCT*>(data);
    if (this->closing || !GetPropW(this->m_hWnd, PrimaryFrame) || !request ||
        (request->dwData != ShowPlayer && request->dwData != ShowFolders))
    {
        return FALSE;
    }

    /* a forwarded host is a counted UTF-16 string from the command line. */
    constexpr size_t maxCommandChars = 32767;
    std::wstring host;
    if (request->cbData) {
        if (request->dwData != ShowPlayer || !request->lpData || request->cbData % sizeof(wchar_t) ||
            request->cbData > maxCommandChars * sizeof(wchar_t))
        {
            return FALSE;
        }
        host.assign(static_cast<const wchar_t*>(request->lpData), request->cbData / sizeof(wchar_t));
        if (host.find(L'\0') != std::wstring::npos) {
            return FALSE;
        }
    }

    if (!this->IsWindowEnabled()) {
        ::SetForegroundWindow(::GetLastActivePopup(this->m_hWnd));
        /* don't change libraries or start a second modal loop underneath
        an open settings dialog. only a plain activation has succeeded. */
        return request->dwData == ShowPlayer && host.empty();
    }

    this->RestorePlayer();
    if (request->dwData == ShowFolders) {
        return this->PostMessage(WM_COMMAND, Folders);
    }
    else if (!host.empty()) {
        try {
            this->connections->OpenHost(host);
        }
        catch (const std::exception& error) {
            this->ConnectionError(DefaultLocalLibrary, wtl::Wide(error.what()));
            return FALSE;
        }
    }
    return TRUE;
}
