// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "SpectralDrone.h"
#include "SpscQueue.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace aion {

// Bounded spectral-freeze capture/render handoff for one loop or sampler
// track. One control owner pins immutable regions with source/revision/rate
// identity and optional pitch mapping or gradual morph control; one worker
// performs all SpectralDrone preparation and destruction; one audio owner
// admits requests, adopts prepared captures at block boundaries, either
// crossfades with the existing 10 ms gate ramps or morphs adjacent captures
// with smooth sum-to-one gains, and retires superseded storage. Audio methods
// never allocate, free, lock or read source storage. Preparation failures and
// stale completions leave the active capture untouched.
class DroneSpectralFreeze {
public:
    enum class SourceKind : std::uint8_t { loop = 0, sampler = 1 };
    struct SourceIdentity {
        SourceKind source = SourceKind::loop;
        std::uint32_t track = 0;
        std::uint64_t revision = 1;
        std::uint64_t clearEpoch = 1;
        std::uint64_t projectEpoch = 1;
        double sampleRate = 48000;
        bool operator==(const SourceIdentity&) const = default;
    };
    using Stereo = SpectralDrone::Stereo;
    static constexpr std::size_t frames = SpectralDrone::frames;
    static constexpr std::size_t slotCapacity = 6;
    static constexpr unsigned maxLiveRegions = 6;
    static constexpr unsigned maxIncomingPerPoll = 4;
    static_assert(maxLiveRegions < 7, "SpscQueue<*,8> keeps one slot free");
    static constexpr unsigned maxRejectedOutcomes = maxIncomingPerPoll + slotCapacity;
    struct Completion {
        unsigned installed = 0, failed = 0, rejected = 0, queued = 0;
        std::uint64_t frame = 0;
        // Terminal outcomes carry the exact pin token so callers never attribute a
        // superseded capture's rejection or failure to a newer pending capture.
        std::uint64_t installedToken = 0;
        std::uint64_t failedToken = 0;
        std::array<std::uint64_t, maxRejectedOutcomes> rejectedTokens{};
        unsigned rejectedTokenCount = 0;
    };
    // Per-capture musical control. pitch defaults to preserved original pitch;
    // morphMs 0 uses the existing 10 ms gate crossfade, while 1..4000 ms
    // gradually morphs from the active capture to this adjacent capture with
    // smooth bounded gains that sum to one.
    struct CaptureControl {
        SpectralPitchMap pitch{};
        unsigned morphMs = 0;
        bool operator==(const CaptureControl&) const noexcept = default;
    };
    struct Status {
        bool active = false, pending = false, fading = false, failed = false;
        bool morphing = false;
        unsigned morphRemaining = 0;
        std::uint64_t installations = 0, adoptedFrame = 0;
        SourceIdentity source{};
        std::uint64_t regionStart = 0;
    };

    DroneSpectralFreeze() = default;
    DroneSpectralFreeze(const DroneSpectralFreeze&) = delete;
    DroneSpectralFreeze& operator=(const DroneSpectralFreeze&) = delete;
    ~DroneSpectralFreeze() noexcept { releaseStopped(); }

    // Stopped owner only: both audio and worker must be quiescent. Invalid input
    // preserves the previous component.
    bool prepareStopped(const SourceIdentity& source) noexcept {
        if (!validSource(source)) return false;
        releaseStopped();
        current = source;
        fence.store(1, std::memory_order_release);
        clearRequested.store(0, std::memory_order_release);
        appliedClearRequest = 0;
        return true;
    }
    // Stopped owner only: discard every queued, prepared, active and retired
    // region/drone on this non-audio thread.
    void releaseStopped() noexcept {
        PinnedRegion* raw = nullptr;
        while (incoming.pop(raw)) delete raw;
        while (disposals.pop(raw)) delete raw;
        for (auto& slot : slots) {
            slot.region.reset();
            slot.drone.reset();
            slot.token = 0;
            slot.cancelled.store(false, std::memory_order_relaxed);
            slot.phase.store(Phase::free, std::memory_order_relaxed);
        }
        liveRegions.store(0, std::memory_order_release);
        current = SourceIdentity{};
        current.revision = current.clearEpoch = current.projectEpoch = 0;
        current.sampleRate = 0;
        fence.store(0, std::memory_order_release);
        clearRequested.store(0, std::memory_order_release);
        appliedClearRequest = 0;
        active = fading = pending = nullptr;
        fadeRemaining = morphElapsed = morphTotal = 0;
        morphing = false;
        workerCursor = 0;
        installations = adoptedFrame = 0;
        failed = false;
    }

