// SPDX-License-Identifier: AGPL-3.0-only
// First functional native analog drone slice. Header-only because the owner's
// protected build file is not modified: Engine.cpp is the only translation unit
// that instantiates it in production, and test aggregates include it directly.
//
// Ownership:
//   * The message thread owns the product DroneModel (Processor.cpp) and is the
//     sole writer of the published render settings.
//   * The audio thread is the sole reader. It copies one coherent snapshot into
//     audio-owned storage at the start of each callback, so it never keeps a
//     reference into a buffer the message thread may recycle.
//   * The sequencer position, envelopes and voice pool are audio-owned only.
// No allocation, locking or file work happens on the audio callback.
#pragma once
#include "Compressor.h"
#include "CompressorSettings.h"
#include "Delay.h"
#include "DelaySettings.h"
#include "Drive.h"
#include "DriveSettings.h"
#include "DroneTuning.h"
#include "DroneSpectralFreeze.h"
#include "Dusk.h"
#include "DuskSettings.h"
#include "EqSettings.h"
#include "Equalizer.h"
#include "Griz.h"
#include "GrizSettings.h"
#include "Reverb.h"
#include "ReverbImpulse.h"
#include "ReverbSettings.h"
#include "SignalChain.h"
#include "ZigZ.h"
#include "ZigZSettings.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <thread>

namespace aion {
inline constexpr unsigned droneCapacity = 20;
inline constexpr unsigned droneDefaultCount = 10;
inline constexpr unsigned droneStepCapacity = 64;
inline constexpr unsigned droneVoiceCapacity = 64;
inline constexpr unsigned droneVoicesPerTrack = 8;
inline constexpr double dronePi = 3.14159265358979323846;

enum class DroneWave : std::uint8_t { sine = 0, triangle = 1, sawtooth = 2, square = 3, pulse = 4 };
enum class DroneFilterType : std::uint8_t { lowpass = 0, highpass = 1, bandpass = 2, notch = 3 };
enum class DroneNoiseType : std::uint8_t { white = 0, pink = 1, brown = 2 };
enum class DroneRhythm : unsigned { harmonic = 0, dissonant = 1, random = 2, euclidean4 = 3, techno = 4, chaos = 5, fill = 6 };

// Stable product parameter names for the shared GUI/CLI command. The numeric
// order is internal; name mapping lives in Processor.cpp.
enum class DroneParam : std::uint16_t {
    volume = 0, detune, subMix, noiseMix, unison, osc1Type, osc2Type, subType, noiseType,
    cutoff, resonance, envMod, drive, attack, decay, sustain, release, punch, fmAmount,
    lfoRate, lfoDepth, vibratoRate, vibratoDepth, pan, glide, rate, stepsCount, scale,
    filterType, muted
};
inline constexpr unsigned droneParamCount = static_cast<unsigned>(DroneParam::muted) + 1;

// Per-drone effect chain. It reuses the loop effect settings/kernels, but owns
// its own bounded state so a drone chain can never touch a loop track's FX.
// The chain order is the same append-only SignalChain routing text; letters
// whose native kernel is not yet wired for drones (A arp, V/AFX) keep their
// position as metadata, exactly like unported loop codes.
// Default order for fresh drones and legacy state missing chain data. Explicit
// empty chains (order:"" / chainReset) remain exact bypass and custom saved
// orders stay verbatim.
inline constexpr SignalChain defaultDroneChain = normalizedSignalChain(defaultSignalChain);

struct DroneFxSettings {
    SignalChain chain = defaultDroneChain;
    EqSettings equalizer{};
    CompressorSettings compressor{};
    DriveBank drives = defaultDriveBank();
    DelaySettings delay{};
    ReverbSettings reverb{};
    DuskSettings dusk{};
    ZigZSettings zigZ{};
    GrizSettings griz{};
    // Message owner bumps this for every chain edit. The audio owner applies
    // the complete new settings once, then renders with them.
    std::uint32_t revision = 0;
    bool operator==(const DroneFxSettings&) const noexcept = default;
};
inline bool validDroneFxSettings(const DroneFxSettings& fx) noexcept {
    if (fx.chain.size > fx.chain.codes.size()) return false;
    if (fx.chain.size && !validSignalChain(fx.chain)) return false;
    for (unsigned i = 0; i < fx.chain.codes.size(); ++i)
        if (i >= fx.chain.size && fx.chain.codes[i]) return false;
    if (fx.reverb.engine != ReverbEngine::convolution) return false;
    return validEqSettings(fx.equalizer) && validCompressorSettings(fx.compressor)
        && validDriveBank(fx.drives) && validDelaySettings(fx.delay)
        && validReverbSettings(fx.reverb)
        && validDuskSettings(fx.dusk) && validZigZSettings(fx.zigZ)
        && validGrizSettings(fx.griz);
}

struct DroneRenderSettings {
    float volume = 0.25f, detune = 10.0f, subMix = 0.5f, noiseMix = 0.1f, unison = 0.35f;
    float cutoff = 800.0f, resonance = 10.0f, envMod = 1000.0f, drive = 0.0f;
    float attack = 0.1f, decay = 0.2f, sustain = 0.8f, release = 0.5f;
    float punch = 0.0f, fmAmount = 0.0f;
    float lfoRate = 2.0f, lfoDepth = 0.0f, vibratoRate = 5.0f, vibratoDepth = 0.0f;
    float pan = 0.0f, glide = 0.1f, rate = 8.0f;
    std::uint8_t osc1Type = 1, osc2Type = 2, subType = 1, noiseType = 1, filterType = 0;
    std::uint16_t stepsCount = 16;
    std::uint16_t scale = 0; // Index into the preserved reference scale table.
    bool muted = false, playing = false;
    // Message-owned hard-stop generation for STOP ALL/panic. A change forces an
    // immediate stop that bypasses the synchronized stop boundary.
    std::uint32_t stopEpoch = 0;
    // Bumped by the message owner for clear/copy so the audio owner can release
    // voices that belonged to the old destination content.
    std::uint32_t editEpoch = 0;
    // Effects run after the voice mix for this drone, on its own bus.
    DroneFxSettings fx{};
    std::array<float, droneStepCapacity> steps{};
    std::array<float, droneStepCapacity> gates{};
    std::array<float, droneStepCapacity> vels{};
    DroneRenderSettings() {
        steps.fill(0.5f);
        gates.fill(1.0f);
        vels.fill(1.0f);
    }
    bool operator==(const DroneRenderSettings&) const = default;
};

// Preserved reference scale table lives in DroneTuning.h so the spectral drone
// and analog voice bank share the same stable scale IDs and tuning helpers.

struct DroneRng {
    std::uint64_t state = 0x9e3779b97f4a7c15ull;
    explicit DroneRng(std::uint64_t seed = 0) : state(seed ? seed : 0x9e3779b97f4a7c15ull) {}
    double next() noexcept {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        return static_cast<double>(state * 2685821657736338717ull) * (1.0 / 18446744073709551615.0);
    }
    float range(float a, float b) noexcept { return a + (b - a) * static_cast<float>(next()); }
};

// All scale degrees mapped into the playable [-12, +12] window, deduped, as in
// the unchanged reference. Returns the count (always >= 1).
inline unsigned droneScaleOffsets(unsigned scale, std::array<float, 64>& out) noexcept {
    unsigned count = 0;
    if (const auto* entry = droneScaleAt(scale)) {
        for (float octave : {-12.0f, 0.0f, 12.0f}) {
            for (unsigned i = 0; i < entry->count; ++i) {
                const float offset = entry->intervals[i] + octave;
                if (offset < -12.0f || offset > 12.0f) continue;
                bool seen = false;
                for (unsigned n = 0; n < count; ++n)
                    if (std::llround(static_cast<double>(out[n]) * 100.0) == std::llround(static_cast<double>(offset) * 100.0)) { seen = true; break; }
                if (!seen && count < out.size()) out[count++] = offset;
            }
        }
    }
    if (count == 0) out[count++] = 0.0f;
    return count;
}
inline unsigned droneIntervalClass(float offset) noexcept {
    const int rounded = static_cast<int>(std::lround(offset));
    return static_cast<unsigned>(((rounded % 12) + 12) % 12);
}
inline float dronePickWeighted(const std::array<float, 64>& offsets, const std::array<float, 64>& weights, unsigned count, DroneRng& rng) noexcept {
    float sum = 0;
    for (unsigned i = 0; i < count; ++i) sum += weights[i];
    if (!(sum > 0)) return offsets[count ? count - 1 : 0];
    double r = rng.next() * static_cast<double>(sum);
    for (unsigned i = 0; i < count; ++i) {
        r -= static_cast<double>(weights[i]);
        if (r <= 0) return offsets[i];
    }
    return offsets[count - 1];
}
// mode: 0 neutral, 1 harmonic (stable, stepwise), 2 dissonant (tension, leaps).
inline float droneHarmonyOffset(unsigned scale, float prevOffset, int mode, DroneRng& rng) noexcept {
    static constexpr float consonance[12] = {1.0f, 0.12f, 0.35f, 0.72f, 0.80f, 0.82f, 0.10f, 0.95f, 0.60f, 0.66f, 0.42f, 0.18f};
    std::array<float, 64> offsets{};
    std::array<float, 64> weights{};
    const unsigned count = droneScaleOffsets(scale, offsets);
    const float smooth = mode == 1 ? 0.65f : (mode == 2 ? 0.22f : 0.45f);
    for (unsigned i = 0; i < count; ++i) {
        const float cons = consonance[droneIntervalClass(offsets[i]) % 12];
        float w = mode == 2 ? std::pow(1.0f - cons, 2.2f) : (mode == 1 ? std::pow(cons, 3.0f) : std::pow(cons, 1.1f));
        w += 0.02f;
        w *= 1.0f / (1.0f + std::abs(offsets[i] - prevOffset) * smooth);
        w *= 1.0f - 0.15f * (std::abs(offsets[i]) / 12.0f);
        weights[i] = w;
    }
    return dronePickWeighted(offsets, weights, count, rng);
}
inline float droneChordToneOffset(unsigned scale, DroneRng& rng, bool rootBias, bool allowThirds = true) noexcept {
    std::array<float, 64> offsets{};
    std::array<float, 64> pool{};
    const unsigned count = droneScaleOffsets(scale, offsets);
    unsigned poolCount = 0;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned cls = droneIntervalClass(offsets[i]) % 12;
        if (cls == 0 || cls == 7) pool[poolCount++] = offsets[i];
    }
    if (rootBias) {
        std::array<float, 64> roots{};
        unsigned rootCount = 0;
        for (unsigned i = 0; i < poolCount; ++i) if (droneIntervalClass(pool[i]) % 12 == 0) roots[rootCount++] = pool[i];
        if (rootCount && rng.next() < 0.6) return roots[static_cast<unsigned>(rng.next() * rootCount) % rootCount];
    }
    if (!poolCount && allowThirds) {
        for (unsigned i = 0; i < count; ++i) {
            const unsigned cls = droneIntervalClass(offsets[i]) % 12;
            if (cls == 3 || cls == 4) pool[poolCount++] = offsets[i];
        }
    }
    if (!poolCount) for (unsigned i = 0; i < count; ++i) pool[poolCount++] = offsets[i];
    return pool[static_cast<unsigned>(rng.next() * poolCount) % poolCount];
}
// Mirrors the unchanged reference applyRhythm gate/pitch logic. Velocities are
// intentionally untouched, exactly like the reference.
inline void droneGenerate(DroneRenderSettings& s, DroneRhythm rhythm, std::uint64_t seed) noexcept {
    DroneRng rng(seed);
    const unsigned steps = std::clamp<unsigned>(s.stepsCount, 1, droneStepCapacity);
    float prevOffset = 0;
    for (unsigned i = 0; i < steps; ++i) {
        const bool downbeat = i % 4 == 0;
        float offset = 0;
        if (rhythm == DroneRhythm::harmonic) {
            offset = downbeat ? droneChordToneOffset(s.scale, rng, i % 8 == 0)
                              : (rng.next() < 0.6 ? droneChordToneOffset(s.scale, rng, false) : droneHarmonyOffset(s.scale, prevOffset, 1, rng));
        } else if (rhythm == DroneRhythm::dissonant) {
            offset = (downbeat && rng.next() < 0.3) ? droneChordToneOffset(s.scale, rng, true)
                                                   : droneHarmonyOffset(s.scale, prevOffset, 2, rng);
        } else {
            offset = droneHarmonyOffset(s.scale, prevOffset, 0, rng);
            if (downbeat && rng.next() < 0.75) offset = droneChordToneOffset(s.scale, rng, i % 8 == 0);
        }
        prevOffset = offset;
        s.steps[i] = std::clamp(0.5f + offset / 24.0f, 0.0f, 1.0f);
        float gate = 1;
        switch (rhythm) {
            case DroneRhythm::random: gate = rng.next() > 0.8 ? 0 : 1; break;
            case DroneRhythm::euclidean4: gate = i % 4 == 0 ? 1 : 0; break; // Actual every-fourth-step behavior.
            case DroneRhythm::techno: gate = i % 4 == 0 ? 1 : (i % 4 == 2 ? 0 : (rng.next() > 0.5 ? 1 : 0)); break;
            case DroneRhythm::chaos: gate = rng.next() > 0.5 ? 1 : 0; break;
            case DroneRhythm::harmonic: gate = downbeat ? 1 : (i % 4 == 2 ? (rng.next() < 0.7 ? 1 : 0) : (rng.next() < 0.25 ? 1 : 0)); break;
            case DroneRhythm::dissonant: gate = downbeat ? (rng.next() < 0.9 ? 1 : 0) : (rng.next() < 0.6 ? 1 : 0); break;
            case DroneRhythm::fill: gate = 1; break;
        }
        s.gates[i] = gate;
    }
}
// Mirrors the reference evolveSequence mutation (15% gate toggle, 20% pitch).
inline void droneEvolve(DroneRenderSettings& s, std::uint64_t seed) noexcept {
    DroneRng rng(seed);
    const unsigned steps = std::clamp<unsigned>(s.stepsCount, 1, droneStepCapacity);
    float prevOffset = (s.steps[0] - 0.5f) * 24.0f;
    for (unsigned i = 0; i < steps; ++i) {
        if (rng.next() < 0.15) s.gates[i] = s.gates[i] > 0.5f ? 0.0f : 1.0f;
        if (rng.next() < 0.20) {
            const float offset = droneHarmonyOffset(s.scale, prevOffset, 0, rng);
            s.steps[i] = std::clamp(0.5f + offset / 24.0f, 0.0f, 1.0f);
        }
        prevOffset = (s.steps[i] - 0.5f) * 24.0f;
    }
}
// Non-destructive clear: gates off, pitches and velocities retained.
inline void droneClear(DroneRenderSettings& s, std::uint32_t epoch) noexcept {
    const unsigned steps = std::clamp<unsigned>(s.stepsCount, 1, droneStepCapacity);
    for (unsigned i = 0; i < steps; ++i) s.gates[i] = 0;
    s.editEpoch = epoch;
}
// Complete copy of the renderable synth state. Transport (playing) is owned by
// the destination, and a fresh edit epoch releases its old voices.
inline void droneCopyRender(DroneRenderSettings& destination, const DroneRenderSettings& source, std::uint32_t epoch) noexcept {
    const bool playing = destination.playing;
    const std::uint32_t stopEpoch = destination.stopEpoch;
    destination = source;
    destination.playing = playing;
    destination.stopEpoch = stopEpoch;
    destination.editEpoch = epoch;
}

