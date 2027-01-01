#include <musikcore/api-impl/sdk/context-internal.h>
#include <musikcore/api-impl/sdk/library-handles.h>
#include <musikcore/musikcore.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace {
    thread_local bool measuring = false;
    thread_local size_t allocations = 0;
    thread_local size_t allocatedBytes = 0;
}

/* count this thread's allocations only while drawing cached rows. */
void* operator new(size_t bytes) {
    if (auto* memory = std::malloc(bytes ? bytes : 1)) {
        if (measuring) {
            ++allocations;
            allocatedBytes += bytes;
        }
        return memory;
    }
    throw std::bad_alloc();
}

void operator delete(void* memory) noexcept {
    std::free(memory);
}
void* operator new[](size_t bytes) {
    return ::operator new(bytes);
}
void operator delete[](void* memory) noexcept {
    std::free(memory);
}

int main() {
    using namespace musik::core;
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_NONE;
    api::Context context(options);
    const auto library = std::make_shared<library::Library>("unused", context.Get()->mainDispatcher);
    std::vector<int64_t> trackIds;
    library::query::ProjectedTrackPage page;
    page.names = { MC_TRACK_FIELD_ID, MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_ARTIST, MC_TRACK_FIELD_ALBUM,
        MC_TRACK_FIELD_DURATION, MC_TRACK_FIELD_TRACK, MC_TRACK_FIELD_RATING };
    for (int64_t id = 1; id <= 1024; ++id) {
        trackIds.push_back(id);
        page.rows.push_back({
            .id = id,
            .fields = { { std::to_string(id) }, { "A moderately long track title" }, { "Example artist" },
                { "Example album" }, { "240.5" }, { "1" }, { "4" } },
            .replayGain = {},
        });
    }
    const auto data = std::make_shared<TrackListData>(std::move(trackIds), library);
    library->MetadataCache().Store(page);
    api::TrackListWindow window(context, api::TrackList(new mc_track_list { data }), page.names, {});

    /* leave the window unloaded to model redraws throughout a delayed metadata reply. */
    constexpr size_t frames = 1000;
    constexpr size_t rows = 60;
    std::vector<double> timings;
    timings.reserve(frames);
    size_t characters = 0;
    for (size_t frame = 0; frame < frames; ++frame) {
        measuring = true;
        const auto start = std::chrono::steady_clock::now();
        for (size_t row = 0; row < rows; ++row) {
            const auto track = window.CachedTrack(row);
            if (!track) {
                return 1;
            }
            characters += track->Title().size();
        }
        const auto elapsed = std::chrono::steady_clock::now() - start;
        measuring = false;
        timings.push_back(std::chrono::duration<double, std::micro>(elapsed).count());
    }
    std::sort(timings.begin(), timings.end());
    std::printf(
        "cache fallback: rows=%zu frames=%zu median_us=%.2f p95_us=%.2f "
        "allocations_per_frame=%.1f bytes_per_frame=%.1f characters=%zu\n",
        rows, frames, timings[frames / 2], timings[frames * 95 / 100], double(allocations) / frames,
        double(allocatedBytes) / frames, characters);
}
