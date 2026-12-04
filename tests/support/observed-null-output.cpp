#include <musikcore/context.h>
#include <musikcore/plugin.h>
#include <mutex>

namespace {
    std::mutex mutex;
    bool admission = false;
    mc_wakeup_fn wake = nullptr;
    void* context = nullptr;
}

/* unregistering joins any callback before its test state leaves scope. */
extern "C" MC_PLUGIN_API void MC_CALL ObserveNullOutputWrites(bool atAdmission, mc_wakeup_fn callback, void* data) {
    std::lock_guard lock(mutex);
    admission = atAdmission;
    wake = callback;
    context = data;
}

void NotifyNullOutputWrite(bool atAdmission) noexcept {
    std::lock_guard lock(mutex);
    if (wake && admission == atAdmission) {
        wake(context);
    }
}
