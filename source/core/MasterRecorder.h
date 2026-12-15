#pragma once
#include "core/LoopTrackMask.h"
#include "core/SpscQueue.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
namespace aion {
// Explicit RECORD MASTER + EXP INPUT + loop EXP ALL ownership. The audio
// callback is the sole producer of the sample-aligned ring (performed master,
// input 0 DRY/WET stems and selected audible loop track DRY/WET stems) and the
// sole authority for start/stop frames. The message thread consumes bounded
// events and drains the ring to disk. All storage (ring, command/event queues)
// is allocated off the audio path; the audio path never allocates, frees,
// locks, waits or performs I/O.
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
    // Admission failure before any start command was queued: safe to drop.
    void discardPreparedLoopStems() noexcept { stagedLoopRing_.reset(); }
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
    }
    bool enqueueStart(std::uint64_t token, std::uint32_t generation) noexcept {
        return enqueueStart(token, generation, 0);
    }
    bool enqueueStart(std::uint64_t token, std::uint32_t generation,
                      LoopTrackMask loopStems) noexcept {
        if (!token || !generation) return false;
        if (loopStems == 0) {
            if (stagedLoopRing_) return false;
            return commands_.push({token, generation, CommandKind::start, 0, nullptr});
        }
        if (!stagedLoopRing_ || stagedLoopRing_->mask != loopStems) return false;
        for (unsigned i = 0; i < loopRingCount_; ++i)
            if (loopRings_[i].token == token) return false;
        if (!commands_.push({token, generation, CommandKind::start, loopStems,
                stagedLoopRing_.get()})) return false;
        auto& holder = loopRings_[loopRingCount_++];
        holder.token = token;
        holder.audioDone = false;
        holder.messageDone = false;
        holder.ring = std::move(stagedLoopRing_);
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
                    || (command.loopStems == 0 && command.loopRing != nullptr)) {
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
                publish(MasterRecordEventKind::started, command.token, generation, frame);
            } else if (command.kind == CommandKind::stop) {
                if (active_ && command.token == token_) {
                    active_ = false;
                    activeLoopRing_ = nullptr;
                    activeLoopMask_ = 0;
                    publish(MasterRecordEventKind::stopped, command.token, generation, frame);
                }
            } else {
                const bool owned = active_ && command.token == token_;
                if (owned) {
                    active_ = false;
                    activeLoopRing_ = nullptr;
                    activeLoopMask_ = 0;
                }
                publish(MasterRecordEventKind::cancelled, command.token, generation, frame);
            }
        }
    }
    // Audio owner, after the performed master mix for this sample is known.
    // `left`/`right` are the pre-limiter, pre-click performed mix; the dry/wet
    // pairs are the approved input 0 and loop stem taps for the exact same frame.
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
        if (!active_) return;
        if (writtenFrames_ >= maxFrames_) {
            active_ = false;
            activeLoopRing_ = nullptr;
            activeLoopMask_ = 0;
            publish(MasterRecordEventKind::limitReached, token_, generation_, frame);
            return;
        }
        const auto writeCount = write_.load(std::memory_order_relaxed);
        const auto readCount = read_.load(std::memory_order_acquire);
        if (writeCount - readCount >= static_cast<std::uint64_t>(mask_) + 1) {
            active_ = false;
            activeLoopRing_ = nullptr;
            activeLoopMask_ = 0;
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
            capacity, frames);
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
    void clearPublishedRing(LoopStemRing* ring) noexcept {
        if (!ring) return;
        auto expected = ring;
        (void)publishedLoopRing_.compare_exchange_strong(expected, nullptr,
            std::memory_order_acq_rel, std::memory_order_acquire);
    }
    void removeRing(unsigned index) noexcept {
        clearPublishedRing(loopRings_[index].ring.get());
        for (unsigned j = index + 1; j < loopRingCount_; ++j)
            loopRings_[j - 1] = std::move(loopRings_[j]);
        loopRings_[--loopRingCount_] = LoopRingHolder{};
    }
    bool drainImpl(float* left, float* right, float* dryLeft, float* dryRight,
                   float* wetLeft, float* wetRight,
                   float* const* loopDryLeft, float* const* loopDryRight,
                   float* const* loopWetLeft, float* const* loopWetRight,
                   unsigned loopSlots, unsigned capacity, unsigned& frames) noexcept {
        frames = 0;
        const auto readCount = read_.load(std::memory_order_relaxed);
        const auto writeCount = write_.load(std::memory_order_acquire);
        const auto available = writeCount - readCount;
        if (!available) return true;
        const auto count = static_cast<unsigned>(available < capacity ? available : capacity);
        const auto* ring = publishedLoopRing_.load(std::memory_order_acquire);
        const bool copyLoops = ring && loopSlots == ring->count
            && loopDryLeft && loopDryRight && loopWetLeft && loopWetRight;
        const auto stride = ring ? static_cast<std::size_t>(ring->count) * 4 : 0;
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
                    + static_cast<std::size_t>(index) * stride;
                for (unsigned slot = 0; slot < ring->count; ++slot) {
                    const auto offset = static_cast<std::size_t>(slot) * 4;
                    loopDryLeft[slot][i] = base[offset + 0];
                    loopDryRight[slot][i] = base[offset + 1];
                    loopWetLeft[slot][i] = base[offset + 2];
                    loopWetRight[slot][i] = base[offset + 3];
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
};
}
