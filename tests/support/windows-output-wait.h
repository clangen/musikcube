#pragma once

#include <atomic>
#include <chrono>
#include <semaphore>

/* only the copy of the native output compiled into the test executable uses
this gate. the installed DLL is exercised independently through its C table. */
namespace output_wait_test {
    inline std::binary_semaphore entered { 0 };
    inline std::binary_semaphore stopping { 0 };
    inline std::atomic<bool> armed { false };

    inline void AtDeviceWait() {
        if (armed.load()) {
            entered.release();
            stopping.acquire();
        }
    }

    inline void OnStop() {
        if (armed.exchange(false)) {
            stopping.release();
        }
    }
}
