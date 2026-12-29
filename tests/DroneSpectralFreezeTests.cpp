// SPDX-License-Identifier: AGPL-3.0-only
// Focused spectral freeze capture/playback handoff checks, included by
// CoreTests.cpp so the protected CMake source list stays unchanged.
#include "core/DroneSpectralFreeze.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <thread>
#include <vector>

namespace {
using namespace aion;
using Completion = DroneSpectralFreeze::Completion;
using SourceIdentity = DroneSpectralFreeze::SourceIdentity;

constexpr double freezeTau = 2.0 * std::numbers::pi;

struct FreezePcm {
    std::vector<float> left, right;
};

SourceIdentity freezeLoop(double rate, std::uint64_t revision = 1,
                          std::uint64_t clear = 3, std::uint64_t project = 5,
                          std::uint32_t track = 0) {
    SourceIdentity id;
    id.source = DroneSpectralFreeze::SourceKind::loop;
    id.track = track;
    id.revision = revision;
    id.clearEpoch = clear;
    id.projectEpoch = project;
    id.sampleRate = rate;
    return id;
}

FreezePcm freezeTone(double rate, double hz, double amp, bool stereo, double phase = 0) {
    FreezePcm pcm;
    pcm.left.resize(DroneSpectralFreeze::frames);
    if (stereo) pcm.right.resize(DroneSpectralFreeze::frames);
    for (std::size_t i = 0; i < DroneSpectralFreeze::frames; ++i) {
        const double value = amp * std::sin(freezeTau * hz * static_cast<double>(i) / rate + phase);
        pcm.left[i] = static_cast<float>(value);
        if (stereo) pcm.right[i] = static_cast<float>(-value);
    }
    return pcm;
}

FreezePcm freezeSilence(bool stereo) {
    FreezePcm pcm;
    pcm.left.assign(DroneSpectralFreeze::frames, 0.0f);
    if (stereo) pcm.right.assign(DroneSpectralFreeze::frames, 0.0f);
    return pcm;
}

template <class Body>
void freezeAudio(Body&& body) {
    const int before = allocations.load();
    watch = true;
    body();
    watch = false;
    check(allocations.load() == before, "Spectral freeze audio callback allocation/free");
}

void freezeInstallFirst(DroneSpectralFreeze& freeze, const SourceIdentity& id,
                        const FreezePcm& pcm, int block, std::uint64_t& frame) {
    check(freeze.prepareStopped(id), "Spectral freeze prepare");
    check(freeze.pin(id, 0, pcm.left, pcm.right), "Spectral freeze pin");
    Completion queued;
    freezeAudio([&] { queued = freeze.poll(0); });
    check(queued.queued == 1 && queued.installed == 0 && freeze.status().pending
          && !freeze.status().active, "Spectral freeze pin waits for worker and boundary");
    bool silent = true;
    freezeAudio([&] {
        for (int i = 0; i < block; ++i) {
            const auto out = freeze.next();
            silent = silent && out.left == 0.0f && out.right == 0.0f;
        }
    });
    check(silent, "Spectral freeze does not sound before adoption boundary");
    freeze.serviceWorker();
    Completion adopted;
    freezeAudio([&] { adopted = freeze.poll(static_cast<std::uint64_t>(block)); });
    check(adopted.installed == 1 && adopted.frame == static_cast<std::uint64_t>(block)
          && freeze.status().active && !freeze.status().pending && !freeze.status().fading,
          "Spectral freeze adopts only at the next block boundary");
    frame = static_cast<std::uint64_t>(block);
}

void freezeRenderCompare(DroneSpectralFreeze& freeze, SpectralDrone& reference,
                         int block, unsigned samples, std::uint64_t& frame, bool& equal) {
    for (unsigned done = 0; done < samples; done += static_cast<unsigned>(block)) {
        freezeAudio([&] {
            for (int i = 0; i < block; ++i) {
                const auto actual = freeze.next();
                const auto expected = reference.next();
                equal = equal && actual.left == expected.left && actual.right == expected.right;
            }
            frame += static_cast<std::uint64_t>(block);
            (void)freeze.poll(frame);
        });
    }
}

struct FreezeRun {
    std::vector<float> left, right;
    float peak = 0;
};

FreezeRun freezePlaybackRun(double rate, int block, bool stereo) {
    FreezeRun run;
    auto freeze = std::make_unique<DroneSpectralFreeze>();
    const auto id = freezeLoop(rate);
    const auto pcm = freezeTone(rate, 217.3, 0.35, stereo);
    std::uint64_t frame = 0;
    freezeInstallFirst(*freeze, id, pcm, block, frame);
    constexpr int total = 8192;
    run.left.resize(total);
    run.right.resize(total);
    bool silent = true;
    freezeAudio([&] {
        for (int base = 0; base < total; base += block) {
            for (int i = 0; i < block; ++i) {
                const auto out = freeze->next();
                run.left[static_cast<std::size_t>(base + i)] = out.left;
                run.right[static_cast<std::size_t>(base + i)] = out.right;
                run.peak = std::max(run.peak, std::abs(out.left));
                if (!stereo) silent = silent && out.left == out.right;
            }
            frame += static_cast<std::uint64_t>(block);
            (void)freeze->poll(frame);
        }
    });
    check(silent, "Spectral freeze mono capture stays centred");
    if (stereo) {
        for (int i = 0; i < total; ++i) {
            if (run.left[static_cast<std::size_t>(i)] != -run.right[static_cast<std::size_t>(i)])
                check(false, "Spectral freeze stereo opposite phase preserved");
        }
    }
    const auto status = freeze->status();
    check(status.active && status.installations == 1 && status.source == id
          && status.regionStart == 0, "Spectral freeze adopts the pinned identity");
    bool cleared = false;
    freezeAudio([&] {
        freeze->clear();
        const auto out = freeze->next();
        cleared = out.left == 0.0f && out.right == 0.0f;
        (void)freeze->poll(frame + static_cast<std::uint64_t>(block));
    });
    check(cleared && !freeze->status().active, "Spectral freeze clear silences active capture");
    freeze->serviceWorker();
    freezeAudio([&] { (void)freeze->poll(frame + static_cast<std::uint64_t>(block * 2)); });
    check(!freeze->status().active, "Spectral freeze clear cannot be resurrected");
    return run;
}

void freezePlaybackTests() {
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        for (const bool stereo : {true, false}) {
            const auto first = freezePlaybackRun(rate, 64, stereo);
            const auto second = freezePlaybackRun(rate, 128, stereo);
            check(first.left == second.left && first.right == second.right,
                  "Spectral freeze 64/128 block invariance");
            check(first.peak > 0.15f && first.peak < 0.45f,
                  "Spectral freeze retains bounded musical level");
        }
    }
    auto invalid = std::make_unique<DroneSpectralFreeze>();
    const auto id = freezeLoop(48000);
    const auto pcm = freezeTone(48000, 217.3, 0.35, true);
    auto badPrepare = id;
    badPrepare.sampleRate = 7999.0;
    check(!invalid->prepareStopped(badPrepare), "Spectral freeze rejects invalid rate");
    check(invalid->prepareStopped(id), "Spectral freeze valid stopped prepare");
    std::vector<float> shortLeft(DroneSpectralFreeze::frames - 1, 0.1f);
    std::vector<float> shortRight(DroneSpectralFreeze::frames - 1, 0.1f);
    auto badLoop = id;
    badLoop.track = 20;
    auto badSampler = id;
    badSampler.source = DroneSpectralFreeze::SourceKind::sampler;
    badSampler.track = 10;
    auto badRate = id;
    badRate.sampleRate = std::numeric_limits<double>::quiet_NaN();
    check(!invalid->pin(id, 0, shortLeft, {}), "Spectral freeze rejects short mono region");
    check(!invalid->pin(id, 0, pcm.left, shortRight), "Spectral freeze rejects short stereo region");
    check(!invalid->pin(badLoop, 0, pcm.left, pcm.right), "Spectral freeze rejects invalid loop track");
    check(!invalid->pin(badSampler, 0, pcm.left, pcm.right), "Spectral freeze rejects invalid sampler track");
    check(!invalid->pin(badRate, 0, pcm.left, pcm.right), "Spectral freeze rejects invalid pin rate");
    check(!invalid->pin(id, std::numeric_limits<std::uint64_t>::max(), pcm.left, pcm.right),
          "Spectral freeze rejects region start overflow");
    // Bounded live region admission recovers after the worker disposes rejects.
    for (unsigned i = 0; i < DroneSpectralFreeze::maxLiveRegions; ++i)
        check(invalid->pin(id, i, pcm.left, pcm.right), "Spectral freeze bounded pin admission");
    check(!invalid->pin(id, 99, pcm.left, pcm.right), "Spectral freeze rejects overflow pins");
    freezeAudio([&] { (void)invalid->poll(0); });
    invalid->serviceWorker();
    check(invalid->pin(id, 100, pcm.left, pcm.right), "Spectral freeze recovers pin capacity after cleanup");
    std::cout << "PASS: spectral freeze pin, boundary adoption, 64/128 stereo/mono and allocation-free playback\n";
}