    // Control owner only (single producer, never audio): copy the region into
    // immutable storage and publish one bounded pin request. Allocations here
    // and in the worker are the only heap work in the component.
    bool pin(const SourceIdentity& source, std::uint64_t regionStart,
             std::span<const float> left, std::span<const float> right) noexcept {
        return pin(source, regionStart, left, right, CaptureControl{}, 0);
    }
    bool pin(const SourceIdentity& source, std::uint64_t regionStart,
             std::span<const float> left, std::span<const float> right,
             const CaptureControl& control) noexcept {
        return pin(source, regionStart, left, right, control, 0);
    }
    bool pin(const SourceIdentity& source, std::uint64_t regionStart,
             std::span<const float> left, std::span<const float> right,
             const CaptureControl& control, std::uint64_t token) noexcept {
        try {
            if (!validSource(source) || !validCaptureControl(control) || left.size() != frames
                || (!right.empty() && right.size() != frames)) return false;
            if (regionStart > std::numeric_limits<std::uint64_t>::max() - frames) return false;
            if (liveRegions.load(std::memory_order_acquire) >= maxLiveRegions) return false;
            if (liveRegions.fetch_add(1, std::memory_order_acq_rel) >= maxLiveRegions) {
                liveRegions.fetch_sub(1, std::memory_order_release);
                return false;
            }
            const auto fenceStamp = fence.load(std::memory_order_acquire);
            std::unique_ptr<PinnedRegion> region;
            try { region = std::make_unique<PinnedRegion>(source, regionStart, fenceStamp, left, right, control, token); }
            catch (...) { liveRegions.fetch_sub(1, std::memory_order_release); throw; }
            if (!incoming.push(region.get())) {
                liveRegions.fetch_sub(1, std::memory_order_release);
                return false;
            }
            (void)region.release();
            return true;
        } catch (...) { return false; }
    }

    // Audio owner, block boundary only. Each source event invalidates every
    // older pin/completion while deliberately keeping the adopted capture
    // playing. Invalid values preserve the current identity unchanged.
    bool sourceReplaced(const SourceIdentity& next) noexcept {
        if (!validSource(next)) return false;
        current = next;
        invalidatePending();
        return true;
    }
    bool sourceCleared(SourceKind source, std::uint32_t track, std::uint64_t clearEpoch) noexcept {
        if (source != current.source || track != current.track) return false;
        current.clearEpoch = clearEpoch;
        invalidatePending();
        return true;
    }
    bool rateChanged(double sampleRate) noexcept {
        if (!std::isfinite(sampleRate) || sampleRate < 8000 || sampleRate > 192000) return false;
        current.sampleRate = sampleRate;
        invalidatePending();
        return true;
    }
    void projectReloaded(std::uint64_t projectEpoch) noexcept {
        current.projectEpoch = projectEpoch;
        invalidatePending();
    }
    // Audio owner, block boundary only: explicit user clear stops the active
    // capture immediately, cancels pending work and fences already queued pins.
    void clear() noexcept {
        (void)fence.fetch_add(1, std::memory_order_acq_rel);
        applyClearState();
    }
    // Control owner only: request an audio-boundary clear without touching audio
    // state. Pins created afterwards carry the new fence and remain admissible.
    void requestClear() noexcept {
        const auto next = fence.fetch_add(1, std::memory_order_acq_rel) + 1;
        clearRequested.store(next, std::memory_order_release);
    }

