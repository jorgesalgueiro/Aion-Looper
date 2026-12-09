// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace aion {
// Message-owner tap-tempo estimator. Callers supply one monotonic timestamp, so
// browser/CLI clock skew never enters the interval. Arrival/dispatch jitter can
// still affect intervals; this does not timestamp physical input. The accepted
// interval set is bounded and the median resists a single jitter/outlier tap.
enum class TapTempoStatus { armed, applied, ignored, reset };
enum class TapTempoReason { first, accepted, debounce, tooFast, tooSlow, inactivity, clock, range };

inline const char* tapTempoStatusName(TapTempoStatus status) noexcept {
    switch(status) {
        case TapTempoStatus::armed: return "armed";
        case TapTempoStatus::applied: return "applied";
        case TapTempoStatus::ignored: return "ignored";
        case TapTempoStatus::reset: return "reset";
    }
    return "ignored";
}

inline const char* tapTempoReasonName(TapTempoReason reason) noexcept {
    switch(reason) {
        case TapTempoReason::first: return "first_tap";
        case TapTempoReason::accepted: return "accepted";
        case TapTempoReason::debounce: return "debounce";
        case TapTempoReason::tooFast: return "too_fast";
        case TapTempoReason::tooSlow: return "too_slow";
        case TapTempoReason::inactivity: return "inactivity";
        case TapTempoReason::clock: return "clock";
        case TapTempoReason::range: return "range";
    }
    return "clock";
}

struct TapTempoResult {
    TapTempoStatus status = TapTempoStatus::ignored;
    TapTempoReason reason = TapTempoReason::clock;
    double bpm = 120.0;          // Native BPM after this tap (unchanged unless applied).
    double intervalMs = 0.0;     // Accepted interval; zero for armed/ignored/reset.
};

class TapTempo {
public:
    static constexpr double minTapIntervalMs = 80.0;
    static constexpr double minBeatIntervalMs = 200.0;
    static constexpr double maxBeatIntervalMs = 2000.0;
    static constexpr double inactivityResetMs = 3000.0;
    static constexpr std::size_t maxIntervals = 8;

    // First tap after construction/reset arms without changing BPM. Taps less than
    // 80 ms apart are ignored and do not move the accepted clock. Taps 80..199 ms
    // apart are out of the 30..300 BPM range and are ignored for the same reason:
    // they must never be clamped into a plausible tempo. Gaps of 200..2000 ms are
    // accepted. A gap above 2000 ms cannot represent 30..300 BPM, so it resets the
    // sequence (reported as too_slow; above 3000 ms as inactivity) and the current
    // tap becomes the new first tap. The accepted interval set keeps the newest
    // eight intervals; the applied BPM is the rounded median of that set.
    TapTempoResult tap(double nowMs, double currentBpm) noexcept {
        if(!std::isfinite(nowMs) || !std::isfinite(currentBpm)) {
            return {TapTempoStatus::ignored, TapTempoReason::clock, currentBpm, 0.0};
        }
        if(!anchored) {
            anchored = true;
            anchorMs = nowMs;
            clearIntervals();
            return {TapTempoStatus::armed, TapTempoReason::first, currentBpm, 0.0};
        }
        const double gap = nowMs - anchorMs;
        if(gap < 0.0) {
            anchorMs = nowMs;
            clearIntervals();
            return {TapTempoStatus::reset, TapTempoReason::clock, currentBpm, 0.0};
        }
        if(gap < minTapIntervalMs) {
            return {TapTempoStatus::ignored, TapTempoReason::debounce, currentBpm, 0.0};
        }
        if(gap < minBeatIntervalMs) {
            return {TapTempoStatus::ignored, TapTempoReason::tooFast, currentBpm, 0.0};
        }
        if(gap > maxBeatIntervalMs) {
            const auto reason = gap > inactivityResetMs ? TapTempoReason::inactivity : TapTempoReason::tooSlow;
            anchored = true;
            anchorMs = nowMs;
            clearIntervals();
            return {TapTempoStatus::reset, reason, currentBpm, 0.0};
        }
        const double candidate = std::round(60000.0 / gap);
        if(!std::isfinite(candidate) || candidate < 30.0 || candidate > 300.0) {
            return {TapTempoStatus::ignored, TapTempoReason::range, currentBpm, 0.0};
        }
        appendInterval(gap);
        anchorMs = nowMs;
        return {TapTempoStatus::applied, TapTempoReason::accepted, medianBpm(), gap};
    }

    void reset() noexcept {
        anchored = false;
        anchorMs = 0.0;
        clearIntervals();
    }

    bool anchoredAt() const noexcept { return anchored; }
    std::size_t intervalCount() const noexcept { return count; }

private:
    void clearIntervals() noexcept {
        count = 0;
        next = 0;
    }
    void appendInterval(double interval) noexcept {
        intervals[next] = interval;
        next = (next + 1) % maxIntervals;
        if(count < maxIntervals) ++count;
    }
    double medianBpm() const noexcept {
        std::array<double, maxIntervals> sorted{};
        std::copy_n(intervals.begin(), count, sorted.begin());
        std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(count));
        const auto middle = count / 2;
        const double median = count % 2 ? sorted[middle] : (sorted[middle - 1] + sorted[middle]) * 0.5;
        return std::round(60000.0 / median);
    }

    std::array<double, maxIntervals> intervals{};
    std::size_t count = 0;
    std::size_t next = 0;
    double anchorMs = 0.0;
    bool anchored = false;
};
}