// Classic wait-free triple buffer: the writer alone touches writeIndex, the
// reader alone touches readIndex, and `middle` transfers ownership. The reader
// must not retain a reference across a later exchange, which DroneBank honours
// by copying the snapshot into audio-owned storage at beginBlock().
template <class T> class DroneTripleBuffer {
public:
    DroneTripleBuffer() : storage(std::make_unique<std::array<T, 3>>()) {}
    T& write() noexcept { return (*storage)[writeIndex]; }
    void publish() noexcept {
        const unsigned previous = middle.exchange(writeIndex | dirtyFlag, std::memory_order_acq_rel);
        writeIndex = previous & indexMask;
    }
    const T& read() noexcept {
        const unsigned observed = middle.load(std::memory_order_acquire);
        if (observed & dirtyFlag) {
            const unsigned previous = middle.exchange(readIndex, std::memory_order_acq_rel);
            readIndex = previous & indexMask;
        }
        return (*storage)[readIndex];
    }
private:
    static constexpr unsigned dirtyFlag = 0x80000000u, indexMask = 0x3u;
    std::unique_ptr<std::array<T, 3>> storage;
    std::atomic<unsigned> middle{0};
    unsigned writeIndex = 1, readIndex = 2;
};

// ---------------------------------------------------------------------------
// Bounded analog voice.
// ---------------------------------------------------------------------------
struct DroneAdsr {
    enum Stage : std::uint8_t { idle = 0, attack, decay, sustain, release };
    std::uint8_t stage = idle;
    float level = 0, attackIncrement = 0.01f, decayCoefficient = 0.999f, sustainLevel = 0.8f;
    float releaseStart = 0;
    double releaseStep = 0, releasePhase = 0;
    void configure(float a, float d, float s, float r, double sampleRate) noexcept {
        const double sr = sampleRate > 0 ? sampleRate : 48000.0;
        attackIncrement = static_cast<float>(1.0 / (std::max(0.002f, a) * sr));
        decayCoefficient = static_cast<float>(std::exp(-1.0 / (std::max(0.005f, d) * sr * 0.35)));
        sustainLevel = std::clamp(s, 0.0f, 1.0f);
        releaseStep = 1.0 / (std::max(0.005f, r) * sr);
    }
    void noteOn() noexcept { stage = attack; }
    void noteOff() noexcept {
        // The sequencer may repeat note-off every sample after the gate closes.
        if (stage == idle || stage == release) return;
        releaseStart = level;
        releasePhase = 1;
        stage = release;
    }
    float tick() noexcept {
        switch (stage) {
            case attack:
                level += attackIncrement;
                if (level >= 1) { level = 1; stage = decay; }
                break;
            case decay:
                level = sustainLevel + (level - sustainLevel) * decayCoefficient;
                if (level - sustainLevel < 1e-4f) stage = sustain;
                break;
            case sustain: level = sustainLevel; break;
            case release:
                // Cubic fall retains the initial analog-like slope but reaches
                // silence smoothly at the requested time, even mid-attack.
                releasePhase = std::max(0.0, releasePhase - releaseStep);
                level = static_cast<float>(releaseStart * releasePhase * releasePhase * releasePhase);
                if (level < 1e-7f) { level = 0; stage = idle; }
                break;
            default: level = 0; break;
        }
        return level;
    }
    bool active() const noexcept { return stage != idle; }
};

// Two cascaded TPT state-variable filters (24 dB/oct) with bounded saturation.
struct DroneFilter {
    double ic1a = 0, ic2a = 0, ic1b = 0, ic2b = 0;
    static double saturate(double x) noexcept {
        const double x2 = x * x;
        return x * (27.0 + x2) / (27.0 + 9.0 * x2);
    }
    static void stage(double input, double g, double k, double& ic1, double& ic2, int type, double& out) noexcept {
        const double a1 = 1.0 / (1.0 + g * (g + k));
        const double a2 = g * a1;
        const double a3 = g * a2;
        const double v3 = input - ic2;
        const double v1 = a1 * ic1 + a2 * v3;
        const double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        if (type == 0) out = v2;
        else if (type == 1) out = input - k * v1 - v2;
        else if (type == 2) out = v1;
        else out = input - k * v1;
    }
    double process(double input, double cutoff, double q, int type, double sampleRate) noexcept {
        const double clamped = std::clamp(cutoff, 20.0, sampleRate * 0.45);
        const double g = std::min(0.49, dronePi * clamped / sampleRate);
        const double k = 1.0 / std::max(0.5, q);
        double first = 0, second = 0;
        stage(input, g, k, ic1a, ic2a, type, first);
        stage(saturate(first), g, k, ic1b, ic2b, type, second);
        return second;
    }
};

struct DroneVoice {
    bool active = false;
    unsigned track = 0;
    std::uint64_t serial = 0, releaseFrame = 0;
    double frequency = 440, targetFrequency = 440, glideCoefficient = 0;
    double increment1 = 0, increment2 = 0, incrementSub = 0, incrementUni = 0;
    double phase1 = 0, phase2 = 0, phaseSub = 0, phaseUni = 0;
    double vibratoPhase = 0, lfoPhase = 0;
    double pitchEnvelope = 0, pitchEnvelopeCoefficient = 0;
    double filterEnvelope = 0, filterEnvelopeCoefficient = 0;
    DroneAdsr amp{};
    DroneFilter filter{};
    double leftGain = 0.7, rightGain = 0.7;
    double amplitude = 0, lastSample = 0;
    double detune1 = 0, detune2 = 0, detune3 = 0;
    std::uint32_t noiseState = 0x1234567u;
    double pink0 = 0, pink1 = 0, pink2 = 0, brown = 0;
    double nextNoise(std::uint8_t type) noexcept {
        noiseState = noiseState * 1664525u + 1013904223u;
        const double white = static_cast<double>(noiseState >> 9) * (2.0 / 8388608.0) - 1.0;
        if (type == 1) {
            pink0 = 0.99765 * pink0 + white * 0.0990460;
            pink1 = 0.96300 * pink1 + white * 0.2965164;
            pink2 = 0.57000 * pink2 + white * 1.0526913;
            return (pink0 + pink1 + pink2 + white * 0.1848) * 0.2;
        }
        if (type == 2) {
            brown = std::clamp(brown + white * 0.02, -1.0, 1.0);
            return brown * 3.0;
        }
        return white;
    }
};

