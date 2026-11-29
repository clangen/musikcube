#include "../../support/check.h"
#include <musikcore/library/TrackMetadataCache.h>

using namespace musik::core::library;

int main() {
    TrackMetadataCache cache;
    query::ProjectedTrackPage input;
    input.names = { "title", "missing", "empty" };
    input.rows.push_back({ 1, { { "original" }, {}, { "" } }, {} });
    cache.Store(input);

    query::ProjectedTrackPage output;
    if (!TEST_CHECK(cache.Read(1, { "empty", "title", "missing" }, output)) ||
        !TEST_CHECK(output.rows.front().fields[0] == std::vector<std::string> { "" }) ||
        !TEST_CHECK(output.rows.front().fields[1] == std::vector<std::string> { "original" }) ||
        !TEST_CHECK(output.rows.front().fields[2].empty()) ||
        !TEST_CHECK(!cache.Read(1, { "unread" }, output)))
    {
        return 1;
    }

    /* a narrower refresh replaces its values without discarding other known fields. */
    input.names = { "title" };
    input.rows.front().fields = { { "updated" } };
    cache.Store(input);
    if (!TEST_CHECK(cache.Read(1, { "title", "empty" }, output)) ||
        !TEST_CHECK(output.rows.front().fields[0] == std::vector<std::string> { "updated" }))
    {
        return 1;
    }

    /* the cache must evict old tracks instead of retaining an entire large library. */
    for (int64_t id = 2; id <= 10000; ++id) {
        input.rows.front().id = id;
        cache.Store(input);
    }
    if (!TEST_CHECK(!cache.Read(1, { "title" }, output)) ||
        !TEST_CHECK(cache.Read(10000, { "title" }, output)))
    {
        return 1;
    }

    /* exceptionally large tags remain in the returned page, outside this cache. */
    input.rows.front().fields = { { std::string(1024 * 1024, 'x') } };
    cache.Store(input);
    return TEST_CHECK(!cache.Read(10000, { "title" }, output)) ? 0 : 1;
}
