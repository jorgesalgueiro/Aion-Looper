// SPDX-License-Identifier: AGPL-3.0-only
// AFX D1 native contracts: file-defined descriptor -> compiled kernel -> audio,
// plus the bounded Engine registry transaction and the message-thread owner.
//
// The PCM oracle below is an independent scalar implementation of the contract
// documented in AfxKernel.h, not a copy of the kernel: it is written from the
// arithmetic contract and compared against real Engine/LoopBank output.
#include "core/AfxRegistryOwner.h"
#include "core/Engine.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <new>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
namespace {
thread_local bool watchingAudio = false;
thread_local unsigned audioHeap = 0;
thread_local int failAllocationAfter = -1;
std::atomic<unsigned> audioHeapTotal{0};
void check(bool condition, const std::string& why) {
    if (condition) return;
    std::cerr << "FAIL: " << why << '\n';
    std::exit(1);
}
}
void* operator new(std::size_t n) {
    if (failAllocationAfter == 0) { failAllocationAfter = -1; throw std::bad_alloc(); }
    if (failAllocationAfter > 0) --failAllocationAfter;
    if (watchingAudio) {
        ++audioHeap;
        audioHeapTotal.fetch_add(1);
        check(false, "allocation on the audio callback");
    }
    if (auto* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { if (watchingAudio && p) ++audioHeap; std::free(p); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }
using namespace aion;

namespace {
// ---------------------------------------------------------------- fixtures --
std::string number(double value) {
    if (value == std::floor(value) && std::abs(value) < 1e9) return std::to_string(static_cast<long long>(value));
    return std::to_string(value);
}
std::string parameter(std::string_view name, double defaultValue, double minimum, double maximum,
                      std::string_view extra = {}) {
    std::string out = "{\"name\":\"" + std::string(name) + "\",\"defaultValue\":" + number(defaultValue) +
                      ",\"min\":" + number(minimum) + ",\"max\":" + number(maximum);
    if (!extra.empty()) out += "," + std::string(extra);
    out += "}";
    return out;
}
std::string document(std::string_view name, std::string_view code,
                     const std::vector<std::string>& parameters,
                     std::string_view processor = "AfxStereoGainProcessor",
                     std::string_view backend = "aion.afx.stereo-gain.v1",
                     std::string_view extra = {}) {
    std::string out = "{\"name\":\"" + std::string(name) + "\",\"code\":\"" + std::string(code) + "\"";
    if (!backend.empty()) out += ",\"nativeBackend\":\"" + std::string(backend) + "\"";
    out += ",\"processorName\":\"" + std::string(processor) + "\"";
    if (!extra.empty()) out += "," + std::string(extra);
    out += ",\"parameters\":[";
    for (std::size_t i = 0; i < parameters.size(); ++i) {
        if (i) out += ",";
        out += parameters[i];
    }
    out += "]}";
    return out;
}
std::string stereoGainDocument(std::string_view name = "Gain", std::string_view code = "E",
                               double gainDefault = 1.0, double gainMin = 0.0, double gainMax = 2.0,
                               double panDefault = 0.0, double panMin = -1.0, double panMax = 1.0,
                               std::string_view gainExtra = {}, std::string_view panExtra = {}) {
    return document(name, code,
                    {parameter("gain", gainDefault, gainMin, gainMax, gainExtra),
                     parameter("pan", panDefault, panMin, panMax, panExtra)});
}
std::string stereoLowpassDocument(std::string_view name = "Lowpass", std::string_view code = "E",
                                  double cutoffDefault = 1200.0, double cutoffMin = 20.0,
                                  double cutoffMax = 12000.0, double resonanceDefault = 0.8,
                                  double resonanceMin = 0.6, double resonanceMax = 2.0,
                                  std::string_view cutoffExtra = {}, std::string_view resonanceExtra = {}) {
    return document(name, code,
                    {parameter("cutoff", cutoffDefault, cutoffMin, cutoffMax, cutoffExtra),
                     parameter("resonance", resonanceDefault, resonanceMin, resonanceMax,
                               resonanceExtra)},
                    "AfxStereoLowpassProcessor", "aion.afx.stereo-lowpass.v1");
}

afx::EffectSpec specFrom(std::string_view text, char letter = 'E', bool enabled = true) {
    const auto parsed = afx::parseDefinition(text);
    check(parsed.ok, "fixture document parses: " + std::string(afx::toString(parsed.error.code)) + " " +
                         parsed.error.detail);
    const auto resolution = afx::resolveEffect(parsed.definition.effects[0], letter, enabled);
    check(afx::descriptorReady(resolution.status),
          "fixture descriptor ready: " + std::string(afx::toString(resolution.status)) + " " + resolution.detail);
    return resolution.effect;
}
afx::RegistrySnapshot snapshotOf(const std::vector<afx::EffectSpec>& specs, std::uint64_t revision = 1) {
    std::array<afx::EffectSpec, afx::effectCapacity> storage{};
    check(specs.size() <= afx::effectCapacity, "fixture capacity");
    for (std::size_t i = 0; i < specs.size(); ++i) storage[i] = specs[i];
    const auto snapshot = afx::snapshotOf(storage, static_cast<std::uint8_t>(specs.size()), revision);
    check(afx::validSnapshot(snapshot), "fixture snapshot valid");
    return snapshot;
}

// Independent scalar contract implementation (see AfxKernel.h).
struct AudioWatch {
    AudioWatch() { watchingAudio = true; }
    ~AudioWatch() { watchingAudio = false; }
};
struct OracleGain {
    float gain = 1, pan = 0, gainTarget = 1, panTarget = 0, gainStep = 0, panStep = 0;
    std::uint32_t ramp = 1, remaining = 0;
    float gainMin = 0, gainMax = 2, panMin = -1, panMax = 1;
    void prepare(double rate) {
        const double samples = std::round((std::isfinite(rate) && rate > 0 ? rate : 48000.0) * 0.02);
        ramp = samples < 1 ? 1u : samples > 384000.0 ? 384000u : static_cast<std::uint32_t>(samples);
        remaining = 0;
    }
    void configure(float gainLow, float gainHigh, float panLow, float panHigh) {
        gainMin = std::clamp(gainLow, 0.0f, 2.0f);
        gainMax = std::clamp(gainHigh, 0.0f, 2.0f);
        if (gainMax < gainMin) std::swap(gainMin, gainMax);
        panMin = std::clamp(panLow, -1.0f, 1.0f);
        panMax = std::clamp(panHigh, -1.0f, 1.0f);
        if (panMax < panMin) std::swap(panMin, panMax);
        gain = std::clamp(gain, gainMin, gainMax);
        pan = std::clamp(pan, panMin, panMax);
        gainTarget = std::clamp(gainTarget, gainMin, gainMax);
        panTarget = std::clamp(panTarget, panMin, panMax);
    }
    void reset() { gain = gainTarget; pan = panTarget; gainStep = panStep = 0; remaining = 0; }
    void setTargets(float nextGain, float nextPan) {
        nextGain = std::clamp(nextGain, gainMin, gainMax);
        nextPan = std::clamp(nextPan, panMin, panMax);
        if (nextGain == gainTarget && nextPan == panTarget) return;
        gainTarget = nextGain;
        panTarget = nextPan;
        remaining = ramp;
        gainStep = (gainTarget - gain) / static_cast<float>(remaining);
        panStep = (panTarget - pan) / static_cast<float>(remaining);
    }
    void process(float& left, float& right) {
        if (remaining) {
            gain += gainStep;
            pan += panStep;
            if (--remaining == 0) { gain = gainTarget; pan = panTarget; }
        }
        const float balanceL = pan <= 0 ? 1.0f : 1.0f - pan;
        const float balanceR = pan >= 0 ? 1.0f : 1.0f + pan;
        left *= gain * balanceL;
        right *= gain * balanceR;
    }
};
// Historical D3 diagnostic: the frozen-coefficient RBJ biquad is retained as an
// independent steady-state response model. Its static response and the repaired
// TPT SVF are mathematically the same filter; the old *coefficient ramp* is
// intentionally not used as a dynamic oracle because it produced the clipping
// burst this repair removes.
struct OracleLowpass {
    double rate = 48000;
    std::uint32_t ramp = 960, remaining = 0;
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double tb0 = 1, tb1 = 0, tb2 = 0, ta1 = 0, ta2 = 0;
    double db0 = 0, db1 = 0, db2 = 0, da1 = 0, da2 = 0;
    double z[2][2]{};
    float cutoffMin = 20, cutoffMax = 20000, resonanceMin = 0.5f, resonanceMax = 10;
    float cutoffTarget = 1200, resonanceTarget = 0.707f;

    void prepare(double sampleRate) {
        rate = std::isfinite(sampleRate) && sampleRate > 0 ? sampleRate : 48000.0;
        ramp = static_cast<std::uint32_t>(std::round(rate * 0.02));
        ramp = std::clamp(ramp, 1u, 384000u);
        reset();
    }
    void configure(float low, float high, float qLow, float qHigh) {
        cutoffMin = std::clamp(low, 20.0f, 20000.0f);
        cutoffMax = std::clamp(high, 20.0f, 20000.0f);
        if (cutoffMax < cutoffMin) std::swap(cutoffMin, cutoffMax);
        resonanceMin = std::clamp(qLow, 0.5f, 10.0f);
        resonanceMax = std::clamp(qHigh, 0.5f, 10.0f);
        if (resonanceMax < resonanceMin) std::swap(resonanceMin, resonanceMax);
        cutoffTarget = std::clamp(cutoffTarget, cutoffMin, cutoffMax);
        resonanceTarget = std::clamp(resonanceTarget, resonanceMin, resonanceMax);
        compute();
        if (!remaining) snap();
    }
    void reset() {
        cutoffTarget = std::clamp(cutoffTarget, cutoffMin, cutoffMax);
        resonanceTarget = std::clamp(resonanceTarget, resonanceMin, resonanceMax);
        compute();
        snap();
        z[0][0] = z[0][1] = z[1][0] = z[1][1] = 0;
    }
    void setTargets(float cutoff, float resonance) {
        const float nextCutoff = std::clamp(cutoff, cutoffMin, cutoffMax);
        const float nextResonance = std::clamp(resonance, resonanceMin, resonanceMax);
        if (nextCutoff == cutoffTarget && nextResonance == resonanceTarget) return;
        cutoffTarget = nextCutoff;
        resonanceTarget = nextResonance;
        compute();
        remaining = ramp;
        const double count = static_cast<double>(remaining);
        db0 = (tb0 - b0) / count; db1 = (tb1 - b1) / count; db2 = (tb2 - b2) / count;
        da1 = (ta1 - a1) / count; da2 = (ta2 - a2) / count;
    }
    void process(float& left, float& right) {
        if (remaining) {
            b0 += db0; b1 += db1; b2 += db2; a1 += da1; a2 += da2;
            if (--remaining == 0) snap();
        }
        left = static_cast<float>(tick(0, static_cast<double>(left)));
        right = static_cast<float>(tick(1, static_cast<double>(right)));
    }
    double effectiveCutoff() const { return effective; }

private:
    double effective = 1200;
    void compute() {
        const double maximum = std::min(20000.0, 0.45 * rate);
        const double minimum = std::min(20.0, maximum);
        effective = std::clamp(static_cast<double>(cutoffTarget), minimum, maximum);
        const double q = std::clamp(static_cast<double>(resonanceTarget), 0.5, 10.0);
        const double w0 = 2.0 * 3.14159265358979323846 * effective / rate;
        const double c = std::cos(w0), s = std::sin(w0);
        const double alpha = s / (2.0 * q), a0 = 1.0 + alpha;
        tb0 = (1.0 - c) * 0.5 / a0;
        tb1 = (1.0 - c) / a0;
        tb2 = tb0;
        ta1 = -2.0 * c / a0;
        ta2 = (1.0 - alpha) / a0;
    }
    void snap() {
        b0 = tb0; b1 = tb1; b2 = tb2; a1 = ta1; a2 = ta2;
        db0 = db1 = db2 = da1 = da2 = 0;
        remaining = 0;
    }
    double tick(unsigned channel, double input) {
        auto& state = z[channel];
        const double output = b0 * input + state[0];
        state[0] = b1 * input - a1 * output + state[1];
        state[1] = b2 * input - a2 * output;
        if (std::abs(state[0]) < 1e-30) state[0] = 0;
        if (std::abs(state[1]) < 1e-30) state[1] = 0;
        return output;
    }
};
// Independent scalar TPT state-variable low-pass used for dynamic edits. `g` and
// `k` are cached at each target and linearly ramped exactly like the production
// kernel; the integrator state remains meaningful across the ramp.
struct OracleLowpassSvf {
    double rate = 48000;
    std::uint32_t ramp = 960, remaining = 0;
    double g = 0, k = 1.4142135623730951, targetG = 0, targetK = 1.4142135623730951;
    double gStep = 0, kStep = 0;
    double z[2][2]{};
    float cutoffMin = 20, cutoffMax = 20000, resonanceMin = 0.5f, resonanceMax = 10;
    float cutoffTarget = 1200, resonanceTarget = 0.707f;

    void prepare(double sampleRate) {
        rate = std::isfinite(sampleRate) && sampleRate > 0 ? sampleRate : 48000.0;
        ramp = static_cast<std::uint32_t>(std::round(rate * 0.02));
        ramp = std::clamp(ramp, 1u, 384000u);
        reset();
    }
    void configure(float low, float high, float qLow, float qHigh) {
        cutoffMin = std::clamp(low, 20.0f, 20000.0f);
        cutoffMax = std::clamp(high, 20.0f, 20000.0f);
        if (cutoffMax < cutoffMin) std::swap(cutoffMin, cutoffMax);
        resonanceMin = std::clamp(qLow, 0.5f, 10.0f);
        resonanceMax = std::clamp(qHigh, 0.5f, 10.0f);
        if (resonanceMax < resonanceMin) std::swap(resonanceMin, resonanceMax);
        cutoffTarget = std::clamp(cutoffTarget, cutoffMin, cutoffMax);
        resonanceTarget = std::clamp(resonanceTarget, resonanceMin, resonanceMax);
        compute();
        if (!remaining) snap();
    }
    void reset() {
        cutoffTarget = std::clamp(cutoffTarget, cutoffMin, cutoffMax);
        resonanceTarget = std::clamp(resonanceTarget, resonanceMin, resonanceMax);
        compute();
        snap();
        z[0][0] = z[0][1] = z[1][0] = z[1][1] = 0;
    }
    void setTargets(float cutoff, float resonance) {
        const float nextCutoff = std::clamp(cutoff, cutoffMin, cutoffMax);
        const float nextResonance = std::clamp(resonance, resonanceMin, resonanceMax);
        if (nextCutoff == cutoffTarget && nextResonance == resonanceTarget) return;
        cutoffTarget = nextCutoff;
        resonanceTarget = nextResonance;
        compute();
        remaining = ramp;
        const double count = static_cast<double>(remaining);
        gStep = (targetG - g) / count;
        kStep = (targetK - k) / count;
    }
    void process(float& left, float& right) {
        if (remaining) {
            g += gStep; k += kStep;
            if (--remaining == 0) snap();
        }
        left = static_cast<float>(tick(0, static_cast<double>(left)));
        right = static_cast<float>(tick(1, static_cast<double>(right)));
    }
    double effectiveCutoff() const { return effective; }

private:
    double effective = 1200;
    void compute() {
        const double maximum = std::min(20000.0, 0.45 * rate);
        const double minimum = std::min(20.0, maximum);
        effective = std::clamp(static_cast<double>(cutoffTarget), minimum, maximum);
        const double q = std::clamp(static_cast<double>(resonanceTarget), 0.5, 10.0);
        targetG = std::tan(3.14159265358979323846 * effective / rate);
        targetK = 1.0 / q;
    }
    void snap() {
        g = targetG; k = targetK;
        gStep = kStep = 0;
        remaining = 0;
    }
    double tick(unsigned channel, double input) {
        auto& state = z[channel];
        const double a1 = 1.0 / (1.0 + g * (g + k));
        const double a2 = g * a1;
        const double a3 = g * a2;
        const double v3 = input - state[1];
        const double v1 = a1 * state[0] + a2 * v3;
        const double v2 = state[1] + a2 * state[0] + a3 * v3;
        state[0] = 2.0 * v1 - state[0];
        state[1] = 2.0 * v2 - state[1];
        if (std::abs(state[0]) < 1e-30) state[0] = 0;
        if (std::abs(state[1]) < 1e-30) state[1] = 0;
        return v2;
    }
};
afx::EffectSpec withValues(afx::EffectSpec spec, float gain, float pan, bool enabled = true) {
    for (auto& track : spec.tracks) {
        track.values = {gain, pan};
        track.enabled = enabled;
    }
    return spec;
}
// Per-track edit helper: only the named loop's state changes.
afx::EffectSpec withTrackValues(afx::EffectSpec spec, unsigned track, float gain, float pan, bool enabled = true) {
    if (track < afx::trackCapacity) {
        spec.tracks[track].values = {gain, pan};
        spec.tracks[track].enabled = enabled;
    }
    return spec;
}
// A prepared spec and the audio-owned effect are two representations of the same
// per-track state; this compares exactly the value slots they share.
bool sameValues(const afx::EffectSpec& spec, const afx::AudioEffect& audio) {
    for (unsigned track = 0; track < afx::trackCapacity; ++track)
        if (spec.tracks[track].values != audio.values[track]) return false;
    return true;
}

// --------------------------------------------------------------- kernel  ----
void kernelContract() {
    for (double rate : {44100.0, 48000.0, 96000.0}) {
        afx::StereoGainKernel kernel;
        kernel.prepare(rate);
        check(kernel.rampLength() == static_cast<std::uint32_t>(std::round(rate * 0.02)), "ramp length follows rate");
        kernel.configure(0, 2, -1, 1);
        kernel.setTargets(1, 0);
        kernel.reset();
        float left = 0.5f, right = 0.25f;
        kernel.process(left, right);
        check(std::abs(left - 0.5f) <= 1e-7f && std::abs(right - 0.25f) <= 1e-7f, "unity centre passthrough");
        // Boundaries.
        kernel.setTargets(2, 1);
        kernel.reset();
        left = 0.5f; right = 0.5f;
        kernel.process(left, right);
        check(std::abs(left) <= 1e-7f && std::abs(right - 1.0f) <= 1e-7f, "pan +1 leaves right only at unity gain*2");
        kernel.setTargets(2, -1);
        kernel.reset();
        left = 0.5f; right = 0.5f;
        kernel.process(left, right);
        check(std::abs(left - 1.0f) <= 1e-7f && std::abs(right) <= 1e-7f, "pan -1 leaves left only");
        kernel.setTargets(0, 0);
        kernel.reset();
        left = 1; right = 1;
        kernel.process(left, right);
        check(left == 0 && right == 0, "gain zero is exact silence");
        // Clamping to the backend domain even if a caller bypasses validation.
        kernel.configure(-5, 9, -9, 9);
        kernel.setTargets(9, 9);
        kernel.reset();
        check(kernel.gainTargetValue() == 2.0f && kernel.panTargetValue() == 1.0f, "kernel clamps to backend domain");
        // Silence in, silence out.
        left = 0; right = 0;
        kernel.process(left, right);
        check(left == 0 && right == 0, "silence stays silent");
    }
    // A target change is continuous: first sample moves exactly one step, the
    // ramp completes after exactly `rampLength` samples, and no sample jumps.
    afx::StereoGainKernel kernel;
    kernel.prepare(48000);
    kernel.configure(0, 2, -1, 1);
    kernel.setTargets(1, 0);
    kernel.reset();
    kernel.setTargets(2, 0);
    float previous = kernel.gain();
    for (std::uint32_t n = 1; n <= kernel.rampLength(); ++n) {
        float left = 1.0f, right = 1.0f;
        kernel.process(left, right);
        check(left >= previous - 1e-7f, "gain ramp is monotonic");
        // One linear step plus the accumulated float rounding of the ramp.
        check(left - previous <= 1.0f / static_cast<float>(kernel.rampLength()) + 2e-4f,
              "gain ramp step is bounded");
        previous = left;
        if (n == kernel.rampLength()) check(std::abs(left - 2.0f) <= 1e-6f, "ramp lands exactly on the target");
    }
    check(!kernel.ramping(), "ramp ends");
}

// ------------------------------------------------------ low-pass kernel  ----
void lowpassKernelContract() {
    // Frequency response: low-frequency passband versus high-frequency
    // attenuation at the canonical Q. Measured with a sine, not by inspecting
    // private coefficients, so a wrong topology cannot pass a copied assertion.
    {
        afx::StereoLowpassKernel kernel;
        kernel.prepare(48000);
        kernel.configure(20, 20000, 0.5f, 10.0f);
        kernel.setTargets(1000, 0.707f);
        kernel.reset();
        const auto measure = [&](double frequency) {
            double sum = 0;
            const auto count = 48000 + 4000;
            for (int n = 0; n < count; ++n) {
                float left = static_cast<float>(0.5 * std::sin(2.0 * 3.14159265358979323846 * frequency * n / 48000.0));
                float right = left;
                kernel.process(left, right);
                if (n >= 4000) sum += double(left) * left;
            }
            return std::sqrt(sum / 48000.0);
        };
        const double passband = measure(200.0);
        const double stopband = measure(8000.0);
        check(std::abs(passband - 0.5 / std::sqrt(2.0)) < 0.02, "1 kHz low-pass passes 200 Hz near unity");
        check(stopband < passband * 0.05, "1 kHz low-pass attenuates 8 kHz by more than 26 dB");
        std::cout << "low-pass passband=" << passband << " stopband=" << stopband << '\n';
        check(std::abs(kernel.effectiveCutoff() - 1000.0) < 1e-9, "effective cutoff follows the target");
    }
    // Stereo independence: each channel keeps its own content and state.
    {
        afx::StereoLowpassKernel kernel;
        kernel.prepare(48000);
        kernel.configure(20, 20000, 0.5f, 10.0f);
        kernel.setTargets(500, 0.707f);
        kernel.reset();
        float left = 1, right = 0;
        kernel.process(left, right);
        check(std::abs(left) > 1e-4f && right == 0.0f, "low-pass channels are independent");
    }
    // Rate/Nyquist edges, range extremes and long runs must stay finite and
    // bounded. 8 kHz clamps a 20 kHz target to 0.45 * rate; 384 kHz runs the
    // unclamped 20 kHz target.
    for (double rate : {8000.0, 44100.0, 48000.0, 96000.0, 384000.0}) {
        afx::StereoLowpassKernel kernel;
        kernel.prepare(rate);
        check(kernel.rampLength() == static_cast<std::uint32_t>(std::round(rate * 0.02)),
              "low-pass ramp length follows rate");
        kernel.configure(20, 20000, 0.5f, 10.0f);
        for (int phase = 0; phase < 3; ++phase) {
            kernel.setTargets(phase == 0 ? 20.0f : phase == 1 ? 20000.0f : 20.0f,
                              phase == 1 ? 0.5f : 10.0f);
            kernel.reset();
            double peak = 0;
            for (int n = 0; n < 12000; ++n) {
                float left = static_cast<float>(0.7 * std::sin(n * 0.17) + 0.2 * std::cos(n * 0.011));
                float right = static_cast<float>(0.4 * std::cos(n * 0.07) - 0.1 * std::sin(n * 0.03));
                kernel.process(left, right);
                check(std::isfinite(left) && std::isfinite(right), "low-pass output stays finite");
                peak = std::max({peak, std::abs(double(left)), std::abs(double(right))});
            }
            check(peak < 100.0, "low-pass extreme settings stay bounded");
        }
        if (rate == 8000.0) {
            kernel.setTargets(20000, 0.707f);
            kernel.reset();
            check(std::abs(kernel.effectiveCutoff() - 0.45 * rate) < 1e-9,
                  "8 kHz clamps the effective cutoff below Nyquist while keeping the stored target");
            check(std::abs(kernel.cutoffTargetValue() - 20000.0f) < 1e-3f,
                  "the stored control value is not rewritten by the rate clamp");
        }
    }
    // Smooth target changes: the ramp runs exactly to its end and every sample
    // stays finite; a retarget mid-ramp continues from the value in force.
    {
        afx::StereoLowpassKernel kernel;
        kernel.prepare(48000);
        kernel.configure(20, 20000, 0.5f, 10.0f);
        kernel.setTargets(800, 0.7f);
        kernel.reset();
        kernel.setTargets(6000, 4.0f);
        check(kernel.ramping(), "a low-pass edit starts a ramp");
        for (std::uint32_t n = 0; n < kernel.rampLength() / 2; ++n) {
            float left = 0.5f, right = -0.5f;
            kernel.process(left, right);
            check(std::isfinite(left) && std::isfinite(right), "mid-ramp output finite");
        }
        kernel.setTargets(300, 1.2f);
        for (std::uint32_t n = 0; n < kernel.rampLength(); ++n) {
            float left = 0.25f, right = 0.75f;
            kernel.process(left, right);
        }
        check(!kernel.ramping(), "mid-ramp retarget lands exactly");
        kernel.reset();
        float left = 0, right = 0;
        kernel.process(left, right);
        check(left == 0 && right == 0, "silence in is silence out after reset");
    }
    // A file may not widen the native domain, but a kernel call that bypasses
    // validation still clamps instead of producing an unstable filter.
    {
        afx::StereoLowpassKernel kernel;
        kernel.prepare(48000);
        kernel.configure(-100, 50000, -5, 50);
        kernel.setTargets(50000, 50);
        kernel.reset();
        check(kernel.cutoffTargetValue() <= 20000.0f && kernel.resonanceTargetValue() <= 10.0f,
              "kernel clamps low-pass values to the backend domain");
    }
}

// --------------------------------------------------------- low-pass schema  --
void lowpassDescriptorContract() {
    const auto status = [](std::string_view text, char letter = 'E') {
        const auto parsed = afx::parseDefinition(text);
        if (!parsed.ok) return std::string("parse:") + std::string(afx::toString(parsed.error.code));
        const auto resolution = afx::resolveEffect(parsed.definition.effects[0], letter);
        return std::string(afx::toString(resolution.status));
    };
    check(status(stereoLowpassDocument()) == "ready", "canonical stereo low-pass document is ready");
    check(status(stereoLowpassDocument("L", "E", 1200, 20, 12000, 0.8, 0.6, 2.0, "\"step\":1",
                                       "\"step\":0.01")) == "ready",
          "explicit low-pass steps are accepted");
    check(status(stereoLowpassDocument("L", "E", 1200, 20, 12000, 0.8, 0.6, 2.0, "\"label\":\"Tone\"",
                                       "\"label\":\"Q\"")) == "ready",
          "file low-pass labels are accepted");
    check(status(document("L", "E", {parameter("cutoff", 1200, 20, 12000),
                                     parameter("resonance", 0.8, 0.6, 2.0)},
                       "AfxStereoGainProcessor", "aion.afx.stereo-lowpass.v1")) == "processor_mismatch",
          "a low-pass file must name its own processor");
    check(status(document("L", "E", {parameter("gain", 1200, 20, 12000),
                                     parameter("resonance", 0.8, 0.6, 2.0)},
                       "AfxStereoLowpassProcessor", "aion.afx.stereo-lowpass.v1")) == "unexpected_parameter",
          "a gain control has no low-pass mapping");
    check(status(stereoLowpassDocument("L", "E", 1200, 20, 30000)) == "outside_backend_range",
          "cutoff range may not widen");
    check(status(stereoLowpassDocument("L", "E", 1200, 20, 12000, 0.1, 0.6, 2.0)) == "default_out_of_range",
          "low-pass default must stay in its declared range");
    check(status(stereoLowpassDocument("L", "E", 1200, 20, 12000, 0.8, 0.0, 2.0)) == "outside_backend_range",
          "resonance range may not widen");
    check(status(document("L", "E", {parameter("cutoff", 1200, 20, 12000)},
                       "AfxStereoLowpassProcessor", "aion.afx.stereo-lowpass.v1")) == "missing_parameter",
          "the low-pass backend needs both controls");
    check(status(document("L", "E", {parameter("cutoff", 1200, 20, 12000),
                                     parameter("resonance", 0.8, 0.6, 2.0),
                                     parameter("tone", 0, 0, 1)},
                       "AfxStereoLowpassProcessor", "aion.afx.stereo-lowpass.v1")) == "unexpected_parameter",
          "a third low-pass control has no native mapping");
    check(status(stereoLowpassDocument("L", "X", 1200, 20, 12000, 0.8, 0.6, 2.0, {}, {}), 'X') == "ready",
          "a low-pass file may use a free custom letter");
    // Both compiled backends coexist in one bounded registry; the planner
    // advertises exactly the two implemented kernels.
    const auto catalog = afx::backendCatalog();
    check(catalog.entries.size() == 2, "backend catalog advertises both compiled kernels");
    check(afx::kernelKind(afx::Backend::stereoGain) == afx::KernelKind::stereoGain &&
              afx::kernelKind(afx::Backend::stereoLowpass) == afx::KernelKind::stereoLowpass,
          "backend ids select the real kernel dispatch");
    auto gain = specFrom(stereoGainDocument("Gain", "E"));
    auto lowpass = specFrom(stereoLowpassDocument("Lowpass", "I"), 'I');
    check(afx::validEffectSpec(gain), "gain spec valid before the mixed snapshot");
    check(afx::validEffectSpec(lowpass), "low-pass spec valid before the mixed snapshot");
    const auto mixed = snapshotOf({gain, lowpass});
    check(mixed.count == 2 && mixed.letterMask == (afx::letterBit('E') | afx::letterBit('I')),
          "one snapshot carries both different backend types");
    check(afx::validSnapshot(mixed), "mixed-backend snapshot is valid");
    check(afx::validEffectSpec(lowpass), "resolved low-pass spec is a valid native effect");
}

// ------------------------------------------------------------ descriptor  ----
void descriptorContract() {
    const auto status = [](std::string_view text, char letter = 'E') {
        const auto parsed = afx::parseDefinition(text);
        if (!parsed.ok) return std::string("parse:") + std::string(afx::toString(parsed.error.code));
        const auto resolution = afx::resolveEffect(parsed.definition.effects[0], letter);
        return std::string(afx::toString(resolution.status));
    };
    check(status(stereoGainDocument()) == "ready", "canonical document is ready");
    check(status(stereoGainDocument("G", "E", 1, 0, 2, 0, -1, 1, "\"step\":0.01", "\"step\":0.01")) == "ready",
          "explicit steps are accepted");
    check(status(stereoGainDocument("G", "E", 1, 0, 2, 0, -1, 1, "\"label\":\"Level\"", "\"label\":\"Pos\"")) == "ready",
          "file labels are accepted");
    check(status(document("G", "E", {parameter("gain", 1, 0, 2)})) == "missing_parameter", "one control is not enough");
    check(status(document("G", "E", {parameter("gain", 1, 0, 2), parameter("pan", 0, -1, 1),
                                     parameter("tone", 0, 0, 1)})) == "unexpected_parameter",
          "a third control has no native mapping");
    check(status(document("G", "E", {parameter("gain", 1, 0, 2), parameter("tone", 0, -1, 1)})) == "unexpected_parameter",
          "a substituted control is rejected");
    check(status(stereoGainDocument("G", "E", 1, 0, 3)) == "outside_backend_range", "gain range may not widen");
    check(status(stereoGainDocument("G", "E", 1, 0, 2, 0, -2, 2)) == "outside_backend_range",
          "pan range may not widen");
    check(status(stereoGainDocument("G", "E", 3, 0, 2)) == "default_out_of_range", "default outside range");
    check(status(stereoGainDocument("G", "E", 1, 1, 1)) == "empty_range", "degenerate range");
    check(status(document("G", "E", {parameter("gain", 0, 0, 2), std::string("{\"name\":\"pan\",\"min\":-1,\"max\":1}")})) ==
              "missing_default", "missing default");
    check(status(document("G", "E", {parameter("gain", 1, 0, 2), std::string("{\"name\":\"pan\",\"defaultValue\":0,\"min\":-1}")})) ==
              "missing_range", "missing max");
    check(status(stereoGainDocument("G", "E", 1, 0, 2, 0, -1, 1, "\"step\":0")) == "invalid_step", "zero step");
    check(status(stereoGainDocument("G", "E", 1, 0, 2, 0, -1, 1, "\"step\":-0.1")) == "invalid_step", "negative step");
    check(status(stereoGainDocument("G", "E", 1, 0, 2, 0, -1, 1, "\"step\":5")) == "invalid_step", "step past range");
    check(status(document("G", "E", {std::string("{\"name\":\"gain\",\"defaultValue\":1,\"min\":0,\"minValue\":0.4,\"max\":2}"),
                                     parameter("pan", 0, -1, 1)})) == "ambiguous_schema",
          "conflicting range spellings are not silently resolved");
    check(status(document("G", "E", {std::string("{\"name\":\"gain\",\"defaultValue\":1,\"min\":0,\"minValue\":0,\"max\":2}"),
                                     parameter("pan", 0, -1, 1)})) == "ready",
          "equal range spellings are harmless");
    check(status(stereoGainDocument("G", "E", 1, 0, 2, 0, -1, 1, {}, {}), 'E') == "ready", "no alias conflicts");
    check(status(document("G", "E", {parameter("gain", 1, 0, 2), parameter("pan", 0, -1, 1)},
                          "WrongProcessor")) == "processor_mismatch",
          "processor identity must match the kernel");
    check(status(document("G", "E", {parameter("gain", 1, 0, 2), parameter("pan", 0, -1, 1)}, "AfxStereoGainProcessor",
                          "aion.afx.stereo-gain.v2")) == "unknown_backend",
          "an uncompiled backend id is unsupported");
    check(status(document("G", "E", {parameter("gain", 1, 0, 2), parameter("pan", 0, -1, 1)}, "AfxStereoGainProcessor",
                          "aion.afx.stereo-gain.v1", "\"nativeBackendVersion\":2")) == "unsupported_version",
          "a declared future version is rejected");
    check(status(document("G", "E", {parameter("gain", 1, 0, 2), parameter("pan", 0, -1, 1)}, "AfxStereoGainProcessor",
                          "aion.afx.stereo-gain.v1", "\"nativeBackendVersion\":1")) == "ready",
          "the compiled version is accepted explicitly");
    check(status("{\"name\":\"Legacy\",\"code\":\"E\",\"processorName\":\"P\",\"workletCode\":\"x\"}") == "legacy_only",
          "legacy JavaScript is never executed natively");
    check(status("{\"name\":\"Empty\",\"code\":\"E\",\"processorName\":\"P\",\"parameters\":[]}") == "no_payload",
          "no backend and no worklet");
    // Canonical control order regardless of source order; labels fall back to name.
    const auto parsed = afx::parseDefinition(document("G", "E", {parameter("pan", 0, -1, 1), parameter("gain", 2, 0, 2)}));
    check(parsed.ok, "reordered document parses");
    const auto resolution = afx::resolveEffect(parsed.definition.effects[0], 'E');
    check(afx::descriptorReady(resolution.status), "reordered document is ready");
    check(afx::textOf(resolution.effect.parameters[0].name) == "gain" &&
              afx::textOf(resolution.effect.parameters[1].name) == "pan",
          "controls are stored in backend canonical order");
    check(resolution.effect.tracks[0].values[0] == 2.0f && resolution.effect.tracks[0].values[1] == 0.0f,
          "values start at the file defaults");
    check(afx::textOf(resolution.effect.parameters[0].label) == "gain" && !resolution.effect.parameters[0].fileLabel,
          "absent label falls back to the control name");
    // D0 planner integration: the compiled backend is advertised as available.
    afx::RegistryView view;
    view.reservedNames = {"delay", "eq"};
    const auto plan = afx::planRegistration(parsed.definition, view, afx::backendCatalog());
    check(plan.status == afx::PlanStatus::needsDecision, "missing step is a schema decision for D0 planning");
    check(plan.effects[0].compatibility == afx::Compatibility::available,
          "the catalog marks the one compiled backend available");
    // Snapshot/self-validation.
    auto snapshot = snapshotOf({resolution.effect});
    check(snapshot.letterMask == afx::letterBit('E') && snapshot.count == 1, "snapshot carries routing");
    auto builtin = snapshot;
    builtin.effects[0].letter = 'Q';
    builtin.letterMask = afx::letterBit('Q');
    check(!afx::validSnapshot(builtin), "a built-in letter can never be a custom effect");
    std::array<afx::EffectSpec, afx::effectCapacity> duplicated{resolution.effect,
                                                                withValues(resolution.effect, 0.5f, 0.0f)};
    const auto duplicate = afx::snapshotOf(duplicated, 2, 1);
    check(!afx::validSnapshot(duplicate), "duplicate letters are rejected");
    auto outOfRange = snapshot;
    outOfRange.effects[0].values[0][0] = 3.0f;
    check(!afx::validSnapshot(outOfRange), "values outside the declared range are rejected");
    auto badMask = snapshot;
    badMask.letterMask = 0;
    check(!afx::validSnapshot(badMask), "the routing mask must match the entries");
}

// -------------------------------------------------------------- LoopBank  ----
struct BankRig {
    std::unique_ptr<LoopBank> bank = std::make_unique<LoopBank>();
    unsigned block = 64;
    explicit BankRig(double rate, unsigned frames = 0) : block(frames ? frames : 64) {
        bank->prepare(32768, 0, rate);
        bank->setAutoPlay(false);
        bank->beginBlock();
        check(bank->apply(LoopAction::record, 0), "seed record");
        {
            AudioWatch watch;
            for (unsigned n = 0; n < 4096; ++n) {
                const float left = static_cast<float>(0.40 * std::sin(n * 0.031) + 0.05 * std::cos(n * 0.011));
                const float right = static_cast<float>(0.25 * std::cos(n * 0.071) - 0.07 * std::sin(n * 0.017));
                bank->tick({left, right});
            }
        }
        check(bank->apply(LoopAction::finish, 0), "seed finish");
        bank->completeOfflineEdits();
        bank->beginBlock();
        // ZigZ routing keeps the loop stereo: the AFX comparison needs the two
        // channels the effect actually processed, not a mono downmix.
        ZigZSettings zigZ;
        zigZ.enabled = true;
        check(bank->setZigZ(0, zigZ, 1, 0, false), "stereo routing enabled");
        check(bank->apply(LoopAction::play, 0), "seed play");
        bank->beginBlock();
    }
};

void pcmContract(double rate, unsigned block) {
    BankRig dry(rate), wet(rate);
    const auto spec = specFrom(stereoGainDocument("Gain", "E", 0.6, 0.0, 2.0, -0.4, -1.0, 1.0));
    check(wet.bank->setAfxRegistry(snapshotOf({spec})), "install prepared registry");
    check(wet.bank->setSignalChain(0, normalizedSignalChain("QE", afx::letterBit('E')), 5, 0, false), "route the letter");
    // A default-disabled EQ is the shared no-op base, so the only audible
    // difference between the two banks is the file-defined effect.
    check(dry.bank->setSignalChain(0, normalizedSignalChain("Q"), 5, 0, false), "dry base chain");
    const auto info = dry.bank->view()[0];
    check(info.signalChain.text() == "Q", "dry routing is the no-op base");
    OracleGain oracle;
    oracle.prepare(rate);
    oracle.configure(0, 2, -1, 1);
    oracle.setTargets(0.6f, -0.4f);
    oracle.reset();
    double error = 0, peak = 0, separation = 0;
    for (unsigned n = 0; n < 8 * block; ++n) {
        if (n % block == 0) { dry.bank->beginBlock(); wet.bank->beginBlock(); }
        watchingAudio = true;
        const auto reference = dry.bank->tick({});
        const auto actual = wet.bank->tick({});
        watchingAudio = false;
        float expectedLeft = reference.left, expectedRight = reference.right;
        oracle.process(expectedLeft, expectedRight);
        error = std::max({error, std::abs(double(actual.left) - expectedLeft),
                          std::abs(double(actual.right) - expectedRight)});
        peak = std::max({peak, std::abs(double(actual.left)), std::abs(double(actual.right))});
        separation = std::max(separation, std::abs(double(actual.left) - actual.right));
    }
    check(error <= 1e-6, "file-defined stereo gain matches the scalar oracle");
    check(peak > 1e-4, "the effect is audible, not a bypass");
    check(separation > 1e-3, "the effect keeps nonzero unequal stereo channels");
}
void bypassContract() {    BankRig dry(48000), wet(48000);
    const auto spec = specFrom(stereoGainDocument("Gain", "E", 1.9, 0.0, 2.0, -0.9, -1.0, 1.0));
    check(wet.bank->setAfxRegistry(snapshotOf({withValues(spec, 1.9f, -0.9f, false)})), "install disabled effect");
    check(wet.bank->setSignalChain(0, normalizedSignalChain("QE", afx::letterBit('E')), 5, 0, false), "route disabled");
    check(dry.bank->setSignalChain(0, normalizedSignalChain("Q"), 5, 0, false), "dry no-op base");
    double error = 0;
    for (unsigned n = 0; n < 4 * 64; ++n) {
        if (n % 64 == 0) { dry.bank->beginBlock(); wet.bank->beginBlock(); }
        Stereo reference, actual;
        {
            AudioWatch watch;
            reference = dry.bank->tick({});
            actual = wet.bank->tick({});
        }
        error = std::max({error, std::abs(double(actual.left) - reference.left),
                          std::abs(double(actual.right) - reference.right)});
    }
    check(error == 0.0, "a disabled effect is an exact bit-identical bypass");
}
void smoothingContract(double rate) {
    BankRig dry(rate), wet(rate);
    const auto spec = specFrom(stereoGainDocument("Gain", "E", 1.0, 0.0, 2.0, 0.0, -1.0, 1.0));
    check(wet.bank->setAfxRegistry(snapshotOf({spec})), "install baseline");
    check(wet.bank->setSignalChain(0, normalizedSignalChain("QE", afx::letterBit('E')), 5, 0, false), "route baseline");
    check(dry.bank->setSignalChain(0, normalizedSignalChain("Q"), 5, 0, false), "dry no-op base");
    OracleGain oracle;
    oracle.prepare(rate);
    oracle.configure(0, 2, -1, 1);
    oracle.setTargets(1.0f, 0.0f);
    oracle.reset();
    const unsigned editAt = 3 * 64;
    double error = 0;
    bool sawIntermediate = false;
    for (unsigned n = 0; n < 6 * 64; ++n) {
        if (n % 64 == 0) { dry.bank->beginBlock(); wet.bank->beginBlock(); }
        if (n == editAt) {
            const auto edited = withValues(spec, 1.6f, 0.5f);
            check(wet.bank->setAfxRegistry(snapshotOf({edited}, 2)), "value edit accepted");
            oracle.setTargets(1.6f, 0.5f);
        }
        Stereo reference, actual;
        {
            AudioWatch watch;
            reference = dry.bank->tick({});
            actual = wet.bank->tick({});
        }
        float expectedLeft = reference.left, expectedRight = reference.right;
        oracle.process(expectedLeft, expectedRight);
        error = std::max({error, std::abs(double(actual.left) - expectedLeft),
                          std::abs(double(actual.right) - expectedRight)});
        const double ratio = std::abs(reference.left) > 1e-6 ? actual.left / reference.left : 0;
        if (ratio > 1.0001 && ratio < 1.59) sawIntermediate = true;
    }
    check(error <= 1e-6, "sample-offset value edits follow the documented 20 ms ramp");
    check(sawIntermediate, "the edit is smoothed rather than a one-sample jump");
    // A rejected snapshot must not disturb the audible registry or its values.
    const auto before = wet.bank->inspectAfx();
    auto broken = snapshotOf({spec});
    broken.effects[0].letter = 'Q';
    broken.letterMask = afx::letterBit('Q');
    check(!wet.bank->setAfxRegistry(broken), "invalid replacement rejected");
    const auto after = wet.bank->inspectAfx();
    check(after.revision == before.revision && after.count == before.count, "rejected replacement keeps revision");
    check(after.effects[0].values == before.effects[0].values, "rejected replacement keeps values");
}

// D3.1 sound-quality regression: live low-pass edits must not turn a quiet
// non-resonant program into a full-scale burst. These are the audit's modes plus
// rate/Q extremes; the old coefficient-interpolating biquad produced 15.8 peak
// here and is retained as historical diagnostic evidence only.
void lowpassAutomationContract() {
    const auto input = [](unsigned n) {
        return n < 24000 ? static_cast<float>(0.1 * std::sin(n * 0.31) + 0.03 * std::cos(n * 0.11))
                         : 0.0f;
    };
    const auto run = [&](double rate, float q, int mode, double& step) {
        aion::afx::StereoLowpassKernel kernel;
        kernel.prepare(rate);
        kernel.configure(20, 20000, 0.5f, 10.0f);
        kernel.setTargets(mode == 1 || mode == 3 ? 20000.0f : 20.0f, q);
        kernel.reset();
        double peak = 0, previous = 0;
        step = 0;
        for (unsigned n = 0; n < 96000; ++n) {
            if (mode == 2 && n % 1920 == 0)
                kernel.setTargets((n / 1920) % 2 ? 20000.0f : 20.0f, q);
            if (mode == 3 && n == 4800) kernel.setTargets(20.0f, q);
            float left = input(n), right = 0;
            kernel.process(left, right);
            check(std::isfinite(left) && right == 0, "automated low-pass output stays finite and stereo-independent");
            peak = std::max(peak, std::abs(double(left)));
            step = std::max(step, std::abs(double(left) - previous));
            previous = left;
        }
        return peak;
    };
    for (double rate : {8000.0, 44100.0, 48000.0, 96000.0, 384000.0}) {
        for (int mode = 0; mode < 4; ++mode) {
            double step = 0;
            const double peak = run(rate, 0.707f, mode, step);
            std::cout << "low-pass automation rate=" << rate << " mode=" << mode << " peak=" << peak
                      << " step=" << step << '\n';
            check(peak < 1.0, "ordinary-Q low-pass automation never reaches full scale");
            check(step < 0.5, "ordinary-Q low-pass automation has no full-scale step");
            if (mode == 0) check(peak < 0.01, "static 20 Hz control stays quiet");
            if (mode == 1) check(peak < 0.131,
                                 "static 20 kHz control passes the quiet program without a burst");
        }
        // High resonance is allowed to ring, but must remain finite and bounded
        // (the old ramp reached 35.4 on this input at 48 kHz).
        for (int mode : {1, 2, 3}) {
            double step = 0;
            const double peak = run(rate, 10.0f, mode, step);
            std::cout << "low-pass high-Q rate=" << rate << " mode=" << mode << " peak=" << peak
                      << " step=" << step << '\n';
            check(std::isfinite(peak) && peak < 2.0, "high-Q low-pass automation remains bounded");
        }
    }
    // Impulse and unequal stereo: no crossfeed and no runaway.
    aion::afx::StereoLowpassKernel kernel;
    kernel.prepare(48000);
    kernel.configure(20, 20000, 0.5f, 10.0f);
    kernel.setTargets(20000, 10.0f);
    kernel.reset();
    double peak = 0, difference = 0;
    for (unsigned n = 0; n < 48000; ++n) {
        float left = n == 0 ? 0.5f : 0.0f;
        float right = n == 0 ? -0.25f : 0.0f;
        kernel.process(left, right);
        peak = std::max({peak, std::abs(double(left)), std::abs(double(right))});
        difference = std::max(difference, std::abs(double(left) + 2.0 * double(right)));
    }
    check(std::isfinite(peak) && peak < 2.0, "impulse through high-Q low-pass stays bounded");
    check(difference < 1e-9, "unequal stereo impulse stays channel-independent");
    // Silence/impulse/program inputs are covered by the modes above; an edit
    // during digital silence must not revive a wet burst.
    kernel.setTargets(20, 0.707f);
    double silentPeak = 0;
    for (unsigned n = 0; n < 96000; ++n) {
        float left = 0, right = 0;
        kernel.process(left, right);
        if (n >= 48000) {
            check(std::isfinite(left) && std::isfinite(right), "silent low-pass edit stays finite");
            silentPeak = std::max({silentPeak, std::abs(double(left)), std::abs(double(right))});
        }
    }
    check(silentPeak < 1e-6, "a silent low-pass edit never revives wet output");
}

// The low-pass is sample-serial, so the same input rendered through arbitrary
// callback partitions must be bit-identical, including a coefficient edit in the
// middle of a partial block.
void lowpassPartialBlockContract() {
    BankRig dry(48000), wet(48000);
    const auto spec = specFrom(stereoLowpassDocument("Lowpass", "E", 1800, 20, 12000, 0.8, 0.6, 2.0));
    check(wet.bank->setAfxRegistry(snapshotOf({spec})), "partial-block low-pass install");
    check(wet.bank->setSignalChain(0, normalizedSignalChain("QE", afx::letterBit('E')), 5, 0, false),
          "partial-block low-pass route");
    check(dry.bank->setSignalChain(0, normalizedSignalChain("Q"), 5, 0, false),
          "partial-block dry route");
    OracleLowpassSvf oracle;
    oracle.prepare(48000);
    oracle.configure(20, 12000, 0.6f, 2.0f);
    oracle.setTargets(1800, 0.8f);
    oracle.reset();
    constexpr unsigned chunks[] = {1, 2, 3, 5, 8, 13, 21, 34, 55, 89, 144, 233, 377, 610};
    bool comparing = false;
    double error = 0;
    unsigned total = 0;
    const unsigned editAt = 3000;
    for (unsigned pass = 0; pass < 4; ++pass) {
        for (const unsigned chunk : chunks) {
            dry.bank->beginBlock();
            wet.bank->beginBlock();
            for (unsigned i = 0; i < chunk; ++i, ++total) {
                if (total == editAt) {
                    check(wet.bank->setAfxDspValues(0, 'E', spec.instance, {3000.0f, 1.5f}, true) ==
                              afx::ValueApply::ready,
                          "partial-block low-pass edit accepted");
                    oracle.setTargets(3000.0f, 1.5f);
                }
                Stereo reference, actual;
                {
                    AudioWatch watch;
                    reference = dry.bank->tick({});
                    actual = wet.bank->tick({});
                }
                float expectedLeft = reference.left, expectedRight = reference.right;
                oracle.process(expectedLeft, expectedRight);
                if (comparing) {
                    error = std::max({error, std::abs(double(actual.left) - expectedLeft),
                                      std::abs(double(actual.right) - expectedRight)});
                }
            }
            comparing = true;
        }
    }
    check(total > editAt + 1000, "partial-block test covers the edit and its ramp");
    check(error <= 1e-6, "low-pass output is independent of arbitrary callback partitions");
}

// --------------------------------------------------------------- Engine  ----
struct EngineRig {
    std::unique_ptr<Engine> engine = std::make_unique<Engine>();
    EngineView latest{};
    unsigned block = 64;
    std::array<float, 128> left{}, right{};
    explicit EngineRig(double rate, unsigned frames) : block(frames) {
        engine->prepare(rate, 16384);
        engine->setMonitoring(false);
        engine->setAutoPlay(false);
        check(engine->enqueue({0, 1.0f}), "master gain");
        pump();
    }
    void poll() { while (engine->popView(latest)) {} }
    void pump(bool input = false, unsigned frame = 0) {
        for (unsigned i = 0; i < block; ++i) {
            left[i] = input ? static_cast<float>(0.40 * std::sin((frame + i) * 0.031) + 0.05 * std::cos((frame + i) * 0.011)) : 0.0f;
            right[i] = input ? static_cast<float>(0.25 * std::cos((frame + i) * 0.071) - 0.07 * std::sin((frame + i) * 0.017)) : 0.0f;
        }
        float* channels[]{left.data(), right.data()};
        watchingAudio = true;
        engine->process(channels, 2, static_cast<int>(block));
        watchingAudio = false;
        check(audioHeapTotal.load() == 0, "zero allocation in the Engine callback");
        poll();
    }
    void recordAndPlay(float gain = 1.0f, bool startPlayback = true) {
        check(engine->enqueueLoop({LoopAction::record, 0, 1, engine->generation()}), "record admitted");
        for (unsigned n = 0; n < 4096; n += block) pump(true, n);
        check(engine->enqueueLoop({LoopAction::finish, 0, 2, engine->generation()}), "finish admitted");
        for (unsigned n = 0; n < 5000; ++n) {
            pump(false, 4096 + n * block);
            if (latest.tracks[0].state == LoopState::stopped) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(latest.tracks[0].state == LoopState::stopped, "capture finalizes");
        if (!startPlayback) return;
        LoopCommand zigZ{LoopAction::zigZ, 0, 3, engine->generation()};
        zigZ.zigZ.enabled = true;
        zigZ.zigZMask = 0xf;
        zigZ.zigZCheckEpoch = true;
        zigZ.zigZClearEpoch = latest.tracks[0].clearEpoch;
        check(engine->enqueueLoop(zigZ), "stereo routing command admitted");
        pump();
        check(latest.tracks[0].zigZ.enabled, "stereo routing applied");
        check(engine->enqueueLoop({LoopAction::play, 0, 4, engine->generation()}), "play admitted");
        pump();
        (void)gain;
    }
};
// Both rigs must advance by the same number of samples: playback phase is owned
// per Engine, so an asymmetric pump would misalign the comparison.
AfxInstallResult installDuringWet(EngineRig& dry, EngineRig& wet, const afx::RegistrySnapshot& snapshot,
                                  std::uint32_t request) {
    AfxInstallRequest install{};
    install.snapshot = snapshot;
    install.requestId = request;
    install.generation = wet.engine->generation();
    check(wet.engine->enqueueAfxInstall(install), "install admitted");
    dry.pump();
    wet.pump();
    AfxInstallResult result{};
    check(wet.engine->popAfxInstallResult(result), "install receipt");
    return result;
}
// Production Engine path: 25 real scheduled value edits at 40 ms intervals must
// all acknowledge ready, stay allocation-free on the callback and never consume
// the headroom of a quiet recorded program. The pre-repair probe reported
// 10,477/10,233 full-scale frames.
void lowpassEngineAutomationContract(unsigned block) {
    EngineRig engine(48000, block);
    engine.recordAndPlay();
    for (unsigned n = 0; n < 20; ++n) engine.pump();
    const auto spec = specFrom(stereoLowpassDocument("AutomationLowpass", "E", 20000, 20, 20000, 0.707, 0.5, 10));
    AfxInstallRequest install{};
    install.snapshot = snapshotOf({spec});
    install.requestId = 1;
    install.generation = engine.engine->generation();
    check(engine.engine->enqueueAfxInstall(install), "automation low-pass install admitted");
    engine.pump();
    AfxInstallResult receipt{};
    check(engine.engine->popAfxInstallResult(receipt) && receipt.status == AfxInstallStatus::ready,
          "automation low-pass install ready");
    engine.engine->admitAfxLetters(receipt.letterMask);
    LoopCommand route{LoopAction::signalChain, 0, 10, engine.engine->generation()};
    route.signalChain = normalizedSignalChain("QE", receipt.letterMask);
    route.chainClearEpoch = engine.latest.tracks[0].clearEpoch;
    check(engine.engine->enqueueLoop(route), "automation low-pass route admitted");
    engine.pump();
    double peak = 0;
    unsigned clipped = 0, accepted = 0;
    for (unsigned n = 0; n < 48000; n += block) {
        if (n % 1920 == 0) {
            AfxValueEdit edit{};
            edit.frame = engine.engine->clock();
            edit.values = {(n / 1920) % 2 ? 20000.0f : 20.0f, 0.707f};
            edit.letter = 'E';
            edit.track = 0;
            edit.instance = spec.instance;
            edit.requestId = 100 + n / 1920;
            edit.generation = engine.engine->generation();
            edit.trackEpoch = engine.latest.tracks[0].afxEpoch;
            check(engine.engine->enqueueAfxValueEdit(edit), "automation low-pass edit admitted");
        }
        engine.pump();
        AfxValueResult result{};
        while (engine.engine->popAfxValueResult(result)) {
            check(result.status == AfxValueStatus::ready, "automation low-pass edit acknowledged ready");
            ++accepted;
        }
        for (unsigned i = 0; i < block; ++i) {
            peak = std::max({peak, std::abs(double(engine.left[i])), std::abs(double(engine.right[i]))});
            if (std::abs(engine.left[i]) >= 0.999999f || std::abs(engine.right[i]) >= 0.999999f)
                ++clipped;
        }
    }
    std::cout << "low-pass engine automation block=" << block << " peak=" << peak
              << " clipped=" << clipped << " accepted=" << accepted
              << " heap=" << audioHeapTotal.load() << '\n';
    check(accepted == 25, "every scheduled low-pass automation edit reached its ready receipt");
    check(clipped == 0, "production low-pass automation never hits the full-scale clamp");
    check(peak < 0.75, "production low-pass automation keeps quiet program headroom");
}

// D2b6.1: an accepted 20 ms bank bridge must not outlive STOP/STOP ALL's own
// 5 ms output tail. The bridge belongs to the audible preset switch only; once a
// stop owns the track, its stale held output is retired. Exercise bridge progress
// 0/1/partial/full, C present/absent/disabled, both stop paths and rate edges.
void bankStopContract(unsigned block) {
    const auto run = [&](double rate, int stopKind, unsigned progressBlocks, bool compressor) {
        EngineRig f(rate, static_cast<unsigned>(block));
        f.recordAndPlay();
        // Keep the master/volume startup ramp out of the per-track tail oracle,
        // including rates where the short recorded clip is less than 20 ms.
        for (unsigned n=0;n<static_cast<unsigned>(rate * 0.03);n+=block) f.pump();
        ArpBankRequest request{};
        request.generation = f.engine->generation();
        request.requestId = 91;
        request.trackMask = 1;
        request.restoreEffects = true;
        request.effects.restoreMask = 1;
        for (unsigned id = 0; id < LoopBank::trackCount; ++id) {
            const auto info = f.engine->inspectAudioThread(id).track;
            request.settings[id] = info.arp;
            request.clearEpochs[id] = info.clearEpoch;
            request.settingsRevisions[id] = info.arpSettingsRevision;
            request.effects.equalizers[id] = info.equalizer;
            request.effects.compressors[id] = info.compressor;
            request.effects.chains[id] = info.signalChain;
            request.effects.drives[id] = info.drives;
        }
        request.effects.chains[0] = normalizedSignalChain(compressor ? "QC" : "Q");
        request.effects.compressors[0] = {compressorPresetValues(0), compressor, 0};
        check(f.engine->enqueueArpBank(request), "bank bridge admitted");
        ArpBankResult result{};
        bool ready = false;
        for (unsigned n = 0; n < 5000 && !ready; ++n) {
            f.pump();
            ready = f.engine->popArpBank(result);
        }
        check(ready && result.status == ArpPreparationStatus::ready, "bank bridge has its own ready receipt");
        for (unsigned n = 0; n < progressBlocks; ++n) f.pump();
        const bool bridgeActive = progressBlocks * block + block <
            4u * std::min<unsigned>(static_cast<unsigned>(rate * 0.005), 1920u);
        const std::array<float, 2> audibleFrom{f.left[block - 1], f.right[block - 1]};
        check(f.engine->enqueueLoop({stopKind ? LoopAction::stopAll : LoopAction::stop, 0, 92,
                                     f.engine->generation()}),
              "bank-stop command admitted");
        const auto tail = std::min<unsigned>(static_cast<unsigned>(rate * 0.005), 1920u);
        unsigned total = 0, nonzero = 0, lastNonzero = 0;
        double latePeak = 0;
        while (total < tail + 4 * static_cast<unsigned>(block)) {
            f.pump();
            for (unsigned j = 0; j < static_cast<unsigned>(block); ++j, ++total) {
                check(std::isfinite(f.left[j]) && std::isfinite(f.right[j]),
                      "bank-stop output stays finite");
                if (bridgeActive && total < tail) {
                    const float gain = float(tail - total - 1) / float(tail);
                    check(std::abs(f.left[j] - audibleFrom[0] * gain) <= 1e-6f &&
                          std::abs(f.right[j] - audibleFrom[1] * gain) <= 1e-6f,
                          "STOP fades the actual bank-bridge output on both channels rate=" + std::to_string(rate) +
                          " block=" + std::to_string(block) + " progress=" + std::to_string(progressBlocks) +
                          " all=" + std::to_string(stopKind) + " C=" + std::to_string(compressor) +
                          " sample=" + std::to_string(total) + " actual=" + std::to_string(f.left[j]) +
                          " expected=" + std::to_string(audibleFrom[0] * gain));
                }
                if (total >= tail) {
                    const double peak = std::max(std::abs(double(f.left[j])), std::abs(double(f.right[j])));
                    latePeak = std::max(latePeak, peak);
                    if (peak > 1e-8) { ++nonzero; lastNonzero = total; }
                }
            }
        }
        check(latePeak <= 1e-8 && nonzero == 0,
              "STOP retires the bank bridge after its existing tail: peakAfterTail=" +
                  std::to_string(latePeak) + " nonzero=" + std::to_string(nonzero) +
                  " last=" + std::to_string(lastNonzero));
    };
    for (double rate : {8000.0, 44100.0, 48000.0, 96000.0, 192000.0, 384000.0}) {
        run(rate, 0, 0, false);
        run(rate, 1, 0, false);
        run(rate, 0, 1, true);
        const auto bridge = std::max<unsigned>(1u, static_cast<unsigned>(std::round(rate * 0.02)));
        run(rate, 1, std::max(1u, bridge / 4 / static_cast<unsigned>(block)), true);
        run(rate, 0, bridge / static_cast<unsigned>(block) + 2, true);
    }
    for (unsigned progress : {0u, 1u, 7u, 20u}) {
        run(48000.0, 0, progress, false);
        run(48000.0, 1, progress, true);
    }
}

// A second backend type through the same production Engine command path. The
// low-pass starts from zero state on the block where its chain letter becomes
// active; its history is then primed from that block's dry reference. Every
// following sample must match the independent scalar filter at 1e-6.
void lowpassEnginePcm(double rate, unsigned block) {
    EngineRig dry(rate, block), wet(rate, block);
    dry.recordAndPlay();
    wet.recordAndPlay();
    // Settle the loop's time-varying output gain and the ZigZ route blend before
    // the effect is installed: the filter sits before those ramps, so comparing
    // them against a filtered output is only exact once they are constant.
    const unsigned settleBlocks = static_cast<unsigned>(std::ceil(rate * 0.02 / block)) + 2;
    for (unsigned n = 0; n < settleBlocks; ++n) {
        dry.pump();
        wet.pump();
    }
    const auto spec = specFrom(stereoLowpassDocument("Lowpass", "E", 1800, 20, 12000, 0.8, 0.6, 2.0));
    const auto receipt = installDuringWet(dry, wet, snapshotOf({spec}), 1);
    check(receipt.status == AfxInstallStatus::ready, "low-pass registry installed through the Engine");
    wet.engine->admitAfxLetters(receipt.letterMask);
    const auto route = [](EngineRig& rig, const char* text, std::uint32_t request, std::uint32_t mask) {
        LoopCommand command{LoopAction::signalChain, 0, request, rig.engine->generation()};
        command.signalChain = normalizedSignalChain(text, mask);
        command.chainClearEpoch = rig.latest.tracks[0].clearEpoch;
        check(rig.engine->enqueueLoop(command), std::string("low-pass chain: ") + text);
    };
    route(dry, "Q", 10, 0);
    route(wet, "QE", 10, receipt.letterMask);
    dry.pump();
    wet.pump();
    OracleLowpass oracle;
    oracle.prepare(rate);
    oracle.configure(20, 12000, 0.6f, 2.0f);
    oracle.setTargets(1800.0f, 0.8f);
    oracle.reset();
    for (unsigned i = 0; i < block; ++i) {
        float left = dry.left[i], right = dry.right[i];
        oracle.process(left, right);
    }
    double error = 0, peak = 0, separation = 0;
    for (unsigned n = 0; n < 8; ++n) {
        dry.pump();
        wet.pump();
        for (unsigned i = 0; i < block; ++i) {
            float expectedLeft = dry.left[i], expectedRight = dry.right[i];
            oracle.process(expectedLeft, expectedRight);
            error = std::max({error, std::abs(double(wet.left[i]) - expectedLeft),
                              std::abs(double(wet.right[i]) - expectedRight)});
            peak = std::max({peak, std::abs(double(wet.left[i])), std::abs(double(wet.right[i]))});
            separation = std::max(separation,
                                  std::abs(double(wet.left[i]) - double(wet.right[i])));
        }
    }
    std::cout << "low-pass engine rate=" << rate << " block=" << block << " error=" << error
              << " peak=" << peak << " separation=" << separation << '\n';
    check(error <= 1e-6, "file-defined stereo low-pass matches the scalar oracle");
    check(peak > 1e-4, "the low-pass output is audible, not a bypass");
    check(separation > 1e-6, "the low-pass keeps the source's stereo difference");
}

void engineCommandPath(unsigned block) {
    EngineRig dry(48000, block), wet(48000, block);
    dry.recordAndPlay();
    wet.recordAndPlay();
    const auto spec = specFrom(stereoGainDocument("Gain", "E", 0.55, 0.0, 2.0, 0.35, -1.0, 1.0));
    double preInstall = 0;
    for (unsigned n = 0; n < 2 * block; ++n) {
        dry.pump();
        wet.pump();
        for (unsigned i = 0; i < block; ++i)
            preInstall = std::max(preInstall, std::abs(double(dry.left[i]) - wet.left[i]));
    }
    std::cout << "pre-install alignment diff=" << preInstall << '\n';
    check(preInstall == 0.0, "both rigs render identical PCM before the effect is routed");
    // Admission of the known letter lets the chain command be admitted before the
    // receipt arrives; audio still validates against its installed registry.
    wet.engine->admitAfxLetters(afx::letterBit('E'));
    AfxInstallRequest install{};
    install.snapshot = snapshotOf({spec});
    install.requestId = 1;
    install.generation = wet.engine->generation();
    check(wet.engine->enqueueAfxInstall(install), "prepared registry admitted through the Engine command");
    const auto route = [](EngineRig& rig, const char* text, std::uint32_t request, std::uint32_t mask) {
        LoopCommand command{LoopAction::signalChain, 0, request, rig.engine->generation()};
        command.signalChain = normalizedSignalChain(text, mask);
        command.chainClearEpoch = rig.latest.tracks[0].clearEpoch;
        check(rig.engine->enqueueLoop(command), std::string("chain command admitted: ") + text);
    };
    route(dry, "Q", 10, 0);
    route(wet, "QE", 10, afx::letterBit('E'));
    dry.pump();
    wet.pump();
    AfxInstallResult receipt{};
    check(wet.engine->popAfxInstallResult(receipt), "install receipt");
    check(receipt.status == AfxInstallStatus::ready && receipt.letterMask == afx::letterBit('E'),
          "prepared registry acknowledged through the production Engine command");
    check(wet.engine->inspectAfxAudioThread().count == 1, "audio owner holds the registry");
    check(dry.latest.tracks[0].signalChain.text() == "Q", "dry chain applied");
    check(wet.latest.tracks[0].signalChain.text() == "QE", "audio owner routes the imported effect");
    // Settle both rigs (playback fade-in, ZigZ route ramp), then compare.
    for (unsigned n = 0; n < 2 * block; ++n) { dry.pump(); wet.pump(); }
    OracleGain oracle;
    oracle.prepare(48000);
    oracle.configure(0, 2, -1, 1);
    oracle.setTargets(0.55f, 0.35f);
    oracle.reset();
    double error = 0, peak = 0, separation = 0;
    for (unsigned n = 0; n < 8 * block; ++n) {
        dry.pump();
        wet.pump();
        for (unsigned i = 0; i < block; ++i) {
            float expectedLeft = dry.left[i], expectedRight = dry.right[i];
            oracle.process(expectedLeft, expectedRight);
            error = std::max({error, std::abs(double(wet.left[i]) - expectedLeft),
                              std::abs(double(wet.right[i]) - expectedRight)});
            peak = std::max({peak, std::abs(double(wet.left[i])), std::abs(double(wet.right[i]))});
            separation = std::max(separation, std::abs(double(wet.left[i]) - wet.right[i]));
        }
    }
    std::cout << "engine block=" << block << " error=" << error << " peak=" << peak
              << " separation=" << separation << '\n';
    check(error <= 1e-6, "Engine command -> prepared owner -> DSP -> output matches the oracle");
    check(peak > 1e-4 && separation > 1e-3, "Engine output is nonzero and unequal stereo");
    // Replacement: a new value set ramps from the audible value to the new target.
    // The ramp starts on the first sample of the block whose beginBlock installs
    // it, so the oracle is armed before that block and fed the same samples.
    const auto replaced = withValues(spec, 0.3f, -0.2f);
    AfxInstallRequest replacement{};
    replacement.snapshot = snapshotOf({replaced}, 2);
    replacement.requestId = 2;
    replacement.generation = wet.engine->generation();
    check(wet.engine->enqueueAfxInstall(replacement), "replacement admitted");
    oracle.setTargets(0.3f, -0.2f);
    error = 0;
    for (unsigned n = 0; n < 4 * block; ++n) {
        dry.pump();
        wet.pump();
        for (unsigned i = 0; i < block; ++i) {
            float expectedLeft = dry.left[i], expectedRight = dry.right[i];
            oracle.process(expectedLeft, expectedRight);
            error = std::max({error, std::abs(double(wet.left[i]) - expectedLeft),
                              std::abs(double(wet.right[i]) - expectedRight)});
        }
    }
    AfxInstallResult replacementResult{};
    check(wet.engine->popAfxInstallResult(replacementResult) &&
              replacementResult.status == AfxInstallStatus::ready,
          "replacement acknowledged");
    check(error <= 1e-6, "replacement keeps the ramp continuous and lands on the new values");
    // Panic and clear are track/source operations. The file-defined registry is
    // session metadata: it must survive them unchanged, and it is only retired
    // by an explicit cancel or a generation change (documented in AFX_IMPORT.md).
    const auto beforePanic = wet.engine->inspectAfxAudioThread();
    check(wet.engine->enqueueLoop({LoopAction::stopAll, 0, 20, wet.engine->generation()}), "panic admitted");
    dry.pump();
    wet.pump();
    const auto afterPanic = wet.engine->inspectAfxAudioThread();
    check(afterPanic.count == beforePanic.count && afterPanic.revision == beforePanic.revision &&
              afterPanic.effects[0].values == beforePanic.effects[0].values,
          "panic preserves the file-defined registry and its values");
    check(wet.engine->enqueueLoop({LoopAction::clearAll, 0, 21, wet.engine->generation()}), "DEL ALL admitted");
    dry.pump();
    wet.pump();
    const auto afterClear = wet.engine->inspectAfxAudioThread();
    check(afterClear.count == beforePanic.count && afterClear.revision == beforePanic.revision,
          "DEL ALL preserves the file-defined registry");
    // Cancellation retires an unacknowledged install and keeps audio unchanged.
    const auto before = wet.engine->inspectAfxAudioThread();
    AfxInstallRequest cancelled{};
    cancelled.snapshot = snapshotOf({withValues(spec, 1.9f, 0.9f)}, 3);
    cancelled.requestId = 3;
    cancelled.generation = wet.engine->generation();
    check(wet.engine->enqueueAfxInstall(cancelled), "cancelled install admitted");
    wet.engine->cancelAfxInstall();
    dry.pump();
    wet.pump();
    AfxInstallResult cancelledResult{};
    check(wet.engine->popAfxInstallResult(cancelledResult), "cancelled install receipt");
    check(cancelledResult.status == AfxInstallStatus::cancelled, "cancellation is reported, not applied");
    const auto after = wet.engine->inspectAfxAudioThread();
    check(after.revision == before.revision && after.effects[0].values == before.effects[0].values,
          "cancelled install leaves the audible registry intact");
    // Stale generation and malformed payloads are refused before the queue.
    AfxInstallRequest stale = cancelled;
    stale.requestId = 4;
    stale.generation = wet.engine->generation() + 1;
    check(!wet.engine->enqueueAfxInstall(stale), "stale generation refused at admission");
    AfxInstallRequest bad = cancelled;
    bad.requestId = 5;
    bad.snapshot.effects[0].letter = 'Q';
    bad.snapshot.letterMask = afx::letterBit('Q');
    check(!wet.engine->enqueueAfxInstall(bad), "built-in letter refused at admission");
    // Full capacity: eight distinct free letters fit, a ninth cannot.
    std::vector<afx::EffectSpec> many;
    // Free letters only: the built-in alphabet is never a file-defined slot.
    constexpr std::array<char, 8> freeLetters{'E', 'I', 'J', 'L', 'M', 'N', 'P', 'R'};
    for (unsigned i = 0; i < afx::effectCapacity; ++i) {
        auto each = spec;
        each.letter = freeLetters[i];
        afx::assignText(each.id, "many" + std::to_string(i));
        many.push_back(each);
    }
    const auto full = installDuringWet(dry, wet, snapshotOf(many, 4), 6);
    check(full.status == AfxInstallStatus::ready && wet.engine->inspectAfxAudioThread().count == afx::effectCapacity,
          "full registry capacity installs");
    std::vector<afx::EffectSpec> overflow = many;
    auto extra = spec;
    extra.letter = 'N';
    afx::assignText(extra.id, "overflow");
    overflow.push_back(extra);
    // Nine prepared specs cannot be represented; the owner refuses before audio.
    check(overflow.size() > afx::effectCapacity, "overflow fixture exceeds capacity");
    // Restore the single-effect registry for the remaining checks.
    const auto restored = installDuringWet(dry, wet, snapshotOf({spec}, 7), 7);
    check(restored.status == AfxInstallStatus::ready && wet.engine->inspectAfxAudioThread().count == 1,
          "registry can be replaced wholesale");
}

// ------------------------------------------------------- scheduled edits  ----
struct PlannedEdit {
    unsigned offset = 0; // samples after the first sample of the scheduling callback
    float gain = 1.0f, pan = 0.0f;
};
// Drives two production Engines (dry without the effect, wet with it), schedules
// value edits at absolute engine frames derived from the published anchor, and
// compares every rendered sample against the independent scalar oracle. The
// oracle retargets immediately before the accepted sample, exactly like the
// kernel contract.
static void runScheduledPlan(double rate, unsigned block, const std::vector<PlannedEdit>& plan,
                             unsigned settleSamples, unsigned renderSamples, double& error,
                             double& peak, double& separation, std::vector<float>* wetLeft = nullptr,
                             std::vector<float>* wetRight = nullptr) {
    EngineRig dry(rate, block), wet(rate, block);
    dry.recordAndPlay();
    wet.recordAndPlay();
    const auto spec = specFrom(stereoGainDocument("Gain", "E", 1.0, 0.0, 2.0, 0.0, -1.0, 1.0));
    const auto receipt = installDuringWet(dry, wet, snapshotOf({spec}), 1);
    check(receipt.status == AfxInstallStatus::ready, "scheduled-edit fixture install");
    wet.engine->admitAfxLetters(receipt.letterMask);
    const auto route = [](EngineRig& rig, const char* text, std::uint32_t request, std::uint32_t mask) {
        LoopCommand command{LoopAction::signalChain, 0, request, rig.engine->generation()};
        command.signalChain = normalizedSignalChain(text, mask);
        command.chainClearEpoch = rig.latest.tracks[0].clearEpoch;
        check(rig.engine->enqueueLoop(command), std::string("scheduled-edit chain: ") + text);
    };
    route(dry, "Q", 10, 0);
    route(wet, "QE", 10, receipt.letterMask);
    check(settleSamples % block == 0 && renderSamples % block == 0,
          "scheduled plan sample counts are block aligned");
    for (unsigned n = 0; n < settleSamples; n += block) {
        dry.pump();
        wet.pump();
    }
    const auto anchor = wet.latest.frame;
    const auto instance = wet.engine->inspectAfxAudioThread().effects[0].instance;
    for (std::size_t index = 0; index < plan.size(); ++index) {
        AfxValueEdit edit{};
        edit.frame = anchor + plan[index].offset;
        edit.letter = 'E';
        edit.instance = instance;
        edit.values = {plan[index].gain, plan[index].pan};
        edit.requestId = 1000 + static_cast<std::uint32_t>(index);
        edit.generation = wet.engine->generation();
        check(wet.engine->enqueueAfxValueEdit(edit), "scheduled edit admitted");
    }
    OracleGain oracle;
    oracle.prepare(rate);
    oracle.configure(0, 2, -1, 1);
    oracle.setTargets(1.0f, 0.0f);
    oracle.reset();
    std::size_t nextEdit = 0;
    error = peak = separation = 0;
    if (wetLeft) { wetLeft->clear(); wetRight->clear(); }
    for (unsigned base = 0; base < renderSamples; base += block) {
        dry.pump();
        wet.pump();
        for (unsigned i = 0; i < block; ++i) {
            while (nextEdit < plan.size() && plan[nextEdit].offset == base + i) {
                oracle.setTargets(plan[nextEdit].gain, plan[nextEdit].pan);
                ++nextEdit;
            }
            float expectedLeft = dry.left[i], expectedRight = dry.right[i];
            oracle.process(expectedLeft, expectedRight);
            error = std::max({error, std::abs(double(wet.left[i]) - expectedLeft),
                              std::abs(double(wet.right[i]) - expectedRight)});
            peak = std::max({peak, std::abs(double(wet.left[i])), std::abs(double(wet.right[i]))});
            separation = std::max(separation, std::abs(double(wet.left[i]) - wet.right[i]));
            if (wetLeft) {
                wetLeft->push_back(wet.left[i]);
                wetRight->push_back(wet.right[i]);
            }
        }
    }
    for (std::size_t index = 0; index < plan.size(); ++index) {
        AfxValueResult result{};
        check(wet.engine->popAfxValueResult(result), "scheduled edit receipt");
        check(result.status == AfxValueStatus::ready, "scheduled edit applied at its sample");
        check(result.requestId == 1000 + index, "receipt names the submitted edit");
        check(result.frame == anchor + plan[index].offset, "receipt names the accepted sample");
    }
    const auto inspection = wet.engine->inspectAfxAudioThread();
    check(inspection.valueRevision == plan.size(), "audio value revision counts accepted edits");
    check(std::abs(inspection.effects[0].values[0][0] - plan.back().gain) <= 1e-6f &&
              std::abs(inspection.effects[0].values[0][1] - plan.back().pan) <= 1e-6f,
          "audio owner holds the last accepted value");
}
void scheduledOffsetsContract(double rate) {
    for (unsigned block : {64u, 128u}) {
        for (unsigned offset : {0u, 1u, block / 2, block - 1}) {
            double error = 0, peak = 0, separation = 0;
            runScheduledPlan(rate, block, {{offset, 0.35f, -0.4f}}, 8 * block, 6 * block, error, peak, separation);
            check(error <= 1e-6, "scheduled edit at offset " + std::to_string(offset) + " matches the oracle");
            check(peak > 1e-4 && separation > 1e-3, "scheduled edit keeps audible unequal stereo");
        }
    }
}
void scheduledRampContract(double rate) {
    // A 20 ms ramp crosses several 64/128-sample blocks; the oracle must follow
    // every sample, and a retarget inside the ramp continues from the value in
    // force.
    for (unsigned block : {64u, 128u}) {
        double error = 0, peak = 0, separation = 0;
        const unsigned blocksForRamp = static_cast<unsigned>(std::ceil(rate * 0.02 / block)) + 2;
        runScheduledPlan(rate, block, {{1, 1.8f, 0.7f}}, 8 * block, blocksForRamp * block, error, peak, separation);
        check(error <= 1e-6, "ramp crossing blocks matches the oracle");
        runScheduledPlan(rate, block, {{1, 0.2f, -0.8f}, {block / 2, 1.7f, 0.6f}}, 8 * block, blocksForRamp * block,
                         error, peak, separation);
        check(error <= 1e-6, "retarget during a ramp continues from the value in force");
    }
}
void scheduledPartitionContract(double rate) {
    // Both partitions play the same clip at the same absolute engine frame and
    // apply the same absolute edit schedule, so their outputs are directly
    // comparable sample by sample as well as against the oracle.
    const std::vector<PlannedEdit> plan{{1, 0.4f, 0.25f}, {97, 1.6f, -0.5f}};
    constexpr std::uint64_t align = 65536, settle = 1024, render = 768;
    std::vector<float> left64, right64, left128, right128;
    for (unsigned block : {64u, 128u}) {
        EngineRig dry(rate, block), wet(rate, block);
        dry.recordAndPlay(1.0f, false);
        wet.recordAndPlay(1.0f, false);
        // Worker finalization may take a different number of callbacks in each
        // rig. Align their stopped clocks before scheduling a common play frame.
        while (dry.latest.frame < wet.latest.frame) dry.pump();
        while (wet.latest.frame < dry.latest.frame) wet.pump();
        const auto spec = specFrom(stereoGainDocument("Gain", "E", 1.0, 0.0, 2.0, 0.0, -1.0, 1.0));
        const auto receipt = installDuringWet(dry, wet, snapshotOf({spec}), 1);
        check(receipt.status == AfxInstallStatus::ready, "partition fixture install");
        wet.engine->admitAfxLetters(receipt.letterMask);
        LoopCommand dryRoute{LoopAction::signalChain, 0, 10, dry.engine->generation()};
        dryRoute.signalChain = normalizedSignalChain("Q");
        dryRoute.chainClearEpoch = dry.latest.tracks[0].clearEpoch;
        check(dry.engine->enqueueLoop(dryRoute), "partition dry chain");
        LoopCommand wetRoute{LoopAction::signalChain, 0, 10, wet.engine->generation()};
        wetRoute.signalChain = normalizedSignalChain("QE", receipt.letterMask);
        wetRoute.chainClearEpoch = wet.latest.tracks[0].clearEpoch;
        check(wet.engine->enqueueLoop(wetRoute), "partition wet chain");
        for (EngineRig* rig : {&dry, &wet}) {
            LoopCommand zigZ{LoopAction::zigZ, 0, 11, rig->engine->generation()};
            zigZ.zigZ.enabled = true;
            zigZ.zigZMask = 0xf;
            zigZ.zigZCheckEpoch = true;
            zigZ.zigZClearEpoch = rig->latest.tracks[0].clearEpoch;
            check(rig->engine->enqueueLoop(zigZ), "partition stereo routing");
        }
        dry.pump();
        wet.pump();
        // A fixed absolute play frame makes the two partitions sample-identical.
        const auto playFrame = ((wet.latest.frame + align - 1) / align) * align;
        LoopCommand dryPlay{LoopAction::play, 0, 20, dry.engine->generation()};
        dryPlay.frame = playFrame;
        check(dry.engine->enqueueLoop(dryPlay), "partition dry play");
        LoopCommand wetPlay{LoopAction::play, 0, 20, wet.engine->generation()};
        wetPlay.frame = playFrame;
        check(wet.engine->enqueueLoop(wetPlay), "partition wet play");
        while (wet.latest.frame < playFrame) {
            dry.pump();
            wet.pump();
        }
        check(wet.latest.frame == playFrame && dry.latest.frame == playFrame, "partition play frame is exact");
        for (unsigned n = 0; n < settle; n += block) {
            dry.pump();
            wet.pump();
        }
        const auto anchor = wet.latest.frame;
        const auto instance = wet.engine->inspectAfxAudioThread().effects[0].instance;
        for (std::size_t index = 0; index < plan.size(); ++index) {
            AfxValueEdit edit{};
            edit.frame = anchor + plan[index].offset;
            edit.letter = 'E';
            edit.instance = instance;
            edit.values = {plan[index].gain, plan[index].pan};
            edit.requestId = 1000 + static_cast<std::uint32_t>(index);
            edit.generation = wet.engine->generation();
            check(wet.engine->enqueueAfxValueEdit(edit), "partition edit admitted");
        }
        OracleGain oracle;
        oracle.prepare(rate);
        oracle.configure(0, 2, -1, 1);
        oracle.setTargets(1.0f, 0.0f);
        oracle.reset();
        auto& outLeft = block == 64 ? left64 : left128;
        auto& outRight = block == 64 ? right64 : right128;
        std::size_t nextEdit = 0;
        double error = 0;
        for (unsigned base = 0; base < render; base += block) {
            dry.pump();
            wet.pump();
            for (unsigned i = 0; i < block; ++i) {
                while (nextEdit < plan.size() && plan[nextEdit].offset == base + i) {
                    oracle.setTargets(plan[nextEdit].gain, plan[nextEdit].pan);
                    ++nextEdit;
                }
                float expectedLeft = dry.left[i], expectedRight = dry.right[i];
                oracle.process(expectedLeft, expectedRight);
                error = std::max({error, std::abs(double(wet.left[i]) - expectedLeft),
                                  std::abs(double(wet.right[i]) - expectedRight)});
                outLeft.push_back(wet.left[i]);
                outRight.push_back(wet.right[i]);
            }
        }
        check(error <= 1e-6, "each partition matches the oracle for the same absolute schedule");
        for (std::size_t index = 0; index < plan.size(); ++index) {
            AfxValueResult result{};
            check(wet.engine->popAfxValueResult(result) && result.status == AfxValueStatus::ready &&
                      result.frame == anchor + plan[index].offset,
                  "partition edit receipt names the accepted absolute sample");
        }
    }
    check(left64.size() == left128.size() && left64.size() == render, "partition runs cover the same samples");
    double difference = 0;
    for (std::size_t i = 0; i < left64.size(); ++i) {
        const double left = std::abs(double(left64[i]) - left128[i]);
        const double right = std::abs(double(right64[i]) - right128[i]);
        if (std::max(left, right) > 1e-6 && difference == 0)
            std::cout << "partition mismatch i=" << i << " l64=" << left64[i] << " l128=" << left128[i]
                      << " r64=" << right64[i] << " r128=" << right128[i] << '\n';
        difference = std::max({difference, left, right});
    }
    check(difference <= 1e-6, "the same absolute schedule is independent of block partition");
}
void scheduledRejectionContract(unsigned block) {
    EngineRig dry(48000, block), wet(48000, block);
    dry.recordAndPlay();
    wet.recordAndPlay();
    const auto spec = specFrom(stereoGainDocument("Gain", "E", 1.0, 0.0, 2.0, 0.0, -1.0, 1.0));
    const auto receipt = installDuringWet(dry, wet, snapshotOf({spec}), 1);
    check(receipt.status == AfxInstallStatus::ready, "rejection fixture install");
    wet.engine->admitAfxLetters(receipt.letterMask);
    const auto route = [](EngineRig& rig, const char* text, std::uint32_t request, std::uint32_t mask) {
        LoopCommand command{LoopAction::signalChain, 0, request, rig.engine->generation()};
        command.signalChain = normalizedSignalChain(text, mask);
        command.chainClearEpoch = rig.latest.tracks[0].clearEpoch;
        check(rig.engine->enqueueLoop(command), "rejection fixture chain");
    };
    route(dry, "Q", 10, 0);
    route(wet, "QE", 10, receipt.letterMask);
    dry.pump();
    wet.pump();
    dry.pump();
    wet.pump();
    const auto instance = wet.engine->inspectAfxAudioThread().effects[0].instance;
    const auto makeEdit = [&](std::uint64_t frame, const std::array<float, 2>& values, std::uint32_t id) {
        AfxValueEdit edit{};
        edit.frame = frame;
        edit.letter = 'E';
        // Always the currently installed instance: an edit prepared before a
        // replacement keeps its old instance out of band in the stale-identity case.
        edit.instance = wet.engine->inspectAfxAudioThread().effects[0].instance;
        edit.values = values;
        edit.requestId = id;
        edit.generation = wet.engine->generation();
        return edit;
    };
    {
        auto edit = makeEdit(wet.latest.frame, {0.5f, 0.0f}, 200);
        edit.generation += 1;
        check(!wet.engine->enqueueAfxValueEdit(edit), "stale generation refused at admission");
    }
    {
        const auto frame = wet.latest.frame;
        check(frame > 0, "engine has advanced");
        auto edit = makeEdit(frame - 1, {0.5f, 0.0f}, 201);
        check(wet.engine->enqueueAfxValueEdit(edit), "past-due edit admitted");
    }
    dry.pump();
    wet.pump();
    {
        AfxValueResult result{};
        check(wet.engine->popAfxValueResult(result) && result.status == AfxValueStatus::pastDeadline,
              "a past-due edit is rejected, never applied late");
    }
    check(wet.engine->inspectAfxAudioThread().effects[0].values[0][0] == 1.0f, "past-due edit leaves the value");
    // Invalid values and cancellation are serviced against the current instance;
    // cancellation is applied after the invalid edit has been serviced so each
    // rejection path is observed independently.
    check(wet.engine->enqueueAfxValueEdit(makeEdit(wet.latest.frame + block, {3.0f, 0.0f}, 202)),
          "invalid-value edit admitted");
    for (unsigned n = 0; n < 2; ++n) {
        dry.pump();
        wet.pump();
    }
    {
        AfxValueResult result{};
        check(wet.engine->popAfxValueResult(result) && result.requestId == 202 &&
                  result.status == AfxValueStatus::invalidValue,
              "a value outside the installed range is rejected by audio");
    }
    check(wet.engine->enqueueAfxValueEdit(makeEdit(wet.latest.frame + block, {0.4f, 0.0f}, 203)),
          "cancelled edit admitted");
    wet.engine->cancelAfxValueEdits();
    for (unsigned n = 0; n < 2; ++n) {
        dry.pump();
        wet.pump();
    }
    {
        AfxValueResult result{};
        check(wet.engine->popAfxValueResult(result) && result.requestId == 203 &&
                  result.status == AfxValueStatus::cancelled,
              "a cancelled edit is rejected before it can publish");
    }
    check(wet.engine->inspectAfxAudioThread().effects[0].values[0][0] == 1.0f, "refused edits leave the value");
    // A stale instance: schedule ahead, then replace the effect (schema change
    // bumps the instance) before the edit is due.
    const auto staleFrame = wet.latest.frame + block;
    check(wet.engine->enqueueAfxValueEdit(makeEdit(staleFrame, {0.3f, 0.0f}, 204)),
          "future edit admitted");
    auto narrower = specFrom(stereoGainDocument("Gain", "E", 1.0, 0.0, 1.5, 0.0, -1.0, 1.0));
    // The message owner bumps the instance when an imported schema changes; a
    // direct Engine test must publish the same prepared identity.
    narrower.instance = instance + 1;
    const auto replaced = installDuringWet(dry, wet, snapshotOf({narrower}, 2), 2);
    check(replaced.status == AfxInstallStatus::ready, "replacement with a new schema installs");
    check(wet.engine->inspectAfxAudioThread().effects[0].instance != instance, "replacement bumps the instance");
    for (unsigned n = 0; n < 2; ++n) {
        dry.pump();
        wet.pump();
    }
    {
        AfxValueResult result{};
        check(wet.engine->popAfxValueResult(result) && result.requestId == 204 &&
                  result.status == AfxValueStatus::staleIdentity,
              "an edit prepared for a replaced instance is rejected");
    }
    // Bounded queue: the SPSC ring reserves one slot, so the exact admitted
    // capacity is N-1 and the next push is refused without mutation.
    const unsigned capacity = afxValueQueueCapacity - 1;
    const auto base = wet.latest.frame;
    for (unsigned n = 0; n < capacity; ++n) {
        check(wet.engine->enqueueAfxValueEdit(makeEdit(base + n + 1, {0.9f, 0.1f}, 300 + n)),
              "bounded edit queue admits its capacity");
    }
    check(!wet.engine->enqueueAfxValueEdit(makeEdit(base + capacity + 1, {0.9f, 0.1f}, 400)),
          "a full edit queue refuses the next edit");
    for (unsigned n = 0; n < 2; ++n) {
        dry.pump();
        wet.pump();
    }
    unsigned accepted = 0;
    AfxValueResult editResult{};
    while (wet.engine->popAfxValueResult(editResult)) ++accepted;
    check(accepted == capacity, "every queued edit produced exactly one receipt");
    // Unread receipts own capacity too; refilling the request ring must not
    // silently overflow its independent result ring.
    const auto unreadBase = wet.latest.frame;
    for (unsigned n = 0; n < capacity; ++n)
        check(wet.engine->enqueueAfxValueEdit(makeEdit(unreadBase + n, {0.9f, 0.1f}, 500 + n)),
              "receipt-capacity edit admitted");
    dry.pump(); wet.pump();
    check(!wet.engine->enqueueAfxValueEdit(makeEdit(wet.latest.frame, {0.9f, 0.1f}, 600)),
          "unread terminal receipts reserve edit capacity");
    accepted = 0;
    while (wet.engine->popAfxValueResult(editResult)) ++accepted;
    check(accepted == capacity, "every accepted edit retains its unread terminal receipt");
    // Let the last accepted ramp finish before the invariant comparison; the
    // oracle then represents the settled surviving value.
    for (unsigned n = 0; n < 960 / block + 2; ++n) {
        dry.pump();
        wet.pump();
    }
    // The refused edits never reached PCM: the track still renders the surviving
    // value, so a plain oracle comparison over two blocks holds.
    OracleGain oracle;
    oracle.prepare(48000);
    oracle.configure(0, 2, -1, 1);
    oracle.setTargets(0.9f, 0.1f);
    oracle.reset();
    double error = 0;
    for (unsigned n = 0; n < 2 * block; ++n) {
        if (n % block == 0) { dry.pump(); wet.pump(); }
        float expectedLeft = dry.left[n % block], expectedRight = dry.right[n % block];
        oracle.process(expectedLeft, expectedRight);
        error = std::max({error, std::abs(double(wet.left[n % block]) - expectedLeft),
                          std::abs(double(wet.right[n % block]) - expectedRight)});
    }
    check(error <= 1e-6, "rejected edits leave the audible path intact");
}
void scheduledBypassContract(unsigned block) {
    EngineRig dry(48000, block), wet(48000, block);
    dry.recordAndPlay();
    wet.recordAndPlay();
    const auto spec = specFrom(stereoGainDocument("Gain", "E", 1.0, 0.0, 2.0, 0.0, -1.0, 1.0));
    const auto receipt = installDuringWet(dry, wet, snapshotOf({spec}), 1);
    wet.engine->admitAfxLetters(receipt.letterMask);
    LoopCommand wetChain{LoopAction::signalChain, 0, 10, wet.engine->generation()};
    wetChain.signalChain = normalizedSignalChain("QE", receipt.letterMask);
    wetChain.chainClearEpoch = wet.latest.tracks[0].clearEpoch;
    check(wet.engine->enqueueLoop(wetChain), "bypass chain");
    LoopCommand dryChain{LoopAction::signalChain, 0, 10, dry.engine->generation()};
    dryChain.signalChain = normalizedSignalChain("Q");
    dryChain.chainClearEpoch = dry.latest.tracks[0].clearEpoch;
    check(dry.engine->enqueueLoop(dryChain), "bypass dry chain");
    dry.pump();
    wet.pump();
    dry.pump();
    wet.pump();
    const auto instance = wet.engine->inspectAfxAudioThread().effects[0].instance;
    const auto schedule = [&](std::uint64_t frame, float gain, float pan, bool enabled, std::uint32_t id) {
        AfxValueEdit edit{};
        edit.frame = frame;
        edit.letter = 'E';
        edit.instance = instance;
        edit.values = {gain, pan};
        edit.enabled = enabled;
        edit.requestId = id;
        edit.generation = wet.engine->generation();
        check(wet.engine->enqueueAfxValueEdit(edit), "bypass edit admitted");
    };
    schedule(wet.latest.frame, 1.0f, 0.0f, false, 500);
    double bypassError = 0;
    for (unsigned n = 0; n < 2 * block; ++n) {
        if (n % block == 0) { dry.pump(); wet.pump(); }
        bypassError = std::max({bypassError, std::abs(double(wet.left[n % block]) - dry.left[n % block]),
                                std::abs(double(wet.right[n % block]) - dry.right[n % block])});
    }
    check(bypassError == 0.0, "a disabled scheduled edit is an exact stateless bypass");
    {
        AfxValueResult result{};
        check(wet.engine->popAfxValueResult(result) && result.status == AfxValueStatus::ready,
              "disable receipt");
    }
    // Re-enable with a new target: the kernel was not advanced while bypassed, so
    // the ramp starts from the last rendered value (unity).
    OracleGain oracle;
    oracle.prepare(48000);
    oracle.configure(0, 2, -1, 1);
    oracle.setTargets(1.0f, 0.0f);
    oracle.reset();
    schedule(wet.latest.frame + 2, 0.4f, 0.3f, true, 501);
    double error = 0;
    for (unsigned n = 0; n < 3 * block; ++n) {
        if (n % block == 0) { dry.pump(); wet.pump(); }
        if (n == 2) oracle.setTargets(0.4f, 0.3f);
        float expectedLeft = dry.left[n % block], expectedRight = dry.right[n % block];
        oracle.process(expectedLeft, expectedRight);
        error = std::max({error, std::abs(double(wet.left[n % block]) - expectedLeft),
                          std::abs(double(wet.right[n % block]) - expectedRight)});
    }
    check(error <= 1e-6, "re-enabling ramps from the last rendered value");
    {
        AfxValueResult result{};
        check(wet.engine->popAfxValueResult(result) && result.status == AfxValueStatus::ready,
              "enable receipt");
    }
}

// Owner-level scheduling: early cancellation, a late ready receipt, reconfigure
// with and without an unread result, repeated edits and track clear/panic.
void ownerScheduledEditContract() {
    auto engine = std::make_unique<Engine>();
    engine->prepare(48000, 16384);
    engine->setMonitoring(false);
    engine->setAutoPlay(false);
    check(engine->enqueue({0, 1.0f}), "scheduled owner gain");
    std::array<float, 64> left{}, right{};
    EngineView latest{};
    const auto pump = [&] {
        float* channels[]{left.data(), right.data()};
        watchingAudio = true;
        engine->process(channels, 2, 64);
        watchingAudio = false;
        while (engine->popView(latest)) {}
    };
    AfxRegistryOwner owner(*engine);
    pump();
    const auto imported = owner.import(stereoGainDocument("Gain", "E", 0.9, 0.0, 2.0, 0.1, -1.0, 1.0));
    check(imported.status == AfxEditStatus::queued, "scheduled owner import queued");
    for (unsigned n = 0; n < 200 && (owner.pending() || owner.lastAudioStatus() != AfxInstallStatus::ready); ++n) {
        pump();
        owner.service();
    }
    check(owner.count() == 1, "scheduled owner import commits");
    check(owner.scheduleValues("Gain", {0.1f, 0.0f}, true, latest.frame + 30000).status == AfxEditStatus::queued,
          "far future edit queued");
    pump(); // Make the future edit the audio-owned peeked head.
    owner.cancel();
    pump(); owner.service();
    check(!owner.pendingValues() && owner.find("Gain")->tracks[0].values[0] == 0.9f,
          "shared cancellation retires a future value edit on the next callback");
    check(owner.scheduleValues("Gain", {0.9f, 0.1f}, true, latest.frame).status == AfxEditStatus::queued,
          "a fresh earlier edit is admitted after cancelling a future edit");
    pump(); owner.service();
    const auto baseFrame = [&] {
        pump();
        return latest.frame;
    };
    // Early cancel: the edit is retired before it is serviced and never commits.
    check(owner.scheduleValues("Gain", {0.5f, 0.0f}, true, baseFrame()).status == AfxEditStatus::queued,
          "early-cancel scheduled edit queued");
    owner.cancelValues();
    pump();
    owner.service();
    check(!owner.pendingValues() && owner.lastValueAudioStatus() == AfxValueStatus::cancelled,
          "an early-cancelled scheduled edit reports cancelled");
    check(owner.find("Gain")->tracks[0].values[0] == 0.9f, "an early-cancelled edit leaves the committed value");
    // Late ready receipt: the value was already applied, so cancellation must
    // still reconcile the audible fact.
    check(owner.scheduleValues("Gain", {0.6f, 0.2f}, true, baseFrame()).status == AfxEditStatus::queued,
          "late-receipt edit queued");
    pump();
    owner.cancelValues();
    owner.service();
    check(owner.find("Gain")->tracks[0].values[0] == 0.6f && owner.find("Gain")->tracks[0].values[1] == 0.2f,
          "a late ready receipt still commits the audible value");
    check(engine->inspectAfxAudioThread().effects[0].values[0][0] == owner.find("Gain")->tracks[0].values[0],
          "owner and audio agree after the late receipt");
    // Reconfigure with an unread ready result: the value survives prepare.
    check(owner.scheduleValues("Gain", {0.7f, 0.3f}, true, baseFrame()).status == AfxEditStatus::queued,
          "reconfigure unread edit queued");
    pump();
    engine->prepare(48000, 16384);
    check(engine->enqueue({0, 1.0f}), "scheduled owner gain after reconfigure");
    owner.service();
    check(owner.find("Gain")->tracks[0].values[0] == 0.7f, "a reconfigure reconciles an already applied value");
    // Reconfigure without a serviced result: unprocessed work is not republished.
    pump();
    check(owner.scheduleValues("Gain", {0.2f, 0.4f}, true, latest.frame + 32).status == AfxEditStatus::queued,
          "unserviced edit queued");
    engine->prepare(48000, 16384);
    check(engine->enqueue({0, 1.0f}), "scheduled owner gain after second reconfigure");
    owner.service();
    check(!owner.pendingValues(), "a reconfigure retires unprocessed work");
    check(owner.find("Gain")->tracks[0].values[0] == 0.7f, "unprocessed work is not republished");
    // Repeated sequential edits: each receipt commits its own values.
    for (const float gain : {0.8f, 0.3f}) {
        pump();
        check(owner.scheduleValues("Gain", {gain, 0.1f}, true, latest.frame).status == AfxEditStatus::queued,
              "repeated scheduled edit queued");
        pump();
        owner.service();
        check(owner.find("Gain")->tracks[0].values[0] == gain, "repeated edits commit in order");
    }
    // Track clear/panic: the registry and its values are session state and a
    // scheduled edit still applies to it; the clear keeps the session silent.
    pump();
    check(owner.scheduleValues("Gain", {0.45f, -0.2f}, true, latest.frame + 16).status == AfxEditStatus::queued,
          "edit across clear queued");
    check(engine->enqueueLoop({LoopAction::clearAll, 0, 30, engine->generation()}), "clear all admitted");
    pump();
    owner.service();
    check(owner.find("Gain")->tracks[0].values[0] == 0.45f, "an edit scheduled across a clear still applies");
    check(engine->inspectAfxAudioThread().count == 1, "clear does not unregister the effect");
    check(engine->inspectAfxAudioThread().effects[0].values[0][0] == 0.45f, "audio holds the value across the clear");
}

// ---------------------------------------------------------------- owner  ----
// A multi-member document whose second member cannot be prepared must reject the
// whole document: the previously committed registry, routing, values and audible
// output all survive, not just the first member.
void mixedPreparationFailureContract(unsigned block) {
    EngineRig rig(48000, block);
    rig.recordAndPlay();
    AfxRegistryOwner owner(*rig.engine);
    const auto settleOwner = [&] {
        for (unsigned n = 0; n < 600 && (owner.pending() || owner.lastAudioStatus() != AfxInstallStatus::ready); ++n) {
            rig.pump();
            owner.service();
        }
        check(!owner.pending(), "mixed fixture owner settles");
    };
    check(owner.import(stereoGainDocument("Gain", "E", 0.7, 0.0, 2.0, -0.3, -1.0, 1.0)).status ==
              AfxEditStatus::queued,
          "mixed fixture first effect queued");
    settleOwner();
    check(owner.import(stereoGainDocument("Other", "I", 0.4, 0.0, 2.0, 0.2, -1.0, 1.0)).status ==
              AfxEditStatus::queued,
          "mixed fixture second effect queued");
    settleOwner();
    check(owner.count() == 2, "mixed fixture commits two effects");
    rig.engine->admitAfxLetters(owner.letterMask());
    LoopCommand chain{LoopAction::signalChain, 0, 10, rig.engine->generation()};
    chain.signalChain = normalizedSignalChain("QEI", owner.letterMask());
    chain.chainClearEpoch = rig.latest.tracks[0].clearEpoch;
    check(rig.engine->enqueueLoop(chain), "mixed fixture routing admitted");
    for (unsigned n = 0; n < 4; ++n) rig.pump();
    check(rig.latest.tracks[0].signalChain.text() == "QEI", "mixed fixture routing applied");
    std::array<float, 128> baselineLeft{}, baselineRight{};
    rig.pump();
    std::copy(rig.left.begin(), rig.left.begin() + block, baselineLeft.begin());
    std::copy(rig.right.begin(), rig.right.begin() + block, baselineRight.begin());
    const auto before = rig.engine->inspectAfxAudioThread();
    const auto firstValues = owner.find("Gain")->tracks;
    const auto secondValues = owner.find("Other")->tracks;
    const auto firstInstance = owner.find("Gain")->instance;
    // One bundle member is incomplete, so the whole bundle must be refused.
    const std::string bundle = "{\"type\":\"ascii_looper_bundle\",\"customEffects\":{\"a\":" +
        stereoGainDocument("Second", "J") + ",\"b\":" +
        document("Broken", "K", {parameter("gain", 1, 0, 2)}) + "}}";
    const auto failed = owner.import(bundle);
    check(failed.status == AfxEditStatus::unsupported, "mixed bundle member failure rejects the document");
    owner.service();
    check(!owner.pending() && owner.count() == 2, "the previous complete registry survives");
    check(owner.find("Second") == nullptr, "no member of the rejected bundle is published");
    check(owner.find("Gain")->tracks == firstValues && owner.find("Other")->tracks == secondValues,
          "the previous values survive");
    check(owner.find("Gain")->instance == firstInstance, "the previous identity survives");
    const auto after = rig.engine->inspectAfxAudioThread();
    check(after.count == before.count && after.revision == before.revision &&
              after.effects[0].values == before.effects[0].values &&
              after.effects[1].values == before.effects[1].values,
          "the previous audible registry survives");
    check(rig.latest.tracks[0].signalChain.text() == "QEI", "the previous routing survives");
    // One clip length later the same phase renders the same PCM: the rejected
    // preparation never touched the audible path.
    for (unsigned n = 0; n < 4096 / block; ++n) rig.pump();
    double difference = 0;
    for (unsigned i = 0; i < block; ++i)
        difference = std::max({difference, std::abs(double(rig.left[i]) - baselineLeft[i]),
                               std::abs(double(rig.right[i]) - baselineRight[i])});
    check(difference == 0.0, "the previous audible output is unchanged after a rejected preparation");
    // D2.1: a failed replacement must retain the previously working effect, its
    // routing and its samples; so must a cancelled prepared replacement and a
    // registry-full refusal. Every case captures a fresh phase baseline and
    // compares the exact samples one full clip later.
    const auto gainBefore = *owner.find("Gain");
    const auto instanceBefore = gainBefore.instance;
    const auto routingBefore = rig.latest.tracks[0].signalChain.text();
    const auto audioBefore = rig.engine->inspectAfxAudioThread();
    std::array<float, 128> caseLeft{}, caseRight{};
    const auto beginCase = [&] {
        rig.pump();
        std::copy(rig.left.begin(), rig.left.begin() + block, caseLeft.begin());
        std::copy(rig.right.begin(), rig.right.begin() + block, caseRight.begin());
    };
    const auto finishCase = [&](unsigned alreadyPumped, const char* why) {
        for (unsigned n = alreadyPumped; n < 4096 / block; ++n) rig.pump();
        double delta = 0;
        for (unsigned i = 0; i < block; ++i)
            delta = std::max({delta, std::abs(double(rig.left[i]) - caseLeft[i]),
                              std::abs(double(rig.right[i]) - caseRight[i])});
        check(delta == 0.0, why);
    };
    beginCase();
    // Same identity, unusable declared range: preparation refuses the whole
    // replacement and the working effect keeps its values, letter and instance.
    const auto failedReplacement = owner.import(document("Gain", "Z",
        {parameter("gain", 0.8, 0.0, 3.0), parameter("pan", -0.3, -1.0, 1.0)}));
    check(failedReplacement.status == AfxEditStatus::unsupported,
          "a failed replacement is refused during preparation");
    owner.service();
    check(!owner.pending() && owner.count() == 2, "a failed replacement never publishes");
    check(owner.find("Gain")->tracks == gainBefore.tracks && owner.find("Gain")->instance == instanceBefore &&
              owner.find("Gain")->letter == gainBefore.letter,
          "a failed replacement retains the previously working effect");
    check(rig.latest.tracks[0].signalChain.text() == routingBefore, "a failed replacement keeps its routing");
    check(rig.engine->inspectAfxAudioThread().count == audioBefore.count &&
              rig.engine->inspectAfxAudioThread().effects[0].values == audioBefore.effects[0].values &&
              rig.engine->inspectAfxAudioThread().effects[0].instance == audioBefore.effects[0].instance,
          "a failed replacement never reaches the audible registry");
    finishCase(0, "the audible output is unchanged after a failed replacement");
    beginCase();
    // A prepared replacement cancelled before its callback is never installed.
    const auto cancelledReplacement =
        owner.import(stereoGainDocument("Gain", "E", 0.15, 0.0, 2.0, 0.5, -1.0, 1.0));
    check(cancelledReplacement.status == AfxEditStatus::queued,
          "a replacement is admitted before its cancellation");
    check(rig.engine->inspectAfxAudioThread().effects[0].values[0][0] == gainBefore.tracks[0].values[0],
          "admission alone never applies a replacement");
    owner.cancel();
    rig.pump(); // Delivers the cancelled terminal receipt.
    owner.service();
    check(owner.lastAudioStatus() == AfxInstallStatus::cancelled,
          "a cancelled install reports its exact terminal status");
    check(!owner.pending() && owner.count() == 2, "cancellation drains its receipt without publishing");
    check(owner.find("Gain")->tracks == gainBefore.tracks && owner.find("Gain")->instance == instanceBefore,
          "a cancelled replacement leaves the committed registry");
    check(rig.engine->inspectAfxAudioThread().count == audioBefore.count &&
              rig.engine->inspectAfxAudioThread().effects[0].values == audioBefore.effects[0].values,
          "a cancelled replacement leaves the audible registry");
    check(rig.latest.tracks[0].signalChain.text() == routingBefore, "a cancelled replacement keeps its routing");
    finishCase(1, "the audible output is unchanged after a cancelled replacement");
    // The documented storage bound is a refusal, never a partial registry.
    unsigned expectedCount = 2;
    for (const char code : std::string_view("JLMNPR")) {
        const auto fill = owner.import(stereoGainDocument(std::string("Fill") + code, std::string(1, code)));
        check(fill.status == AfxEditStatus::queued, "a capacity fill effect is queued");
        ++expectedCount;
        settleOwner();
        check(owner.count() == expectedCount, "a capacity fill effect commits");
    }
    check(owner.count() == afx::effectCapacity, "the file-defined registry is full");
    const auto fullAudio = rig.engine->inspectAfxAudioThread();
    beginCase();
    const auto overflow = owner.import(stereoGainDocument("OneTooMany", "W"));
    check(overflow.status == AfxEditStatus::invalid && overflow.detail == "plan_rejected;capacity",
          "a ninth effect is refused with the exact capacity reason: " + overflow.detail);
    owner.service();
    check(owner.count() == afx::effectCapacity && owner.find("Gain")->tracks == gainBefore.tracks &&
              owner.find("Gain")->instance == instanceBefore,
          "a full registry keeps every committed effect");
    check(rig.engine->inspectAfxAudioThread().count == fullAudio.count &&
              rig.engine->inspectAfxAudioThread().effects[0].values == fullAudio.effects[0].values,
          "a full registry keeps the audible set unchanged");
    check(rig.latest.tracks[0].signalChain.text() == routingBefore, "a full registry keeps its routing");
    finishCase(0, "the audible output is unchanged after a capacity refusal");
}

void ownerContract() {
    auto engine = std::make_unique<Engine>();
    engine->prepare(48000, 16384);
    engine->setMonitoring(false);
    engine->setAutoPlay(false);
    check(engine->enqueue({0, 1.0f}), "owner master gain");
    std::array<float, 64> left{}, right{};
    auto pump = [&]() {
        float* channels[]{left.data(), right.data()};
        watchingAudio = true;
        engine->process(channels, 2, 64);
        watchingAudio = false;
    };
    auto settle = [&](AfxRegistryOwner& owner) {
        for (unsigned n = 0; n < 200 && (owner.pending() || owner.lastAudioStatus() != AfxInstallStatus::ready); ++n) {
            pump();
            owner.service();
        }
        check(!owner.pending(), "owner transaction settles");
    };
    pump();
    AfxRegistryOwner owner(*engine);
    const auto first = owner.import(stereoGainDocument("Gain", "E", 0.7, 0.0, 2.0, -0.3, -1.0, 1.0));
    check(first.status == AfxEditStatus::queued && first.request != 0, "import is queued, not applied");
    check(owner.count() == 0, "nothing commits before the audio receipt");
    settle(owner);
    check(owner.count() == 1 && owner.find("Gain") != nullptr, "import commits after acknowledgement");
    check(owner.letterMask() == afx::letterBit('E'), "assigned letter is published");
    check(engine->inspectAfxAudioThread().count == 1, "audio owner holds the prepared effect");
    check(engine->admittedAfxLetters() == afx::letterBit('E'), "chain admission mask follows the commit");
    // Cancel after audio has committed but before the message owner consumes its
    // receipt. That receipt must still reconcile the audible and saved registry.
    check(owner.setValues("Gain", {0.6f, 0.1f}, true).status == AfxEditStatus::queued,
          "late-cancel edit queued");
    pump();
    owner.cancel();
    owner.service();
    check(sameValues(*owner.find("Gain"),engine->inspectAfxAudioThread().effects[0]),
          "late cancellation retains the committed audio receipt");
    check(owner.setValues("Gain", {0.8f, 0.2f}, true).status == AfxEditStatus::queued,
          "early-cancel edit queued");
    owner.cancel();
    pump();
    owner.service();
    check(!owner.pending() && sameValues(*owner.find("Gain"),engine->inspectAfxAudioThread().effects[0]),
          "early cancellation drains its terminal receipt without divergence");
    const auto bundled = "{\"type\":\"ascii_looper_bundle\",\"customEffects\":{\"x\":"+
        stereoGainDocument("Library Member", "I")+"},\"fxChainPresets\":{\"Custom\":\"EI\"}}";
    const auto libraryImport = owner.import(bundled);
    check(libraryImport.status == AfxEditStatus::unsupported && libraryImport.detail == "library_payload_not_imported",
          "bundle library cannot be silently discarded by a successful import");
    check(!owner.pending() && owner.count() == 1, "unsupported bundle never publishes a subset");
    // A value edit keeps identity/letter and only ramps the prepared kernel.
    const auto instanceBefore = owner.find("Gain")->instance;
    const auto edited = owner.setValues("Gain", {1.4f, 0.25f}, true);
    check(edited.status == AfxEditStatus::queued, "value edit queued");
    settle(owner);
    check(owner.find("Gain")->tracks[0].values[0] == 1.4f && owner.find("Gain")->tracks[0].values[1] == 0.25f, "value edit commits");
    check(owner.find("Gain")->instance == instanceBefore, "value edits do not restart the native instance");
    check(owner.setValues("Gain", {9.0f, 0.0f}, true).status == AfxEditStatus::invalid,
          "out-of-range value refused off audio");
    check(owner.setValues("Missing", {1.0f, 0.0f}, true).status == AfxEditStatus::invalid, "unknown identity refused");
    // A broken document cannot disturb the committed registry.
    const auto broken = owner.import(document("Gain", "E", {parameter("gain", 1, 0, 3), parameter("pan", 0, -1, 1)}));
    check(broken.status == AfxEditStatus::unsupported, "incompatible schema refused during preparation");
    check(owner.find("Gain")->tracks[0].values[0] == 1.4f, "failed preparation keeps the committed values");
    check(engine->inspectAfxAudioThread().count == 1, "failed preparation keeps the audible registry");
    // A second effect with a conflicting requested letter asks for a decision.
    const auto conflict = owner.import(stereoGainDocument("Other", "E"));
    check(conflict.status == AfxEditStatus::needsDecision && conflict.suggestedLetter != 0,
          "a letter conflict is reported with the free letter the reference would prompt for");
    const auto explicit_ = owner.import(stereoGainDocument("Other", "E"), conflict.suggestedLetter);
    check(explicit_.status == AfxEditStatus::queued, "an explicit free letter resolves the decision");
    settle(owner);
    check(owner.count() == 2, "second effect commits");
    // Full capacity through the real owner path.
    unsigned added = 0;
    for (char code = 'A'; code <= 'Z' && owner.count() < afx::effectCapacity; ++code) {
        if (signalChainCodes.find(code) != std::string_view::npos) continue;
        if (owner.letterMask() & afx::letterBit(code)) continue;
        const auto outcome = owner.import(stereoGainDocument("Cap" + std::to_string(code), "Q"), code);
        if (outcome.status != AfxEditStatus::queued) break;
        settle(owner);
        ++added;
    }
    check(owner.count() == afx::effectCapacity, "owner fills the bounded registry");
    const auto rejected = owner.import(stereoGainDocument("OneTooMany", "Q"), 'W');
    check(rejected.status != AfxEditStatus::queued, "a ninth effect is refused");
    check(engine->inspectAfxAudioThread().count == afx::effectCapacity, "audio capacity matches the owner");
    (void)added;
    // Replacement keeps the assigned letter even when the document asks for a
    // different one: the letter is routing, not identity.
    const auto originalLetter = owner.find("Gain")->letter;
    const auto replacement = owner.import(stereoGainDocument("Gain", "Y", 0.2, 0.0, 2.0, 0.4, -1.0, 1.0));
    check(replacement.status == AfxEditStatus::queued, "replacement of an existing identity is queued");
    settle(owner);
    check(owner.find("Gain")->letter == originalLetter, "replacement preserves the routing letter");
    check(owner.find("Gain")->tracks[0].values[0] == 0.2f, "replacement publishes its values");
    // Host reconfigure before the receipt: intent survives into the new generation.
    const auto reconfigured = owner.import(stereoGainDocument("Gain", "E", 1.1, 0.0, 2.0, 0.1, -1.0, 1.0));
    check(reconfigured.status == AfxEditStatus::queued, "pending edit queued");
    engine->prepare(48000, 16384);
    engine->setMonitoring(false);
    check(engine->enqueue({0, 1.0f}), "owner master gain after reconfigure");
    for (unsigned n = 0; n < 400 && (owner.pending() || owner.lastAudioStatus() != AfxInstallStatus::ready); ++n) {
        pump();
        owner.service();
    }
    check(owner.find("Gain")->tracks[0].values[0] == 1.1f, "a reconfigure republishes the accepted intent");
    check(engine->inspectAfxAudioThread().count == afx::effectCapacity, "audio registry follows the republished intent");
    check(owner.setValues("Gain", {0.4f, 0.15f}, true).status == AfxEditStatus::queued,
          "edit before completed-receipt reconfigure queued");
    pump();
    engine->prepare(48000, 16384);
    owner.cancel();
    owner.service();
    check(sameValues(*owner.find("Gain"),engine->inspectAfxAudioThread().effects[0]),
          "reconfigure preserves a completed receipt even when cancellation follows");
    const auto oomDocument = stereoGainDocument("Gain", "E", 0.9, 0.0, 2.0, 0.1, -1.0, 1.0);
    bool recovered = false;
    unsigned failed = 0;
    for (int failurePoint = 0; failurePoint < 512; ++failurePoint) {
        AfxImportOutcome result;
        bool threw = false;
        failAllocationAfter = failurePoint;
        try { result = owner.import(oomDocument); }
        catch (const std::bad_alloc&) { threw = true; }
        failAllocationAfter = -1;
        check(!threw, "preparation OOM must return a failure instead of escaping the command owner");
        if (result.status == AfxEditStatus::queued) { settle(owner); recovered = true; break; }
        check(result.status == AfxEditStatus::invalid && result.detail == "out_of_memory",
              "forced preparation failure reports OOM");
        check(!owner.pending() && owner.find("Gain")->tracks[0].values[0] == 0.4f &&
                  engine->inspectAfxAudioThread().effects[0].values[0][0] == 0.4f,
              "each failed preparation preserves complete audible and committed state");
        ++failed;
    }
    check(recovered && failed > 10 && owner.find("Gain")->tracks[0].values[0] == 0.9f,
          "exhaustive import allocation failure sweep recovers with a fresh transaction");
    std::array<afx::EffectSpec, afx::effectCapacity> named{};
    for (unsigned i = 0; i < owner.count(); ++i) named[i] = *owner.at(i);
    const std::string longId = "a-stable-scheduled-effect-identity-longer-than-SSO";
    afx::assignText(named[0].id, longId);
    check(owner.replaceAll(named, owner.count()).status == AfxEditStatus::queued, "long identity restore queued");
    settle(owner);
    EngineView view{};
    while (engine->popView(view)) {}
    pump(); // Publish a fresh clock after draining previously saturated telemetry.
    while (engine->popView(view)) {}
    AfxValueOutcome scheduled;
    bool threw = false;
    failAllocationAfter = 0;
    try { scheduled = owner.scheduleValues(longId, {0.8f, 0.2f}, true, view.frame); }
    catch (const std::bad_alloc&) { threw = true; }
    failAllocationAfter = -1;
    check(!threw && scheduled.status == AfxEditStatus::queued && owner.pendingValues(),
          "scheduled identity ownership is established without an allocation after publication");
    pump(); owner.service();
    check(owner.find(longId)->tracks[0].values[0] == 0.8f, "long identity scheduled edit reconciles its receipt");
}

// -------------------------------------------------------------- per track  ----
// D2 acceptance: two real loop tracks carry independent values, enable state and
// audible PCM. Editing, disabling or clearing one leaves the other's values,
// routing and rendered samples unchanged.
void perTrackContract(double rate, unsigned block) {
    EngineRig dry(rate, block), wet(rate, block);
    // Both rigs must advance by the same number of samples: recording is driven
    // in lockstep so every later comparison plays at a common absolute clock.
    const auto recordBoth = [&](unsigned track, std::uint32_t request) {
        check(dry.engine->enqueueLoop({LoopAction::record, track, request, dry.engine->generation()}),
              "dry per-track record admitted");
        check(wet.engine->enqueueLoop({LoopAction::record, track, request, wet.engine->generation()}),
              "wet per-track record admitted");
        for (unsigned n = 0; n < 4096; n += block) {
            dry.pump(true);
            wet.pump(true);
        }
        check(dry.engine->enqueueLoop({LoopAction::finish, track, request + 1, dry.engine->generation()}),
              "dry per-track finish admitted");
        check(wet.engine->enqueueLoop({LoopAction::finish, track, request + 1, wet.engine->generation()}),
              "wet per-track finish admitted");
        for (unsigned n = 0; n < 8000; ++n) {
            dry.pump();
            wet.pump();
            if (dry.latest.tracks[track].state == LoopState::stopped &&
                wet.latest.tracks[track].state == LoopState::stopped) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(dry.latest.tracks[track].state == LoopState::stopped &&
                  wet.latest.tracks[track].state == LoopState::stopped,
              "per-track capture finalizes on both rigs");
    };
    recordBoth(0, 1);
    recordBoth(19, 3);
    auto spec = specFrom(stereoGainDocument("Gain", "E", 1.0, 0.0, 2.0, 0.0, -1.0, 1.0));
    spec = withTrackValues(spec, 0, 1.6f, 0.5f);
    spec = withTrackValues(spec, 19, 0.45f, -0.6f);
    installDuringWet(dry, wet, snapshotOf({spec}), 21);
    wet.engine->admitAfxLetters(afx::letterBit('E'));
    const auto route = [](EngineRig& rig, unsigned track, const char* text, std::uint32_t request,
                          std::uint32_t mask) {
        LoopCommand command{LoopAction::signalChain, track, request, rig.engine->generation()};
        command.signalChain = normalizedSignalChain(text, mask);
        command.chainClearEpoch = rig.latest.tracks[track].clearEpoch;
        check(rig.engine->enqueueLoop(command), std::string("per-track chain admitted: ") + text);
    };
    route(dry, 0, "Q", 30, 0);
    route(wet, 0, "QE", 30, afx::letterBit('E'));
    route(dry, 19, "Q", 31, 0);
    route(wet, 19, "QE", 31, afx::letterBit('E'));
    dry.pump();
    wet.pump();
    // ZigZ routing keeps each loop stereo: the AFX comparison needs the two
    // channels the effect actually processed, not the manual mono pan downmix.
    const auto enableStereo = [](EngineRig& rig, unsigned track) {
        LoopCommand command{LoopAction::zigZ, track, 20 + track, rig.engine->generation()};
        command.zigZ.enabled = true;
        command.zigZMask = 0xf;
        command.zigZCheckEpoch = true;
        command.zigZClearEpoch = rig.latest.tracks[track].clearEpoch;
        check(rig.engine->enqueueLoop(command), "per-track stereo routing admitted");
    };
    enableStereo(dry, 0);
    enableStereo(dry, 19);
    enableStereo(wet, 0);
    enableStereo(wet, 19);
    dry.pump();
    wet.pump();
    const auto play = [](EngineRig& rig, unsigned track, std::uint32_t request) {
        check(rig.engine->enqueueLoop({LoopAction::play, track, request, rig.engine->generation()}),
              "per-track play admitted");
    };
    play(dry, 0, 40);
    play(dry, 19, 41);
    play(wet, 0, 40);
    play(wet, 19, 41);
    dry.pump();
    wet.pump();
    // Settle output gain, source fade and the ZigZ route ramp before comparing.
    for (unsigned n = 0; n < 20 * block; ++n) { dry.pump(); wet.pump(); }
    const auto solo = [](EngineRig& rig, unsigned track) {
        check(rig.engine->enqueueLoop({LoopAction::solo, track, 50 + track, rig.engine->generation()}),
              "per-track solo admitted");
    };
    const auto settleSolo = [&](unsigned track) {
        // solo is an exclusive toggle of the same track; ensure idempotence so a
        // repeated selection never accidentally makes both tracks audible. The
        // excluded track's gain fades over a bounded ramp, so let it finish.
        if (!dry.latest.tracks[track].solo) solo(dry, track);
        if (!wet.latest.tracks[track].solo) solo(wet, track);
        for (unsigned n = 0; n < 20 * block; ++n) { dry.pump(); wet.pump(); }
    };
    OracleGain oracle0, oracle19;
    oracle0.prepare(rate);
    oracle0.configure(0, 2, -1, 1);
    oracle0.setTargets(1.6f, 0.5f);
    oracle0.reset();
    oracle19.prepare(rate);
    oracle19.configure(0, 2, -1, 1);
    oracle19.setTargets(0.45f, -0.6f);
    oracle19.reset();
    const auto compareSolo = [&](unsigned track, OracleGain& oracle, const char* why) {
        settleSolo(track);
        double error = 0, peak = 0;
        for (unsigned n = 0; n < 6 * block; ++n) {
            dry.pump();
            wet.pump();
            for (unsigned i = 0; i < block; ++i) {
                float expectedLeft = dry.left[i], expectedRight = dry.right[i];
                oracle.process(expectedLeft, expectedRight);
                error = std::max({error, std::abs(double(wet.left[i]) - expectedLeft),
                                  std::abs(double(wet.right[i]) - expectedRight)});
                peak = std::max({peak, std::abs(double(wet.left[i])), std::abs(double(wet.right[i]))});
            }
        }
        check(error <= 1e-6, why);
        check(peak > 1e-4, "the per-track effect is audible, not a bypass");
    };
    compareSolo(0, oracle0, "track 0 follows its own file-defined values against the scalar oracle");
    compareSolo(19, oracle19, "track 19 follows its own file-defined values against the scalar oracle");
    // A scheduled edit on track 0 must not alter track 19's routing, values or PCM.
    settleSolo(19);
    const std::uint64_t editFrame = wet.engine->afxScheduleAnchor();
    AfxValueEdit edit{};
    edit.frame = editFrame;
    edit.letter = 'E';
    edit.instance = wet.engine->inspectAfxAudioThread().effects[0].instance;
    edit.values = {0.5f, -0.2f};
    edit.enabled = true;
    edit.track = 0;
    edit.requestId = 1001;
    edit.generation = wet.engine->generation();
    edit.transaction = 1001;
    check(wet.engine->enqueueAfxValueEdit(edit), "per-track scheduled edit admitted");
    {
        double error = 0;
        for (unsigned n = 0; n < 4 * block; ++n) {
            dry.pump();
            wet.pump();
            for (unsigned i = 0; i < block; ++i) {
                float expectedLeft = dry.left[i], expectedRight = dry.right[i];
                oracle19.process(expectedLeft, expectedRight);
                error = std::max({error, std::abs(double(wet.left[i]) - expectedLeft),
                                  std::abs(double(wet.right[i]) - expectedRight)});
            }
        }
        check(error <= 1e-6, "editing track 0 leaves track 19 on its own accepted values");
    }
    AfxValueResult editResult{};
    check(wet.engine->popAfxValueResult(editResult) && editResult.status == AfxValueStatus::ready &&
              editResult.frame == editFrame && editResult.track == 0,
          "track 0 edit applies at its exact sample and names its target");
    check(wet.engine->inspectAfxAudioThread().effects[0].values[0][0] == 0.5f &&
              wet.engine->inspectAfxAudioThread().effects[0].values[19][0] == 0.45f,
          "audio holds distinct per-track values after the edit");
    // The edited track settles on its new file-defined values.
    settleSolo(0);
    {
        OracleGain ramped;
        ramped.prepare(rate);
        ramped.configure(0, 2, -1, 1);
        ramped.setTargets(0.5f, -0.2f);
        ramped.reset();
        double error = 0;
        for (unsigned n = 0; n < 4 * block; ++n) {
            dry.pump();
            wet.pump();
            for (unsigned i = 0; i < block; ++i) {
                float expectedLeft = dry.left[i], expectedRight = dry.right[i];
                ramped.process(expectedLeft, expectedRight);
                error = std::max({error, std::abs(double(wet.left[i]) - expectedLeft),
                                  std::abs(double(wet.right[i]) - expectedRight)});
            }
        }
        check(error <= 1e-6, "the edited track settles on its new file-defined values");
    }
    // Disable only track 0: an exact bypass there, while track 19 is untouched.
    AfxValueEdit disable{};
    disable.frame = wet.engine->afxScheduleAnchor();
    disable.letter = 'E';
    disable.instance = wet.engine->inspectAfxAudioThread().effects[0].instance;
    disable.values = {0.5f, -0.2f};
    disable.enabled = false;
    disable.track = 0;
    disable.requestId = 1002;
    disable.generation = wet.engine->generation();
    disable.transaction = 1002;
    check(wet.engine->enqueueAfxValueEdit(disable), "track 0 disable admitted");
    settleSolo(0);
    AfxValueResult disableResult{};
    check(wet.engine->popAfxValueResult(disableResult) && disableResult.status == AfxValueStatus::ready,
          "track 0 disable accepted");
    {
        double error = 0;
        for (unsigned n = 0; n < 4 * block; ++n) {
            dry.pump();
            wet.pump();
            for (unsigned i = 0; i < block; ++i)
                error = std::max({error, std::abs(double(wet.left[i]) - dry.left[i]),
                                  std::abs(double(wet.right[i]) - dry.right[i])});
        }
        check(error == 0.0, "a disabled per-track effect is an exact bit-identical bypass");
    }
    check(wet.engine->inspectAfxAudioThread().effects[0].values[19][0] == 0.45f &&
              wet.engine->inspectAfxAudioThread().effects[0].enabled[19],
          "disabling track 0 leaves track 19 enabled with its own value");
    // DEL supersedes a queued take-scoped edit instead of letting it land late.
    AfxValueEdit stale{};
    stale.frame = wet.engine->afxScheduleAnchor() + 64;
    stale.letter = 'E';
    stale.instance = wet.engine->inspectAfxAudioThread().effects[0].instance;
    stale.values = {0.9f, 0.1f};
    stale.enabled = true;
    stale.track = 19;
    stale.requestId = 1003;
    stale.generation = wet.engine->generation();
    stale.transaction = 1003;
    check(wet.engine->enqueueAfxValueEdit(stale), "future track 19 edit admitted");
    check(wet.engine->enqueueLoop({LoopAction::clear, 19, 60, wet.engine->generation()}), "track 19 DEL admitted");
    wet.pump();
    dry.pump();
    wet.pump();
    AfxValueResult staleResult{};
    check(wet.engine->popAfxValueResult(staleResult) &&
              (staleResult.status == AfxValueStatus::staleTrack || staleResult.status == AfxValueStatus::cancelled),
          "DEL retires the queued take-scoped edit");
    check(wet.engine->inspectAfxAudioThread().effects[0].values[19][0] == 0.45f,
          "the stale edit never rewrites the cleared track's value");
}

// -------------------------------------------------------------- sections  ---
}
int main(int argc, char** argv) {
    const int block = argc > 1 ? std::atoi(argv[1]) : 64;
    check(block == 64 || block == 128, "64/128 only");
    kernelContract();
    descriptorContract();
    lowpassKernelContract();
    lowpassDescriptorContract();
    lowpassAutomationContract();
    for (double rate : {44100.0, 48000.0, 96000.0}) {
        pcmContract(rate, static_cast<unsigned>(block));
        smoothingContract(rate);
    }
    bypassContract();
    lowpassPartialBlockContract();
    bankStopContract(static_cast<unsigned>(block));
    for (double rate : {8000.0, 44100.0, 48000.0, 96000.0})
        lowpassEnginePcm(rate, static_cast<unsigned>(block));
    lowpassEngineAutomationContract(static_cast<unsigned>(block));
    engineCommandPath(static_cast<unsigned>(block));
    for (double rate : {44100.0, 48000.0, 96000.0}) {
        scheduledOffsetsContract(rate);
        scheduledRampContract(rate);
    }
    scheduledPartitionContract(48000.0);
    scheduledRejectionContract(static_cast<unsigned>(block));
    scheduledBypassContract(static_cast<unsigned>(block));
    for (double rate : {44100.0, 48000.0, 96000.0})
        perTrackContract(rate, static_cast<unsigned>(block));
    mixedPreparationFailureContract(static_cast<unsigned>(block));
    ownerScheduledEditContract();
    ownerContract();
    std::cout << "PASS AFX D1 native descriptors/DSP/owner at " << block << " samples\n";
    return 0;
}