class DroneBank {
public:
    // Complete message->audio drone state. Tracks keep the existing array
    // layout/access; soloId is the transient exclusive drone solo (reference
    // DroneSynth.soloInstanceId, -1 clears) and is never saved.
    struct FreezeFence {
        bool valid = false;
        bool detached = false; // Saved self-contained capture; do not bind to live source state.
        std::uint64_t serial = 0;
        DroneSpectralFreeze::SourceIdentity source{};
        bool operator==(const FreezeFence&) const noexcept = default;
    };
    struct Settings {
        std::array<DroneRenderSettings, droneCapacity> tracks{};
        int soloId = -1;
        FreezeFence freeze{};
        DroneRenderSettings& operator[](std::size_t i) noexcept { return tracks[i]; }
        const DroneRenderSettings& operator[](std::size_t i) const noexcept { return tracks[i]; }
        auto begin() noexcept { return tracks.begin(); }
        auto end() noexcept { return tracks.end(); }
        auto begin() const noexcept { return tracks.begin(); }
        auto end() const noexcept { return tracks.end(); }
        bool operator==(const Settings&) const noexcept = default;
    };
    DroneBank() : spectralFreeze(std::make_unique<DroneSpectralFreeze>()) {
        (void)spectralFreeze->prepareStopped(defaultFreezeSource(48000.0));
    }
    ~DroneBank() { discardDelayReplacements(); discardReverbReplacements(); }
    void prepare(double sampleRate) noexcept {
        // A fresh prepare is the new storage authority: retire any candidate or
        // adopted ring/graph left from an unfinished live replacement first.
        discardDelayReplacements();
        discardReverbReplacements();
        rate = sampleRate > 0 ? sampleRate : 48000.0;
        reset();
        if (spectralFreeze) {
            spectralFreeze->releaseStopped();
            (void)spectralFreeze->prepareStopped(defaultFreezeSource(rate));
        }
        freezeSourceIdentity = defaultFreezeSource(rate);
        freezeFenceAppliedSerial = 0;
        freezeFenceAppliedSerialPublished.store(0, std::memory_order_release);
        spectralWorkerRequested.store(false, std::memory_order_release);
        freezeAudible = false;
        freezeWasActive = false;
        freezeHadTransition = false;
        freezeRejectedTotal.store(0, std::memory_order_release);
        freezeFailedTotal.store(0, std::memory_order_release);
        {
            SpectralFreezeOutcome discarded{};
            while (freezeOutcomes.pop(discarded)) {}
            freezeOutcomeLostToken.store(0, std::memory_order_release);
        }
        publishFreezeStatus(DroneSpectralFreeze::Status{});
        prepareFx();
        storagePrepared = true;
    }
    void reset() noexcept {
        storagePrepared = false;
        voices.fill({});
        fadingSteals = false;
        fadeFrames = static_cast<unsigned>(std::clamp(rate * 0.002, 1.0, 2048.0));
        tracks.fill({});
        serialCounter = 0;
        blockSettings = Settings{};
        blockSoloId = -1;
        loopSolo = false;
        blockSettingsValid = false;
        blockFxActive = false;
        blockFxEnabled.fill(false);
        freezeAudible = false;
        freezeWasActive = false;
        freezeHadTransition = false;
        bpm = 120;
        syncOrigin = 0;
        syncEnabled = false;
        syncLoopFrames = 0;
        currentFrame = 0;
        for (auto& stage : stageAtomics) stage.store(0, std::memory_order_relaxed);
        for (auto& runtime : fxRuntimes) {
            if (!runtime.prepared) continue;
            runtime.equalizer.reset();
            runtime.compressor.reset();
            for (auto& drive : runtime.drives) drive.reset();
            runtime.delay.reset();
            runtime.reverb.reset();
            runtime.dusk.reset();
            runtime.zigZ.reset();
            runtime.griz.reset();
            runtime.reverbActive = false;
            runtime.revision = 0xffffffffu;
            runtime.appliedChain = SignalChain{{}, 0};
            runtime.muted = false;
            runtime.forceApply = false;
        }
    }
    // Message owner only: exactly one writer. Publishes one complete snapshot.
    void publish(const Settings& settings) noexcept {
        auto& next = snapshot.write();
        next = settings;
        snapshot.publish();
    }
    // Audio owner only, once per callback before the first render().
    void beginBlock(std::uint64_t firstFrame = 0) noexcept {
        serviceDelayReplacements();
        serviceReverbReplacements();
        const Settings& next = snapshot.read();
        applyFreezeFence(next.freeze);
        blockSettings = next;
        blockSoloId = next.soloId >= 0 && next.soloId < static_cast<int>(droneCapacity) ? next.soloId : -1;
        blockSettingsValid = true;
        // The common neutral/bypass case (including the canonical default chain
        // with every effect disabled) keeps the original direct voice sum: no
        // per-sample chain walk or float bus rounding when nothing processes.
        blockFxActive = false;
        for (unsigned d = 0; d < droneCapacity; ++d) {
            const auto& fx = blockSettings[d].fx;
            blockFxEnabled[d] = fxChainActive(fx);
            if (blockFxEnabled[d]) blockFxActive = true;
        }
        // The fast path skips processFx, so apply any pending revision/tail
        // retirement here exactly once before rendering.
        if (!blockFxActive) {
            for (unsigned d = 0; d < droneCapacity; ++d) {
                auto& runtime = fxRuntimes[d];
                const auto& fx = blockSettings[d].fx;
                if (!runtime.prepared) continue;
                if (!runtime.forceApply && fx.revision == runtime.revision) continue;
                applyFxSettings(d, fx);
                runtime.revision = fx.revision;
                runtime.forceApply = false;
            }
        }
        if (!spectralFreeze) return;
        const auto completion = spectralFreeze->poll(firstFrame);
        if (completion.rejected) freezeRejectedTotal.fetch_add(completion.rejected, std::memory_order_relaxed);
        if (completion.failed) freezeFailedTotal.fetch_add(completion.failed, std::memory_order_relaxed);
        const auto recordFreezeOutcome = [this](std::uint64_t token, SpectralFreezeOutcomeKind kind) noexcept {
            if (!token) return;
            if (!freezeOutcomes.push(SpectralFreezeOutcome{token, kind})) {
                std::uint64_t expected = 0;
                (void)freezeOutcomeLostToken.compare_exchange_strong(expected, token,
                    std::memory_order_release, std::memory_order_relaxed);
            }
        };
        if (completion.installed)
            recordFreezeOutcome(completion.installedToken, SpectralFreezeOutcomeKind::installed);
        if (completion.failed)
            recordFreezeOutcome(completion.failedToken, SpectralFreezeOutcomeKind::failed);
        for (unsigned n = 0; n < completion.rejectedTokenCount; ++n)
            recordFreezeOutcome(completion.rejectedTokens[n], SpectralFreezeOutcomeKind::rejected);
        const auto status = spectralFreeze->status();
        const bool wasActive = freezeWasActive;
        const bool wasTransitioning = freezeHadTransition;
        freezeWasActive = status.active;
        freezeHadTransition = status.fading || status.morphing || status.pending;
        if (completion.queued || completion.failed || completion.rejected || status.pending
            || freezeHadTransition || wasTransitioning || wasActive != status.active
            || status.fading || status.morphing) {
            spectralWorkerRequested.store(true, std::memory_order_release);
        }
        freezeAudible = status.active;
        publishFreezeStatus(status);
    }
    // Message/control owner: one bounded immutable capture handoff. The sole
    // worker prepares it off audio; DroneId 0 renders it through its usual bus.
    // Optional pin tokens attribute each terminal outcome to its exact request.
    bool pinSpectralFreeze(const DroneSpectralFreeze::SourceIdentity& source, std::uint64_t regionStart,
                           std::span<const float> left, std::span<const float> right,
                           const DroneSpectralFreeze::CaptureControl& control,
                           std::uint64_t token) noexcept {
        if (!spectralFreeze || !spectralFreeze->pin(source, regionStart, left, right, control, token))
            return false;
        spectralWorkerRequested.store(true, std::memory_order_release);
        return true;
    }
    bool pinSpectralFreeze(const DroneSpectralFreeze::SourceIdentity& source, std::uint64_t regionStart,
                           std::span<const float> left, std::span<const float> right,
                           const DroneSpectralFreeze::CaptureControl& control) noexcept {
        return pinSpectralFreeze(source, regionStart, left, right, control, 0);
    }
    bool pinSpectralFreeze(const DroneSpectralFreeze::SourceIdentity& source, std::uint64_t regionStart,
                           std::span<const float> left, std::span<const float> right) noexcept {
        return pinSpectralFreeze(source, regionStart, left, right, DroneSpectralFreeze::CaptureControl{}, 0);
    }
    enum class SpectralFreezeOutcomeKind : std::uint8_t { installed, failed, rejected };
    struct SpectralFreezeOutcome {
        std::uint64_t token = 0;
        SpectralFreezeOutcomeKind kind = SpectralFreezeOutcomeKind::rejected;
    };
    // Message owner: consume terminal outcomes in audio order. Outcomes never
    // alter the audio path or allocate; the bounded ring covers all live pins.
    bool popSpectralFreezeOutcome(SpectralFreezeOutcome& outcome) noexcept {
        return freezeOutcomes.pop(outcome);
    }
    std::uint64_t spectralFreezeOutcomeLostToken() const noexcept {
        return freezeOutcomeLostToken.load(std::memory_order_acquire);
    }
    // Control owner: ordered clear applied at the next audio block boundary.
    void requestSpectralFreezeClear() noexcept {
        if (!spectralFreeze) return;
        spectralFreeze->requestClear();
        spectralWorkerRequested.store(true, std::memory_order_release);
    }
    bool serviceSpectralFreezeWorkerOnce() noexcept {
        return spectralFreeze && spectralFreeze->serviceWorker();
    }
    bool takeSpectralFreezeWorkerService() noexcept {
        return spectralWorkerRequested.exchange(false, std::memory_order_acq_rel);
    }
    bool spectralFreezeWorkerServiceRequested() const noexcept {
        return spectralWorkerRequested.load(std::memory_order_acquire);
    }
    std::uint64_t spectralFreezeFenceApplied() const noexcept {
        return freezeFenceAppliedSerialPublished.load(std::memory_order_acquire);
    }
    // Audio owner only (Engine): observe the latest published fence/selection so
    // actual loop/sampler source changes invalidate pending pins on that boundary.
    FreezeFence latestFreezeFenceForAudio() noexcept { return snapshot.read().freeze; }
    void applyActualFreezeSource(const DroneSpectralFreeze::SourceIdentity& actual,
                                 std::uint64_t serial) noexcept {
        if (!spectralFreeze || !serial || freezeSourceIdentity == actual) return;
        applyFreezeSourceIdentity(actual);
        freezeFenceAppliedSerial = serial;
        freezeFenceAppliedSerialPublished.store(serial, std::memory_order_release);
    }
    bool spectralFreezeActive() const noexcept { return freezeActivePublished.load(std::memory_order_acquire); }
    bool spectralFreezePending() const noexcept { return freezePendingPublished.load(std::memory_order_acquire); }
    bool spectralFreezeFading() const noexcept { return freezeFadingPublished.load(std::memory_order_acquire); }
    bool spectralFreezeMorphing() const noexcept { return freezeMorphingPublished.load(std::memory_order_acquire); }
    unsigned spectralFreezeMorphRemaining() const noexcept { return freezeMorphRemainingPublished.load(std::memory_order_acquire); }
    bool spectralFreezeFailed() const noexcept { return freezeFailedPublished.load(std::memory_order_acquire); }
    std::uint64_t spectralFreezeInstallations() const noexcept { return freezeInstallationsPublished.load(std::memory_order_acquire); }
    std::uint64_t spectralFreezeAdoptedFrame() const noexcept { return freezeAdoptedFramePublished.load(std::memory_order_acquire); }
    std::uint64_t spectralFreezeRejectedTotal() const noexcept { return freezeRejectedTotal.load(std::memory_order_acquire); }
    std::uint64_t spectralFreezeFailedTotal() const noexcept { return freezeFailedTotal.load(std::memory_order_acquire); }
    void setClock(double tempo, double origin, bool synced, double loopFrames = 0) noexcept {
        bpm = std::isfinite(tempo) && tempo >= 10.0 && tempo <= 999.0 ? tempo : 120.0;
        syncOrigin = std::isfinite(origin) ? origin : 0.0;
        syncEnabled = synced;
        syncLoopFrames = std::isfinite(loopFrames) && loopFrames > 0 ? loopFrames : 0.0;
    }
    double sampleRate() const noexcept { return rate; }
    // Audio owner only: exclusive drone solo state from the block snapshot.
    int soloId() const noexcept { return blockSoloId; }
    bool soloActive() const noexcept { return blockSoloId >= 0; }
    // Engine audio owner: the loop solo currently gates every drone bus
    // (reference DroneSynth.updateOutputGain loop-solo precedence).
    void setLoopSolo(bool active) noexcept { loopSolo = active; }
    Settings& messageSettings() noexcept { return snapshot.write(); }
    void publishMessageSettings() noexcept { snapshot.publish(); }
    // Message owner only. The D ring is prepared storage: Delay::set refuses a
    // repeat-mode change or an exact count larger than the installed ring, and
    // the audio owner cannot allocate a replacement on the callback. The
    // command owner consults this mirror so an accepted edit can never leave the
    // published drone state claiming a repeat mode the runtime silently bypasses.
    bool canRenderDelay(unsigned drone, const DelaySettings& settings) const noexcept {
        if (drone >= droneCapacity || !preparedDelayValid[drone]) return false;
        const auto& preparedRing = preparedDelay[drone];
        if (settings.repeatMode != preparedRing.repeatMode) return false;
        return settings.repeatMode != DelayRepeatMode::exact || settings.repeatCount <= preparedRing.repeatCount;
    }
    // Message owner only. Distinguishes "no ring prepared yet" from "the ring
    // cannot render this setting": a state restored before prepare must keep its
    // saved D values, because prepare will size storage from the published state.
    bool delayStorageReady(unsigned drone) const noexcept {
        return drone < droneCapacity && preparedDelayValid[drone];
    }
    // Message owner only. The D settings of the ring installed by the last
    // prepare; always renderable when delayStorageReady() is true.
    bool preparedDelaySettings(unsigned drone, DelaySettings& out) const noexcept {
        if (drone >= droneCapacity || !preparedDelayValid[drone]) return false;
        out = preparedDelay[drone];
        return true;
    }
    unsigned delayReplacementState(unsigned drone) const noexcept {
        return drone < droneCapacity ? delayReplacements[drone].state.load(std::memory_order_acquire) : 0;
    }
    unsigned reverbReplacementState(unsigned drone) const noexcept {
        return drone < droneCapacity ? reverbReplacements[drone].state.load(std::memory_order_acquire) : 0;
    }
    // Message owner only. Two-phase preparation: staging builds a candidate the
    // audio owner cannot see (state 5); activation publishes it (state 1). Both
    // Delay and Reverb can be staged before either is activated so a failed
    // second candidate never exposes a rejected first one to the audio boundary.
    bool stageDelayReplacement(unsigned drone, const DelaySettings& settings) noexcept {
        if (drone >= droneCapacity) return false;
        auto& slot = delayReplacements[drone];
        if (slot.state.load(std::memory_order_acquire) != 0) return false;
        if (replacementCount >= maxPendingReplacements) return false;
        if (delayReplacementFailureForTest) { delayReplacementFailureForTest = false; return false; }
        auto* candidate = new (std::nothrow) Delay;
        if (!candidate) return false;
        // Storage size depends on sample rate and repeat count, not tempo. The
        // audio owner re-derives the synchronized read position at the real bpm
        // on its first tick after adoption.
        if (!candidate->prepare(rate, settings, 120.0)) { delete candidate; return false; }
        slot.target = settings;
        slot.candidate = candidate;
        slot.state.store(5, std::memory_order_release);
        ++replacementCount;
        return true;
    }
    bool activateDelayReplacement(unsigned drone) noexcept {
        if (drone >= droneCapacity) return false;
        auto& slot = delayReplacements[drone];
        unsigned expected = 5;
        return slot.state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel,
                                                  std::memory_order_acquire);
    }
    // Build one complete D ring off audio for a mode/count the installed ring
    // cannot render. Returns false when a candidate is already in flight for this
    // drone or preparation fails; the published ring and mirror are untouched.
    bool prepareDelayReplacement(unsigned drone, const DelaySettings& settings) noexcept {
        if (!stageDelayReplacement(drone, settings)) return false;
        if (activateDelayReplacement(drone)) return true;
        discardDelayReplacement(drone);
        return false;
    }
    // Native test-only deterministic failure seams; message owner only.
    void injectNextDelayReplacementFailureForTest() noexcept { delayReplacementFailureForTest = true; }
    void injectNextReverbReplacementFailureForTest() noexcept { reverbReplacementFailureForTest = true; }
    // Message owner only. True once the audio owner adopted the candidate.
    bool delayReplacementRetired(unsigned drone) const noexcept {
        return drone < droneCapacity && delayReplacements[drone].state.load(std::memory_order_acquire) == 3;
    }
    // Message owner only. Consume an adopted candidate and publish its settings
    // to the mirror. The previous ring is destroyed here, never on audio.
    bool commitDelayReplacement(unsigned drone, DelaySettings& out) noexcept {
        if (drone >= droneCapacity) return false;
        auto& slot = delayReplacements[drone];
        if (slot.state.load(std::memory_order_acquire) != 3) return false;
        Delay* previous = slot.candidate;
        slot.candidate = nullptr;
        out = slot.target;
        slot.state.store(0, std::memory_order_release);
        preparedDelay[drone] = out;
        preparedDelayValid[drone] = true;
        if (replacementCount) --replacementCount;
        delete previous;
        return true;
    }
    void discardDelayReplacement(unsigned drone) noexcept {
        if (drone >= droneCapacity) return;
        auto& slot = delayReplacements[drone];
        for (;;) {
            const unsigned state = slot.state.load(std::memory_order_acquire);
            if (state == 0) break;
            if (state == 2 || state == 4) { std::this_thread::yield(); continue; }
            if (state == 1 || state == 5) {
                unsigned expected = state;
                if (!slot.state.compare_exchange_strong(expected, 4, std::memory_order_acq_rel, std::memory_order_acquire)) continue;
                delete slot.candidate;
                slot.candidate = nullptr;
                slot.target = {};
                if (replacementCount) --replacementCount;
                slot.state.store(0, std::memory_order_release);
                break;
            }
            Delay* previous = slot.candidate;
            slot.candidate = nullptr;
            preparedDelay[drone] = slot.target;
            preparedDelayValid[drone] = true;
            if (replacementCount) --replacementCount;
            slot.state.store(0, std::memory_order_release);
            delete previous;
            break;
        }
    }
    // Message/prepare owner only. Cancel an unadopted candidate or retire an
    // adopted one. An adoption already in progress is bounded and completes
    // before the slot is reclaimed.
    void discardDelayReplacements() noexcept {
        for (unsigned drone = 0; drone < droneCapacity; ++drone) discardDelayReplacement(drone);
    }
    // Message owner only. Prepared convolution graph mirror and two-phase
    // replacement handoff. Reverb shape (duration/decay) changes need a fresh
    // graph; live controls (volume/mix/damp/predelay) update the active graph.
    bool effectsStoragePrepared() const noexcept { return storagePrepared; }
    bool reverbStorageReady(unsigned drone) const noexcept {
        return drone < droneCapacity && preparedReverbValid[drone];
    }
    bool canRenderReverb(unsigned drone, const ReverbSettings& settings) const noexcept {
        if (drone >= droneCapacity || !preparedReverbValid[drone]) return false;
        if (settings.engine != ReverbEngine::convolution) return false;
        const auto& prepared = preparedReverb[drone];
        return prepared.engine == ReverbEngine::convolution
            && prepared.values[2] == settings.values[2] && prepared.values[3] == settings.values[3];
    }
    bool preparedReverbSettings(unsigned drone, ReverbSettings& out) const noexcept {
        if (drone >= droneCapacity || !preparedReverbValid[drone]) return false;
        out = preparedReverb[drone];
        return true;
    }
    bool stageReverbReplacement(unsigned drone, const ReverbSettings& settings) noexcept {
        if (drone >= droneCapacity || !validReverbSettings(settings)
            || settings.engine != ReverbEngine::convolution) return false;
        auto& slot = reverbReplacements[drone];
        if (slot.state.load(std::memory_order_acquire) != 0) return false;
        if (replacementCount >= maxPendingReplacements) return false;
        if (reverbReplacementFailureForTest) { reverbReplacementFailureForTest = false; return false; }
        auto* candidate = new (std::nothrow) Reverb;
        if (!candidate) return false;
        ReverbImpulse impulse;
        if (!impulse.prepare(rate, settings, 0)
            || !candidate->prepare(rate, settings, impulse.channel(0), impulse.channel(1))) {
            delete candidate;
            return false;
        }
        slot.target = settings;
        slot.candidate = candidate;
        slot.state.store(5, std::memory_order_release);
        ++replacementCount;
        return true;
    }
    bool activateReverbReplacement(unsigned drone) noexcept {
        if (drone >= droneCapacity) return false;
        auto& slot = reverbReplacements[drone];
        unsigned expected = 5;
        return slot.state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel,
                                                  std::memory_order_acquire);
    }
    bool prepareReverbReplacement(unsigned drone, const ReverbSettings& settings) noexcept {
        if (!stageReverbReplacement(drone, settings)) return false;
        if (activateReverbReplacement(drone)) return true;
        discardReverbReplacement(drone);
        return false;
    }
    bool commitReverbReplacement(unsigned drone, ReverbSettings& out) noexcept {
        if (drone >= droneCapacity) return false;
        auto& slot = reverbReplacements[drone];
        if (slot.state.load(std::memory_order_acquire) != 3) return false;
        Reverb* previous = slot.candidate;
        slot.candidate = nullptr;
        out = slot.target;
        slot.state.store(0, std::memory_order_release);
        preparedReverb[drone] = out;
        preparedReverbValid[drone] = true;
        if (replacementCount) --replacementCount;
        delete previous;
        return true;
    }
    void discardReverbReplacement(unsigned drone) noexcept {
        if (drone >= droneCapacity) return;
        auto& slot = reverbReplacements[drone];
        for (;;) {
            const unsigned state = slot.state.load(std::memory_order_acquire);
            if (state == 0) break;
            if (state == 2 || state == 4) { std::this_thread::yield(); continue; }
            if (state == 1 || state == 5) {
                unsigned expected = state;
                if (!slot.state.compare_exchange_strong(expected, 4, std::memory_order_acq_rel, std::memory_order_acquire)) continue;
                delete slot.candidate;
                slot.candidate = nullptr;
                slot.target = {};
                if (replacementCount) --replacementCount;
                slot.state.store(0, std::memory_order_release);
                break;
            }
            Reverb* previous = slot.candidate;
            slot.candidate = nullptr;
            preparedReverb[drone] = slot.target;
            preparedReverbValid[drone] = true;
            if (replacementCount) --replacementCount;
            slot.state.store(0, std::memory_order_release);
            delete previous;
            break;
        }
    }
    void discardReverbReplacements() noexcept {
        for (unsigned drone = 0; drone < droneCapacity; ++drone) discardReverbReplacement(drone);
    }

    struct Sample { float left = 0, right = 0; };
    Sample render(std::uint64_t frame) noexcept {
        return renderInternal(frame, nullptr, 0);
    }
    // Worker/offline rendering taps the selected drone's pre-FX stereo bus on
    // the same pass as its post-FX output. No state or DSP path is duplicated.
    Sample renderWithDry(std::uint64_t frame, unsigned dryTrack, Sample& dry) noexcept {
        return renderInternal(frame, &dry, dryTrack);
    }
    // EXP ALL drone capture taps several selected drones on the same existing
    // render pass. `stemMask` bit d writes that drone's pre-FX (dry) and
    // post-FX (wet) stereo bus into the supplied arrays at index d. Inactive
    // tracks stay zero; the performed mix is bit-identical to render(frame).
    Sample renderWithStems(std::uint64_t frame, std::uint32_t stemMask,
                           float* dryLeft, float* dryRight,
                           float* wetLeft, float* wetRight) noexcept {
        return renderInternal(frame, nullptr, 0, stemMask, dryLeft, dryRight, wetLeft, wetRight);
    }