    // Audio owner, called only between render blocks. Drains a bounded number
    // of control pins, validates identity/fence, adopts at most one prepared
    // capture when no previous crossfade is in flight, and retires stale slots.
    Completion poll(std::uint64_t firstFrame) noexcept {
        Completion result;
        result.frame = firstFrame;
        const auto recordRejected = [&result](std::uint64_t token) noexcept {
            if (result.rejectedTokenCount < result.rejectedTokens.size())
                result.rejectedTokens[result.rejectedTokenCount++] = token;
        };
        const auto requestedClear = clearRequested.load(std::memory_order_acquire);
        if (requestedClear != appliedClearRequest) {
            appliedClearRequest = requestedClear;
            applyClearState();
        }
        const auto currentFence = fence.load(std::memory_order_acquire);
        PinnedRegion* region = nullptr;
        for (unsigned n = 0; n < maxIncomingPerPoll && incoming.pop(region); ++n) {
            if (region->fence != currentFence || !(region->identity == current)) {
                const auto token = region->token;
                rejectIncoming(region);
                ++result.rejected;
                recordRejected(token);
                continue;
            }
            Slot* freeSlot = nullptr;
            for (auto& slot : slots) {
                if (slot.phase.load(std::memory_order_acquire) == Phase::free) {
                    freeSlot = &slot;
                    break;
                }
            }
            if (!freeSlot) {
                const auto token = region->token;
                rejectIncoming(region);
                ++result.rejected;
                recordRejected(token);
                continue;
            }
            if (pending) {
                pending->cancelled.store(true, std::memory_order_release);
                pending = nullptr;
            }
            freeSlot->identity = region->identity;
            freeSlot->fence = region->fence;
            freeSlot->regionStart = region->regionStart;
            freeSlot->control = region->control;
            freeSlot->token = region->token;
            freeSlot->cancelled.store(false, std::memory_order_relaxed);
            freeSlot->region = std::unique_ptr<PinnedRegion>(region);
            freeSlot->phase.store(Phase::queued, std::memory_order_release);
            pending = freeSlot;
            ++result.queued;
        }
        for (auto& slot : slots) {
            const auto phase = slot.phase.load(std::memory_order_acquire);
            if (phase != Phase::ready && phase != Phase::failed) continue;
            if (&slot != pending) {
                slot.phase.store(Phase::retired, std::memory_order_release);
                ++result.rejected;
                recordRejected(slot.token);
                continue;
            }
            if (slot.cancelled.load(std::memory_order_acquire) || slot.fence != currentFence
                || !(slot.identity == current)) {
                pending = nullptr;
                slot.phase.store(Phase::retired, std::memory_order_release);
                ++result.rejected;
                recordRejected(slot.token);
                continue;
            }
            if (phase == Phase::failed || !slot.drone) {
                pending = nullptr;
                slot.phase.store(Phase::retired, std::memory_order_release);
                result.failedToken = slot.token;
                failed = true;
                ++result.failed;
                continue;
            }
            if (fading) continue; // adopt only after the current crossfade completes
            pending = nullptr;
            Slot* old = active;
            active = &slot;
            result.installedToken = slot.token;
            slot.phase.store(Phase::active, std::memory_order_release);
            morphing = false;
            morphElapsed = morphTotal = 0;
            fadeRemaining = 0;
            if (old) {
                old->phase.store(Phase::fading, std::memory_order_release);
                fading = old;
                if (slot.control.morphMs) {
                    slot.drone->open();
                    morphing = true;
                    morphTotal = morphFrames(slot.identity.sampleRate, slot.control.morphMs);
                } else {
                    if (old->drone) old->drone->gate(false);
                    slot.drone->gate(true);
                    fadeRemaining = std::max(rampFrames(old->identity.sampleRate),
                                             rampFrames(slot.identity.sampleRate));
                }
            } else {
                slot.drone->gate(true);
            }
            ++installations;
            adoptedFrame = firstFrame;
            activeSource = slot.identity;
            activeRegionStart = slot.regionStart;
            failed = false;
            ++result.installed;
        }
        return result;
    }

