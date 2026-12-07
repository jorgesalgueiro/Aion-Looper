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
#include <array>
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

// ------------------------------------------------------- stereo low-pass  ---
// Backend-fixed admissible domain for the second native kernel. The file may
// narrow these ranges, never widen them. The *stored* cutoff is the file's
// value (Hz); the DSP clamps its effective cutoff to 0.45 * sampleRate so a
// file authored for 48 kHz stays finite and stable at 8 kHz. The saved state
// keeps the control value the user committed, so re-opening at another rate
// does not silently rewrite it.
inline constexpr float stereoLowpassMinimumCutoff = 20.0f;
inline constexpr float stereoLowpassMaximumCutoff = 20000.0f;
inline constexpr float stereoLowpassDefaultCutoff = 1200.0f;
inline constexpr float stereoLowpassCutoffStep = 1.0f;
inline constexpr float stereoLowpassMinimumResonance = 0.5f;
inline constexpr float stereoLowpassMaximumResonance = 10.0f;
inline constexpr float stereoLowpassDefaultResonance = 0.707f;
inline constexpr float stereoLowpassResonanceStep = 0.01f;
inline constexpr double stereoLowpassSmoothingSeconds = 0.02;
inline constexpr std::uint32_t stereoLowpassMaximumRampSamples = 384000;

// One independent two-pole RBJ low-pass per channel. Coefficients are computed
// once per target change (off the per-sample path) and linearly ramped over the
// same 20 ms schedule as the gain kernel. The monic two-pole stability region is
// a convex triangle, so interpolating between two stable coefficient sets stays
// stable; the ramp therefore cannot click or blow up during an edit. The first
// processed sample after a target change already carries one ramp step and the
// ramp lands exactly on the new target. `enabled = false` at the LoopBank layer
// is an exact stateless bypass: the kernel is not advanced, and re-enabling
// resumes from the frozen filter state (STOP ALL / clear / replacement reset it).
class StereoLowpassKernel {
public:
    static constexpr unsigned parameterCount = 2;

    void prepare(double sampleRate) noexcept {
        rate = std::isfinite(sampleRate) && sampleRate > 0 ? sampleRate : 48000.0;
        const double samples = std::round(rate * stereoLowpassSmoothingSeconds);
        rampSamples = samples < 1 ? 1u : samples > static_cast<double>(stereoLowpassMaximumRampSamples)
            ? stereoLowpassMaximumRampSamples : static_cast<std::uint32_t>(samples);
        reset();
    }
    // Admissible file-defined range. Values outside the backend domain are
    // clamped here as a last line of defence; the descriptor adapter rejects
    // them before publish, so a kernel never relies on this clamp.
    void configure(float cutoffLow, float cutoffHigh, float resonanceLow, float resonanceHigh) noexcept {
        cutoffMinimum = sane(cutoffLow, stereoLowpassMinimumCutoff);
        cutoffLimit = sane(cutoffHigh, stereoLowpassMaximumCutoff);
        if (!(cutoffMinimum >= stereoLowpassMinimumCutoff)) cutoffMinimum = stereoLowpassMinimumCutoff;
        if (!(cutoffLimit <= stereoLowpassMaximumCutoff)) cutoffLimit = stereoLowpassMaximumCutoff;
        if (cutoffLimit < cutoffMinimum) std::swap(cutoffMinimum, cutoffLimit);
        resonanceMinimum = sane(resonanceLow, stereoLowpassMinimumResonance);
        resonanceLimit = sane(resonanceHigh, stereoLowpassMaximumResonance);
        if (!(resonanceMinimum >= stereoLowpassMinimumResonance)) resonanceMinimum = stereoLowpassMinimumResonance;
        if (!(resonanceLimit <= stereoLowpassMaximumResonance)) resonanceLimit = stereoLowpassMaximumResonance;
        if (resonanceLimit < resonanceMinimum) std::swap(resonanceMinimum, resonanceLimit);
        cutoffTarget = std::clamp(cutoffTarget, cutoffMinimum, cutoffLimit);
        resonanceTarget = std::clamp(resonanceTarget, resonanceMinimum, resonanceLimit);
        computeTarget();
        if (!remaining) snapToTarget();
    }
    // First installation: snap to the targets instead of ramping from an old
    // value that never was audible for this instance.
    void reset() noexcept {
        cutoffTarget = std::clamp(cutoffTarget, cutoffMinimum, cutoffLimit);
        resonanceTarget = std::clamp(resonanceTarget, resonanceMinimum, resonanceLimit);
        computeTarget();
        snapToTarget();
        for (auto& channel : state) channel = {};
    }
    // An edit starts a new ramp from the coefficients currently in force.
    void setTargets(float cutoff, float resonance) noexcept {
        const float nextCutoff = std::clamp(sane(cutoff, stereoLowpassDefaultCutoff), cutoffMinimum, cutoffLimit);
        const float nextResonance = std::clamp(sane(resonance, stereoLowpassDefaultResonance),
                                               resonanceMinimum, resonanceLimit);
        if (nextCutoff == cutoffTarget && nextResonance == resonanceTarget) return;
        cutoffTarget = nextCutoff;
        resonanceTarget = nextResonance;
        computeTarget();
        remaining = rampSamples;
        const double count = static_cast<double>(remaining);
        b0Step = (targetB0 - b0) / count;
        b1Step = (targetB1 - b1) / count;
        b2Step = (targetB2 - b2) / count;
        a1Step = (targetA1 - a1) / count;
        a2Step = (targetA2 - a2) / count;
    }
    void process(float& left, float& right) noexcept {
        if (remaining) {
            b0 += b0Step; b1 += b1Step; b2 += b2Step; a1 += a1Step; a2 += a2Step;
            if (--remaining == 0) snapToTarget();
        }
        left = static_cast<float>(tick(0, static_cast<double>(left)));
        right = static_cast<float>(tick(1, static_cast<double>(right)));
    }
    float cutoffTargetValue() const noexcept { return cutoffTarget; }
    float resonanceTargetValue() const noexcept { return resonanceTarget; }
    double effectiveCutoff() const noexcept { return effectiveCutoffHz; }
    std::uint32_t rampLength() const noexcept { return rampSamples; }
    bool ramping() const noexcept { return remaining != 0; }

private:
    static float sane(float value, float fallback) noexcept {
        if (!std::isfinite(value)) return fallback;
        return value;
    }
    void computeTarget() noexcept {
        // 0.45 * rate keeps the bilinear pre-warp comfortably below Nyquist at
        // every supported rate; below ~44 Hz the minimum and maximum coincide.
        const double maximum = std::min(20000.0, 0.45 * rate);
        const double minimum = std::min(20.0, maximum);
        effectiveCutoffHz = std::clamp(static_cast<double>(cutoffTarget), minimum, maximum);
        const double q = std::clamp(static_cast<double>(resonanceTarget), 0.5, 10.0);
        const double w0 = 2.0 * 3.14159265358979323846 * effectiveCutoffHz / rate;
        const double cosine = std::cos(w0), sine = std::sin(w0);
        const double alpha = sine / (2.0 * q);
        const double a0 = 1.0 + alpha;
        targetB0 = (1.0 - cosine) * 0.5 / a0;
        targetB1 = (1.0 - cosine) / a0;
        targetB2 = targetB0;
        targetA1 = -2.0 * cosine / a0;
        targetA2 = (1.0 - alpha) / a0;
    }
    void snapToTarget() noexcept {
        b0 = targetB0; b1 = targetB1; b2 = targetB2; a1 = targetA1; a2 = targetA2;
        b0Step = b1Step = b2Step = a1Step = a2Step = 0;
        remaining = 0;
    }
    double tick(unsigned channel, double input) noexcept {
        auto& z = state[channel];
        const double output = b0 * input + z[0];
        z[0] = b1 * input - a1 * output + z[1];
        z[1] = b2 * input - a2 * output;
        // Flush subnormal history so silence does not leave denormal work behind.
        if (std::abs(z[0]) < 1e-30) z[0] = 0;
        if (std::abs(z[1]) < 1e-30) z[1] = 0;
        return output;
    }
    double rate = 48000.0;
    std::uint32_t rampSamples = 960, remaining = 0;
    float cutoffMinimum = stereoLowpassMinimumCutoff, cutoffLimit = stereoLowpassMaximumCutoff;
    float resonanceMinimum = stereoLowpassMinimumResonance, resonanceLimit = stereoLowpassMaximumResonance;
    float cutoffTarget = stereoLowpassDefaultCutoff, resonanceTarget = stereoLowpassDefaultResonance;
    double effectiveCutoffHz = stereoLowpassDefaultCutoff;
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double targetB0 = 1, targetB1 = 0, targetB2 = 0, targetA1 = 0, targetA2 = 0;
    double b0Step = 0, b1Step = 0, b2Step = 0, a1Step = 0, a2Step = 0;
    std::array<std::array<double, 2>, 2> state{};
};
static_assert(sizeof(StereoLowpassKernel) <= 256, "AFX low-pass kernel stays a small fixed value");

