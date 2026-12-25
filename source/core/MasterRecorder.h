#pragma once
#include "core/DroneBank.h"
#include "core/SamplerBank.h"
#include "core/LoopTrackMask.h"
#include "core/SpscQueue.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
namespace aion {
inline constexpr unsigned droneStemTrackCapacity = 32;
using DroneStemMask = std::uint32_t;
inline constexpr DroneStemMask allDroneStemTracks =
    (DroneStemMask{1} << droneCapacity) - 1;
constexpr bool validDroneStemMask(DroneStemMask tracks) noexcept {
    return tracks != 0 && (tracks & ~allDroneStemTracks) == 0;
}
inline constexpr unsigned samplerStemTrackCapacity = 32;
using SamplerStemMask = std::uint32_t;
inline constexpr SamplerStemMask allSamplerStemTracks =
    (SamplerStemMask{1} << samplerCapacity) - 1;
constexpr bool validSamplerStemMask(SamplerStemMask tracks) noexcept {
    return tracks != 0 && (tracks & ~allSamplerStemTracks) == 0;
}
static_assert(samplerCapacity < 32, "sampler stem mask shift must stay well-defined");
// Explicit RECORD MASTER + EXP INPUT + loop/drone/sampler EXP ALL ownership. The audio
// callback is the sole producer of the sample-aligned ring (performed master,
// input 0 DRY/WET stems and selected audible loop/drone/sampler track DRY/WET
// stems) and the sole authority for start/stop frames. The message thread
// consumes bounded events and drains the ring to disk. All storage (ring,
// event/command queues) is allocated off the audio path; the audio path never
// allocates, frees, locks, waits or performs I/O.
enum class MasterRecordEventKind : std::uint8_t {
    started, stopped, cancelled, rejected, overflow, limitReached
};
struct MasterRecordEvent {
    std::uint64_t token = 0, frame = 0, frames = 0;
    std::uint32_t generation = 0;
    MasterRecordEventKind kind = MasterRecordEventKind::rejected;
    double sampleRate = 0;
};
class MasterRecorder {
public:
    MasterRecorder() = default;
    // Stopped message-owner lifecycle only. `ringFrames` bounds unread audio;
    // `maxFrames` bounds one take so recording can never be unlimited.
    void prepare(double sampleRate, std::uint32_t ringFrames, std::uint64_t maxFrames) {
        sampleRate_ = sampleRate > 0 && sampleRate < 1.0e9 ? sampleRate : 48000.0;
        auto frames = ringFrames < 2 ? 2u : ringFrames;
        if (frames > (1u << 24)) frames = 1u << 24;
        std::uint32_t capacity = 1;
        while (capacity < frames && capacity < (1u << 30)) capacity <<= 1;
        frames_.assign(capacity, Frame{});
        mask_ = capacity - 1;
        maxFrames_ = maxFrames < 2 ? 2 : maxFrames;
        write_.store(0, std::memory_order_relaxed);
        read_.store(0, std::memory_order_relaxed);
        active_ = false;
        token_ = 0;
        startFrame_ = 0;
        writtenFrames_ = 0;
        activeLoopRing_ = nullptr;
        activeLoopMask_ = 0;
        publishedLoopRing_.store(nullptr, std::memory_order_release);
        stagedLoopRing_.reset();
        for (auto& holder : loopRings_) holder = LoopRingHolder{};
        loopRingCount_ = 0;
        activeDroneRing_ = nullptr;
        activeDroneMask_ = 0;
        publishedDroneRing_.store(nullptr, std::memory_order_release);
        stagedDroneRing_.reset();
        for (auto& holder : droneRings_) holder = DroneRingHolder{};
        droneRingCount_ = 0;
        activeSamplerRing_ = nullptr;
        activeSamplerMask_ = 0;
        publishedSamplerRing_.store(nullptr, std::memory_order_release);
        stagedSamplerRing_.reset();
        for (auto& holder : samplerRings_) holder = SamplerRingHolder{};
        samplerRingCount_ = 0;
        MasterRecordEvent discard{};
        while (events_.pop(discard)) {}
        Command discardCommand{};
        while (commands_.pop(discardCommand)) {}
    }
    // Message owner, before enqueueStart. Allocates bounded loop-stem storage
    // only for the audible committed tracks selected for this take. At most one
    // pending retired ring plus the current take are retained, so repeated
    // failed/cancelled starts can never grow storage without bound.
    bool prepareLoopStems(LoopTrackMask mask) {
        if (mask == 0) {
            stagedLoopRing_.reset();
            return true;
        }
        if (!validLoopTrackMask(mask) || mask_ == 0 || stagedLoopRing_
            || loopRingCount_ >= loopRings_.size()) return false;
        auto ring = std::make_unique<LoopStemRing>();
        ring->mask = mask;
        ring->ringFrames = mask_ + 1;
        unsigned slot = 0;
        for (unsigned track = 0; track < loopTrackMaskCount; ++track) {
            if (!(mask & singleLoopTrack(track))) continue;
            ring->tracks[slot++] = static_cast<std::uint8_t>(track);
        }
        ring->count = slot;
        ring->data.assign(static_cast<std::size_t>(ring->ringFrames) * slot * 4, 0.0f);
        stagedLoopRing_ = std::move(ring);
        return true;
    }
    // Message owner, before enqueueStart. Bounded drone stem storage for the
    // active committed drone tracks selected for this take.
    bool prepareDroneStems(DroneStemMask mask) {
        if (mask == 0) {
            stagedDroneRing_.reset();
            return true;
        }
        if (mask_ == 0 || !validDroneStemMask(mask) || stagedDroneRing_
            || droneRingCount_ >= droneRings_.size()) return false;
        auto ring = std::make_unique<DroneStemRing>();
        ring->mask = mask;
        ring->ringFrames = mask_ + 1;
        unsigned slot = 0;
        for (unsigned track = 0; track < droneCapacity; ++track) {
            if (!(mask & (std::uint32_t{1} << track))) continue;
            ring->tracks[slot++] = static_cast<std::uint8_t>(track);
        }
        if (slot == 0) return false;
        ring->count = slot;
        ring->data.assign(static_cast<std::size_t>(ring->ringFrames) * slot * 4, 0.0f);
        stagedDroneRing_ = std::move(ring);
        return true;
    }
    // Message owner, before enqueueStart. Bounded sampler stem storage for the
    // active committed sampler tracks selected for this take.
    bool prepareSamplerStems(SamplerStemMask mask) {
        if (mask == 0) {
            stagedSamplerRing_.reset();
            return true;
        }
        if (mask_ == 0 || !validSamplerStemMask(mask) || stagedSamplerRing_
            || samplerRingCount_ >= samplerRings_.size()) return false;
        auto ring = std::make_unique<SamplerStemRing>();
        ring->mask = mask;
        ring->ringFrames = mask_ + 1;
        unsigned slot = 0;
        for (unsigned track = 0; track < samplerCapacity; ++track) {
            if (!(mask & (SamplerStemMask{1} << track))) continue;
            ring->tracks[slot++] = static_cast<std::uint8_t>(track);
        }
        if (slot == 0) return false;
        ring->count = slot;
        ring->data.assign(static_cast<std::size_t>(ring->ringFrames) * slot * 4, 0.0f);
        stagedSamplerRing_ = std::move(ring);
        return true;
    }
    // Admission failure before any start command was queued: safe to drop.
    void discardPreparedLoopStems() noexcept { stagedLoopRing_.reset(); }
    void discardPreparedDroneStems() noexcept { stagedDroneRing_.reset(); }
    void discardPreparedSamplerStems() noexcept { stagedSamplerRing_.reset(); }
    // Message owner after the take is finalized/aborted and will never drain
    // this ring again. The ring is freed once the audio owner has also left it.
    void retireLoopStems(std::uint64_t token) noexcept {
        for (unsigned i = 0; i < loopRingCount_;) {
            if (loopRings_[i].token == token && !loopRings_[i].messageDone) {
                loopRings_[i].messageDone = true;
                clearPublishedRing(loopRings_[i].ring.get());
                if (loopRings_[i].audioDone) {
                    removeRing(i);
                    continue;
                }
            }
            ++i;
        }
    }
    void retireDroneStems(std::uint64_t token) noexcept {
        for (unsigned i = 0; i < droneRingCount_;) {
            if (droneRings_[i].token == token && !droneRings_[i].messageDone) {
                droneRings_[i].messageDone = true;
                clearPublishedDroneRing(droneRings_[i].ring.get());
                if (droneRings_[i].audioDone) {
                    removeDroneRing(i);
                    continue;
                }
            }
            ++i;
        }
    }
    void retireSamplerStems(std::uint64_t token) noexcept {
        for (unsigned i = 0; i < samplerRingCount_;) {
            if (samplerRings_[i].token == token && !samplerRings_[i].messageDone) {
                samplerRings_[i].messageDone = true;
                clearPublishedSamplerRing(samplerRings_[i].ring.get());
                if (samplerRings_[i].audioDone) {
                    removeSamplerRing(i);
                    continue;
                }
            }
            ++i;
        }
    }
    void retireStems(std::uint64_t token) noexcept {
        retireLoopStems(token);
        retireDroneStems(token);
        retireSamplerStems(token);
    }
    // Message owner forwards every popped audio event here. A newer token proves
    // all earlier commands (including a cancel/stop) were already applied.
    void noteEvent(const MasterRecordEvent& event) noexcept {
        for (unsigned i = 0; i < loopRingCount_;) {
            auto& holder = loopRings_[i];
            if (event.token > holder.token) {
                if (event.kind != MasterRecordEventKind::rejected) holder.audioDone = true;
            } else if (event.token == holder.token)
                holder.audioDone = event.kind != MasterRecordEventKind::started;
            if (holder.audioDone && holder.messageDone) {
                removeRing(i);
                continue;
            }
            ++i;
        }
        for (unsigned i = 0; i < droneRingCount_;) {
            auto& holder = droneRings_[i];
            if (event.token > holder.token) {
                if (event.kind != MasterRecordEventKind::rejected) holder.audioDone = true;
            } else if (event.token == holder.token)
                holder.audioDone = event.kind != MasterRecordEventKind::started;
            if (holder.audioDone && holder.messageDone) {
                removeDroneRing(i);
                continue;
            }
            ++i;
        }
        for (unsigned i = 0; i < samplerRingCount_;) {
            auto& holder = samplerRings_[i];
            if (event.token > holder.token) {
                if (event.kind != MasterRecordEventKind::rejected) holder.audioDone = true;
            } else if (event.token == holder.token)
                holder.audioDone = event.kind != MasterRecordEventKind::started;
            if (holder.audioDone && holder.messageDone) {
                removeSamplerRing(i);
                continue;
            }
            ++i;
        }
    }
    bool enqueueStart(std::uint64_t token, std::uint32_t generation) noexcept {
        return enqueueStart(token, generation, 0, 0);
    }
    bool enqueueStart(std::uint64_t token, std::uint32_t generation,
                      LoopTrackMask loopStems) noexcept {
        return enqueueStart(token, generation, loopStems, 0);
    }
    bool enqueueStart(std::uint64_t token, std::uint32_t generation,
                      LoopTrackMask loopStems, DroneStemMask droneStems) noexcept {
        return enqueueStart(token, generation, loopStems, droneStems, 0);
    }
    bool enqueueStart(std::uint64_t token, std::uint32_t generation,
                      LoopTrackMask loopStems, DroneStemMask droneStems,
                      SamplerStemMask samplerStems) noexcept {
        if (!token || !generation) return false;
        LoopStemRing* loopRing = nullptr;
        DroneStemRing* droneRing = nullptr;
        SamplerStemRing* samplerRing = nullptr;
        if (loopStems == 0) {
            if (stagedLoopRing_) return false;
        } else {
            if (!validLoopTrackMask(loopStems) || !stagedLoopRing_
                || stagedLoopRing_->mask != loopStems
                || loopRingCount_ >= loopRings_.size()) return false;
            loopRing = stagedLoopRing_.get();
        }
        if (droneStems == 0) {
            if (stagedDroneRing_) return false;
        } else {
            if (!validDroneStemMask(droneStems) || !stagedDroneRing_
                || stagedDroneRing_->mask != droneStems
                || droneRingCount_ >= droneRings_.size()) return false;
            droneRing = stagedDroneRing_.get();
        }
        if (samplerStems == 0) {
            if (stagedSamplerRing_) return false;
        } else {
            if (!validSamplerStemMask(samplerStems) || !stagedSamplerRing_
                || stagedSamplerRing_->mask != samplerStems
                || samplerRingCount_ >= samplerRings_.size()) return false;
            samplerRing = stagedSamplerRing_.get();
        }
        for (unsigned i = 0; i < loopRingCount_; ++i)
            if (loopRings_[i].token == token) return false;
        for (unsigned i = 0; i < droneRingCount_; ++i)
            if (droneRings_[i].token == token) return false;
        for (unsigned i = 0; i < samplerRingCount_; ++i)
            if (samplerRings_[i].token == token) return false;
        if (!commands_.push({token, generation, CommandKind::start, loopStems, loopRing,
                droneStems, droneRing, samplerStems, samplerRing})) return false;
        if (loopRing) {
            auto& holder = loopRings_[loopRingCount_++];
            holder.token = token;
            holder.audioDone = false;
            holder.messageDone = false;
            holder.ring = std::move(stagedLoopRing_);
        }
        if (droneRing) {
            auto& holder = droneRings_[droneRingCount_++];
            holder.token = token;
            holder.audioDone = false;
            holder.messageDone = false;
            holder.ring = std::move(stagedDroneRing_);
        }
        if (samplerRing) {
            auto& holder = samplerRings_[samplerRingCount_++];
            holder.token = token;
            holder.audioDone = false;
            holder.messageDone = false;
            holder.ring = std::move(stagedSamplerRing_);
        }
        return true;
    }
    bool enqueueStop(std::uint64_t token, std::uint32_t generation) noexcept {
        if (!token || !generation) return false;
        return commands_.push({token, generation, CommandKind::stop, 0, nullptr});
    }
    bool enqueueCancel(std::uint64_t token, std::uint32_t generation) noexcept {
        if (!token || !generation) return false;
        return commands_.push({token, generation, CommandKind::cancel, 0, nullptr});
    }
    // Audio owner. Consumes pending commands at the exact sample frame.
    void applyRequests(std::uint64_t frame, std::uint32_t generation) noexcept {
        Command command{};
        while (commands_.pop(command)) {
            if (command.generation != generation || command.token == 0) {
                publish(MasterRecordEventKind::rejected, command.token, command.generation, frame);
                continue;
            }
            if (command.kind == CommandKind::start) {
                if (active_
                    || write_.load(std::memory_order_relaxed) != read_.load(std::memory_order_acquire)
                    || (command.loopStems != 0
                        && (!command.loopRing || !validLoopTrackMask(command.loopStems)
                            || command.loopRing->mask != command.loopStems))
                    || (command.loopStems == 0 && command.loopRing != nullptr)
                    || (command.droneStems != 0
                        && (!validDroneStemMask(command.droneStems)
                            || !command.droneRing
                            || command.droneRing->mask != command.droneStems
                            || command.droneRing->count == 0
                            || command.droneRing->count > droneCapacity))
                    || (command.droneStems == 0 && command.droneRing != nullptr)
                    || (command.samplerStems != 0
                        && (!validSamplerStemMask(command.samplerStems)
                            || !command.samplerRing
                            || command.samplerRing->mask != command.samplerStems
                            || command.samplerRing->count == 0
                            || command.samplerRing->count > samplerCapacity))
                    || (command.samplerStems == 0 && command.samplerRing != nullptr)) {
                    publish(MasterRecordEventKind::rejected, command.token, generation, frame);
                    continue;
                }
                active_ = true;
                token_ = command.token;
                generation_ = generation;
                startFrame_ = frame;
                writtenFrames_ = 0;
                activeLoopRing_ = command.loopRing;
                activeLoopMask_ = command.loopStems;
                publishedLoopRing_.store(command.loopRing, std::memory_order_release);
                activeDroneRing_ = command.droneRing;
                activeDroneMask_ = command.droneStems;
                publishedDroneRing_.store(command.droneRing, std::memory_order_release);
                activeSamplerRing_ = command.samplerRing;
                activeSamplerMask_ = command.samplerStems;
                publishedSamplerRing_.store(command.samplerRing, std::memory_order_release);
                publish(MasterRecordEventKind::started, command.token, generation, frame);
            } else if (command.kind == CommandKind::stop) {
                if (active_ && command.token == token_) {
                    active_ = false;
                    activeLoopRing_ = nullptr;
                    activeLoopMask_ = 0;
                    activeDroneRing_ = nullptr;
                    activeDroneMask_ = 0;
                    activeSamplerRing_ = nullptr;
                    activeSamplerMask_ = 0;
                    publish(MasterRecordEventKind::stopped, command.token, generation, frame);
                }
            } else {
                const bool owned = active_ && command.token == token_;
                if (owned) {
                    active_ = false;
                    activeLoopRing_ = nullptr;
                    activeLoopMask_ = 0;
                    activeDroneRing_ = nullptr;
                    activeDroneMask_ = 0;
                    activeSamplerRing_ = nullptr;
                    activeSamplerMask_ = 0;
                }
                publish(MasterRecordEventKind::cancelled, command.token, generation, frame);
            }
        }
    }
    // Audio owner, after the performed master mix for this sample is known.
    // `left`/`right` are the pre-limiter, pre-click performed mix; the dry/wet
    // pairs are the approved input 0, loop and drone stem taps for the exact
    // same frame.
    void write(float left, float right, std::uint64_t frame) noexcept {
        write(left, right, 0.0f, 0.0f, 0.0f, 0.0f, frame);
    }
    void write(float left, float right, float dryLeft, float dryRight,
               float wetLeft, float wetRight, std::uint64_t frame) noexcept {
        write(left, right, dryLeft, dryRight, wetLeft, wetRight,
            nullptr, nullptr, nullptr, nullptr, frame);
    }
    void write(float left, float right, float dryLeft, float dryRight,
               float wetLeft, float wetRight,
               const float* loopDryLeft, const float* loopDryRight,
               const float* loopWetLeft, const float* loopWetRight,
               std::uint64_t frame) noexcept {
        write(left, right, dryLeft, dryRight, wetLeft, wetRight,
            loopDryLeft, loopDryRight, loopWetLeft, loopWetRight,
            nullptr, nullptr, nullptr, nullptr, frame);
    }
    void write(float left, float right, float dryLeft, float dryRight,
               float wetLeft, float wetRight,
               const float* loopDryLeft, const float* loopDryRight,
               const float* loopWetLeft, const float* loopWetRight,
               const float* droneDryLeft, const float* droneDryRight,
               const float* droneWetLeft, const float* droneWetRight,
               std::uint64_t frame) noexcept {
        write(left, right, dryLeft, dryRight, wetLeft, wetRight,
            loopDryLeft, loopDryRight, loopWetLeft, loopWetRight,
            droneDryLeft, droneDryRight, droneWetLeft, droneWetRight,
            nullptr, nullptr, nullptr, nullptr, frame);
    }
    void write(float left, float right, float dryLeft, float dryRight,
               float wetLeft, float wetRight,
               const float* loopDryLeft, const float* loopDryRight,
               const float* loopWetLeft, const float* loopWetRight,
               const float* droneDryLeft, const float* droneDryRight,
               const float* droneWetLeft, const float* droneWetRight,
               const float* samplerDryLeft, const float* samplerDryRight,
               const float* samplerWetLeft, const float* samplerWetRight,
               std::uint64_t frame) noexcept {
        if (!active_) return;
        if (writtenFrames_ >= maxFrames_) {
            active_ = false;
            activeLoopRing_ = nullptr;
            activeLoopMask_ = 0;
            activeDroneRing_ = nullptr;
            activeDroneMask_ = 0;
            activeSamplerRing_ = nullptr;
            activeSamplerMask_ = 0;
            publish(MasterRecordEventKind::limitReached, token_, generation_, frame);
            return;
        }
        const auto writeCount = write_.load(std::memory_order_relaxed);
        const auto readCount = read_.load(std::memory_order_acquire);
        if (writeCount - readCount >= static_cast<std::uint64_t>(mask_) + 1) {
            active_ = false;
            activeLoopRing_ = nullptr;
            activeLoopMask_ = 0;
            activeDroneRing_ = nullptr;
            activeDroneMask_ = 0;
            activeSamplerRing_ = nullptr;
            activeSamplerMask_ = 0;
            publish(MasterRecordEventKind::overflow, token_, generation_, frame);
            return;
        }
        const auto index = static_cast<std::uint32_t>(writeCount) & mask_;
        frames_[index] = Frame{left, right, dryLeft, dryRight, wetLeft, wetRight};
        if (activeLoopMask_ != 0 && activeLoopRing_ && activeLoopRing_->count != 0) {
            auto* ring = activeLoopRing_;
            auto* base = ring->data.data()
                + static_cast<std::size_t>(index) * ring->count * 4;
            for (unsigned slot = 0; slot < ring->count; ++slot) {
                const auto track = ring->tracks[slot];
                const auto offset = static_cast<std::size_t>(slot) * 4;
                base[offset + 0] = loopDryLeft ? loopDryLeft[track] : 0.0f;
                base[offset + 1] = loopDryRight ? loopDryRight[track] : 0.0f;
                base[offset + 2] = loopWetLeft ? loopWetLeft[track] : 0.0f;
                base[offset + 3] = loopWetRight ? loopWetRight[track] : 0.0f;
            }
        }
        if (activeDroneMask_ != 0 && activeDroneRing_ && activeDroneRing_->count != 0) {
            auto* ring = activeDroneRing_;
            auto* base = ring->data.data()
                + static_cast<std::size_t>(index) * ring->count * 4;
            for (unsigned slot = 0; slot < ring->count; ++slot) {
                const auto track = ring->tracks[slot];
                const auto offset = static_cast<std::size_t>(slot) * 4;
                base[offset + 0] = droneDryLeft ? droneDryLeft[track] : 0.0f;
                base[offset + 1] = droneDryRight ? droneDryRight[track] : 0.0f;
                base[offset + 2] = droneWetLeft ? droneWetLeft[track] : 0.0f;
                base[offset + 3] = droneWetRight ? droneWetRight[track] : 0.0f;
            }
        }
        if (activeSamplerMask_ != 0 && activeSamplerRing_ && activeSamplerRing_->count != 0) {
            auto* ring = activeSamplerRing_;
            auto* base = ring->data.data()
                + static_cast<std::size_t>(index) * ring->count * 4;
            for (unsigned slot = 0; slot < ring->count; ++slot) {
                const auto track = ring->tracks[slot];
                const auto offset = static_cast<std::size_t>(slot) * 4;
                base[offset + 0] = samplerDryLeft ? samplerDryLeft[track] : 0.0f;
                base[offset + 1] = samplerDryRight ? samplerDryRight[track] : 0.0f;
                base[offset + 2] = samplerWetLeft ? samplerWetLeft[track] : 0.0f;
                base[offset + 3] = samplerWetRight ? samplerWetRight[track] : 0.0f;
            }
        }
        writtenFrames_++;
        write_.store(writeCount + 1, std::memory_order_release);
    }
    // Message owner. Copies at most `capacity` published frames. Never waits.
    bool drain(float* left, float* right, unsigned capacity, unsigned& frames) noexcept {
        if (!left || !right || !capacity) {
            frames = 0;
            return true;
        }
        return drainImpl(left, right, nullptr, nullptr, nullptr, nullptr,
            nullptr, nullptr, nullptr, nullptr, 0,
            nullptr, nullptr, nullptr, nullptr, 0,
            nullptr, nullptr, nullptr, nullptr, 0, capacity, frames);
    }
    bool drainStems(float* left, float* right, float* dryLeft, float* dryRight,
                    float* wetLeft, float* wetRight, unsigned capacity,
                    unsigned& frames) noexcept {
        if (!left || !right || !dryLeft || !dryRight || !wetLeft || !wetRight || !capacity) {
            frames = 0;
            return true;
        }
        return drainImpl(left, right, dryLeft, dryRight, wetLeft, wetRight,
            nullptr, nullptr, nullptr, nullptr, 0,
            nullptr, nullptr, nullptr, nullptr, 0,
            nullptr, nullptr, nullptr, nullptr, 0, capacity, frames);
    }
    bool drainAll(float* left, float* right, float* dryLeft, float* dryRight,
                  float* wetLeft, float* wetRight,
                  float* const* loopDryLeft, float* const* loopDryRight,
                  float* const* loopWetLeft, float* const* loopWetRight,
                  unsigned loopSlots, unsigned capacity, unsigned& frames) noexcept {
        if (!left || !right || !dryLeft || !dryRight || !wetLeft || !wetRight || !capacity) {
            frames = 0;
            return true;
        }
        return drainImpl(left, right, dryLeft, dryRight, wetLeft, wetRight,
            loopDryLeft, loopDryRight, loopWetLeft, loopWetRight, loopSlots,
            nullptr, nullptr, nullptr, nullptr, 0,
            nullptr, nullptr, nullptr, nullptr, 0, capacity, frames);
    }
    bool drainAllWithDroneStems(float* left, float* right, float* dryLeft, float* dryRight,
                  float* wetLeft, float* wetRight,
                  float* const* loopDryLeft, float* const* loopDryRight,
                  float* const* loopWetLeft, float* const* loopWetRight,
                  unsigned loopSlots,
                  float* const* droneDryLeft, float* const* droneDryRight,
                  float* const* droneWetLeft, float* const* droneWetRight,
                  unsigned droneSlots, unsigned capacity, unsigned& frames) noexcept {
        if (!left || !right || !dryLeft || !dryRight || !wetLeft || !wetRight || !capacity) {
            frames = 0;
            return true;
        }
        return drainImpl(left, right, dryLeft, dryRight, wetLeft, wetRight,
            loopDryLeft, loopDryRight, loopWetLeft, loopWetRight, loopSlots,
            droneDryLeft, droneDryRight, droneWetLeft, droneWetRight,
            droneSlots, nullptr, nullptr, nullptr, nullptr, 0, capacity, frames);
    }
    bool drainAllWithDroneAndSamplerStems(float* left, float* right, float* dryLeft, float* dryRight,
                  float* wetLeft, float* wetRight,
                  float* const* loopDryLeft, float* const* loopDryRight,
                  float* const* loopWetLeft, float* const* loopWetRight,
                  unsigned loopSlots,
                  float* const* droneDryLeft, float* const* droneDryRight,
                  float* const* droneWetLeft, float* const* droneWetRight,
                  unsigned droneSlots,
                  float* const* samplerDryLeft, float* const* samplerDryRight,
                  float* const* samplerWetLeft, float* const* samplerWetRight,
                  unsigned samplerSlots, unsigned capacity, unsigned& frames) noexcept {
        if (!left || !right || !dryLeft || !dryRight || !wetLeft || !wetRight || !capacity) {
            frames = 0;
            return true;
        }
        return drainImpl(left, right, dryLeft, dryRight, wetLeft, wetRight,
            loopDryLeft, loopDryRight, loopWetLeft, loopWetRight, loopSlots,
            droneDryLeft, droneDryRight, droneWetLeft, droneWetRight,
            droneSlots, samplerDryLeft, samplerDryRight, samplerWetLeft, samplerWetRight,
            samplerSlots, capacity, frames);
    }
    void discard() noexcept {
        const auto writeCount = write_.load(std::memory_order_acquire);
        read_.store(writeCount, std::memory_order_release);
    }
    bool popEvent(MasterRecordEvent& event) noexcept { return events_.pop(event); }
    std::uint64_t available() const noexcept {
        return write_.load(std::memory_order_acquire) - read_.load(std::memory_order_acquire);
    }
    double sampleRate() const noexcept { return sampleRate_; }
    std::uint64_t maxFrames() const noexcept { return maxFrames_; }
    bool active() const noexcept { return active_; }
    std::uint64_t token() const noexcept { return token_; }
    std::uint64_t framesWritten() const noexcept { return writtenFrames_; }
    LoopTrackMask activeLoopStemMask() const noexcept { return active_ ? activeLoopMask_ : 0; }
    DroneStemMask activeDroneStemMask() const noexcept { return active_ ? activeDroneMask_ : 0; }
    SamplerStemMask activeSamplerStemMask() const noexcept { return active_ ? activeSamplerMask_ : 0; }
private:
    struct Frame {
        float left = 0, right = 0, dryLeft = 0, dryRight = 0, wetLeft = 0, wetRight = 0;
    };
    struct LoopStemRing {
        LoopTrackMask mask = 0;
        std::uint32_t ringFrames = 0;
        std::array<std::uint8_t, loopTrackMaskCount> tracks{};
        unsigned count = 0;
        std::vector<float> data;
    };
    struct LoopRingHolder {
        std::uint64_t token = 0;
        bool audioDone = false;
        bool messageDone = false;
        std::unique_ptr<LoopStemRing> ring;
    };
    struct DroneStemRing {
        DroneStemMask mask = 0;
        std::uint32_t ringFrames = 0;
        std::array<std::uint8_t, droneStemTrackCapacity> tracks{};
        unsigned count = 0;
        std::vector<float> data;
    };
    struct DroneRingHolder {
        std::uint64_t token = 0;
        bool audioDone = false;
        bool messageDone = false;
        std::unique_ptr<DroneStemRing> ring;
    };
    struct SamplerStemRing {
        SamplerStemMask mask = 0;
        std::uint32_t ringFrames = 0;
        std::array<std::uint8_t, samplerStemTrackCapacity> tracks{};
        unsigned count = 0;
        std::vector<float> data;
    };
    struct SamplerRingHolder {
        std::uint64_t token = 0;
        bool audioDone = false;
        bool messageDone = false;
        std::unique_ptr<SamplerStemRing> ring;
    };
    void clearPublishedRing(LoopStemRing* ring) noexcept {
        if (!ring) return;
        auto expected = ring;
        (void)publishedLoopRing_.compare_exchange_strong(expected, nullptr,
            std::memory_order_acq_rel, std::memory_order_acquire);
    }
    void clearPublishedDroneRing(DroneStemRing* ring) noexcept {
        if (!ring) return;
        auto expected = ring;
        (void)publishedDroneRing_.compare_exchange_strong(expected, nullptr,
            std::memory_order_acq_rel, std::memory_order_acquire);
    }
    void clearPublishedSamplerRing(SamplerStemRing* ring) noexcept {
        if (!ring) return;
        auto expected = ring;
        (void)publishedSamplerRing_.compare_exchange_strong(expected, nullptr,
            std::memory_order_acq_rel, std::memory_order_acquire);
    }
    void removeRing(unsigned index) noexcept {
        clearPublishedRing(loopRings_[index].ring.get());
        for (unsigned j = index + 1; j < loopRingCount_; ++j)
            loopRings_[j - 1] = std::move(loopRings_[j]);
        loopRings_[--loopRingCount_] = LoopRingHolder{};
    }
    void removeDroneRing(unsigned index) noexcept {
        clearPublishedDroneRing(droneRings_[index].ring.get());
        for (unsigned j = index + 1; j < droneRingCount_; ++j)
            droneRings_[j - 1] = std::move(droneRings_[j]);
        droneRings_[--droneRingCount_] = DroneRingHolder{};
    }
    void removeSamplerRing(unsigned index) noexcept {
        clearPublishedSamplerRing(samplerRings_[index].ring.get());
        for (unsigned j = index + 1; j < samplerRingCount_; ++j)
            samplerRings_[j - 1] = std::move(samplerRings_[j]);
        samplerRings_[--samplerRingCount_] = SamplerRingHolder{};
    }
    bool drainImpl(float* left, float* right, float* dryLeft, float* dryRight,
                   float* wetLeft, float* wetRight,
                   float* const* loopDryLeft, float* const* loopDryRight,
                   float* const* loopWetLeft, float* const* loopWetRight,
                   unsigned loopSlots,
                   float* const* droneDryLeft, float* const* droneDryRight,
                   float* const* droneWetLeft, float* const* droneWetRight,
                   unsigned droneSlots,
                   float* const* samplerDryLeft, float* const* samplerDryRight,
                   float* const* samplerWetLeft, float* const* samplerWetRight,
                   unsigned samplerSlots, unsigned capacity, unsigned& frames) noexcept {
        frames = 0;
        const auto readCount = read_.load(std::memory_order_relaxed);
        const auto writeCount = write_.load(std::memory_order_acquire);
        const auto available = writeCount - readCount;
        if (!available) return true;
        const auto count = static_cast<unsigned>(available < capacity ? available : capacity);
        const auto* ring = publishedLoopRing_.load(std::memory_order_acquire);
        const bool copyLoops = ring && loopSlots == ring->count
            && loopDryLeft && loopDryRight && loopWetLeft && loopWetRight;
        const auto loopStride = ring ? static_cast<std::size_t>(ring->count) * 4 : 0;
        const auto* droneRing = publishedDroneRing_.load(std::memory_order_acquire);
        const bool copyDrones = droneRing && droneSlots == droneRing->count
            && droneDryLeft && droneDryRight && droneWetLeft && droneWetRight;
        const auto droneStride = droneRing ? static_cast<std::size_t>(droneRing->count) * 4 : 0;
        const auto* samplerRing = publishedSamplerRing_.load(std::memory_order_acquire);
        const bool copySamplers = samplerRing && samplerSlots == samplerRing->count
            && samplerDryLeft && samplerDryRight && samplerWetLeft && samplerWetRight;
        const auto samplerStride = samplerRing ? static_cast<std::size_t>(samplerRing->count) * 4 : 0;
        for (unsigned i = 0; i < count; ++i) {
            const auto index = static_cast<std::uint32_t>(readCount + i) & mask_;
            const auto& frame = frames_[index];
            left[i] = frame.left;
            right[i] = frame.right;
            if (dryLeft) dryLeft[i] = frame.dryLeft;
            if (dryRight) dryRight[i] = frame.dryRight;
            if (wetLeft) wetLeft[i] = frame.wetLeft;
            if (wetRight) wetRight[i] = frame.wetRight;
            if (copyLoops) {
                const auto* base = ring->data.data()
                    + static_cast<std::size_t>(index) * loopStride;
                for (unsigned slot = 0; slot < ring->count; ++slot) {
                    const auto offset = static_cast<std::size_t>(slot) * 4;
                    loopDryLeft[slot][i] = base[offset + 0];
                    loopDryRight[slot][i] = base[offset + 1];
                    loopWetLeft[slot][i] = base[offset + 2];
                    loopWetRight[slot][i] = base[offset + 3];
                }
            }
            if (copyDrones) {
                const auto* base = droneRing->data.data()
                    + static_cast<std::size_t>(index) * droneStride;
                for (unsigned slot = 0; slot < droneRing->count; ++slot) {
                    const auto offset = static_cast<std::size_t>(slot) * 4;
                    droneDryLeft[slot][i] = base[offset + 0];
                    droneDryRight[slot][i] = base[offset + 1];
                    droneWetLeft[slot][i] = base[offset + 2];
                    droneWetRight[slot][i] = base[offset + 3];
                }
            }
            if (copySamplers) {
                const auto* base = samplerRing->data.data()
                    + static_cast<std::size_t>(index) * samplerStride;
                for (unsigned slot = 0; slot < samplerRing->count; ++slot) {
                    const auto offset = static_cast<std::size_t>(slot) * 4;
                    samplerDryLeft[slot][i] = base[offset + 0];
                    samplerDryRight[slot][i] = base[offset + 1];
                    samplerWetLeft[slot][i] = base[offset + 2];
                    samplerWetRight[slot][i] = base[offset + 3];
                }
            }
        }
        read_.store(readCount + count, std::memory_order_release);
        frames = count;
        return true;
    }
    enum class CommandKind : std::uint8_t {start, stop, cancel};
    struct Command {
        std::uint64_t token = 0;
        std::uint32_t generation = 0;
        CommandKind kind = CommandKind::start;
        LoopTrackMask loopStems = 0;
        LoopStemRing* loopRing = nullptr;
        DroneStemMask droneStems = 0;
        DroneStemRing* droneRing = nullptr;
        SamplerStemMask samplerStems = 0;
        SamplerStemRing* samplerRing = nullptr;
    };
    void publish(MasterRecordEventKind kind, std::uint64_t token, std::uint32_t generation,
                 std::uint64_t frame) noexcept {
        MasterRecordEvent event{};
        event.token = token;
        event.generation = generation;
        event.kind = kind;
        event.frame = frame;
        event.frames = writtenFrames_;
        event.sampleRate = sampleRate_;
        events_.push(event);
    }
    SpscQueue<Command, 16> commands_{};
    SpscQueue<MasterRecordEvent, 32> events_{};
    std::vector<Frame> frames_;
    std::uint32_t mask_ = 0;
    std::uint64_t maxFrames_ = 0;
    double sampleRate_ = 48000;
    std::atomic<std::uint64_t> write_{0}, read_{0};
    bool active_ = false;
    std::uint32_t generation_ = 0;
    std::uint64_t token_ = 0, startFrame_ = 0, writtenFrames_ = 0;
    LoopStemRing* activeLoopRing_ = nullptr; // Audio owner write-side only.
    LoopTrackMask activeLoopMask_ = 0;
    std::atomic<LoopStemRing*> publishedLoopRing_{nullptr}; // Start publishes; message drains/retires.
    std::unique_ptr<LoopStemRing> stagedLoopRing_;
    std::array<LoopRingHolder, 2> loopRings_{};
    unsigned loopRingCount_ = 0;
    DroneStemRing* activeDroneRing_ = nullptr; // Audio owner write-side only.
    DroneStemMask activeDroneMask_ = 0;
    std::atomic<DroneStemRing*> publishedDroneRing_{nullptr}; // Start publishes; message drains/retires.
    std::unique_ptr<DroneStemRing> stagedDroneRing_;
    std::array<DroneRingHolder, 2> droneRings_{};
    unsigned droneRingCount_ = 0;
    SamplerStemRing* activeSamplerRing_ = nullptr; // Audio owner write-side only.
    SamplerStemMask activeSamplerMask_ = 0;
    std::atomic<SamplerStemRing*> publishedSamplerRing_{nullptr}; // Start publishes; message drains/retires.
    std::unique_ptr<SamplerStemRing> stagedSamplerRing_;
    std::array<SamplerRingHolder, 2> samplerRings_{};
    unsigned samplerRingCount_ = 0;
};
}