private:
    static DroneSpectralFreeze::SourceIdentity defaultFreezeSource(double sampleRate) noexcept {
        DroneSpectralFreeze::SourceIdentity id{};
        id.source = DroneSpectralFreeze::SourceKind::loop;
        id.track = 0;
        id.revision = 1;
        id.clearEpoch = 0;
        id.projectEpoch = 0;
        id.sampleRate = std::isfinite(sampleRate) && sampleRate >= 8000.0 && sampleRate <= 192000.0
            ? sampleRate : 48000.0;
        return id;
    }
    void applyFreezeSourceIdentity(const DroneSpectralFreeze::SourceIdentity& target) noexcept {
        const bool identical = freezeSourceIdentity == target;
        auto current = freezeSourceIdentity;
        if (identical) {
            // A newer serial with the same source identity is an explicit pending
            // capture invalidation; active playback deliberately keeps sounding.
            (void)spectralFreeze->sourceReplaced(target);
        } else {
            if (target.projectEpoch != current.projectEpoch) {
                spectralFreeze->projectReloaded(target.projectEpoch);
                current.projectEpoch = target.projectEpoch;
            }
            if (target.sampleRate != current.sampleRate
                && spectralFreeze->rateChanged(target.sampleRate)) {
                current.sampleRate = target.sampleRate;
            }
            if (target.source == current.source && target.track == current.track
                && target.clearEpoch != current.clearEpoch
                && spectralFreeze->sourceCleared(target.source, target.track, target.clearEpoch)) {
                current.clearEpoch = target.clearEpoch;
            }
            if (!(current == target)) (void)spectralFreeze->sourceReplaced(target);
            current = target;
        }
        freezeSourceIdentity = current;
    }
    void applyFreezeFence(const FreezeFence& next) noexcept {
        if (!spectralFreeze || !next.valid || next.serial == freezeFenceAppliedSerial) return;
        applyFreezeSourceIdentity(next.source);
        freezeFenceAppliedSerial = next.serial;
        freezeFenceAppliedSerialPublished.store(next.serial, std::memory_order_release);
    }
    void publishFreezeStatus(const DroneSpectralFreeze::Status& status) noexcept {
        freezeActivePublished.store(status.active, std::memory_order_release);
        freezePendingPublished.store(status.pending, std::memory_order_release);
        freezeFadingPublished.store(status.fading, std::memory_order_release);
        freezeMorphingPublished.store(status.morphing, std::memory_order_release);
        freezeMorphRemainingPublished.store(status.morphRemaining, std::memory_order_release);
        freezeFailedPublished.store(status.failed, std::memory_order_release);
        freezeInstallationsPublished.store(status.installations, std::memory_order_release);
        freezeAdoptedFramePublished.store(status.adoptedFrame, std::memory_order_release);
    }
    static bool stemSelected(std::uint32_t mask, unsigned track) noexcept {
        return track < droneCapacity && (mask & (std::uint32_t{1} << track)) != 0;
    }
    Sample renderInternal(std::uint64_t frame, Sample* dryOut, unsigned dryTrack,
                          std::uint32_t stemMask = 0,
                          float* stemDryLeft = nullptr, float* stemDryRight = nullptr,
                          float* stemWetLeft = nullptr, float* stemWetRight = nullptr) noexcept {
        currentFrame = frame;
        if (dryOut) *dryOut = {};
        const bool captureStems = stemMask != 0 && stemDryLeft && stemDryRight
            && stemWetLeft && stemWetRight;
        if (captureStems) {
            for (unsigned d = 0; d < droneCapacity; ++d) {
                if (!stemSelected(stemMask, d)) continue;
                stemDryLeft[d] = 0.0f; stemDryRight[d] = 0.0f;
                stemWetLeft[d] = 0.0f; stemWetRight[d] = 0.0f;
            }
        }
        if (!blockSettingsValid) return {};
        // Sequencer: one bounded pass per sample over the fixed inventory.
        for (unsigned d = 0; d < droneCapacity; ++d) {
            const auto& settings = blockSettings[d];
            auto& track = tracks[d];
            if (settings.editEpoch != track.editEpoch) {
                track.editEpoch = settings.editEpoch;
                releaseTrack(d);
                track.releasePending = false;
                fxRuntimes[d].forceApply = true;
            }
            // Hard stop (STOP ALL/reset) wins over a synchronized stop.
            if (settings.stopEpoch != track.stopEpoch) {
                track.stopEpoch = settings.stopEpoch;
                track.running = false;
                track.nextStepFrame = 0;
                // Panic must also retire long, already-releasing pads without a hard cut.
                for (auto& voice : voices) {
                    if (!voice.active || voice.track != d) continue;
                    voice.amp.noteOff();
                    voice.amp.releaseStep = std::max(voice.amp.releaseStep, 1.0 / (0.015 * rate));
                }
                track.releasePending = false;
                setStage(d, track, stageStopped);
                track.intent = settings.playing;
            }
            const bool want = settings.playing;
            if (want != track.intent) {
                track.intent = want;
                if (want) {
                    const bool inheritsStop = track.stage == stageStopping && !track.released;
                    const double target = syncEnabled ? nextGridFrame(static_cast<double>(frame)) : static_cast<double>(frame);
                    // A release still owed from an earlier synchronized stop survives a
                    // stop -> re-arm cycle: only the code below clears it, after it runs.
                    if (target > static_cast<double>(frame) + 0.5) {
                        // Re-arming during a synchronized stop must not inherit the
                        // sustained pre-stop voices: keep the retained stop release
                        // at targetFrame - 15ms even though the track is now armed.
                        if (inheritsStop) {
                            track.releasePending = true;
                            track.releaseAtFrame = track.targetFrame;
                            // Scope the owed release to the voices sounding now:
                            // setClock may have moved the grid, so the next start
                            // can precede releaseAtFrame and create newer voices.
                            track.releaseSerial = serialCounter;
                        }
                        track.targetFrame = target;
                        track.released = false;
                        track.running = false;
                        track.nextStepFrame = 0;
                        setStage(d, track, stageArmed);
                    } else {
                        // An immediate start takes over from any scheduled stop and
                        // runs a retained release now rather than dropping it.
                        if (inheritsStop || track.releasePending) releaseTrack(d);
                        track.releasePending = false;
                        track.targetFrame = target;
                        track.released = false;
                        track.running = true;
                        startTrack(d, frame, settings, stepFramesFor(settings));
                        setStage(d, track, stagePlaying);
                    }
                } else if (track.stage == stageArmed) {
                    // Cancel an armed start immediately, as _stopSynth(id) does.
                    track.running = false;
                    track.nextStepFrame = 0;
                    setStage(d, track, stageStopped);
                } else if (track.stage == stagePlaying) {
                    const double target = syncEnabled ? nextGridFrame(static_cast<double>(frame)) : static_cast<double>(frame);
                    track.targetFrame = target;
                    if (target > static_cast<double>(frame) + 0.5) {
                        track.released = false;
                        setStage(d, track, stageStopping);
                    } else {
                        track.running = false;
                        track.nextStepFrame = 0;
                        releaseTrack(d);
                        setStage(d, track, stageStopped);
                    }
                }
            }
            // A re-armed restart still owes the retained stop release so the old
            // voices end at the original boundary rather than into the new start.
            // Clearing releasePending is this release's own completion: a newer
            // synchronized stop keeps its separate `released` flag and still
            // releases every voice (including the post-re-arm start) at its own
            // target below.
            if (track.releasePending && !track.released && static_cast<double>(frame) >= track.releaseAtFrame - 0.015 * rate) {
                releaseTrackUpTo(d, track.releaseSerial);
                track.releasePending = false;
            }
            if (track.stage == stageArmed && static_cast<double>(frame) + 0.5 >= track.targetFrame) {
                track.running = true;
                startTrack(d, frame, settings, stepFramesFor(settings));
                setStage(d, track, stagePlaying);
            }
            // Keep sounding through a synchronized stop until the reference's
            // 15ms-before-grid release; an armed track stays silent.
            const bool sounding = track.stage == stagePlaying || (track.stage == stageStopping && !track.released);
            if (track.running && sounding) {
                const double stepFrames = stepFramesFor(settings);
                unsigned guard = 0;
                while (static_cast<double>(frame) + 0.5 >= track.nextStepFrame && guard++ < 4) {
                    triggerStep(d, track, settings, stepFrames);
                    track.nextStepFrame += stepFrames;
                }
            }
            if (track.stage == stageStopping) {
                if (!track.released && static_cast<double>(frame) >= track.targetFrame - 0.015 * rate) {
                    releaseTrack(d);
                    track.released = true;
                }
                if (static_cast<double>(frame) + 0.5 >= track.targetFrame) {
                    track.running = false;
                    track.nextStepFrame = 0;
                    setStage(d, track, stageStopped);
                }
            }
            // Slow, bounded analog drift: one cheap update every 64 samples.
            if ((frame & 63u) == 0) {
                track.driftPhase += 64.0 / rate * 0.07;
                if (track.driftPhase >= 1) track.driftPhase -= 1;
            }
        }
        // The direct sum keeps the accepted analog slice's arithmetic exactly
        // when no chain is active.
        if (!blockFxActive) {
            double left = 0, right = 0, dryLeft = 0, dryRight = 0;
            std::array<double, droneCapacity> stemLeft, stemRight;
            if (captureStems) { stemLeft.fill(0.0); stemRight.fill(0.0); }
            for (auto& voice : voices) {
                if (!voice.active) continue;
                const auto& settings = blockSettings[voice.track];
                double out = voiceSample(voice, settings, frame);
                out *= settings.muted ? 0.0 : static_cast<double>(settings.volume);
                if (loopSolo || (blockSoloId >= 0 && blockSoloId != static_cast<int>(voice.track))) out = 0.0;
                left += out * voice.leftGain;
                right += out * voice.rightGain;
                if (dryOut && voice.track == dryTrack) {
                    dryLeft += out * voice.leftGain;
                    dryRight += out * voice.rightGain;
                }
                if (captureStems && stemSelected(stemMask, voice.track)) {
                    stemLeft[voice.track] += out * voice.leftGain;
                    stemRight[voice.track] += out * voice.rightGain;
                }
                if (!voice.amp.active()) voice.active = false;
            }
            mixStealFades([&](unsigned d, double l, double r) {
                left += l;
                right += r;
                if (dryOut && d == dryTrack) { dryLeft += l; dryRight += r; }
                if (captureStems && stemSelected(stemMask, d)) { stemLeft[d] += l; stemRight[d] += r; }
            });
            if (freezeAudible && spectralFreeze) {
                const auto spectral = spectralFreeze->next();
                const auto& s0 = blockSettings[0];
                if (!s0.muted && !loopSolo && (blockSoloId < 0 || blockSoloId == 0)) {
                    const double gain = static_cast<double>(s0.volume);
                    const double fl = static_cast<double>(spectral.left) * gain;
                    const double fr = static_cast<double>(spectral.right) * gain;
                    left += fl; right += fr;
                    if (dryOut && dryTrack == 0) { dryLeft += fl; dryRight += fr; }
                    if (captureStems && stemSelected(stemMask, 0)) { stemLeft[0] += fl; stemRight[0] += fr; }
                }
            }
            if (dryOut) *dryOut = {static_cast<float>(dryLeft), static_cast<float>(dryRight)};
            if (captureStems) {
                for (unsigned d = 0; d < droneCapacity; ++d) {
                    if (!stemSelected(stemMask, d)) continue;
                    const float l = static_cast<float>(stemLeft[d]);
                    const float r = static_cast<float>(stemRight[d]);
                    stemDryLeft[d] = l; stemDryRight[d] = r;
                    stemWetLeft[d] = l; stemWetRight[d] = r;
                }
            }
            return {static_cast<float>(left), static_cast<float>(right)};
        }
        std::array<Sample, droneCapacity> droneBus{};
        for (auto& voice : voices) {
            if (!voice.active) continue;
            const auto& settings = blockSettings[voice.track];
            double out = voiceSample(voice, settings, frame);
            out *= settings.muted ? 0.0 : static_cast<double>(settings.volume);
            if (loopSolo || (blockSoloId >= 0 && blockSoloId != static_cast<int>(voice.track))) out = 0.0;
            auto& bus = droneBus[voice.track];
            bus.left += static_cast<float>(out * voice.leftGain);
            bus.right += static_cast<float>(out * voice.rightGain);
            if (!voice.amp.active()) voice.active = false;
        }
        mixStealFades([&](unsigned d, double l, double r) {
            droneBus[d].left += static_cast<float>(l);
            droneBus[d].right += static_cast<float>(r);
        });
        if (freezeAudible && spectralFreeze) {
            const auto spectral = spectralFreeze->next();
            const auto& s0 = blockSettings[0];
            if (!s0.muted && !loopSolo && (blockSoloId < 0 || blockSoloId == 0)) {
                const double gain = static_cast<double>(s0.volume);
                droneBus[0].left += static_cast<float>(static_cast<double>(spectral.left) * gain);
                droneBus[0].right += static_cast<float>(static_cast<double>(spectral.right) * gain);
            }
        }
        // Each drone's chain processes only its own bus, then the buses sum.
        float left = 0, right = 0;
        for (unsigned d = 0; d < droneCapacity; ++d) {
            if (dryOut && d == dryTrack) *dryOut = droneBus[d];
            if (captureStems && stemSelected(stemMask, d)) {
                stemDryLeft[d] = droneBus[d].left;
                stemDryRight[d] = droneBus[d].right;
            }
            auto processed = processFx(d, droneBus[d]);
            // Solo/loop-solo gates the complete track bus after FX (reference
            // output gain) so a previously enabled delay/reverb tail cannot leak
            // an excluded drone's audio. Mute already resets and returns silence.
            if (loopSolo || (blockSoloId >= 0 && blockSoloId != static_cast<int>(d))) processed = {};
            if (captureStems && stemSelected(stemMask, d)) {
                stemWetLeft[d] = processed.left;
                stemWetRight[d] = processed.right;
            }
            left += processed.left;
            right += processed.right;
        }
        // Keep one bounded bus stage: substantial dry tone, gentle saturation.
        return {left, right};
    }
