#include <app/model/SmartPlaylistDate.h>

#include <cstdio>
#include <cstdint>

using namespace musik::cube::smartdate;

int main() {
    for (int64_t value : { INT64_MIN, INT64_C(0), INT64_C(1730622601), INT64_C(1730626201), INT64_MAX }) {
        if (Parse(Display(value)) != std::to_string(value)) {
            std::fprintf(stderr, "lost UTC seconds through local time conversion\n");
            return 1;
        }
    }
    for (const auto* value : { "", "2024-02", "2024-02-30 12:00:00 +0000", "2024-01-01 25:05:31 +0000" }) {
        if (Parse(value) != value) {
            std::fprintf(stderr, "invalid date must remain editable\n");
            return 1;
        }
    }
#ifndef _WIN32
    /* the test runs in Pacific time. a repeated hour has two valid instants. */
    const std::string gap = "2024-03-10 02:15:00 -0800";
    if (Parse(gap) != gap || Parse("2024-11-03 01:30:01 -0700") != "1730622601" ||
        Parse("2024-11-03 01:30:01 -0800") != "1730626201")
    {
        std::fprintf(stderr, "local time gap or repeated hour was misinterpreted\n");
        return 1;
    }
#endif
    return 0;
}