FreezeRun freezeCrossfadeRun(double rate, int block) {
    FreezeRun run;
    auto freeze = std::make_unique<DroneSpectralFreeze>();
    const auto id = freezeLoop(rate);
    const auto a = freezeTone(rate, 217.3, 0.35, true);
    const auto b = freezeTone(rate, 653.2, 0.28, true);
    std::uint64_t frame = 0;
    freezeInstallFirst(*freeze, id, a, block, frame);
    SpectralDrone refA;
    check(refA.prepare(a.left, a.right, rate), "Spectral freeze reference A prepare");
    refA.gate(true);
    const unsigned warm = static_cast<unsigned>(((static_cast<int>(std::ceil(rate * 0.02)) + 127) / 128) * 128);
    bool warmEqual = true;
    for (unsigned done = 0; done < warm; done += static_cast<unsigned>(block)) {
        freezeAudio([&] {
            for (int i = 0; i < block; ++i) {
                const auto actual = freeze->next();
                const auto expected = refA.next();
                warmEqual = warmEqual && actual.left == expected.left && actual.right == expected.right;
            }
            frame += static_cast<std::uint64_t>(block);
            (void)freeze->poll(frame);
        });
    }
    check(warmEqual, "Spectral freeze initial capture matches prepared drone");
    check(freeze->pin(id, 107, b.left, b.right), "Spectral freeze replacement pin");
    Completion queued, installed;
    freezeAudio([&] { queued = freeze->poll(frame); });
    check(queued.queued == 1, "Spectral freeze replacement queued");
    freeze->serviceWorker();
    freezeAudio([&] { installed = freeze->poll(frame); });
    check(installed.installed == 1 && freeze->status().fading
          && freeze->status().installations == 2
          && freeze->status().regionStart == 107, "Spectral freeze replacement crossfade starts at boundary");
    SpectralDrone refB;
    check(refB.prepare(b.left, b.right, rate), "Spectral freeze reference B prepare");
    refA.gate(false);
    refB.gate(true);
    const unsigned fade = static_cast<unsigned>(std::round(rate * 0.01));
    const unsigned total = fade + 512;
    run.left.resize(total);
    run.right.resize(total);
    bool equal = true;
    freezeAudio([&] {
        for (unsigned base = 0; base < total; base += static_cast<unsigned>(block)) {
            for (unsigned i = base; i < std::min(total, base + static_cast<unsigned>(block)); ++i) {
                const auto actual = freeze->next();
                const auto oldOut = refA.next();
                const auto newOut = refB.next();
                const float expectedLeft = oldOut.left + newOut.left;
                const float expectedRight = oldOut.right + newOut.right;
                equal = equal && actual.left == expectedLeft && actual.right == expectedRight;
                run.left[i] = actual.left;
                run.right[i] = actual.right;
                run.peak = std::max(run.peak, std::abs(actual.left));
            }
            frame += static_cast<std::uint64_t>(block);
            (void)freeze->poll(frame);
        }
    });
    check(equal, "Spectral freeze crossfade is exact old+new gate-ramp sum");
    check(!freeze->status().fading && freeze->status().active,
          "Spectral freeze crossfade completes and retires old slot");
    // A third capture requested during a fade waits for the sample boundary
    // after the current crossfade completes.
    const auto c = freezeTone(rate, 350.0, 0.25, false);
    check(freeze->pin(id, 211, c.left, c.right), "Spectral freeze third pin");
    Completion cQueued, cAdopt;
    freezeAudio([&] { cQueued = freeze->poll(frame); });
    check(cQueued.queued == 1, "Spectral freeze third capture queued");
    freeze->serviceWorker();
    // Trigger B->C while B is stable is tested here; deferred-adoption coverage
    // follows in a dedicated quick fixture below.
    freezeAudio([&] {
        cAdopt = freeze->poll(frame);
        for (int i = 0; i < block; ++i) (void)freeze->next();
        frame += static_cast<std::uint64_t>(block);
    });
    check(cAdopt.installed == 1 && freeze->status().installations == 3
          && freeze->status().regionStart == 211 && freeze->status().fading,
          "Spectral freeze later capture crossfades from active");
    freezeAudio([&] { freeze->clear(); });
    freeze->serviceWorker();
    return run;
}

void freezeCrossfadeTests() {
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        const auto first = freezeCrossfadeRun(rate, 64);
        const auto second = freezeCrossfadeRun(rate, 128);
        check(first.left == second.left && first.right == second.right,
              "Spectral freeze 64/128 crossfade invariance");
        check(first.peak > 0.15f && first.peak <= 0.80001f,
              "Spectral freeze crossfade remains bounded");
    }
    // Deferred adoption while a crossfade is in progress.
    auto freeze = std::make_unique<DroneSpectralFreeze>();
    const double rate = 48000.0;
    const auto id = freezeLoop(rate);
    const auto a = freezeTone(rate, 217.3, 0.35, true);
    const auto b = freezeTone(rate, 653.2, 0.28, true);
    const auto c = freezeTone(rate, 350.0, 0.25, true);
    std::uint64_t frame = 0;
    freezeInstallFirst(*freeze, id, a, 64, frame);
    check(freeze->pin(id, 1, b.left, b.right), "Spectral freeze deferred B pin");
    Completion q;
    freezeAudio([&] { q = freeze->poll(frame); });
    check(q.queued == 1, "Spectral freeze deferred B queued");
    freeze->serviceWorker();
    Completion adoptB;
    freezeAudio([&] { adoptB = freeze->poll(frame); });
    check(adoptB.installed == 1 && freeze->status().fading, "Spectral freeze deferred B adopted");
    // Only one 64-sample block of the 480-sample crossfade has elapsed.
    freezeAudio([&] { for (int i = 0; i < 64; ++i) (void)freeze->next(); frame += 64; });
    check(freeze->pin(id, 2, c.left, c.right), "Spectral freeze deferred C pin");
    Completion qC, early;
    freezeAudio([&] { qC = freeze->poll(frame); });
    check(qC.queued == 1, "Spectral freeze deferred C queued");
    freeze->serviceWorker();
    freezeAudio([&] { early = freeze->poll(frame); });
    check(early.installed == 0 && freeze->status().pending && freeze->status().fading
          && freeze->status().installations == 2,
          "Spectral freeze waits for crossfade before adopting next capture");
    for (int n = 0; n < 8; ++n) {
        freezeAudio([&] { for (int i = 0; i < 64; ++i) (void)freeze->next(); frame += 64; });
    }
    check(!freeze->status().fading, "Spectral freeze crossfade finished while next pending");
    Completion adoptC;
    freezeAudio([&] { adoptC = freeze->poll(frame); });
    check(adoptC.installed == 1 && freeze->status().installations == 3
          && freeze->status().regionStart == 2 && freeze->status().fading,
          "Spectral freeze deferred capture adopted after fade");
    freezeAudio([&] { freeze->clear(); });
    freeze->serviceWorker();
    std::cout << "PASS: spectral freeze exact crossfade, register retirement, deferred adoption and 64/128 invariance\n";
}

