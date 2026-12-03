// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Native DSP kernels for file-defined `.afx` effects (AFX D1).
//
// A kernel is a fixed-size, trivially copyable value: `prepare` allocates
// nothing, `process` allocates/locks nothing and every operation is a bounded
// number of floating-point steps per sample. Nothing here reads a file, a
// string, a device or a clock. File-defined *descriptors* select which compiled
// kernel is used and which admissible range its two controls have; the
// arithmetic itself is compiled code, never evaluated JavaScript.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace aion::afx {
// Backend-fixed admissible domain for the first real native kernel. A file may
// narrow a control inside this domain, never widen it.
inline constexpr float stereoGainMinimum = 0.0f;
inline constexpr float stereoGainMaximum = 2.0f;
inline constexpr float stereoGainDefault = 1.0f;
inline constexpr float stereoPanMinimum = -1.0f;
inline constexpr float stereoPanMaximum = 1.0f;
inline constexpr float stereoPanDefault = 0.0f;
inline constexpr float stereoGainStep = 0.01f;
inline constexpr float stereoPanStep = 0.01f;
// Edit smoothing contract: one linear ramp of 20 ms (clamped to a positive
// whole-sample count) from the value in force to the new target. Retargeting
// mid-ramp keeps the current value and restarts the ramp, so a stream of edits
// stays continuous and never jumps.
inline constexpr double stereoGainSmoothingSeconds = 0.02;
inline constexpr std::uint32_t stereoGainMaximumRampSamples = 384000;

// Arithmetic contract (documented, independent of any browser oracle):
//   left'  = left  * gain * (pan <= 0 ? 1 : 1 - pan)
//   right' = right * gain * (pan >= 0 ? 1 : 1 + pan)
// Stereo balance, unity at centre, no crossfeed and no channel mixing: the two
// channels keep their own content and only their amplitudes change. pan = -1
// leaves only the left channel, pan = +1 only the right. The gain and pan ramp
// advance once per processed sample, and the first sample after a target change
// already carries one step, so the output is independent of block partition.
class StereoGainKernel {
public:
    static constexpr unsigned parameterCount = 2;

    void prepare(double sampleRate) noexcept {
        const double rate = std::isfinite(sampleRate) && sampleRate > 0 ? sampleRate : 48000.0;
        const double samples = std::round(rate * stereoGainSmoothingSeconds);
        rampSamples = samples < 1 ? 1u : samples > static_cast<double>(stereoGainMaximumRampSamples)
            ? stereoGainMaximumRampSamples : static_cast<std::uint32_t>(samples);
        remaining = 0;
    }
    // Admissible file-defined range. Values outside the backend domain are
    // clamped here as a last line of defence; the descriptor adapter rejects
    // them before publish, so a kernel never relies on this clamp.
    void configure(float gainLow, float gainHigh, float panLow, float panHigh) noexcept {
        gainMinimum = std::clamp(gainLow, stereoGainMinimum, stereoGainMaximum);
        gainLimit = std::clamp(gainHigh, stereoGainMinimum, stereoGainMaximum);
        if (gainLimit < gainMinimum) std::swap(gainMinimum, gainLimit);
        panMinimum = std::clamp(panLow, stereoPanMinimum, stereoPanMaximum);
        panLimit = std::clamp(panHigh, stereoPanMinimum, stereoPanMaximum);
        if (panLimit < panMinimum) std::swap(panMinimum, panLimit);
        gainTarget = std::clamp(gainTarget, gainMinimum, gainLimit);
        panTarget = std::clamp(panTarget, panMinimum, panLimit);
        gainCurrent = std::clamp(gainCurrent, gainMinimum, gainLimit);
        panCurrent = std::clamp(panCurrent, panMinimum, panLimit);
    }
    // First installation: snap to the targets instead of ramping from an old
    // value that never was audible for this instance.
    void reset() noexcept {
        gainTarget = std::clamp(gainTarget, gainMinimum, gainLimit);
        panTarget = std::clamp(panTarget, panMinimum, panLimit);
        gainCurrent = gainTarget;
        panCurrent = panTarget;
        gainStep = panStep = 0;
        remaining = 0;
    }
    // An edit starts a new ramp from the value currently in force.
    void setTargets(float gain, float pan) noexcept {
        const float nextGain = std::clamp(gain, gainMinimum, gainLimit);
        const float nextPan = std::clamp(pan, panMinimum, panLimit);
        if (nextGain == gainTarget && nextPan == panTarget) return;
        gainTarget = nextGain;
        panTarget = nextPan;
        remaining = rampSamples;
        const float count = static_cast<float>(remaining);
        // The ramp always runs to completion and snaps exactly at its end, so a
        // sub-epsilon step can never leave the kernel short of its target.
        gainStep = (gainTarget - gainCurrent) / count;
        panStep = (panTarget - panCurrent) / count;
    }
    void process(float& left, float& right) noexcept {
        if (remaining) {
            gainCurrent += gainStep;
            panCurrent += panStep;
            if (--remaining == 0) {
                gainCurrent = gainTarget;
                panCurrent = panTarget;
            }
        }
        const float pan = std::clamp(panCurrent, stereoPanMinimum, stereoPanMaximum);
        const float leftBalance = pan <= 0 ? 1.0f : 1.0f - pan;
        const float rightBalance = pan >= 0 ? 1.0f : 1.0f + pan;
        left *= gainCurrent * leftBalance;
        right *= gainCurrent * rightBalance;
    }
    float gain() const noexcept { return gainCurrent; }
    float pan() const noexcept { return panCurrent; }
    float gainTargetValue() const noexcept { return gainTarget; }
    float panTargetValue() const noexcept { return panTarget; }
    std::uint32_t rampLength() const noexcept { return rampSamples; }
    bool ramping() const noexcept { return remaining != 0; }

private:
    float gainMinimum = stereoGainMinimum, gainLimit = stereoGainMaximum;
    float panMinimum = stereoPanMinimum, panLimit = stereoPanMaximum;
    float gainCurrent = stereoGainDefault, gainTarget = stereoGainDefault;
    float panCurrent = stereoPanDefault, panTarget = stereoPanDefault;
    float gainStep = 0, panStep = 0;
    std::uint32_t rampSamples = 960, remaining = 0;
};
static_assert(sizeof(StereoGainKernel) <= 64, "AFX kernel stays a small fixed value");
}
