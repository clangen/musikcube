#include "result-summary.h"
#include <shlwapi.h>
#include <algorithm>
#include <charconv>
#include <cwchar>
#include <utility>

namespace api = musik::core::api;

void ResultSummary::Reset(api::Context& context) {
    ++revision;

    if (pending) {
        context.Cancel(std::exchange(pending, 0));
    }

    offset = bytes = 0;
    duration = {};
    this->longest = {};
    haveDuration = false;
}

void ResultSummary::Read(api::Context& context, const api::TrackList& result, std::function<void(bool)> ready) {
    const auto count = result.Size();

    if (pending || offset >= count) {
        return;
    }

    constexpr size_t summaryPageSize = 512;
    api::TrackRange range { offset, std::min<size_t>(summaryPageSize, count - offset),
        { MC_TRACK_FIELD_DURATION, MC_TRACK_FIELD_FILESIZE } };
    pending = result.Read(context, range,
        [this, version = revision, count, ready = std::move(ready)](
            mc_result status, api::TrackPage page, std::string_view) {
            if (version != revision) {
                return;
            }

            pending = 0;

            if (status != MC_OK || !page.Size()) {
                return;
            }

            for (size_t i = 0; i < page.Size(); ++i) {
                auto track = page.Track(i);

                if (auto duration = track.Duration()) {
                    haveDuration = true;
                    this->duration += *duration;
                    this->longest = std::max(this->longest, *duration);
                }

                auto value = track.Value(MC_TRACK_FIELD_FILESIZE);
                uint64_t size = 0;

                if (!value.empty() &&
                    std::from_chars(value.data(), value.data() + value.size(), size).ec == std::errc {}) {
                    bytes += size;
                }
            }

            offset += page.Size();
            ready(offset >= count);
        });
}

size_t ResultSummary::MinuteDigits() const {
    /* reserve a typical audiobook duration while metadata arrives. only
    wider times should trigger another layout as we read the summary. */
    constexpr size_t minimum = 4;
    if (this->longest.count() < static_cast<double>(INT64_MAX)) {
        const auto minutes = std::chrono::duration_cast<std::chrono::minutes>(this->longest);
        return std::max(minimum, std::to_string(minutes.count()).size());
    }
    return minimum;
}

std::wstring ResultSummary::Caption(size_t count) const {
    std::wstring text = L"song count: " + std::to_wstring(count);

    if (haveDuration && duration.count() < static_cast<double>(UINT64_MAX)) {
        const auto seconds = static_cast<uint64_t>(duration.count());
        const auto days = seconds / 86400;
        text += L"  \u00b7  running time: ";

        if (days >= 7) {
            text += std::to_wstring(days / 7) + L"w ";
        }

        if (days % 7) {
            text += std::to_wstring(days % 7) + L"d ";
        }

        wchar_t time[32] {};
        swprintf_s(time, days > 0 ? L"%lluh %02llum %02llus" : L"%llu:%02llu:%02llu", seconds / 3600 % 24,
            seconds / 60 % 60, seconds % 60);
        text += time;
    }

    if (this->bytes > 0) {
        wchar_t size[80] {};

        if (SUCCEEDED(StrFormatByteSizeEx(bytes, SFBS_FLAGS_ROUND_TO_NEAREST_DISPLAYED_DIGIT, size, _countof(size)))) {
            text += L"  \u00b7  size: ";
            text += size;
        }
    }

    return text;
}