void freezeFailurePreservesActive(int block) {
    const double rate = 48000.0;
    const auto id = freezeLoop(rate);
    const auto a = freezeTone(rate, 217.3, 0.35, true);
    auto freeze = std::make_unique<DroneSpectralFreeze>();
    std::uint64_t frame = 0;
    freezeInstallFirst(*freeze, id, a, block, frame);
    SpectralDrone refA;
    check(refA.prepare(a.left, a.right, rate), "Spectral freeze failed-attempt reference prepare");
    refA.gate(true);
    bool equal = true;
    freezeRenderCompare(*freeze, refA, block, static_cast<unsigned>(block * 12), frame, equal);
    check(equal, "Spectral freeze warm active reference");
    const auto before = freeze->status();
    // Failed preparation from silence preserves the playing capture.
    const auto silent = freezeSilence(true);
    check(freeze->pin(id, 100, silent.left, silent.right), "Spectral freeze silent pin admitted");
    Completion q, failed;
    freezeAudio([&] { q = freeze->poll(frame); });
    check(q.queued == 1, "Spectral freeze silent request queued");
    freeze->serviceWorker();
    freezeAudio([&] { failed = freeze->poll(frame); });
    check(failed.failed == 1 && failed.installed == 0 && freeze->status().failed,
          "Spectral freeze silent preparation reports failure");
    check(freeze->status().active && freeze->status().installations == before.installations
          && freeze->status().adoptedFrame == before.adoptedFrame
          && freeze->status().source == before.source
          && freeze->status().regionStart == before.regionStart,
          "Spectral freeze failed preparation preserves active identity");
    freezeRenderCompare(*freeze, refA, block, static_cast<unsigned>(block * 4), frame, equal);
    check(equal, "Spectral freeze failed preparation preserves exact sound");
    // Worker allocation failure also preserves the active capture.
    const auto b = freezeTone(rate, 653.2, 0.28, true);
    check(freeze->pin(id, 200, b.left, b.right), "Spectral freeze OOM pin admitted");
    freezeAudio([&] { q = freeze->poll(frame); });
    check(q.queued == 1, "Spectral freeze OOM request queued");
    failWorkerAllocation.store(true);
    freeze->serviceWorker();
    check(!failWorkerAllocation.load(), "Spectral freeze worker allocation failure injected");
    freezeAudio([&] { failed = freeze->poll(frame); });
    check(failed.failed == 1 && failed.installed == 0 && freeze->status().active
          && freeze->status().installations == before.installations,
          "Spectral freeze worker OOM preserves active capture");
    freezeRenderCompare(*freeze, refA, block, static_cast<unsigned>(block * 4), frame, equal);
    check(equal, "Spectral freeze worker OOM preserves exact sound");
    // Invalid events and stopped prepare do not disturb the active sound.
    check(!freeze->rateChanged(7999.0), "Spectral freeze rejects invalid rate event");
    auto badPrepare = id;
    badPrepare.sampleRate = 0.0;
    check(!freeze->prepareStopped(badPrepare), "Spectral freeze invalid stopped prepare preserves state");
    freezeRenderCompare(*freeze, refA, block, static_cast<unsigned>(block), frame, equal);
    check(equal && freeze->status().active, "Spectral freeze invalid controls preserve active sound");
    freeze->serviceWorker();
    freezeAudio([&] { freeze->clear(); });
    freeze->serviceWorker();
    std::cout << "PASS: spectral freeze failed/OOM preparation preserves exact active sound and identity at " << block << "\n";
}

void freezeStaleCompletions(int block) {
    const double rate = 48000.0;
    const auto a = freezeTone(rate, 217.3, 0.35, true);
    const auto b = freezeTone(rate, 653.2, 0.28, true);
    for (int eventKind = 0; eventKind < 6; ++eventKind) {
        const auto id = freezeLoop(rate, 11, 4, 7);
        auto freeze = std::make_unique<DroneSpectralFreeze>();
        std::uint64_t frame = 0;
        freezeInstallFirst(*freeze, id, a, block, frame);
        SpectralDrone refA;
        check(refA.prepare(a.left, a.right, rate), "Spectral freeze stale reference prepare");
        refA.gate(true);
        bool equal = true;
        freezeRenderCompare(*freeze, refA, block, static_cast<unsigned>(block * 10), frame, equal);
        check(equal, "Spectral freeze stale warm reference");
        const auto before = freeze->status();
        auto nextId = id;
        if (eventKind == 5) {
            // Pin left queued, then a source replacement must reject it at poll.
            check(freeze->pin(id, 500, b.left, b.right), "Spectral freeze incoming stale pin");
            nextId.revision += 1;
            check(freeze->sourceReplaced(nextId), "Spectral freeze source replacement with queued pin");
            Completion rejected;
            freezeAudio([&] { rejected = freeze->poll(frame); });
            check(rejected.installed == 0 && rejected.rejected == 1
                  && freeze->status().active && freeze->status().installations == before.installations
                  && freeze->status().source == before.source,
                  "Spectral freeze rejects stale queued pin without mutating active sound");
            freezeRenderCompare(*freeze, refA, block, static_cast<unsigned>(block * 2), frame, equal);
            check(equal, "Spectral freeze stale queued pin preserves exact sound");
            freeze->serviceWorker();
            freezeAudio([&] { freeze->clear(); });
            freeze->serviceWorker();
            continue;
        }
        check(freeze->pin(id, 600 + static_cast<std::uint64_t>(eventKind), b.left, b.right), "Spectral freeze ready stale pin");
        Completion queued;
        freezeAudio([&] { queued = freeze->poll(frame); });
        check(queued.queued == 1, "Spectral freeze ready stale request queued");
        freeze->serviceWorker();
        if (eventKind == 0) {
            nextId.revision += 1;
            check(freeze->sourceReplaced(nextId), "Spectral freeze source replacement event");
        } else if (eventKind == 1) {
            nextId.clearEpoch += 1;
            check(freeze->sourceCleared(id.source, id.track, nextId.clearEpoch),
                  "Spectral freeze source clear event");
        } else if (eventKind == 2) {
            nextId.sampleRate = 96000.0;
            check(freeze->rateChanged(nextId.sampleRate), "Spectral freeze rate change event");
        } else if (eventKind == 3) {
            nextId.projectEpoch += 1;
            freeze->projectReloaded(nextId.projectEpoch);
        } else {
            bool silentNow = false;
            freezeAudio([&] {
                freeze->clear();
                const auto out = freeze->next();
                silentNow = out.left == 0.0f && out.right == 0.0f;
            });
            check(silentNow, "Spectral freeze explicit clear stops sound");
        }
        Completion rejected;
        freezeAudio([&] { rejected = freeze->poll(frame + static_cast<std::uint64_t>(block)); });
        if (eventKind == 4) {
            check(rejected.installed == 0 && rejected.rejected >= 1 && !freeze->status().active,
                  "Spectral freeze stale completion cannot revive explicitly cleared capture");
        } else {
            check(rejected.installed == 0 && rejected.rejected >= 1 && rejected.failed == 0
                  && freeze->status().active && freeze->status().installations == before.installations
                  && freeze->status().adoptedFrame == before.adoptedFrame
                  && freeze->status().source == before.source
                  && freeze->status().regionStart == before.regionStart,
                  "Spectral freeze stale completion preserves active identity");
            freezeRenderCompare(*freeze, refA, block, static_cast<unsigned>(block * 2), frame, equal);
            check(equal, "Spectral freeze stale completion preserves exact active sound");
        }
        freeze->serviceWorker();
        // Derive a fresh rate-matched region after the invalidation event.
        const auto freshRate = nextId.sampleRate;
        const auto fresh = freezeTone(freshRate, 350.0, 0.25, true);
        if (eventKind == 4) {
            check(freeze->pin(id, 900, fresh.left, fresh.right), "Spectral freeze post-clear fresh pin");
        } else {
            check(freeze->pin(nextId, 900, fresh.left, fresh.right), "Spectral freeze post-event fresh pin");
        }
        Completion freshQueue, freshAdopt;
        freezeAudio([&] { freshQueue = freeze->poll(frame + static_cast<std::uint64_t>(block * 2)); });
        check(freshQueue.queued == 1, "Spectral freeze fresh post-event request queued");
        freeze->serviceWorker();
        freezeAudio([&] { freshAdopt = freeze->poll(frame + static_cast<std::uint64_t>(block * 3)); });
        check(freshAdopt.installed == 1 && freeze->status().active
              && freeze->status().regionStart == 900,
              "Spectral freeze fresh identity is adopted after invalidation event");
        freezeAudio([&] { freeze->clear(); });
        freeze->serviceWorker();
    }
    std::cout << "PASS: spectral freeze rejects stale clear/source/rate/project completions without mutating active sound at " << block << "\n";
}

