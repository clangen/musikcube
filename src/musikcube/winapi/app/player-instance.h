#pragma once

#include <windows.h>
#include <string>

/* serialize startup until the frame can accept another launch. test
instances skip both the lock and the window marker. */
class PlayerInstance {
public:
    enum class Result { Start, Redirected, Failed };

    PlayerInstance() = default;
    ~PlayerInstance();
    PlayerInstance(const PlayerInstance&) = delete;
    PlayerInstance& operator=(const PlayerInstance&) = delete;

    Result Start(bool indexer, const std::wstring& host);
    bool Publish(HWND frame);
    static void Remove(HWND frame);

private:
    void Unlock();

    HANDLE startup = nullptr;
};
