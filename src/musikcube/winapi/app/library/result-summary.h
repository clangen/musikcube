#pragma once
#include <musikcore/musikcore.hpp>
#include <functional>
#include <string>

// Read just the two summary fields in bounded pages, independently of the list viewport.
class ResultSummary {
public:
    void Reset(musik::core::api::Context& context);
    void Read(musik::core::api::Context& context, const musik::core::api::TrackList& result,
        std::function<void(bool complete)> ready);
    size_t MinuteDigits() const;
    std::wstring Caption(size_t count) const;

private:
    mc_request_id pending = 0;
    size_t revision = 0, offset = 0;
    std::chrono::duration<double> duration {};
    std::chrono::duration<double> longest {};
    uint64_t bytes = 0;
    bool haveDuration = false;
};
