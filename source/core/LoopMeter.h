// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace aion {
// Transient stereo meter for one loop strip. The audio owner feeds the actual
// post-gain/pan loop output (before MASTER, input monitor and metronome/click)
// into fixed 64-frame windows, so the result is independent of the callback
// size and of UI polling. RMS has an immediate attack and 0.18 s exponential
// release. The held sample peak keeps the original 0.8 s hold and then falls
// 20 dB/s. Clip detection holds for 1.2 s. All constants are derived once in
// prepare; the callback only does bounded multiply/add/max work.
//
// This is not a fake RMS built from a block peak and it never scans or copies
// stored PCM. State is transient and never saved or exposed as a parameter.
class LoopMeter {
public:
    static constexpr unsigned windowFrames = 64;
    struct Reading {
        float rmsLeft = 0, rmsRight = 0, peakLeft = 0, peakRight = 0;
        bool clipped = false;
    };
    void prepare(double sampleRate) noexcept {
        rate = std::isfinite(sampleRate) && sampleRate > 0 ? sampleRate : 48000.0;
        const double windowSeconds = static_cast<double>(windowFrames) / rate;
        rmsRelease = std::exp(-windowSeconds / 0.18);
        peakFall = std::pow(10.0, -windowSeconds); // 20 dB/s after the hold.
        holdWindows = static_cast<std::uint32_t>(std::max(1.0, std::ceil(0.8 / windowSeconds)));
        clipWindows = static_cast<std::uint32_t>(std::max(1.0, std::ceil(1.2 / windowSeconds)));
        reset();
    }
    void reset() noexcept {
        sumLeftSquares = sumRightSquares = 0;
        blockPeakLeft = blockPeakRight = 0;
        frames = 0;
        reading = {};
        holdLeft = holdRight = 0;
        clipRemaining = 0;
    }
    // Returns true exactly when a fixed window was completed and `value()` changed.
    bool push(float left, float right) noexcept {
        left = std::isfinite(left) ? left : 0.0f;
        right = std::isfinite(right) ? right : 0.0f;
        const double l = left, r = right;
        sumLeftSquares += l * l;
        sumRightSquares += r * r;
        blockPeakLeft = std::max(blockPeakLeft, std::abs(left));
        blockPeakRight = std::max(blockPeakRight, std::abs(right));
        if (++frames < windowFrames) return false;
        finishWindow();
        return true;
    }
    const Reading& value() const noexcept { return reading; }
private:
    void finishWindow() noexcept {
        const double count = static_cast<double>(frames);
        const double rmsLeft = std::sqrt(sumLeftSquares / count);
        const double rmsRight = std::sqrt(sumRightSquares / count);
        reading.rmsLeft = rmsLeft >= reading.rmsLeft
            ? static_cast<float>(rmsLeft)
            : static_cast<float>(rmsLeft + (reading.rmsLeft - rmsLeft) * rmsRelease);
        reading.rmsRight = rmsRight >= reading.rmsRight
            ? static_cast<float>(rmsRight)
            : static_cast<float>(rmsRight + (reading.rmsRight - rmsRight) * rmsRelease);
        // Match the original display floor: inaudible residue becomes exact
        // silence instead of an ever-smaller stale bar.
        if (reading.rmsLeft < 0.001f) reading.rmsLeft = 0;
        if (reading.rmsRight < 0.001f) reading.rmsRight = 0;
        followPeak(blockPeakLeft, reading.peakLeft, holdLeft);
        followPeak(blockPeakRight, reading.peakRight, holdRight);
        if (blockPeakLeft >= 1.0f || blockPeakRight >= 1.0f) clipRemaining = clipWindows;
        reading.clipped = clipRemaining > 0;
        if (clipRemaining) --clipRemaining;
        sumLeftSquares = sumRightSquares = 0;
        blockPeakLeft = blockPeakRight = 0;
        frames = 0;
    }
    void followPeak(float blockPeak, float& held, std::uint32_t& hold) noexcept {
        if (hold) --hold;
        else held = static_cast<float>(held * peakFall);
        if (blockPeak > 0 && blockPeak >= held) { held = blockPeak; hold = holdWindows; }
        if (held < 0.001f) held = 0;
    }
    double rate = 48000, rmsRelease = 0, peakFall = 1;
    std::uint32_t holdWindows = 1, clipWindows = 1;
    double sumLeftSquares = 0, sumRightSquares = 0;
    float blockPeakLeft = 0, blockPeakRight = 0;
    std::uint32_t frames = 0;
    Reading reading{};
    std::uint32_t holdLeft = 0, holdRight = 0, clipRemaining = 0;
};
}
