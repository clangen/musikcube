#pragma once

#include <musikcore/context.h>
#include <functional>

extern "C" void MC_CALL query_test_wakeup(void*);
extern "C" int query_test_wait_for_wakeup(unsigned count);
extern "C" unsigned query_test_wakeup_count();
extern "C" void query_test_release_wakeup(void);
bool query_test_dispatch_until(mc_context*, const std::function<bool()>&);

class CoreRuntime;

namespace wrapper_tests {
    struct QueryFixture {
        const char* directory;
#ifdef MUSIKCORE_TEST_PRODUCTION_RUNTIME
        const CoreRuntime& runtime;
#endif
    };

    bool checkQuery(const QueryFixture& fixture);
    bool checkSearch(const QueryFixture& fixture);
    bool checkResultWindows(const QueryFixture& fixture);
#ifdef MUSIKCORE_TEST_PRODUCTION_RUNTIME
    bool checkMessageCleanup();
    bool checkPlaybackCommands(CoreRuntime& host);
    bool checkRemoteQueryPayloads(const CoreRuntime& host);
    bool checkBrowseReads(const CoreRuntime& host, const char* directory, const char* mediaDirectory);
    bool checkSelectedBackend(const CoreRuntime& host);
#endif
}
