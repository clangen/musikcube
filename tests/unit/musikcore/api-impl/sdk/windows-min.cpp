#include <musikcore/detail/state-version.hpp>
#include <musikcore/detail/track-page-cache.hpp>

/* simulate the function-like macro left by windows.h without requiring a Windows host. */
#ifndef min
#define min(a, b) (((a) < (b)) ? (a) : (b))
#endif
#include <musikcore/track-list-window.hpp>

static_assert(min(1, 2) == 1, "the SDK must preserve the caller's macro");