// Which compiled kernel a prepared effect owns. This is the real dispatch tag:
// an imported slot is not silently a StereoGainKernel.
enum class KernelKind : std::uint8_t {none = 0, stereoGain = 1, stereoLowpass = 2};

// One fixed-size, trivially copyable slot holding every compiled backend. The
// audio path selects by KernelKind, so adding a backend compiles a new kernel
// without making every imported slot a gain. Both kernels are prepared at the
// same rate; only the installed one is configured/processed.
class AfxKernel {
public:
    void prepare(double sampleRate) noexcept {
        gain.prepare(sampleRate);
        lowpass.prepare(sampleRate);
    }
    void install(KernelKind kind, float firstLow, float firstHigh, float secondLow, float secondHigh,
                 float first, float second) noexcept {
        configure(kind, firstLow, firstHigh, secondLow, secondHigh);
        setTargets(kind, first, second);
        reset();
    }
    void configure(KernelKind kind, float firstLow, float firstHigh, float secondLow,
                   float secondHigh) noexcept {
        switch (kind) {
        case KernelKind::stereoGain: gain.configure(firstLow, firstHigh, secondLow, secondHigh); break;
        case KernelKind::stereoLowpass: lowpass.configure(firstLow, firstHigh, secondLow, secondHigh); break;
        default: break;
        }
    }
    void setTargets(KernelKind kind, float first, float second) noexcept {
        switch (kind) {
        case KernelKind::stereoGain: gain.setTargets(first, second); break;
        case KernelKind::stereoLowpass: lowpass.setTargets(first, second); break;
        default: break;
        }
    }
    // STOP ALL, clear, DEL and a replaced instance reset every backend: a slot
    // may change kind and must never inherit another effect's history.
    void reset() noexcept {
        gain.reset();
        lowpass.reset();
    }
    void process(KernelKind kind, float& left, float& right) noexcept {
        switch (kind) {
        case KernelKind::stereoGain: gain.process(left, right); break;
        case KernelKind::stereoLowpass: lowpass.process(left, right); break;
        default: break;
        }
    }
    const StereoGainKernel& gainKernel() const noexcept { return gain; }
    const StereoLowpassKernel& lowpassKernel() const noexcept { return lowpass; }

private:
    StereoGainKernel gain{};
    StereoLowpassKernel lowpass{};
};
static_assert(sizeof(AfxKernel) <= 320, "AFX kernel slot stays a bounded fixed value");
}