    // Audio owner: one rendered sample. Crossfade replacement runs both
    // captures through their matching 10 ms gate ramps (one out, one in).
    // Morph replacement blends both opened captures with smooth polynomial
    // gains whose sum is exactly one, so headroom stays bounded.
    Stereo next() noexcept {
        if (!active || !active->drone) return {};
        if (morphing && fading) {
            Stereo oldOut{};
            if (fading->drone) oldOut = fading->drone->next();
            const auto newOut = active->drone->next();
            ++morphElapsed;
            if (morphElapsed >= morphTotal) {
                Slot* old = fading;
                fading = nullptr;
                morphing = false;
                morphElapsed = morphTotal = 0;
                old->phase.store(Phase::retired, std::memory_order_release);
                return newOut;
            }
            const double t = static_cast<double>(morphElapsed) / static_cast<double>(morphTotal);
            const double w = t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
            const double oldGain = 1.0 - w;
            return {static_cast<float>(oldGain * oldOut.left + w * newOut.left),
                    static_cast<float>(oldGain * oldOut.right + w * newOut.right)};
        }
        if (!fading || fadeRemaining == 0) return active->drone->next();
        Stereo oldOut{};
        if (fading->drone) oldOut = fading->drone->next();
        const auto newOut = active->drone->next();
        if (--fadeRemaining == 0) {
            Slot* old = fading;
            fading = nullptr;
            old->phase.store(Phase::retired, std::memory_order_release);
        }
        return {oldOut.left + newOut.left, oldOut.right + newOut.right};
    }

    // Sole worker only: reclaim retired slots, free rejected pins and prepare at
    // most one queued region. Every allocation and deletion stays off audio.
    bool serviceWorker() noexcept {
        bool did = reclaimRetired();
        PinnedRegion* raw = nullptr;
        while (disposals.pop(raw)) {
            if (!raw) continue;
            delete raw;
            liveRegions.fetch_sub(1, std::memory_order_release);
            did = true;
        }
        for (unsigned i = 0; i < slotCapacity; ++i) {
            auto& slot = slots[workerCursor];
            workerCursor = (workerCursor + 1) % slotCapacity;
            if (slot.phase.load(std::memory_order_acquire) != Phase::queued) continue;
            slot.phase.store(Phase::preparing, std::memory_order_relaxed);
            bool ok = false;
            if (!slot.cancelled.load(std::memory_order_acquire) && slot.region) {
                try {
                    slot.drone.emplace();
                    const auto& region = *slot.region;
                    const std::span<const float> left(region.left.data(), region.left.size());
                    std::span<const float> right;
                    if (!region.right.empty())
                        right = std::span<const float>(region.right.data(), region.right.size());
                    ok = slot.drone->prepare(left, right, region.identity.sampleRate,
                                             slot.control.pitch);
                } catch (...) { ok = false; }
            }
            discardRegion(slot.region);
            if (!ok) slot.drone.reset();
            slot.phase.store(ok ? Phase::ready : Phase::failed, std::memory_order_release);
            did = true;
            break;
        }
        return did;
    }

    // Audio owner inspection only.
    Status status() const noexcept {
        Status result;
        result.active = active != nullptr;
        result.pending = pending != nullptr;
        result.fading = fading != nullptr;
        result.morphing = morphing;
        result.morphRemaining = morphing && morphTotal > morphElapsed
            ? morphTotal - morphElapsed : 0;
        result.failed = failed;
        result.installations = installations;
        result.adoptedFrame = adoptedFrame;
        if (active) {
            result.source = activeSource;
            result.regionStart = activeRegionStart;
        }
        return result;
    }

private:
    enum class Phase : std::uint8_t { free, queued, preparing, ready, failed, active, fading, retired };
    static_assert(std::atomic<Phase>::is_always_lock_free);
    static_assert(std::atomic<bool>::is_always_lock_free);
    struct PinnedRegion {
        const SourceIdentity identity;
        const std::uint64_t regionStart;
        const std::uint64_t fence;
        const std::vector<float> left;
        const std::vector<float> right;
        const CaptureControl control;
        const std::uint64_t token;
        PinnedRegion(const SourceIdentity& id, std::uint64_t start, std::uint64_t f,
                     std::span<const float> l, std::span<const float> r,
                     const CaptureControl& c, std::uint64_t t)
            : identity(id), regionStart(start), fence(f),
              left(l.begin(), l.end()),
              right(r.empty() ? std::vector<float>{} : std::vector<float>(r.begin(), r.end())),
              control(c), token(t) {}
    };
    struct Slot {
        std::atomic<Phase> phase{Phase::free};
        std::atomic<bool> cancelled{false};
        SourceIdentity identity{};
        std::uint64_t fence = 0;
        std::uint64_t regionStart = 0;
        CaptureControl control{};
        std::uint64_t token = 0;
        std::unique_ptr<PinnedRegion> region; // audio -> worker, never freed on audio
        std::optional<SpectralDrone> drone;   // worker writes, audio reads, worker destroys
    };

