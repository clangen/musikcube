#include <cstdlib>

namespace {
    /* leave the original diagnostic and abort exit status intact. */
    const auto previousBehavior = _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
}