public:
    // Audio owner diagnostics for focused tests.
    unsigned activeVoices(unsigned track = droneCapacity) const noexcept {
        unsigned count = 0;
        for (const auto& voice : voices)
            if (voice.active && (track >= droneCapacity || voice.track == track)) ++count;
        return count;
    }
    unsigned activeStep(unsigned track) const noexcept { return tracks[track].stepIndex; }
    bool trackRunning(unsigned track) const noexcept { return tracks[track].running; }
    // Audio-published transport stage (0 stopped, 1 armed, 2 playing, 3 stopping)
    // for the message-owned UI snapshot.
    unsigned stage(unsigned track) const noexcept {
        return track < droneCapacity ? stageAtomics[track].load(std::memory_order_acquire) : 0u;
    }

private:
    // One in-flight D ring handoff per drone. state: 0 free, 1 pending,
    // 2 audio adopting, 3 adopted (message may destroy the old ring), 5 staged.
    struct DelayReplacement {
        std::atomic<unsigned> state{0};
        Delay* candidate = nullptr;
        DelaySettings target{};
    };
    // One in-flight B convolution graph handoff per drone, same states.
    struct ReverbReplacement {
        std::atomic<unsigned> state{0};
        Reverb* candidate = nullptr;
        ReverbSettings target{};
    };
    // Per-drone FX state. Every owner is prepared off audio in prepareFx(); the
    // callback only calls set/process/reset, all of which are fixed-work and
    // allocation-free once prepared.
    struct FxRuntime {
        Equalizer equalizer; bool eqReady = false;
        Compressor compressor; bool compReady = false;
        std::array<Drive, 3> drives{}; std::array<bool, 3> drivesReady{};
        Delay delay; bool delayReady = false; double delayBpm = -1;
        Reverb reverb; bool reverbReady = false; bool reverbActive = false;
        Dusk dusk; bool duskReady = false;
        ZigZ zigZ; bool zigZReady = false;
        Griz griz; bool grizReady = false;
        std::uint32_t revision = 0xffffffffu;
        SignalChain appliedChain{{}, 0};
        bool forceApply = false, prepared = false, muted = false;
    };
    static bool fxChainActive(const DroneFxSettings& fx) noexcept {
        const auto& chain = fx.chain;
        if (!chain.size) return false;
        return (chain.contains('Q') && fx.equalizer.enabled)
            || (chain.contains('C') && fx.compressor.enabled)
            || (chain.contains('D') && fx.delay.enabled)
            || (chain.contains('B') && fx.reverb.enabled)
            || (chain.contains('K') && fx.dusk.enabled)
            || (chain.contains('Z') && fx.zigZ.enabled)
            || (chain.contains('G') && fx.griz.enabled)
            || (chain.contains('T') && fx.drives[0].enabled)
            || (chain.contains('O') && fx.drives[1].enabled)
            || (chain.contains('F') && fx.drives[2].enabled);
    }
    static void resetFxStages(FxRuntime& runtime) noexcept {
        runtime.equalizer.reset();
        runtime.compressor.reset();
        for (auto& drive : runtime.drives) drive.reset();
        runtime.delay.reset();
        if (runtime.reverbReady) runtime.reverb.reset();
        runtime.dusk.reset();
        runtime.zigZ.reset();
        runtime.griz.reset();
        runtime.reverbActive = false;
    }
    void prepareFx() noexcept {
        const Settings& current = snapshot.read();
        for (unsigned d = 0; d < droneCapacity; ++d) {
            auto& runtime = fxRuntimes[d];
            const auto& fx = current[d].fx;
            {
                // Retire any previous convolution graph on this prepare thread
                // before conditionally installing the next one.
                Reverb fresh;
                runtime.reverb.adopt(fresh);
            }
            runtime.eqReady = runtime.equalizer.prepare(rate, fx.equalizer.values);
            runtime.compReady = runtime.compressor.prepare(rate, fx.compressor.values);
            for (unsigned k = 0; k < 3; ++k)
                runtime.drivesReady[k] = runtime.drives[k].prepare(rate, static_cast<DriveKind>(k), fx.drives[k]);
            runtime.delayReady = runtime.delay.prepare(rate, fx.delay, bpm);
            // The message owner's mirror of the ring just installed. Kept in
            // step with the actual prepare result so a failed preparation can
            // never authorize a live edit either.
            preparedDelay[d] = fx.delay;
            preparedDelayValid[d] = runtime.delayReady;
            runtime.delayBpm = bpm;
            runtime.reverbReady = false;
            preparedReverbValid[d] = false;
            const bool needReverb = fx.chain.contains('B') && fx.reverb.enabled;
            if (needReverb && fx.reverb.engine == ReverbEngine::convolution) {
                ReverbImpulse impulse;
                if (impulse.prepare(rate, fx.reverb, 0)
                    && runtime.reverb.prepare(rate, fx.reverb, impulse.channel(0), impulse.channel(1))) {
                    runtime.reverbReady = true;
                    preparedReverb[d] = fx.reverb;
                    preparedReverbValid[d] = true;
                }
            }
            runtime.reverbActive = runtime.reverbReady && fx.chain.contains('B') && fx.reverb.enabled;
            runtime.duskReady = runtime.dusk.prepare(rate, fx.dusk);
            runtime.zigZReady = runtime.zigZ.prepare(rate, fx.zigZ);
            runtime.grizReady = runtime.griz.prepare(rate, fx.griz);
            runtime.appliedChain = fx.chain;
            runtime.revision = fx.revision;
            runtime.forceApply = false;
            runtime.prepared = true;
        }
    }
    void serviceReverbReplacements() noexcept {
        for (unsigned d = 0; d < droneCapacity; ++d) {
            auto& slot = reverbReplacements[d];
            unsigned expected = 1;
            if (!slot.state.compare_exchange_strong(expected, 2, std::memory_order_acq_rel,
                                                    std::memory_order_acquire)) continue;
            Reverb* incoming = slot.candidate;
            auto& runtime = fxRuntimes[d];
            runtime.reverb.adopt(*incoming);
            runtime.reverbReady = true;
            runtime.reverbActive = false;
            runtime.revision = 0xffffffffu;
            runtime.forceApply = true;
            slot.state.store(3, std::memory_order_release);
        }
    }
    // Audio owner only. A prepared replacement is fully built off audio; this
    // swaps it in with noexcept moves only. The old ring travels back inside the
    // candidate for the message owner to destroy.
    void serviceDelayReplacements() noexcept {
        for (unsigned d = 0; d < droneCapacity; ++d) {
            auto& slot = delayReplacements[d];
            unsigned expected = 1;
            if (!slot.state.compare_exchange_strong(expected, 2, std::memory_order_acq_rel, std::memory_order_acquire)) continue;
            Delay* incoming = slot.candidate;
            auto& runtime = fxRuntimes[d];
            runtime.delay.adopt(*incoming);
            runtime.delayReady = true;
            runtime.delayBpm = -1;
            slot.state.store(3, std::memory_order_release);
        }
    }
    // Audio owner only. Applies one complete published chain edit, then drops
    // the state of stages the new chain no longer uses so bypass/clear cannot
    // leave an old tail behind.
    void applyFxSettings(unsigned d, const DroneFxSettings& fx) noexcept {
        auto& runtime = fxRuntimes[d];
        if (runtime.eqReady) (void)runtime.equalizer.configure(fx.equalizer.values);
        if (runtime.compReady) (void)runtime.compressor.setTargets(fx.compressor.values);
        for (unsigned k = 0; k < 3; ++k)
            if (runtime.drivesReady[k]) (void)runtime.drives[k].set(fx.drives[k]);
        if (runtime.delayReady) {
            auto next = fx.delay;
            if (!fx.chain.contains('D')) next.enabled = false;
            const bool wasEnabled = runtime.delay.settings().enabled;
            if (!runtime.delay.set(next, bpm)) {
                // A mode/capacity change needs a freshly prepared ring, which this
                // owner cannot allocate on the callback. Keep the old runtime but
                // guarantee at least an honest bypass instead of stale wet output.
                auto bypass = runtime.delay.settings();
                bypass.enabled = false;
                (void)runtime.delay.set(bypass, bpm);
            }
            runtime.delayBpm = bpm;
            if (!wasEnabled && runtime.delay.settings().enabled) runtime.delay.armFirstEchoFade();
        }
        runtime.reverbActive = false;
        if (runtime.reverbReady) {
            auto next = fx.reverb;
            const bool used = fx.chain.contains('B') && fx.reverb.enabled;
            if (!used) next.enabled = false;
            if (!runtime.reverb.set(next)) {
                // Only a prepared convolution shape can run. A changed shape the
                // audio owner was not handed stays honestly bypassed and clears
                // stale tail state instead of processing mismatched coefficients.
                auto bypass = runtime.reverb.settings();
                bypass.enabled = false;
                (void)runtime.reverb.set(bypass);
                runtime.reverb.reset();
            } else if (!used) {
                // Disabled or absent from the chain: clear convolution/predelay
                // history so a later enable starts with a fresh tail.
                runtime.reverb.reset();
            } else {
                runtime.reverbActive = true;
            }
        }
        if (runtime.duskReady) (void)runtime.dusk.set(fx.dusk);
        if (runtime.zigZReady) (void)runtime.zigZ.set(fx.zigZ);
        if (runtime.grizReady) (void)runtime.griz.set(fx.griz);
        const bool eqUsed = fx.chain.contains('Q') && fx.equalizer.enabled;
        const bool compUsed = fx.chain.contains('C') && fx.compressor.enabled;
        const bool delayUsed = fx.chain.contains('D') && runtime.delay.settings().enabled;
        const bool duskUsed = fx.chain.contains('K') && fx.dusk.enabled;
        const bool zigZUsed = fx.chain.contains('Z') && fx.zigZ.enabled;
        const bool grizUsed = fx.chain.contains('G') && fx.griz.enabled;
        if (!eqUsed) runtime.equalizer.reset();
        if (!compUsed) runtime.compressor.reset();
        for (unsigned k = 0; k < 3; ++k) {
            const char code = driveCodes[k];
            if (!(fx.chain.contains(code) && fx.drives[k].enabled)) runtime.drives[k].reset();
        }
        if (!delayUsed && runtime.delayReady) {
            auto bypass = runtime.delay.settings();
            bypass.enabled = false;
            (void)runtime.delay.set(bypass, bpm);
            runtime.delay.reset();
        }
        if (!duskUsed) runtime.dusk.reset();
        if (!zigZUsed) runtime.zigZ.reset();
        if (!grizUsed) runtime.griz.reset();
        runtime.appliedChain = fx.chain;
    }
    Sample processFx(unsigned d, Sample input) noexcept {
        auto& runtime = fxRuntimes[d];
        if (!runtime.prepared) return input;
        const auto& settings = blockSettings[d];
        // An independent drone mute silences its whole bus. Drop the chain state
        // once so unmuting starts clean instead of replaying a stale filter tail.
        if (settings.muted) {
            if (!runtime.muted) { runtime.muted = true; resetFxStages(runtime); }
            return {};
        }
        if (runtime.muted) { runtime.muted = false; runtime.forceApply = true; }
        const auto& fx = settings.fx;
        if (runtime.forceApply || fx.revision != runtime.revision) {
            applyFxSettings(d, fx);
            runtime.revision = fx.revision;
            runtime.forceApply = false;
        }
        if (!fx.chain.size || !blockFxEnabled[d]) return input;
        float left = input.left, right = input.right;
        for (const char code : fx.chain.text()) {
            if (code == 'Q' && fx.equalizer.enabled && runtime.eqReady) {
                runtime.equalizer.process(&left, &right, &left, &right, 1);
            } else if (code == 'C' && fx.compressor.enabled && runtime.compReady) {
                runtime.compressor.process(&left, &right, 2, &left, &right, 1);
            } else if (code == 'D' && fx.delay.enabled && runtime.delayReady) {
                // Keep a synchronized delay aligned with the current tempo; the
                // kernel keeps its own smoothed read position.
                if (runtime.delayBpm != bpm) {
                    (void)runtime.delay.set(runtime.delay.settings(), bpm);
                    runtime.delayBpm = bpm;
                }
                runtime.delay.tick(left, right, left, right);
            } else if (code == 'B' && runtime.reverbActive && runtime.reverbReady) {
                runtime.reverb.tick(left, right, left, right);
            } else if (code == 'K' && fx.dusk.enabled && runtime.duskReady) {
                const float inLeft[1]{left}, inRight[1]{right}; float outLeft[1]{}, outRight[1]{};
                if (runtime.dusk.process(std::span<const float>(inLeft, 1), std::span<const float>(inRight, 1),
                        std::span<float>(outLeft, 1), std::span<float>(outRight, 1))) {
                    left = outLeft[0]; right = outRight[0];
                }
            } else if (code == 'Z' && fx.zigZ.enabled && runtime.zigZReady) {
                const float inLeft[1]{left}, inRight[1]{right}; float outLeft[1]{}, outRight[1]{};
                if (runtime.zigZ.process(std::span<const float>(inLeft, 1), std::span<const float>(inRight, 1),
                        std::span<float>(outLeft, 1), std::span<float>(outRight, 1))) {
                    left = outLeft[0]; right = outRight[0];
                }
            } else if (code == 'G' && fx.griz.enabled && runtime.grizReady) {
                const float inLeft[1]{left}, inRight[1]{right}; float outLeft[1]{}, outRight[1]{};
                if (runtime.griz.process(std::span<const float>(inLeft, 1), std::span<const float>(inRight, 1),
                        std::span<float>(outLeft, 1), std::span<float>(outRight, 1))) {
                    left = outLeft[0]; right = outRight[0];
                }
            } else {
                for (unsigned k = 0; k < 3; ++k) {
                    if (code != driveCodes[k] || !fx.drives[k].enabled || !runtime.drivesReady[k]) continue;
                    const auto out = runtime.drives[k].tick(left, right);
                    left = out[0]; right = out[1];
                }
            }
        }
        return {left, right};
    }
    // Reference transport stages (droneSynth.js togglePlay/_startSynth/_stopSynth).
    // The message owner only toggles the desired `playing` flag; the audio owner
    // derives armed/playing/stopping with sample-accurate grid boundaries and
    // publishes the stage for the UI snapshot.
    enum Stage : std::uint8_t { stageStopped = 0, stageArmed = 1, stagePlaying = 2, stageStopping = 3 };
    struct TrackState {
        bool running = false;
        std::uint32_t editEpoch = 0;
        unsigned stepIndex = 0;
        double nextStepFrame = 0;
        double driftPhase = 0;
        double stolenLeft = 0, stolenRight = 0;
        unsigned fadeRemaining = 0;
        Stage stage = stageStopped;
        bool intent = false;      // Last observed settings.playing.
        double targetFrame = 0;    // Grid boundary for an armed start or scheduled stop.
        bool released = false;    // Stopping already released the voices.
        bool releasePending = false; // Armed restart still owes the retained stop release.
        double releaseAtFrame = 0;    // Retained stop boundary for that release.
        std::uint64_t releaseSerial = 0; // Newest voice serial that release may cut.
        std::uint32_t stopEpoch = 0;
    };
    double stepFramesFor(const DroneRenderSettings& s) const noexcept {
        const double rateValue = s.rate > 0 && std::isfinite(s.rate) ? static_cast<double>(s.rate) : 8.0;
        return (60.0 / bpm) * (4.0 / rateValue) * rate;
    }
    // Reference SyncManager.getNextGridTime: one shared master-loop boundary at
    // least 30ms ahead. Falls back to "now" without a usable grid.
    double nextGridFrame(double frame) const noexcept {
        if (!syncEnabled || !(syncLoopFrames > 0)) return frame;
        const double lead = 0.03 * rate;
        const double steps = std::max(0.0, std::ceil((frame + lead - syncOrigin) / syncLoopFrames));
        return syncOrigin + steps * syncLoopFrames;
    }
    void setStage(unsigned d, TrackState& track, Stage stage) noexcept {
        if (track.stage == stage) return;
        track.stage = stage;
        stageAtomics[d].store(static_cast<unsigned>(stage), std::memory_order_release);
    }
    void startTrack(unsigned d, std::uint64_t frame, const DroneRenderSettings& settings, double framesPerStep) noexcept {
        auto& track = tracks[d];
        const unsigned steps = std::clamp<unsigned>(settings.stepsCount, 1, droneStepCapacity);
        if (syncEnabled) {
            // Reference phase: round the elapsed grid steps, then play the
            // current step immediately (the source starts at the target time).
            const double elapsed = static_cast<double>(frame) - syncOrigin;
            const auto index = static_cast<long long>(std::llround(elapsed / std::max(1.0, framesPerStep)));
            track.nextStepFrame = static_cast<double>(frame);
            track.stepIndex = static_cast<unsigned>(((index % static_cast<long long>(steps)) + static_cast<long long>(steps)) % static_cast<long long>(steps));
        } else {
            track.nextStepFrame = static_cast<double>(frame);
            track.stepIndex = 0;
        }
    }
    void triggerStep(unsigned d, TrackState& track, const DroneRenderSettings& settings, double framesPerStep) noexcept {
        const unsigned steps = std::clamp<unsigned>(settings.stepsCount, 1, droneStepCapacity);
        const unsigned index = track.stepIndex % steps;
        const float pitch = std::clamp(settings.steps[index], 0.0f, 1.0f);
        const float gate = settings.gates[index];
        const float velocity = std::clamp(settings.vels[index], 0.0f, 1.0f);
        if (gate > 0.5f && velocity > 0.01f) {
            const double semitone = (static_cast<double>(pitch) - 0.5) * 24.0;
            const double frequency = droneFrequency(settings.scale, 36.0 + semitone);
            const bool downbeat = index % 4 == 0;
            const double accent = (downbeat ? 1.2 : 0.8) * static_cast<double>(velocity);
            triggerVoice(d, frequency, framesPerStep / rate, accent);
        }
        track.stepIndex = (index + 1) % steps;
    }
    // A replacement may have a different pan or even belong to another
    // drone. Fade the displaced sample on its original bus, before FX.
    bool fadingSteals = false;
    unsigned fadeFrames = 1;
    void retireVoice(const DroneVoice& voice) noexcept {
        auto& t = tracks[voice.track];
        const double remaining = static_cast<double>(t.fadeRemaining) / fadeFrames;
        t.stolenLeft = t.stolenLeft * remaining + voice.lastSample * voice.leftGain;
        t.stolenRight = t.stolenRight * remaining + voice.lastSample * voice.rightGain;
        t.fadeRemaining = fadeFrames;
        fadingSteals = true;
    }
    template<class Mix>
    void mixStealFades(Mix mix) noexcept {
        if (!fadingSteals) return;
        fadingSteals = false;
        for (unsigned d = 0; d < droneCapacity; ++d) {
            auto& t = tracks[d];
            if (!t.fadeRemaining) continue;
            const auto& settings = blockSettings[d];
            if (settings.muted || loopSolo || (blockSoloId >= 0 && blockSoloId != static_cast<int>(d))) {
                t.fadeRemaining = 0;
                continue;
            }
            const double gain = static_cast<double>(settings.volume) * t.fadeRemaining / fadeFrames;
            mix(d, t.stolenLeft * gain, t.stolenRight * gain);
            if (--t.fadeRemaining) fadingSteals = true;
        }
    }
    DroneVoice* allocateVoice(unsigned track) noexcept {
        unsigned owned = 0;
        DroneVoice* oldestOwned = nullptr;
        for (auto& voice : voices) {
            if (!voice.active || voice.track != track) continue;
            ++owned;
            if (!oldestOwned || voice.serial < oldestOwned->serial) oldestOwned = &voice;
        }
        if (owned >= droneVoicesPerTrack && oldestOwned) return oldestOwned;
        for (auto& voice : voices) if (!voice.active) return &voice;
        DroneVoice* oldest = nullptr;
        for (auto& voice : voices) if (!oldest || voice.serial < oldest->serial) oldest = &voice;
        return oldest;
    }
    void triggerVoice(unsigned track, double frequency, double durationSeconds, double accent) noexcept {
        DroneVoice* voice = allocateVoice(track);
        if (!voice) return;
        const auto& settings = blockSettings[track];
        const double sr = rate;
        if (voice->active) retireVoice(*voice);
        *voice = DroneVoice{};
        voice->active = true;
        voice->track = track;
        voice->serial = ++serialCounter;
        voice->targetFrequency = std::max(1.0, frequency);
        voice->frequency = voice->targetFrequency;
        if (settings.glide > 0.001f && lastFrequency[track] > 0) {
            voice->frequency = lastFrequency[track];
            const double glideSeconds = std::max(0.005, static_cast<double>(settings.glide) * std::max(0.01, durationSeconds));
            voice->glideCoefficient = 1.0 - std::exp(-1.0 / (glideSeconds * sr));
        } else {
            voice->glideCoefficient = 1.0;
        }
        lastFrequency[track] = voice->targetFrequency;
        voice->releaseFrame = currentFrame + static_cast<std::uint64_t>(std::max(1.0, durationSeconds * sr));
        voice->amp.configure(settings.attack, settings.decay, settings.sustain, settings.release, sr);
        voice->amp.noteOn();
        voice->pitchEnvelope = settings.punch;
        voice->pitchEnvelopeCoefficient = std::exp(-1.0 / (0.05 * sr));
        voice->filterEnvelope = 1.0;
        voice->filterEnvelopeCoefficient = std::exp(-1.0 / (std::max(0.02f, settings.decay) * sr * 0.5));
        voice->vibratoPhase = 0;
        voice->lfoPhase = 0;
        voice->detune1 = static_cast<double>(settings.detune) + randomDetune();
        voice->detune2 = randomDetune();
        voice->detune3 = 8.0 + static_cast<double>(settings.unison) * 14.0;
        const double pan = std::clamp(static_cast<double>(settings.pan) + randomPan(), -1.0, 1.0);
        const double angle = (pan + 1.0) * dronePi / 4.0;
        voice->leftGain = std::cos(angle);
        voice->rightGain = std::sin(angle);
        const unsigned overlap = activeVoices(track);
        voice->amplitude = 0.20 * accent / std::sqrt(static_cast<double>(std::max(1u, overlap)));
    }
    double randomDetune() noexcept {
        randomState ^= randomState >> 12; randomState ^= randomState << 25; randomState ^= randomState >> 27;
        return (static_cast<double>(randomState * 2685821657736338717ull) / 18446744073709551615.0 - 0.5) * 15.0;
    }
    double randomPan() noexcept {
        randomState ^= randomState >> 12; randomState ^= randomState << 25; randomState ^= randomState >> 27;
        return (static_cast<double>(randomState * 2685821657736338717ull) / 18446744073709551615.0 - 0.5) * 0.6;
    }
    static double wrap01(double x) noexcept { return x - std::floor(x); }
    static double polyBlep(double t, double dt) noexcept {
        if (dt <= 0) return 0;
        if (t < dt) { const double x = t / dt; return x + x - x * x - 1.0; }
        if (t > 1.0 - dt) { const double x = (t - 1.0) / dt; return x * x + x + x + 1.0; }
        return 0;
    }
    static double oscillator(double& phase, double increment, std::uint8_t type) noexcept {
        phase += increment;
        phase -= std::floor(phase);
        switch (type) {
            case 0: return std::sin(phase * 2.0 * dronePi);
            case 1: return 1.0 - 4.0 * std::abs(phase - 0.5);
            case 2: return 2.0 * phase - 1.0 - polyBlep(phase, increment);
            case 3: {
                const double square = phase < 0.5 ? 1.0 : -1.0;
                return square + polyBlep(phase, increment) - polyBlep(wrap01(phase + 0.5), increment);
            }
            default: {
                constexpr double pulseWidth = 0.35;
                const double pulse = phase < pulseWidth ? 1.0 : -1.0;
                return pulse + polyBlep(phase, increment) - polyBlep(wrap01(phase + 1.0 - pulseWidth), increment);
            }
        }
    }
    double voiceSample(DroneVoice& v, const DroneRenderSettings& s, std::uint64_t frame) noexcept {
        const double sr = rate;
        // Glide towards the target note.
        v.frequency += (v.targetFrequency - v.frequency) * v.glideCoefficient;
        // Pitch envelope (percussive "punch") decays quickly.
        v.pitchEnvelope *= v.pitchEnvelopeCoefficient;
        const double base = std::max(1.0, v.frequency + v.pitchEnvelope);
        // Vibrato and slow analog drift, both bounded.
        v.vibratoPhase += static_cast<double>(s.vibratoRate) / sr;
        if (v.vibratoPhase >= 1) v.vibratoPhase -= 1;
        const double vibrato = s.vibratoDepth > 0 ? std::sin(v.vibratoPhase * 2.0 * dronePi) * static_cast<double>(s.vibratoDepth) * 0.02 : 0.0;
        const double drift = std::sin(tracks[v.track].driftPhase * 2.0 * dronePi) * 3.0;
        const double detuneScale = 1.0 + vibrato + drift / 1200.0;
        const double inc1 = base * std::exp2((v.detune1 * detuneScale) / 1200.0) / sr;
        const double inc2 = base * std::exp2((v.detune2 * detuneScale) / 1200.0) / sr;
        const double incSub = base * 0.5 / sr;
        const double incUni = base * std::exp2((-v.detune3 * detuneScale) / 1200.0) / sr;
        const double osc1 = oscillator(v.phase1, inc1, s.osc1Type);
        const double osc2 = oscillator(v.phase2, inc2, s.osc2Type);
        const double sub = oscillator(v.phaseSub, incSub, s.subType);
        const double uni = oscillator(v.phaseUni, incUni, s.osc2Type);
        const double noise = v.nextNoise(s.noiseType);
        double mix = osc1 * 0.5 + osc2 * 0.5 + uni * static_cast<double>(s.unison) * 0.4
                   + sub * static_cast<double>(s.subMix) + noise * static_cast<double>(s.noiseMix);
        mix += osc2 * osc1 * static_cast<double>(s.fmAmount) * 0.02;
        // Filter envelope and LFO modulation of cutoff.
        v.filterEnvelope *= v.filterEnvelopeCoefficient;
        v.lfoPhase += static_cast<double>(s.lfoRate) / sr;
        v.lfoPhase -= std::floor(v.lfoPhase);
        // Reference safeFilterLfoDepth: clamp the sweep against the base cutoff so
        // the instantaneous cutoff never collapses to ~0 Hz (a degenerate filter
        // clicks and drops out on every LFO cycle). Depth stays in Hz.
        const double lfoCutoff = std::max(30.0, static_cast<double>(s.cutoff));
        const double maxLfoDepth = std::max(0.0, lfoCutoff - 30.0);
        const double lfoDepth = std::clamp(static_cast<double>(s.lfoDepth), -maxLfoDepth, maxLfoDepth);
        const double lfo = lfoDepth != 0.0 ? std::sin(v.lfoPhase * 2.0 * dronePi) * lfoDepth : 0.0;
        const double cutoff = static_cast<double>(s.cutoff) + static_cast<double>(s.envMod) * v.filterEnvelope + lfo;
        const double q = 0.6 + static_cast<double>(s.resonance) * 0.12;
        double filtered = v.filter.process(mix, cutoff, q, s.filterType, sr);
        // Bounded drive with makeup compensation.
        const double drive = static_cast<double>(s.drive);
        if (drive > 0) {
            const double gain = 1.0 + drive * 0.08;
            filtered = DroneFilter::saturate(filtered * gain) / (1.0 + drive * 0.02);
        }
        const double envelope = v.amp.tick();
        if (frame >= v.releaseFrame) v.amp.noteOff();
        v.lastSample = filtered * envelope * v.amplitude;
        return v.lastSample;
    }
    void releaseTrack(unsigned track) noexcept {
        for (auto& voice : voices) if (voice.active && voice.track == track) voice.amp.noteOff();
    }
    // Retained stop release: only the voices that existed when it was armed. A
    // start at a recomputed grid target (loop length/origin changed between the
    // stop and the re-arm) has a newer serial and must survive it.
    void releaseTrackUpTo(unsigned track, std::uint64_t serial) noexcept {
        for (auto& voice : voices)
            if (voice.active && voice.track == track && voice.serial <= serial) voice.amp.noteOff();
    }

    // Two candidates allow one drone's Delay and Reverb to be staged together
    // without opening an unbounded allocation window.
    static constexpr unsigned maxPendingReplacements = 2;
    double rate = 48000.0, bpm = 120.0, syncOrigin = 0;
    double syncLoopFrames = 0;
    bool syncEnabled = false, blockSettingsValid = false, blockFxActive = false;
    std::array<bool, droneCapacity> blockFxEnabled{};
    int blockSoloId = -1;
    bool loopSolo = false;
    std::uint64_t currentFrame = 0, serialCounter = 0;
    std::uint64_t randomState = 0x2545f4914f6cdd1dull;
    Settings blockSettings{};
    std::array<DroneVoice, droneVoiceCapacity> voices{};
    std::array<TrackState, droneCapacity> tracks{};
    std::array<std::atomic<unsigned>, droneCapacity> stageAtomics{};
    std::array<double, droneCapacity> lastFrequency{};
    std::array<FxRuntime, droneCapacity> fxRuntimes{};
    // Message-owner mirror of the D storage installed by the last prepare. Only
    // the thread that runs prepare() writes it; the audio owner never touches it.
    std::array<DelaySettings, droneCapacity> preparedDelay{};
    std::array<bool, droneCapacity> preparedDelayValid{};
    std::array<ReverbSettings, droneCapacity> preparedReverb{};
    std::array<bool, droneCapacity> preparedReverbValid{};
    std::array<DelayReplacement, droneCapacity> delayReplacements{};
    std::array<ReverbReplacement, droneCapacity> reverbReplacements{};
    bool delayReplacementFailureForTest = false, reverbReplacementFailureForTest = false;
    unsigned replacementCount = 0; // Message-owned; bounded candidate budget.
    // True once prepare() has installed the audio generation's effects storage
    // from the published state. False before the first prepare: a restored
    // D/B setting then stays intact so prepare can size from it instead of
    // refusing it against unbuilt storage.
    bool storagePrepared = false;
    std::unique_ptr<DroneSpectralFreeze> spectralFreeze;
    DroneSpectralFreeze::SourceIdentity freezeSourceIdentity{};
    std::uint64_t freezeFenceAppliedSerial = 0;
    std::atomic<std::uint64_t> freezeFenceAppliedSerialPublished{0};
    std::atomic<bool> spectralWorkerRequested{false};
    std::atomic<bool> freezeActivePublished{false};
    std::atomic<bool> freezePendingPublished{false};
    std::atomic<bool> freezeFadingPublished{false};
    std::atomic<bool> freezeMorphingPublished{false};
    std::atomic<unsigned> freezeMorphRemainingPublished{0};
    std::atomic<bool> freezeFailedPublished{false};
    std::atomic<std::uint64_t> freezeInstallationsPublished{0};
    std::atomic<std::uint64_t> freezeAdoptedFramePublished{0};
    std::atomic<std::uint64_t> freezeRejectedTotal{0};
    std::atomic<std::uint64_t> freezeFailedTotal{0};
    SpscQueue<SpectralFreezeOutcome, 32> freezeOutcomes;
    std::atomic<std::uint64_t> freezeOutcomeLostToken{0};
    bool freezeAudible = false;
    bool freezeWasActive = false;
    bool freezeHadTransition = false;
    DroneTripleBuffer<Settings> snapshot;
};
} // namespace aion