    static bool validSource(const SourceIdentity& source) noexcept {
        if (!std::isfinite(source.sampleRate) || source.sampleRate < 8000
            || source.sampleRate > 192000) return false;
        if (source.source == SourceKind::loop) return source.track < 20;
        if (source.source == SourceKind::sampler) return source.track < 10;
        return false;
    }
    static std::uint32_t rampFrames(double rate) noexcept {
        const double count = std::round(rate * 0.01);
        return count >= 1.0 ? static_cast<std::uint32_t>(count) : 1u;
    }
    static bool validCaptureControl(const CaptureControl& control) noexcept {
        if (!validSpectralPitchMap(control.pitch)) return false;
        return control.morphMs <= 4000;
    }
    static std::uint32_t morphFrames(double rate, unsigned morphMs) noexcept {
        const double count = std::round(rate * static_cast<double>(morphMs) / 1000.0);
        return count >= 1.0 ? static_cast<std::uint32_t>(count) : 1u;
    }
    void applyClearState() noexcept {
        if (pending) {
            pending->cancelled.store(true, std::memory_order_release);
            pending = nullptr;
        }
        if (active) {
            active->phase.store(Phase::retired, std::memory_order_release);
            active = nullptr;
        }
        if (fading) {
            fading->phase.store(Phase::retired, std::memory_order_release);
            fading = nullptr;
        }
        fadeRemaining = morphElapsed = morphTotal = 0;
        morphing = false;
        failed = false;
    }
    void invalidatePending() noexcept {
        (void)fence.fetch_add(1, std::memory_order_acq_rel);
        if (pending) {
            pending->cancelled.store(true, std::memory_order_release);
            pending = nullptr;
        }
    }
    void rejectIncoming(PinnedRegion* region) noexcept {
        if (!region) return;
        // maxLiveRegions < the queue's usable slots guarantees room; the worker
        // performs the only deletion.
        (void)disposals.push(region);
    }
    void discardRegion(std::unique_ptr<PinnedRegion>& region) noexcept {
        if (!region) return;
        region.reset();
        liveRegions.fetch_sub(1, std::memory_order_release);
    }
    bool reclaimRetired() noexcept {
        bool did = false;
        for (auto& slot : slots) {
            if (slot.phase.load(std::memory_order_acquire) != Phase::retired) continue;
            discardRegion(slot.region);
            slot.drone.reset();
            slot.control = CaptureControl{};
            slot.token = 0;
            slot.cancelled.store(false, std::memory_order_relaxed);
            slot.phase.store(Phase::free, std::memory_order_release);
            did = true;
        }
        return did;
    }

    std::array<Slot, slotCapacity> slots{};
    SpscQueue<PinnedRegion*, 8> incoming;
    SpscQueue<PinnedRegion*, 8> disposals;
    std::atomic<std::uint64_t> fence{0};
    std::atomic<std::uint64_t> clearRequested{0};
    std::uint64_t appliedClearRequest = 0;
    std::atomic<unsigned> liveRegions{0};
    SourceIdentity current{};
    Slot* active = nullptr;
    Slot* fading = nullptr;
    Slot* pending = nullptr;
    std::uint32_t fadeRemaining = 0;
    std::uint32_t morphElapsed = 0, morphTotal = 0;
    bool morphing = false;
    unsigned workerCursor = 0;
    std::uint64_t installations = 0, adoptedFrame = 0;
    SourceIdentity activeSource{};
    std::uint64_t activeRegionStart = 0;
    bool failed = false;
};

} // namespace aion
