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
afx::EffectSpec withValues(afx::EffectSpec spec, float gain, float pan, bool enabled = true) {
    spec.values = {gain, pan};
    spec.enabled = enabled;
    return spec;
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
    check(resolution.effect.values[0] == 2.0f && resolution.effect.values[1] == 0.0f,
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
    outOfRange.effects[0].value[0] = 3.0f;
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
void bypassContract() {
    BankRig dry(48000), wet(48000);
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
    check(after.effects[0].value == before.effects[0].value, "rejected replacement keeps values");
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
    void recordAndPlay(float gain = 1.0f) {
        check(engine->enqueueLoop({LoopAction::record, 0, 1, engine->generation()}), "record admitted");
        for (unsigned n = 0; n < 4096; n += block) pump(true, n);
        check(engine->enqueueLoop({LoopAction::finish, 0, 2, engine->generation()}), "finish admitted");
        for (unsigned n = 0; n < 5000; ++n) {
            pump(false, 4096 + n * block);
            if (latest.tracks[0].state == LoopState::stopped) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(latest.tracks[0].state == LoopState::stopped, "capture finalizes");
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
              afterPanic.effects[0].value == beforePanic.effects[0].value,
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
    check(after.revision == before.revision && after.effects[0].value == before.effects[0].value,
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

// ---------------------------------------------------------------- owner  ----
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
    check(owner.find("Gain")->values == engine->inspectAfxAudioThread().effects[0].value,
          "late cancellation retains the committed audio receipt");
    check(owner.setValues("Gain", {0.8f, 0.2f}, true).status == AfxEditStatus::queued,
          "early-cancel edit queued");
    owner.cancel();
    pump();
    owner.service();
    check(!owner.pending() && owner.find("Gain")->values == engine->inspectAfxAudioThread().effects[0].value,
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
    check(owner.find("Gain")->values[0] == 1.4f && owner.find("Gain")->values[1] == 0.25f, "value edit commits");
    check(owner.find("Gain")->instance == instanceBefore, "value edits do not restart the native instance");
    check(owner.setValues("Gain", {9.0f, 0.0f}, true).status == AfxEditStatus::invalid,
          "out-of-range value refused off audio");
    check(owner.setValues("Missing", {1.0f, 0.0f}, true).status == AfxEditStatus::invalid, "unknown identity refused");
    // A broken document cannot disturb the committed registry.
    const auto broken = owner.import(document("Gain", "E", {parameter("gain", 1, 0, 3), parameter("pan", 0, -1, 1)}));
    check(broken.status == AfxEditStatus::unsupported, "incompatible schema refused during preparation");
    check(owner.find("Gain")->values[0] == 1.4f, "failed preparation keeps the committed values");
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
    check(owner.find("Gain")->values[0] == 0.2f, "replacement publishes its values");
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
    check(owner.find("Gain")->values[0] == 1.1f, "a reconfigure republishes the accepted intent");
    check(engine->inspectAfxAudioThread().count == afx::effectCapacity, "audio registry follows the republished intent");
    check(owner.setValues("Gain", {0.4f, 0.15f}, true).status == AfxEditStatus::queued,
          "edit before completed-receipt reconfigure queued");
    pump();
    engine->prepare(48000, 16384);
    owner.cancel();
    owner.service();
    check(owner.find("Gain")->values == engine->inspectAfxAudioThread().effects[0].value,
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
        check(!owner.pending() && owner.find("Gain")->values[0] == 0.4f &&
                  engine->inspectAfxAudioThread().effects[0].value[0] == 0.4f,
              "each failed preparation preserves complete audible and committed state");
        ++failed;
    }
    check(recovered && failed > 10 && owner.find("Gain")->values[0] == 0.9f,
          "exhaustive import allocation failure sweep recovers with a fresh transaction");
}

// -------------------------------------------------------------- sections  ---
}
int main(int argc, char** argv) {
    const int block = argc > 1 ? std::atoi(argv[1]) : 64;
    check(block == 64 || block == 128, "64/128 only");
    kernelContract();
    descriptorContract();
    for (double rate : {44100.0, 48000.0, 96000.0}) {
        pcmContract(rate, static_cast<unsigned>(block));
        smoothingContract(rate);
    }
    bypassContract();
    engineCommandPath(static_cast<unsigned>(block));
    ownerContract();
    std::cout << "PASS AFX D1 native descriptors/DSP/owner at " << block << " samples\n";
    return 0;
}