void freezeInFlightCancellation() {
    const double rate = 48000.0;
    const auto id = freezeLoop(rate);
    const auto a = freezeTone(rate, 217.3, 0.35, true);
    const auto b = freezeTone(rate, 653.2, 0.28, true);
    const auto c = freezeTone(rate, 350.0, 0.25, true);
    auto freeze = std::make_unique<DroneSpectralFreeze>();
    std::uint64_t frame = 0;
    freezeInstallFirst(*freeze, id, a, 64, frame);
    check(freeze->pin(id, 10, b.left, b.right), "Spectral freeze in-flight pin");
    Completion q;
    freezeAudio([&] { q = freeze->poll(frame); });
    check(q.queued == 1, "Spectral freeze in-flight request queued");
    heldWorkerAllocations.store(0);
    holdWorkerAllocation.store(true, std::memory_order_release);
    std::thread worker([&] { freeze->serviceWorker(); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (heldWorkerAllocations.load(std::memory_order_acquire) == 0
           && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    const bool reached = heldWorkerAllocations.load(std::memory_order_acquire) > 0;
    bool silent = false;
    freezeAudio([&] {
        freeze->clear();
        const auto out = freeze->next();
        silent = out.left == 0.0f && out.right == 0.0f;
    });
    check(silent && !freeze->status().active, "Spectral freeze clear during in-flight preparation");
    check(freeze->pin(id, 20, c.left, c.right), "Spectral freeze fresh pin during in-flight cancellation");
    Completion queuedFresh, pollDuring;
    freezeAudio([&] { queuedFresh = freeze->poll(frame + 64); });
    check(queuedFresh.queued == 1, "Spectral freeze fresh request queued while worker blocked");
    freezeAudio([&] { pollDuring = freeze->poll(frame + 128); });
    check(pollDuring.installed == 0 && freeze->status().pending && !freeze->status().active,
          "Spectral freeze in-flight stale result is never visible");
    holdWorkerAllocation.store(false, std::memory_order_release);
    worker.join();
    check(reached, "Spectral freeze worker allocation barrier reached");
    Completion staleDone;
    freezeAudio([&] { staleDone = freeze->poll(frame + 192); });
    check(staleDone.installed == 0 && staleDone.rejected >= 1,
          "Spectral freeze completes obsolete in-flight result as rejected");
    freeze->serviceWorker();
    Completion freshDone;
    freezeAudio([&] { freshDone = freeze->poll(frame + 256); });
    check(freshDone.installed == 1 && freeze->status().active
          && freeze->status().regionStart == 20,
          "Spectral freeze fresh request adopts after obsolete completion");
    bool audible = false;
    freezeAudio([&] {
        for (int i = 0; i < 64; ++i) {
            const auto out = freeze->next();
            audible = audible || out.left != 0.0f || out.right != 0.0f;
        }
    });
    check(audible, "Spectral freeze fresh capture sounds after in-flight cancellation");
    freezeAudio([&] { freeze->clear(); });
    freeze->serviceWorker();
    std::cout << "PASS: spectral freeze concurrent in-flight cancellation and stale completion\n";
}

void freezeConcurrentHandoff(int block) {
    const double rate = 48000.0;
    const auto initial = freezeLoop(rate, 11, 4, 7);
    auto freeze = std::make_unique<DroneSpectralFreeze>();
    check(freeze->prepareStopped(initial), "Spectral freeze concurrent prepare");
    std::vector<FreezePcm> pcms;
    pcms.push_back(freezeTone(rate, 217.3, 0.35, true));
    pcms.push_back(freezeTone(rate, 653.2, 0.28, true));
    pcms.push_back(freezeTone(rate, 350.0, 0.25, false));
    std::atomic<bool> running{true};
    std::thread worker([&] {
        while (running.load(std::memory_order_acquire)) {
            freeze->serviceWorker();
            std::this_thread::yield();
        }
    });
    auto current = initial;
    std::uint64_t accepted = 0, installed = 0, rejected = 0;
    std::uint64_t frame = 0;
    bool finite = true, audible = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    for (unsigned round = 0; round < 320; ++round) {
        const auto& pcm = pcms[static_cast<std::size_t>(round) % pcms.size()];
        if (freeze->pin(current, round, pcm.left, pcm.right)) ++accepted;
        auto next = current;
        const bool doReplace = round % 23 == 0;
        const bool doClearSource = round % 61 == 0;
        const bool doProject = round % 43 == 0;
        if (doReplace) next.revision += 1;
        if (doClearSource) next.clearEpoch += 1;
        if (doProject) next.projectEpoch += 1;
        Completion result;
        bool eventOk = true;
        const int before = allocations.load();
        watch = true;
        if (doReplace) eventOk = freeze->sourceReplaced(next) && eventOk;
        if (doProject) freeze->projectReloaded(next.projectEpoch);
        if (doClearSource) eventOk = freeze->sourceCleared(next.source, next.track, next.clearEpoch) && eventOk;
        if (round % 29 == 0) (void)freeze->rateChanged(rate);
        if (round % 89 == 0) freeze->clear();
        result = freeze->poll(frame);
        installed += result.installed;
        rejected += result.rejected;
        for (int i = 0; i < block; ++i) {
            const auto out = freeze->next();
            finite = finite && std::isfinite(out.left) && std::isfinite(out.right);
            audible = audible || out.left != 0.0f || out.right != 0.0f;
        }
        watch = false;
        if (!eventOk) check(false, "Spectral freeze concurrent source event accepted");
        check(allocations.load() == before, "Spectral freeze concurrent audio callback allocation/free");
        if (doReplace || doClearSource || doProject) current = next;
        frame += static_cast<std::uint64_t>(block);
        check(std::chrono::steady_clock::now() < deadline, "Spectral freeze concurrent handoff bounded progress");
        if (round % 17 == 0) std::this_thread::yield();
        if (round % 8 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    bool clearedSilent = false;
    freezeAudio([&] {
        freeze->clear();
        const auto out = freeze->next();
        clearedSilent = out.left == 0.0f && out.right == 0.0f;
    });
    check(clearedSilent, "Spectral freeze concurrent clear silences");
    running.store(false, std::memory_order_release);
    worker.join();
    for (int i = 0; i < 32; ++i) {
        freezeAudio([&] { (void)freeze->poll(frame); });
        frame += static_cast<std::uint64_t>(block);
        freeze->serviceWorker();
    }
    check(accepted > 0 && installed > 0 && rejected > 0 && audible && finite,
          "Spectral freeze concurrent prepare/swap handoff exercised adoption and stale rejection");
    check(freeze->status().installations == installed && !freeze->status().active
          && !freeze->status().pending,
          "Spectral freeze concurrent handoff tracks every installation and clears cleanly");
    // Recovery after concurrent invalidation: a fresh valid pin still adopts.
    const auto recovery = freezeTone(rate, 440.0, 0.2, true);
    check(freeze->pin(current, 9000, recovery.left, recovery.right), "Spectral freeze recovery pin");
    Completion q, a;
    freezeAudio([&] { q = freeze->poll(frame); });
    check(q.queued == 1, "Spectral freeze recovery queued");
    freeze->serviceWorker();
    freezeAudio([&] { a = freeze->poll(frame); });
    check(a.installed == 1 && freeze->status().active, "Spectral freeze recovery adopts after concurrent stress");
    freezeAudio([&] { freeze->clear(); });
    freeze->serviceWorker();
    std::cout << "PASS: spectral freeze concurrent prepare/swap handoff and zero callback allocation at " << block << "\n";
}

std::uint64_t freezeInstallControlled(DroneSpectralFreeze& freeze, const SourceIdentity& id,
                                      const FreezePcm& pcm,
                                      const DroneSpectralFreeze::CaptureControl& control) {
    check(freeze.prepareStopped(id), "Spectral controlled freeze prepare");
    check(freeze.pin(id, 0, pcm.left, pcm.right, control), "Spectral controlled freeze pin");
    Completion queued, adopted;
    freezeAudio([&] { queued = freeze.poll(0); });
    check(queued.queued == 1 && queued.installed == 0 && freeze.status().pending
          && !freeze.status().active, "Spectral controlled pin waits for worker and boundary");
    freeze.serviceWorker();
    freezeAudio([&] { adopted = freeze.poll(0); });
    check(adopted.installed == 1 && freeze.status().active && !freeze.status().fading
          && !freeze.status().morphing && freeze.status().installations == 1,
          "Spectral controlled pin adopts at first block boundary");
    return 0;
}

struct FreezePitchOutput {
    std::vector<float> left, right;
    float peak = 0;
};

FreezePitchOutput freezePitchRun(double rate, int block, bool stereo,
                                 const DroneSpectralFreeze::CaptureControl& control) {
    auto freeze = std::make_unique<DroneSpectralFreeze>();
    const auto id = freezeLoop(rate);
    const auto pcm = freezeTone(rate, 217.3, 0.35, stereo);
    std::uint64_t frame = freezeInstallControlled(*freeze, id, pcm, control);
    SpectralDrone reference;
    check(reference.prepare(pcm.left, pcm.right, rate, control.pitch),
          "Spectral freeze tuned reference prepare");
    reference.gate(true);
    FreezePitchOutput out;
    const unsigned total = static_cast<unsigned>(rate);
    out.left.resize(total);
    out.right.resize(total);
    bool equal = true, mono = true;
    freezeAudio([&] {
        for (unsigned base = 0; base < total; base += static_cast<unsigned>(block)) {
            const unsigned end = std::min(total, base + static_cast<unsigned>(block));
            for (unsigned n = base; n < end; ++n) {
                const auto actual = freeze->next();
                const auto expected = reference.next();
                equal = equal && actual.left == expected.left && actual.right == expected.right;
                out.left[n] = actual.left;
                out.right[n] = actual.right;
                out.peak = std::max({out.peak, std::abs(actual.left), std::abs(actual.right)});
                if (!stereo) mono = mono && actual.left == actual.right;
            }
            frame += static_cast<std::uint64_t>(block);
            (void)freeze->poll(frame);
        }
    });
    check(equal, "Spectral freeze tuned output matches prepared drone");
    check(mono, "Spectral freeze tuned mono stays centred");
    check(freeze->status().active && freeze->status().installations == 1
          && freeze->status().source == id && freeze->status().regionStart == 0,
          "Spectral freeze tuning preserves stable source identity");
    freezeAudio([&] { freeze->clear(); });
    freeze->serviceWorker();
    return out;
}

double freezeCrossingHz(const std::vector<float>& data, double rate) {
    int crossings = 0;
    float prior = 0;
    for (float value : data) {
        if (value > 0 && prior <= 0) ++crossings;
        prior = value;
    }
    return static_cast<double>(crossings) * rate / static_cast<double>(data.size());
}

void freezePitchScaleTests() {
    using CaptureControl = DroneSpectralFreeze::CaptureControl;
    using PitchMap = SpectralPitchMap;
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        const CaptureControl control{PitchMap{false, 21, 69.0}, 0};
        const auto first = freezePitchRun(rate, 64, true, control);
        const auto second = freezePitchRun(rate, 128, true, control);
        check(first.left == second.left && first.right == second.right,
              "Spectral freeze tuned capture 64/128 block invariance");
        check(std::abs(freezeCrossingHz(first.left, rate) - 528.0) < 2.0
              && std::abs(freezeCrossingHz(first.right, rate) - 528.0) < 2.0,
              "Spectral freeze tuned capture follows A4=528 scale reference");
        check(first.peak > 0.15f && first.peak <= 0.80001f,
              "Spectral freeze tuned capture stays bounded");
    }
    const auto original = freezePitchRun(48000.0, 64, true, CaptureControl{});
    const auto explicitOriginal = freezePitchRun(
        48000.0, 128, true, CaptureControl{PitchMap{true, 21, 69.0}, 0});
    check(original.left == explicitOriginal.left && original.right == explicitOriginal.right,
          "Spectral freeze original pitch mode ignores tuning selection");
    check(std::abs(freezeCrossingHz(original.left, 48000.0) - 217.3) < 2.0,
          "Spectral freeze original pitch keeps captured frequency");
    const auto mono = freezePitchRun(48000.0, 64, false, CaptureControl{PitchMap{false, 0, 69.0}, 0});
    check(std::abs(freezeCrossingHz(mono.left, 48000.0) - 440.0) < 2.0 && mono.peak > 0.15f,
          "Spectral freeze tuned mono follows standard A4 and stays centred");
    const auto rootPinned = freezePitchRun(
        48000.0, 128, true, CaptureControl{PitchMap{false, 23, 36.0}, 0});
    check(std::abs(freezeCrossingHz(rootPinned.left, 48000.0) - 111.0) < 2.0,
          "Spectral freeze tuned capture follows rootHz=111 C2 scale reference");
    const auto scaleDegree = freezePitchRun(
        48000.0, 64, true, CaptureControl{PitchMap{false, 1, 43.0}, 0});
    check(std::abs(freezeCrossingHz(scaleDegree.left, 48000.0) - droneFrequency(1, 43.0)) < 2.0,
          "Spectral freeze maps a selected scale degree through the drone table");
    // Invalid controls are rejected before live-region admission and preserve
    // the active capture and its identity.
    auto freeze = std::make_unique<DroneSpectralFreeze>();
    const auto id = freezeLoop(48000.0);
    const auto pcm = freezeTone(48000.0, 217.3, 0.35, true);
    std::uint64_t frame = freezeInstallControlled(*freeze, id, pcm, CaptureControl{});
    SpectralDrone reference;
    check(reference.prepare(pcm.left, pcm.right, 48000.0), "Spectral freeze invalid control reference");
    reference.gate(true);
    const auto before = freeze->status();
    check(!freeze->pin(id, 10, pcm.left, pcm.right,
                       CaptureControl{PitchMap{false, droneScaleTableCount, 69.0}, 0}),
          "Spectral freeze rejects unknown scale ID control");
    check(!freeze->pin(id, 10, pcm.left, pcm.right,
                       CaptureControl{PitchMap{false, 0, std::numeric_limits<double>::quiet_NaN()}, 0}),
          "Spectral freeze rejects NaN pitch control");
    check(!freeze->pin(id, 10, pcm.left, pcm.right,
                       CaptureControl{PitchMap{false, 0, -1.0}, 0}),
          "Spectral freeze rejects out-of-range pitch control");
    CaptureControl tooLong;
    tooLong.morphMs = 4001;
    check(!freeze->pin(id, 10, pcm.left, pcm.right, tooLong),
          "Spectral freeze rejects unbounded morph duration");
    check(freeze->status().active && freeze->status().installations == before.installations
          && !freeze->status().pending && !freeze->status().morphing
          && freeze->status().source == before.source && freeze->status().regionStart == 0,
          "Spectral freeze invalid control preserves active identity and state");
    bool equal = true;
    for (unsigned done = 0; done < 128; done += 64) {
        freezeAudio([&] {
            for (int i = 0; i < 64; ++i) {
                const auto actual = freeze->next();
                const auto expected = reference.next();
                equal = equal && actual.left == expected.left && actual.right == expected.right;
            }
            frame += 64;
            (void)freeze->poll(frame);
        });
    }
    check(equal, "Spectral freeze invalid controls preserve exact active sound");
    check(freeze->pin(id, 20, pcm.left, pcm.right, CaptureControl{PitchMap{false, 0, 69.0}, 0}),
          "Spectral freeze accepts valid control after rejected pins");
    freezeAudio([&] { (void)freeze->poll(frame); });
    freezeAudio([&] { freeze->clear(); });
    freeze->serviceWorker();
    std::cout << "PASS: spectral freeze original pitch, scale/tuning accuracy and invalid control preservation\n";
}

struct FreezeMorphOutput {
    std::vector<float> left, right;
    float peak = 0;
};

FreezePcm freezeHotCapture(double rate, double f1, double f2, bool stereo) {
    FreezePcm pcm;
    pcm.left.resize(DroneSpectralFreeze::frames);
    if (stereo) pcm.right.resize(DroneSpectralFreeze::frames);
    for (std::size_t i = 0; i < DroneSpectralFreeze::frames; ++i) {
        const double n = static_cast<double>(i);
        pcm.left[i] = static_cast<float>(3.0 * std::sin(freezeTau * f1 * n / rate)
                                         + 2.0 * std::cos(freezeTau * f2 * n / rate));
        if (stereo) pcm.right[i] = static_cast<float>(
            2.5 * std::sin(freezeTau * f1 * n / rate + 0.4)
            + 1.5 * std::cos(freezeTau * f2 * n / rate - 0.3));
    }
    return pcm;
}

FreezeMorphOutput freezeMorphRun(double rate, int block, bool stereo, bool hot) {
    using CaptureControl = DroneSpectralFreeze::CaptureControl;
    const auto id = freezeLoop(rate);
    FreezePcm a, b;
    if (hot) {
        a = freezeHotCapture(rate, 350.0, 817.0, stereo);
        b = freezeHotCapture(rate, 520.0, 1103.0, stereo);
    } else {
        a = freezeTone(rate, 217.3, 0.35, stereo);
        b = freezeTone(rate, 653.2, 0.28, stereo);
    }
    auto freeze = std::make_unique<DroneSpectralFreeze>();
    std::uint64_t frame = freezeInstallControlled(*freeze, id, a, CaptureControl{});
    SpectralDrone refA, refB;
    check(refA.prepare(a.left, a.right, rate), "Spectral morph reference A prepare");
    check(refB.prepare(b.left, b.right, rate), "Spectral morph reference B prepare");
    refA.gate(true);
    bool settleEqual = true;
    const unsigned settle = static_cast<unsigned>(std::ceil(rate * 0.02 / 128.0)) * 128u;
    for (unsigned done = 0; done < settle; done += static_cast<unsigned>(block)) {
        freezeAudio([&] {
            for (int i = 0; i < block; ++i) {
                const auto actual = freeze->next();
                const auto expected = refA.next();
                settleEqual = settleEqual && actual.left == expected.left
                    && actual.right == expected.right;
            }
            frame += static_cast<std::uint64_t>(block);
            (void)freeze->poll(frame);
        });
    }
    check(settleEqual, "Spectral morph settled capture matches prepared drone");
    CaptureControl morph;
    morph.morphMs = 120;
    const std::uint64_t hop = DroneSpectralFreeze::frames / 2;
    check(freeze->pin(id, hop, b.left, b.right, morph), "Spectral morph adjacent capture pin");
    Completion queued, adopted;
    freezeAudio([&] { queued = freeze->poll(frame); });
    check(queued.queued == 1 && freeze->status().pending && !freeze->status().morphing,
          "Spectral morph adjacent capture queues without starting early");
    freeze->serviceWorker();
    freezeAudio([&] { adopted = freeze->poll(frame); });
    const unsigned morphFrames = static_cast<unsigned>(std::round(rate * 0.120));
    check(adopted.installed == 1 && freeze->status().morphing && freeze->status().fading
          && freeze->status().morphRemaining == morphFrames
          && freeze->status().installations == 2 && freeze->status().regionStart == hop,
          "Spectral morph starts at block boundary with bounded remaining frames");
    refB.open();
    FreezeMorphOutput out;
    const unsigned keep = morphFrames + 512;
    out.left.resize(keep);
    out.right.resize(keep);
    const unsigned renderTotal = ((keep + static_cast<unsigned>(block) - 1)
                                  / static_cast<unsigned>(block)) * static_cast<unsigned>(block);
    bool equal = true, mono = true, finite = true;
    for (unsigned base = 0; base < renderTotal; base += static_cast<unsigned>(block)) {
        freezeAudio([&] {
            for (unsigned i = base; i < base + static_cast<unsigned>(block); ++i) {
                const auto actual = freeze->next();
                SpectralDrone::Stereo expected{};
                if (i < morphFrames) {
                    const auto oldOut = refA.next();
                    const auto newOut = refB.next();
                    const unsigned elapsed = i + 1;
                    if (elapsed >= morphFrames) expected = newOut;
                    else {
                        const double t = static_cast<double>(elapsed) / morphFrames;
                        const double w = t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
                        const double oldGain = 1.0 - w;
                        expected.left = static_cast<float>(oldGain * oldOut.left + w * newOut.left);
                        expected.right = static_cast<float>(oldGain * oldOut.right + w * newOut.right);
                    }
                } else {
                    expected = refB.next();
                }
                equal = equal && actual.left == expected.left && actual.right == expected.right;
                finite = finite && std::isfinite(actual.left) && std::isfinite(actual.right);
                if (!stereo) mono = mono && actual.left == actual.right;
                out.peak = std::max({out.peak, std::abs(actual.left), std::abs(actual.right)});
                if (i < keep) {
                    out.left[i] = actual.left;
                    out.right[i] = actual.right;
                }
            }
            frame += static_cast<std::uint64_t>(block);
            (void)freeze->poll(frame);
        });
    }
    check(equal, "Spectral morph follows smooth sum-to-one gains then settles on new capture");
    check(finite && mono, "Spectral morph stays finite, centred on mono and click-bounded");
    check(out.peak > 0.15f && out.peak <= 0.80001f, "Spectral morph output gain stays bounded");
    const auto status = freeze->status();
    check(status.active && !status.fading && !status.morphing && status.morphRemaining == 0
          && status.installations == 2 && status.regionStart == hop && status.source == id,
          "Spectral morph completes and retires old capture state");
    freezeAudio([&] { freeze->clear(); });
    freeze->serviceWorker();
    return out;
}

void freezeMorphTests() {
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        const auto first = freezeMorphRun(rate, 64, true, false);
        const auto second = freezeMorphRun(rate, 128, true, false);
        check(first.left == second.left && first.right == second.right,
              "Spectral morph 64/128 block invariance");
    }
    const auto monoFirst = freezeMorphRun(48000.0, 64, false, false);
    const auto monoSecond = freezeMorphRun(48000.0, 128, false, false);
    check(monoFirst.left == monoSecond.left && monoFirst.right == monoSecond.right,
          "Spectral mono morph 64/128 invariance");
    const auto hotFirst = freezeMorphRun(48000.0, 64, true, true);
    const auto hotSecond = freezeMorphRun(48000.0, 128, true, true);
    check(hotFirst.left == hotSecond.left && hotFirst.right == hotSecond.right,
          "Spectral hot morph 64/128 invariance");
    check(hotFirst.peak <= 0.80001f && hotFirst.peak > 0.25f,
          "Spectral hot morph sum-to-one gain stays inside headroom");
    std::cout << "PASS: spectral morph adjacent captures, smooth bounded gains and 64/128 invariance\n";
}

void freezeRenderExact(DroneSpectralFreeze& freeze, SpectralDrone& reference, int block,
                       unsigned blocks, std::uint64_t& frame, bool& equal) {
    for (unsigned done = 0; done < blocks; ++done) {
        freezeAudio([&] {
            for (int i = 0; i < block; ++i) {
                const auto actual = freeze.next();
                const auto expected = reference.next();
                equal = equal && actual.left == expected.left && actual.right == expected.right;
            }
            frame += static_cast<std::uint64_t>(block);
            (void)freeze.poll(frame);
        });
    }
}

void freezeMorphFailureAndStale(int block) {
    using CaptureControl = DroneSpectralFreeze::CaptureControl;
    const double rate = 48000.0;
    const auto id = freezeLoop(rate);
    const auto a = freezeTone(rate, 217.3, 0.35, true);
    const auto b = freezeTone(rate, 653.2, 0.28, true);
    const auto silent = freezeSilence(true);
    auto freeze = std::make_unique<DroneSpectralFreeze>();
    std::uint64_t frame = freezeInstallControlled(*freeze, id, a, CaptureControl{});
    SpectralDrone refA;
    check(refA.prepare(a.left, a.right, rate), "Spectral morph failure reference prepare");
    refA.gate(true);
    bool equal = true;
    freezeRenderExact(*freeze, refA, block, 12, frame, equal);
    check(equal, "Spectral morph failure baseline exact");
    const auto before = freeze->status();
    CaptureControl morph;
    morph.morphMs = 120;
    check(!freeze->pin(id, 100, b.left, b.right,
                       CaptureControl{SpectralPitchMap{false, droneScaleTableCount, 69.0}, 120}),
          "Spectral morph rejects unknown scale before queue");
    CaptureControl badMorph;
    badMorph.morphMs = 4001;
    check(!freeze->pin(id, 100, b.left, b.right, badMorph),
          "Spectral morph rejects out-of-range duration before queue");
    check(freeze->status().active && freeze->status().installations == before.installations
          && !freeze->status().morphing && !freeze->status().pending
          && freeze->status().regionStart == before.regionStart,
          "Spectral invalid morph control preserves active capture");
    equal = true;
    freezeRenderExact(*freeze, refA, block, 3, frame, equal);
    check(equal, "Spectral invalid morph control preserves exact sound");
    check(freeze->pin(id, 100, silent.left, silent.right, morph),
          "Spectral failed morph pin admitted");
    Completion queued, failed;
    freezeAudio([&] { queued = freeze->poll(frame); });
    check(queued.queued == 1, "Spectral failed morph request queued");
    freeze->serviceWorker();
    freezeAudio([&] { failed = freeze->poll(frame); });
    check(failed.failed == 1 && failed.installed == 0 && freeze->status().failed
          && freeze->status().active && !freeze->status().morphing
          && freeze->status().installations == before.installations
          && freeze->status().regionStart == before.regionStart,
          "Spectral failed morph preparation preserves active capture without morphing");
    equal = true;
    freezeRenderExact(*freeze, refA, block, 3, frame, equal);
    check(equal, "Spectral failed morph preparation preserves exact active sound");
    check(freeze->pin(id, 200, b.left, b.right, morph), "Spectral OOM morph pin admitted");
    freezeAudio([&] { queued = freeze->poll(frame); });
    check(queued.queued == 1, "Spectral OOM morph request queued");
    failWorkerAllocation.store(true);
    freeze->serviceWorker();
    check(!failWorkerAllocation.load(), "Spectral morph OOM injection reached");
    freezeAudio([&] { failed = freeze->poll(frame); });
    check(failed.failed == 1 && failed.installed == 0 && freeze->status().active
          && !freeze->status().morphing
          && freeze->status().installations == before.installations,
          "Spectral OOM morph preparation preserves active capture");
    equal = true;
    freezeRenderExact(*freeze, refA, block, 3, frame, equal);
    check(equal, "Spectral OOM morph preparation preserves exact sound");
    // Start a valid morph then clear mid-transition; both captures retire off
    // audio and no stale result resurrects sound.
    check(freeze->pin(id, 300, b.left, b.right, morph), "Spectral mid-morph clear pin");
    freezeAudio([&] { queued = freeze->poll(frame); });
    check(queued.queued == 1, "Spectral mid-morph clear request queued");
    freeze->serviceWorker();
    Completion adopted;
    freezeAudio([&] { adopted = freeze->poll(frame); });
    check(adopted.installed == 1 && freeze->status().morphing, "Spectral mid-morph clear starts morph");
    bool silentNow = false;
    freezeAudio([&] {
        for (int i = 0; i < 96; ++i) (void)freeze->next();
        freeze->clear();
        const auto out = freeze->next();
        silentNow = out.left == 0.0f && out.right == 0.0f;
    });
    check(silentNow && !freeze->status().active && !freeze->status().morphing
          && !freeze->status().fading, "Spectral clear during morph silences and resets state");
    freeze->serviceWorker();
    freezeAudio([&] { (void)freeze->poll(frame + 64); });
    check(!freeze->status().active && !freeze->status().morphing,
          "Spectral stale completion cannot resurrect mid-morph clear");
    // Stale morph completions preserve the active capture for each invalidation event.
    for (int eventKind = 0; eventKind < 5; ++eventKind) {
        const auto freshId = freezeLoop(rate, 11, 4, 7);
        auto stale = std::make_unique<DroneSpectralFreeze>();
        std::uint64_t staleFrame = freezeInstallControlled(*stale, freshId, a, CaptureControl{});
        SpectralDrone staleRef;
        check(staleRef.prepare(a.left, a.right, rate), "Spectral stale morph reference prepare");
        staleRef.gate(true);
        bool staleEqual = true;
        freezeRenderExact(*stale, staleRef, block, 6, staleFrame, staleEqual);
        check(staleEqual, "Spectral stale morph baseline exact");
        const auto prior = stale->status();
        check(stale->pin(freshId, 600 + static_cast<std::uint64_t>(eventKind),
                         b.left, b.right, morph), "Spectral stale morph pin");
        Completion staleQueued;
        freezeAudio([&] { staleQueued = stale->poll(staleFrame); });
        check(staleQueued.queued == 1, "Spectral stale morph queued");
        stale->serviceWorker();
        auto nextId = freshId;
        if (eventKind == 0) {
            nextId.revision += 1;
            check(stale->sourceReplaced(nextId), "Spectral stale morph source replacement");
        } else if (eventKind == 1) {
            nextId.clearEpoch += 1;
            check(stale->sourceCleared(freshId.source, freshId.track, nextId.clearEpoch),
                  "Spectral stale morph source clear");
        } else if (eventKind == 2) {
            nextId.sampleRate = 96000.0;
            check(stale->rateChanged(nextId.sampleRate), "Spectral stale morph rate change");
        } else if (eventKind == 3) {
            nextId.projectEpoch += 1;
            stale->projectReloaded(nextId.projectEpoch);
        } else {
            freezeAudio([&] { stale->clear(); });
        }
        Completion staleRejected;
        freezeAudio([&] { staleRejected = stale->poll(staleFrame + static_cast<std::uint64_t>(block)); });
        if (eventKind == 4) {
            check(staleRejected.installed == 0 && staleRejected.rejected >= 1
                  && !stale->status().active && !stale->status().morphing,
                  "Spectral stale morph cannot revive explicitly cleared capture");
        } else {
            check(staleRejected.installed == 0 && staleRejected.rejected >= 1
                  && staleRejected.failed == 0 && stale->status().active
                  && !stale->status().morphing && !stale->status().fading
                  && stale->status().installations == prior.installations
                  && stale->status().regionStart == prior.regionStart
                  && stale->status().source == prior.source,
                  "Spectral stale morph completion preserves active capture identity");
            staleEqual = true;
            freezeRenderExact(*stale, staleRef, block, 2, staleFrame, staleEqual);
            check(staleEqual, "Spectral stale morph completion preserves exact sound");
        }
        stale->serviceWorker();
        freezeAudio([&] { stale->clear(); });
        stale->serviceWorker();
    }
    std::cout << "PASS: spectral morph invalid/failed/OOM/stale preservation and mid-morph clear at " << block << "\n";
}

void freezeMorphDeferredAdoption(int block) {
    using CaptureControl = DroneSpectralFreeze::CaptureControl;
    const double rate = 48000.0;
    const auto id = freezeLoop(rate);
    const auto a = freezeTone(rate, 217.3, 0.35, true);
    const auto b = freezeTone(rate, 653.2, 0.28, true);
    const auto c = freezeTone(rate, 350.0, 0.25, false);
    auto freeze = std::make_unique<DroneSpectralFreeze>();
    std::uint64_t frame = freezeInstallControlled(*freeze, id, a, CaptureControl{});
    CaptureControl morph;
    morph.morphMs = 120;
    const std::uint64_t hop = DroneSpectralFreeze::frames / 2;
    check(freeze->pin(id, hop, b.left, b.right, morph), "Spectral deferred morph B pin");
    Completion queued;
    freezeAudio([&] { queued = freeze->poll(frame); });
    check(queued.queued == 1, "Spectral deferred morph B queued");
    freeze->serviceWorker();
    Completion adopted;
    freezeAudio([&] { adopted = freeze->poll(frame); });
    check(adopted.installed == 1 && freeze->status().morphing, "Spectral deferred morph B starts");
    check(freeze->pin(id, 211, c.left, c.right), "Spectral deferred capture C pin during morph");
    Completion cQueued, early;
    freezeAudio([&] { cQueued = freeze->poll(frame); });
    check(cQueued.queued == 1, "Spectral deferred C queued during morph");
    freeze->serviceWorker();
    freezeAudio([&] { early = freeze->poll(frame); });
    check(early.installed == 0 && freeze->status().pending && freeze->status().morphing
          && freeze->status().fading && freeze->status().installations == 2,
          "Spectral deferred capture waits for active morph completion");
    const unsigned morphFrames = static_cast<unsigned>(std::round(rate * 0.120));
    unsigned deferredInstalled = 0;
    for (unsigned done = 0; done < morphFrames; done += static_cast<unsigned>(block)) {
        Completion polled;
        freezeAudio([&] {
            for (int i = 0; i < block; ++i) (void)freeze->next();
            frame += static_cast<std::uint64_t>(block);
            polled = freeze->poll(frame);
        });
        deferredInstalled += polled.installed;
    }
    check(deferredInstalled == 1 && freeze->status().active
          && !freeze->status().morphing && freeze->status().fading
          && freeze->status().installations == 3 && freeze->status().regionStart == 211,
          "Spectral deferred capture adopts after morph completes");
    freezeAudio([&] { freeze->clear(); });
    freeze->serviceWorker();
    std::cout << "PASS: spectral morph deferred adoption at " << block << "\n";
}

void freezeOutcomeTokens() {
    const double rate = 48000.0;
    const auto id = freezeLoop(rate);
    const auto a = freezeTone(rate, 217.3, 0.35, true);
    const auto b = freezeTone(rate, 653.2, 0.28, true);
    const auto silent = freezeSilence(true);
    auto freeze = std::make_unique<DroneSpectralFreeze>();
    std::uint64_t frame = 0;
    freezeInstallFirst(*freeze, id, a, 64, frame);
    check(freeze->pin(id, 40, b.left, b.right, DroneSpectralFreeze::CaptureControl{}, 101),
          "Spectral freeze token capture A admitted");
    Completion queuedA, queuedB;
    freezeAudio([&] { queuedA = freeze->poll(frame); });
    check(queuedA.queued == 1, "Spectral freeze token capture A queued");
    freeze->serviceWorker();
    check(freeze->pin(id, 60, b.left, b.right, DroneSpectralFreeze::CaptureControl{}, 202),
          "Spectral freeze token capture B admitted");
    freezeAudio([&] { queuedB = freeze->poll(frame); });
    check(queuedB.queued == 1 && queuedB.rejected == 1 && queuedB.rejectedTokenCount == 1
          && queuedB.rejectedTokens[0] == 101 && queuedB.installedToken == 0,
          "Spectral freeze superseded capture reports its own rejection token");
    freeze->serviceWorker();
    check(freeze->pin(id, 80, silent.left, silent.right, DroneSpectralFreeze::CaptureControl{}, 303),
          "Spectral freeze token silent capture admitted");
    Completion queuedSilent, failedSilent;
    freezeAudio([&] { queuedSilent = freeze->poll(frame); });
    check(queuedSilent.queued == 1 && queuedSilent.rejected == 1
          && queuedSilent.rejectedTokens[0] == 202,
          "Spectral freeze replaced pending capture reports its own rejection token");
    freeze->serviceWorker();
    freezeAudio([&] { failedSilent = freeze->poll(frame); });
    check(failedSilent.failed == 1 && failedSilent.failedToken == 303
          && failedSilent.installed == 0
          && freeze->status().active && freeze->status().source == id,
          "Spectral freeze silent failure reports its exact capture token");
    check(freeze->pin(id, 100, b.left, b.right, DroneSpectralFreeze::CaptureControl{}, 404),
          "Spectral freeze token stale incoming admitted");
    auto nextId = id;
    nextId.revision += 1;
    check(freeze->sourceReplaced(nextId), "Spectral freeze token source replacement");
    Completion staleIncoming;
    freezeAudio([&] { staleIncoming = freeze->poll(frame); });
    check(staleIncoming.rejected == 1 && staleIncoming.rejectedTokenCount == 1
          && staleIncoming.rejectedTokens[0] == 404,
          "Spectral freeze stale incoming pin reports its exact token");
    auto fresh = std::make_unique<DroneSpectralFreeze>();
    check(fresh->prepareStopped(id), "Spectral freeze token fresh prepare");
    check(fresh->pin(id, 120, a.left, a.right, DroneSpectralFreeze::CaptureControl{}, 505),
          "Spectral freeze token installed capture admitted");
    Completion freshQueued, freshInstalled;
    freezeAudio([&] { freshQueued = fresh->poll(0); });
    check(freshQueued.queued == 1, "Spectral freeze token fresh capture queued");
    fresh->serviceWorker();
    freezeAudio([&] { freshInstalled = fresh->poll(64); });
    check(freshInstalled.installed == 1 && freshInstalled.installedToken == 505
          && fresh->status().active,
          "Spectral freeze installation reports its exact capture token");
    freezeAudio([&] { fresh->clear(); });
    fresh->serviceWorker();
    std::cout << "PASS: spectral freeze terminal outcomes carry exact pin tokens\n";
}

void freezeRequestedClearTests(int block) {
    const double rate = 48000.0;
    const auto id = freezeLoop(rate);
    const auto a = freezeTone(rate, 217.3, 0.35, true);
    const auto b = freezeTone(rate, 331.1, 0.32, true, 0.7);
    // A control-requested clear is applied at the next audio poll before any
    // later pin; a pin created after requestClear uses the new fence and adopts.
    {
        auto freeze = std::make_unique<DroneSpectralFreeze>();
        std::uint64_t frame = 0;
        freezeInstallFirst(*freeze, id, a, block, frame);
        check(freeze->status().active, "Requested clear baseline active");
        freeze->requestClear();
        check(freeze->pin(id, 55, b.left, b.right), "Pin after requested clear admitted");
        Completion result;
        freezeAudio([&] { result = freeze->poll(frame); });
        check(result.rejected == 0 && result.queued == 1 && result.installed == 0
              && !freeze->status().active && freeze->status().pending,
              "Requested clear retires active before queuing later pin");
        freeze->serviceWorker();
        Completion adopted;
        freezeAudio([&] { adopted = freeze->poll(frame); });
        check(adopted.installed == 1 && freeze->status().active
              && freeze->status().regionStart == 55,
              "Requested clear followed by pin adopts the later capture");
        freezeAudio([&] {
            for (int i = 0; i < block; ++i) (void)freeze->next();
        });
        freeze->clear();
        freeze->serviceWorker();
    }
    // A pin queued before requestClear is fenced out while the active capture stops.
    {
        auto freeze = std::make_unique<DroneSpectralFreeze>();
        std::uint64_t frame = 0;
        freezeInstallFirst(*freeze, id, a, block, frame);
        check(freeze->pin(id, 77, b.left, b.right), "Pin before requested clear queued");
        freeze->requestClear();
        Completion result;
        freezeAudio([&] { result = freeze->poll(frame); });
        check(result.rejected == 1 && result.queued == 0 && result.installed == 0
              && !freeze->status().active && !freeze->status().pending,
              "Requested clear fences pins created before it");
        freeze->serviceWorker();
    }
    std::cout << "PASS: spectral freeze requested clear ordering at " << block << "\n";
}

void spectralFreezeTests() {
    freezePlaybackTests();
    freezeCrossfadeTests();
    for (int block : {64, 128}) {
        freezeFailurePreservesActive(block);
        freezeStaleCompletions(block);
        freezeConcurrentHandoff(block);
        freezeMorphFailureAndStale(block);
        freezeMorphDeferredAdoption(block);
        freezeRequestedClearTests(block);
    }
    freezeInFlightCancellation();
    freezeOutcomeTokens();
    freezePitchScaleTests();
    freezeMorphTests();
    std::cout << "PASS: spectral freeze capture and playback handoff foundation complete\n";
}

} // namespace
