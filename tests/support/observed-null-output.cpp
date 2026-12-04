#include <musikcore/context.h>
#include <musikcore/plugin.h>
#include <mutex>

namespace {
    std::mutex mutex;
    mc_wakeup_fn wake = nullptr;
    void* context = nullptr;
}

/* the managed runtime fixture subscribes only while waiting for a device write.
unregistering joins any callback before its host state leaves scope. */
extern "C" MC_PLUGIN_API void MC_CALL ObserveNullOutputWrites(mc_wakeup_fn callback, void* data) {
    std::lock_guard lock(mutex);
    wake = callback;
    context = data;
}

void NotifyNullOutputWrite() noexcept {
    std::lock_guard lock(mutex);
    if (wake) {
        wake(context);
    }
}
