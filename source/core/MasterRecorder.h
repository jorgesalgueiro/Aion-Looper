#pragma once
#include "core/SpscQueue.h"
#include <atomic>
#include <cstdint>
#include <vector>
namespace aion {
// Explicit RECORD MASTER ownership. The audio callback is the sole producer of
// the performed-mix ring and the sole authority for start/stop sample frames.
// The message thread consumes bounded events and drains the ring to disk. All
// storage (ring, command/event queues) is allocated at prepare time; the audio
// path never allocates, frees, locks, waits or performs I/O.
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
        left_.assign(capacity, 0.0f);
        right_.assign(capacity, 0.0f);
        mask_ = capacity - 1;
        maxFrames_ = maxFrames < 2 ? 2 : maxFrames;
        write_.store(0, std::memory_order_relaxed);
        read_.store(0, std::memory_order_relaxed);
        active_ = false;
        token_ = 0;
        startFrame_ = 0;
        writtenFrames_ = 0;
        MasterRecordEvent discard{};
        while (events_.pop(discard)) {}
        Command discardCommand{};
        while (commands_.pop(discardCommand)) {}
    }
    bool enqueueStart(std::uint64_t token, std::uint32_t generation) noexcept {
        if (!token || !generation) return false;
        return commands_.push({token, generation, CommandKind::start});
    }
    bool enqueueStop(std::uint64_t token, std::uint32_t generation) noexcept {
        if (!token || !generation) return false;
        return commands_.push({token, generation, CommandKind::stop});
    }
    bool enqueueCancel(std::uint64_t token, std::uint32_t generation) noexcept {
        if (!token || !generation) return false;
        return commands_.push({token, generation, CommandKind::cancel});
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
                    || write_.load(std::memory_order_relaxed) != read_.load(std::memory_order_acquire)) {
                    publish(MasterRecordEventKind::rejected, command.token, generation, frame);
                    continue;
                }
                active_ = true;
                token_ = command.token;
                generation_ = generation;
                startFrame_ = frame;
                writtenFrames_ = 0;
                publish(MasterRecordEventKind::started, command.token, generation, frame);
            } else if (command.kind == CommandKind::stop) {
                if (active_ && command.token == token_) {
                    active_ = false;
                    publish(MasterRecordEventKind::stopped, command.token, generation, frame);
                }
            } else {
                const bool owned = active_ && command.token == token_;
                if (owned) active_ = false;
                publish(MasterRecordEventKind::cancelled, command.token, generation, frame);
            }
        }
    }
    // Audio owner, after the performed master mix for this sample is known.
    // `left`/`right` are the pre-limiter, pre-click performed mix.
    void write(float left, float right, std::uint64_t frame) noexcept {
        if (!active_) return;
        if (writtenFrames_ >= maxFrames_) {
            active_ = false;
            publish(MasterRecordEventKind::limitReached, token_, generation_, frame);
            return;
        }
        const auto writeCount = write_.load(std::memory_order_relaxed);
        const auto readCount = read_.load(std::memory_order_acquire);
        if (writeCount - readCount >= static_cast<std::uint64_t>(mask_) + 1) {
            active_ = false;
            publish(MasterRecordEventKind::overflow, token_, generation_, frame);
            return;
        }
        const auto index = static_cast<std::uint32_t>(writeCount) & mask_;
        left_[index] = left;
        right_[index] = right;
        writtenFrames_++;
        write_.store(writeCount + 1, std::memory_order_release);
    }
    // Message owner. Copies at most `capacity` published frames. Never waits.
    bool drain(float* left, float* right, unsigned capacity, unsigned& frames) noexcept {
        frames = 0;
        if (!left || !right || !capacity) return true;
        const auto readCount = read_.load(std::memory_order_relaxed);
        const auto writeCount = write_.load(std::memory_order_acquire);
        const auto available = writeCount - readCount;
        if (!available) return true;
        const auto count = static_cast<unsigned>(available < capacity ? available : capacity);
        for (unsigned i = 0; i < count; ++i) {
            const auto index = static_cast<std::uint32_t>(readCount + i) & mask_;
            left[i] = left_[index];
            right[i] = right_[index];
        }
        read_.store(readCount + count, std::memory_order_release);
        frames = count;
        return true;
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
private:
    enum class CommandKind : std::uint8_t {start, stop, cancel};
    struct Command {
        std::uint64_t token = 0;
        std::uint32_t generation = 0;
        CommandKind kind = CommandKind::start;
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
    std::vector<float> left_, right_;
    std::uint32_t mask_ = 0;
    std::uint64_t maxFrames_ = 0;
    double sampleRate_ = 48000;
    std::atomic<std::uint64_t> write_{0}, read_{0};
    bool active_ = false;
    std::uint32_t generation_ = 0;
    std::uint64_t token_ = 0, startFrame_ = 0, writtenFrames_ = 0;
};
}
