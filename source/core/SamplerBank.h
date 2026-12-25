// SPDX-License-Identifier: AGPL-3.0-only
// Native sampler playback foundation. Header-only for the same reason as the
// drone bank: the owner's protected build file is not modified, Engine.cpp is
// the only production translation unit that instantiates it, and focused test
// aggregates include it directly.
//
// Ownership:
//   * Message thread: clip slot storage (allocation, decoding result, reclamation),
//     metadata and the command producer. It is the only writer of clip slots.
//   * Audio thread: command consumer and sole reader of the *adopted* slot index,
//     playback position, gain ramps and solo state. It never allocates, frees or
//     locks. It publishes the adopted clip identity so the message owner can
//     reclaim a retired slot only after the audio owner has provably moved on.
//   * A clip buffer is immutable after publication. While it is adopted, both
//     owners may read it; neither mutates it.
//
// Stable inventory: ten samplers with IDs 0..9, matching the preserved reference
// SamplerManager (state.samplers built for i in 0..9).
#pragma once
#include "core/SpscQueue.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

namespace aion {
inline constexpr unsigned samplerCapacity = 10;
inline constexpr unsigned samplerClipSlots = 40;   // bounded immutable clip storage
inline constexpr unsigned samplerCommandCapacity = 256;
inline constexpr unsigned samplerCommandsPerSample = 8;
inline constexpr std::uint32_t samplerMaxFrames = 4u * 1024u * 1024u; // 32 MiB stereo float
inline constexpr double samplerPi = 3.14159265358979323846;

enum class SamplerCommandType : std::uint8_t {
    load = 0, play, stop, toggle, loop, speed, volume, pan, mute, solo, clear, stopAll,
    reverse, normalize
};

// Message-owner outcome of staging a transformed immutable clip. Only
// `replaced` consumes a free clip slot and queues a command; `unchanged`
// reports normalize's reference no-op guard without touching storage or the
// current take identity. The other outcomes leave the current take intact.
enum class SamplerTransformStatus : std::uint8_t {
    rejected, noClip, queueFull, storageFull, unchanged, replaced
};

// POD command. `serial` is assigned by the message owner and echoed through the
// audio-owned applied serial so a rejected load is reclaimable without events.
struct SamplerCommand {
    SamplerCommandType type = SamplerCommandType::load;
    std::uint8_t track = 0;
    bool flag = false;
    float value = 0;
    std::uint32_t slot = 0;
    std::uint32_t generation = 0;
    std::uint64_t serial = 0;
    std::uint64_t clipId = 0;
    std::uint64_t frame = 0;
};

// What one clip slot holds. Owned by the message thread; the audio thread only
// reads the vectors of an adopted slot.
struct SamplerClip {
    std::vector<float> left, right;
    double sampleRate = 0;
    std::uint64_t id = 0;
    std::uint32_t frames = 0;
    // The source was mono; left/right hold the same signal. Kept separately so
    // the panner can apply Web Audio's mono law instead of the stereo one.
    bool mono = false;
    bool occupied = false;
};

class SamplerBank {
public:
    static constexpr unsigned capacity = samplerCapacity;

    SamplerBank() { adoptedSlot.fill(-1); requestedSlot.fill(-1); }
    SamplerBank(const SamplerBank&) = delete;
    SamplerBank& operator=(const SamplerBank&) = delete;

    // Message owner, lifecycle boundary (host prepare). The audio callback is
    // not running concurrently. Queued work from the old generation is dropped
    // so nothing stale can resurrect, but already adopted immutable clips and
    // their voice ownership are retained: a same-rate device/buffer change must
    // not lose loaded PCM. A real rate change keeps the same content and only
    // recomputes the rate-dependent playback increment and gain ramp. Pending
    // clears are honoured on the stopped callback; pending loads are discarded
    // and their staged slots released.
    void prepare(double sampleRate) noexcept {
        rate = sampleRate > 0 && std::isfinite(sampleRate) ? sampleRate : 48000.0;
        // Reap everything the audio owner already applied before retiring the
        // unapplied tail, so the retained message view is the adopted one.
        service();
        SamplerCommand discard{};
        while (commands.pop(discard)) {}
        held = SamplerCommand{};
        hasHeld = false;
        // An unapplied clear was an explicit retire intent; apply it to the
        // stopped callback. An unapplied load never became audible, so release
        // only its staged slot and keep the previous adopted take.
        for (unsigned i = 0; i < pendingCount; ++i) {
            const auto entry = pending[i];
            if (entry.clipId == 0) {
                if (adoptedSlot[entry.track] >= 0) {
                    clips[static_cast<std::size_t>(adoptedSlot[entry.track])] = SamplerClip{};
                    adoptedSlot[entry.track] = -1;
                }
                adoptedClip[entry.track].store(0, std::memory_order_release);
                requestedSlot[entry.track] = -1;
                auto& voice = voices[entry.track];
                voice.slot = -1;
                voice.clipId = 0;
                voice.position = 0;
                voice.playing = false;
                voice.gain = 0;
                voice.gainTarget = 0;
                voice.rampIncrement = 0;
                voice.rampRemaining = 0;
            } else if (adoptedSlot[entry.track] != static_cast<int>(entry.slot)) {
                clips[entry.slot] = SamplerClip{};
            }
        }
        pendingCount = 0;
        // Serials restart in the new generation; clip identities stay monotonic
        // so a retained take can never collide with a later load.
        nextSerial = 0;
        appliedSerial.store(0, std::memory_order_release);
        generationValue.fetch_add(1, std::memory_order_acq_rel);
        for (unsigned track = 0; track < capacity; ++track) requestedSlot[track] = adoptedSlot[track];
        gainRampFrames = static_cast<std::uint32_t>(std::clamp(rate * 0.02, 1.0, 38400.0));
        for (unsigned track = 0; track < capacity; ++track) {
            auto& voice = voices[track];
            voice.playing = false;
            voice.position = 0;
            voice.mono = voice.slot >= 0 && clips[static_cast<std::size_t>(voice.slot)].mono;
            updateIncrement(voice);
            updatePan(voice);
            updateGain(voice);
            transportStampValue[track].store(0, std::memory_order_release);
        }
    }

    double sampleRate() const noexcept { return rate; }
    std::uint32_t generation() const noexcept { return generationValue.load(std::memory_order_acquire); }

    struct Sample { float left = 0, right = 0; };

    // ------------------------- message owner -------------------------
    // Reserve a free slot and publish an immutable clip to one sampler. The
    // caller has already decoded the audio off the audio callback. Returns false
    // without touching the current take when the queue or slot pool is full.
    bool loadClip(unsigned track, std::vector<float>&& left, std::vector<float>&& right,
                  double clipRate, std::uint64_t& clipId) {
        if (track >= capacity || left.empty() || left.size() > samplerMaxFrames
            || (!right.empty() && right.size() != left.size())
            || !(clipRate > 0) || !std::isfinite(clipRate)) return false;
        const bool mono = right.empty();
        if (mono) right = left; // mono source is centred dual-mono
        for (auto& sample : left) if (!std::isfinite(sample)) return false;
        for (auto& sample : right) if (!std::isfinite(sample)) return false;
        if (pendingCount >= pending.size()) return false;
        int slot = freeSlot();
        if (slot < 0) return false;
        auto command = SamplerCommand{};
        command.type = SamplerCommandType::load;
        command.track = static_cast<std::uint8_t>(track);
        command.slot = static_cast<std::uint32_t>(slot);
        command.generation = generation();
        command.serial = ++nextSerial;
        command.clipId = nextClipId++;
        auto& storage = clips[static_cast<std::size_t>(slot)];
        storage.left = std::move(left);
        storage.right = std::move(right);
        storage.sampleRate = clipRate;
        storage.frames = static_cast<std::uint32_t>(storage.left.size());
        storage.id = command.clipId;
        storage.mono = mono;
        storage.occupied = true;
        if (!commands.push(command)) { storage = SamplerClip{}; return false; }
        pending[pendingCount++] = {command.serial, track, static_cast<unsigned>(slot), command.clipId};
        requestedSlot[track] = slot;
        clipId = command.clipId;
        return true;
    }
    // Message owner: publish a transformed immutable replacement of the current
    // clip through the audio owner. Reverse mirrors every sample; normalize
    // applies the reference peak rule and returns `unchanged` when the peak is
    // inside the original no-op guard (the caller still stops the sampler, as
    // the reference does). The current clip is never mutated in place: a fresh
    // slot is staged, adopted on the audio boundary and retired only after the
    // audio owner has moved on. Rejections leave the current take untouched.
    SamplerTransformStatus transformClip(unsigned track, SamplerCommandType type,
                                         std::uint64_t& clipId) {
        clipId = 0;
        if (track >= capacity) return SamplerTransformStatus::rejected;
        if (type != SamplerCommandType::reverse && type != SamplerCommandType::normalize)
            return SamplerTransformStatus::rejected;
        const int sourceSlot = requestedSlot[track];
        if (sourceSlot < 0) return SamplerTransformStatus::noClip;
        const auto& source = clips[static_cast<std::size_t>(sourceSlot)];
        if (!source.occupied || source.frames == 0) return SamplerTransformStatus::noClip;
        double peak = 0;
        if (type == SamplerCommandType::normalize) {
            for (float value : source.left)
                peak = std::max(peak, std::abs(static_cast<double>(value)));
            if (!source.mono)
                for (float value : source.right)
                    peak = std::max(peak, std::abs(static_cast<double>(value)));
            if (peak <= 0.0001 || std::abs(peak - 1.0) <= 0.0001) {
                clipId = source.id;
                return SamplerTransformStatus::unchanged;
            }
        }
        if (pendingCount >= pending.size() || !commands.canPush())
            return SamplerTransformStatus::queueFull;
        const int slot = freeSlot();
        if (slot < 0) return SamplerTransformStatus::storageFull;
        std::vector<float> left = source.left;
        std::vector<float> right;
        if (!source.mono) right = source.right;
        if (type == SamplerCommandType::reverse) {
            std::reverse(left.begin(), left.end());
            if (!source.mono) std::reverse(right.begin(), right.end());
        } else {
            const double ratio = 1.0 / peak;
            for (float& value : left)
                value = static_cast<float>(static_cast<double>(value) * ratio);
            if (!source.mono)
                for (float& value : right)
                    value = static_cast<float>(static_cast<double>(value) * ratio);
        }
        if (source.mono) right = left; // mono clips stay dual-mono with the mono flag
        auto command = SamplerCommand{};
        command.type = type;
        command.track = static_cast<std::uint8_t>(track);
        command.slot = static_cast<std::uint32_t>(slot);
        command.generation = generation();
        command.serial = ++nextSerial;
        command.clipId = nextClipId++;
        auto& storage = clips[static_cast<std::size_t>(slot)];
        storage.left = std::move(left);
        storage.right = std::move(right);
        storage.sampleRate = source.sampleRate;
        storage.frames = static_cast<std::uint32_t>(storage.left.size());
        storage.id = command.clipId;
        storage.mono = source.mono;
        storage.occupied = true;
        if (!commands.push(command)) {
            storage = SamplerClip{};
            return SamplerTransformStatus::queueFull;
        }
        pending[pendingCount++] = {command.serial, track, static_cast<unsigned>(slot), command.clipId};
        requestedSlot[track] = slot;
        clipId = command.clipId;
        return SamplerTransformStatus::replaced;
    }
    // Bounded transport/parameter command. `value` keeps the reference ranges:
    // speed 0.1..4, volume 0..2, pan 0..10 (5 centre). Invalid values reject.
    // Staged clip publications (load/reverse/normalize) have their own
    // ownership methods and are not admitted through this raw control path.
    bool control(SamplerCommandType type, unsigned track, float value = 0, bool flag = false,
                 std::uint64_t frame = 0) noexcept {
        if (track >= capacity || type == SamplerCommandType::load
            || type == SamplerCommandType::reverse || type == SamplerCommandType::normalize)
            return false;
        if (type == SamplerCommandType::speed && !(value >= 0.1f && value <= 4.0f)) return false;
        if (type == SamplerCommandType::volume && !(value >= 0.0f && value <= 2.0f)) return false;
        if (type == SamplerCommandType::pan && !(value >= 0.0f && value <= 10.0f)) return false;
        // Solo is an absolute owner (-1 clears) so a restored session can state
        // its solo without depending on the callback's previous value.
        if (type == SamplerCommandType::solo
            && (!(value >= -1.0f && value <= static_cast<float>(capacity - 1)) || value != std::floor(value)))
            return false;
        SamplerCommand command{};
        command.type = type;
        command.track = static_cast<std::uint8_t>(track);
        command.value = value;
        command.flag = flag;
        command.frame = frame;
        command.generation = generation();
        command.serial = ++nextSerial;
        // A clear retires the adopted clip at the audio boundary; record it so the
        // slot is reclaimed once the audio owner has moved past it. Prepare drains
        // commands and pending records together, so a queued record always runs.
        if (type == SamplerCommandType::clear) {
            if (pendingCount >= pending.size()) return false;
            if (!commands.push(command)) return false;
            pending[pendingCount++] = {command.serial, track, 0, 0};
            requestedSlot[track] = -1;
            return true;
        }
        return commands.push(command);
    }
    // Message owner service: reclaim resolved slots and notice one-shot ends.
    // Safe to call often; it never blocks and never touches audio-owned state.
    void service() noexcept {
        const auto applied = appliedSerial.load(std::memory_order_acquire);
        while (pendingCount && pending[0].serial <= applied) {
            const auto entry = pending[0];
            for (unsigned i = 1; i < pendingCount; ++i) pending[i - 1] = pending[i];
            --pendingCount;
            const auto adopted = adoptedClip[entry.track].load(std::memory_order_acquire);
            if (entry.clipId == 0) {
                // Clear: the adopted slot was retired at the boundary. A newer
                // load pending behind this one resolves afterwards and republishes.
                if (adoptedSlot[entry.track] >= 0) {
                    clips[static_cast<std::size_t>(adoptedSlot[entry.track])] = SamplerClip{};
                    adoptedSlot[entry.track] = -1;
                }
            } else if (adopted == entry.clipId) {
                if (adoptedSlot[entry.track] >= 0
                    && adoptedSlot[entry.track] != static_cast<int>(entry.slot))
                    clips[static_cast<std::size_t>(adoptedSlot[entry.track])] = SamplerClip{};
                adoptedSlot[entry.track] = static_cast<int>(entry.slot);
            } else {
                clips[entry.slot] = SamplerClip{};
            }
        }
    }
    // Current adopted PCM for project persistence (message thread). Both owners
    // only read immutable storage, so this cannot tear the sounding take. The
    // optional mono flag preserves the source-channel identity through a project
    // archive so a restored mono take keeps the equal-power mono pan law.
    bool copyAdoptedClip(unsigned track, std::vector<float>& left, std::vector<float>& right,
                         double& clipRate, std::uint64_t& clipId,
                         bool* mono = nullptr) const {
        if (track >= capacity) return false;
        const int slot = requestedSlot[track];
        if (slot < 0 || !clips[static_cast<std::size_t>(slot)].occupied) return false;
        const auto& clip = clips[static_cast<std::size_t>(slot)];
        left = clip.left;
        right = clip.right;
        clipRate = clip.sampleRate;
        clipId = clip.id;
        if (mono) *mono = clip.mono;
        return true;
    }
    // Message-owner view of the current clip: the latest successfully published
    // load, independent of how many callbacks ago the audio owner adopted it.
    bool hasAdoptedClip(unsigned track) const noexcept {
        return track < capacity && requestedSlot[track] >= 0 && clips[static_cast<std::size_t>(requestedSlot[track])].occupied;
    }
    // Lightweight metadata of the current clip (message thread); never copies PCM.
    bool adoptedClipInfo(unsigned track, std::uint32_t& frames, double& clipRate,
                         std::uint64_t& clipId) const noexcept {
        if (!hasAdoptedClip(track)) return false;
        const auto& clip = clips[static_cast<std::size_t>(requestedSlot[track])];
        frames = clip.frames;
        clipRate = clip.sampleRate;
        clipId = clip.id;
        return true;
    }
    unsigned freeSlots() const noexcept {
        unsigned free = 0;
        for (const auto& slot : clips) if (!slot.occupied) ++free;
        return free;
    }
    std::uint64_t finishedCount(unsigned track) const noexcept {
        return track < capacity ? finishedSerial[track].load(std::memory_order_acquire) : 0;
    }
    // Message owner: serial of the most recently assigned command. A caller
    // that just queued a transport command records it so the audio-published
    // take identity can be reconciled against that specific command.
    std::uint64_t lastQueuedSerial() const noexcept { return nextSerial; }
    // Audio-published transport identity: (command serial << 1) | playing. A
    // one-shot completion clears only the playing bit of its own take, so a
    // newer play/toggle always carries a strictly higher identity.
    std::uint64_t transportStamp(unsigned track) const noexcept {
        return track < capacity ? transportStampValue[track].load(std::memory_order_acquire) : 0;
    }
    // Message owner preflight: with one producer, success guarantees the whole
    // batch can be pushed without a partial publication.
    bool canQueue(std::uint32_t commandCount, std::uint32_t loadRecords) const noexcept {
        return commandCount <= (samplerCommandCapacity - 1) - commands.size()
            && loadRecords <= pending.size() - static_cast<std::size_t>(pendingCount);
    }
    // Message owner: retire every adopted take as one preflighted batch. Returns
    // the last clear serial (zero when the batch cannot be reserved), so the
    // caller can wait for the audio owner before considering it complete.
    std::uint64_t retireAll() noexcept {
        if (!canQueue(capacity, capacity)) return 0;
        std::uint64_t last = 0;
        for (unsigned track = 0; track < capacity; ++track) {
            SamplerCommand command{};
            command.type = SamplerCommandType::clear;
            command.track = static_cast<std::uint8_t>(track);
            command.generation = generation();
            command.serial = ++nextSerial;
            if (!commands.push(command)) return last; // preflight makes this unreachable
            pending[pendingCount++] = {command.serial, track, 0, 0};
            requestedSlot[track] = -1;
            last = command.serial;
        }
        return last;
    }

    // ------------------------- audio owner -------------------------
    // Once per callback before the first render(). The Engine calls this on
    // every bank; the sampler needs no per-block preparation beyond the
    // bounded command application that render() performs.
    void beginBlock() noexcept {}
    Sample render(std::uint64_t frame) noexcept {
        return renderInternal(frame, 0, nullptr, nullptr, nullptr, nullptr);
    }
    // EXP ALL sampler capture taps selected samplers on the same existing
    // voice pass without a second render or new DSP. The native sampler has no
    // FX chain, so both stems are the per-track source bus: post clip
    // interpolation/rate/loop/start and before gain ramp/volume/pan/mute/solo.
    // Inactive/uncommitted tracks stay zero; the performed mix is bit-identical
    // to render(frame).
    Sample renderWithStems(std::uint64_t frame, std::uint32_t stemMask,
                           float* dryLeft, float* dryRight,
                           float* wetLeft, float* wetRight) noexcept {
        return renderInternal(frame, stemMask, dryLeft, dryRight, wetLeft, wetRight);
    }
    std::uint64_t adoptedClipId(unsigned track) const noexcept {
        return track < capacity ? adoptedClip[track].load(std::memory_order_acquire) : 0;
    }
    bool voicePlaying(unsigned track) const noexcept { return track < capacity && voices[track].playing; }
    int activeSlot(unsigned track) const noexcept { return track < capacity ? voices[track].slot : -1; }
    double voicePosition(unsigned track) const noexcept { return track < capacity ? voices[track].position : 0; }
    float voiceGain(unsigned track) const noexcept { return track < capacity ? voices[track].gain : 0; }
    int solo() const noexcept { return soloId; }
    std::uint64_t appliedSerialValue() const noexcept { return appliedSerial.load(std::memory_order_acquire); }

private:
    static bool stemSelected(std::uint32_t mask, unsigned track) noexcept {
        return track < capacity && (mask & (std::uint32_t{1} << track)) != 0;
    }
    Sample renderInternal(std::uint64_t frame, std::uint32_t stemMask,
                          float* stemDryLeft, float* stemDryRight,
                          float* stemWetLeft, float* stemWetRight) noexcept {
        // Bounded command application, exact to the sample. A future-dated
        // command is held in order instead of being popped early.
        unsigned applied = 0;
        if (!hasHeld) hasHeld = commands.pop(held);
        while (applied < samplerCommandsPerSample && hasHeld && held.frame <= frame) {
            apply(held);
            appliedSerial.store(held.serial, std::memory_order_release);
            ++applied;
            hasHeld = commands.pop(held);
        }
        const bool captureStems = stemMask != 0 && stemDryLeft && stemDryRight
            && stemWetLeft && stemWetRight;
        if (captureStems) {
            for (unsigned track = 0; track < capacity; ++track) {
                if (!stemSelected(stemMask, track)) continue;
                stemDryLeft[track] = 0.0f; stemDryRight[track] = 0.0f;
                stemWetLeft[track] = 0.0f; stemWetRight[track] = 0.0f;
            }
        }
        double left = 0, right = 0;
        for (unsigned track = 0; track < capacity; ++track) {
            auto& voice = voices[track];
            if (!voice.playing || voice.slot < 0) continue;
            const auto& clip = clips[static_cast<std::size_t>(voice.slot)];
            if (!clip.occupied || clip.frames == 0) { voice.playing = false; continue; }
            const double position = voice.position;
            const auto index = static_cast<std::uint32_t>(position);
            if (index >= clip.frames) {
                finishOneShot(track);
                continue;
            }
            const auto next = std::min<std::uint32_t>(index + 1, clip.frames - 1);
            const float fraction = static_cast<float>(position - static_cast<double>(index));
            const float sampleLeft = clip.left[index] + (clip.left[next] - clip.left[index]) * fraction;
            const float sampleRight = clip.right[index] + (clip.right[next] - clip.right[index]) * fraction;
            // EXP ALL stems: the per-track source bus before the existing
            // gain/pan/mute/solo stage. No FX chain exists, so dry and wet
            // coincide exactly and no live-sound arithmetic changes.
            if (captureStems && stemSelected(stemMask, track)) {
                stemDryLeft[track] += sampleLeft;
                stemDryRight[track] += sampleRight;
                stemWetLeft[track] += sampleLeft;
                stemWetRight[track] += sampleRight;
            }
            // 20 ms linear gain ramp, matching the reference's scheduled fade.
            if (voice.rampRemaining) {
                voice.gain += voice.rampIncrement;
                if (--voice.rampRemaining == 0) voice.gain = voice.gainTarget;
            }
            const double gain = voice.gain;
            // Same stereo panner law as the reference StereoPannerNode: at
            // centre both channels pass, and a hard pan folds the far channel
            // into the near one instead of discarding it.
            left += (static_cast<double>(sampleLeft) * voice.leftToLeft
                + static_cast<double>(sampleRight) * voice.rightToLeft) * gain;
            right += (static_cast<double>(sampleLeft) * voice.leftToRight
                + static_cast<double>(sampleRight) * voice.rightToRight) * gain;
            voice.position += voice.increment;
            if (voice.position >= static_cast<double>(clip.frames)) {
                if (voice.looping) {
                    const double length = static_cast<double>(clip.frames);
                    voice.position -= length * std::floor(voice.position / length);
                } else {
                    finishOneShot(track);
                }
            }
        }
        return {static_cast<float>(left), static_cast<float>(right)};
    }
    struct PendingLoad { std::uint64_t serial = 0; unsigned track = 0, slot = 0; std::uint64_t clipId = 0; };
    struct Voice {
        int slot = -1;
        std::uint64_t clipId = 0;
        double position = 0, increment = 1;
        float speed = 1, volume = 0.8f, pan = 5;
        float gain = 0, gainTarget = 0, rampIncrement = 0;
        float leftToLeft = 1, rightToLeft = 0, leftToRight = 0, rightToRight = 1;
        std::uint32_t rampRemaining = 0;
        bool playing = false, looping = true, muted = false, mono = false;
    };

    int freeSlot() const noexcept {
        for (unsigned i = 0; i < clips.size(); ++i) if (!clips[i].occupied) return static_cast<int>(i);
        return -1;
    }
    static bool commandFrameReady(const SamplerCommand& command, std::uint64_t frame) noexcept {
        return command.frame <= frame;
    }
    void updateGain(Voice& voice) noexcept {
        const bool silenced = voice.muted || (soloId >= 0 && static_cast<int>(&voice - voices.data()) != soloId);
        const float target = silenced ? 0.0f : voice.volume;
        // A stopped voice has no audible edge to click on: adopt its level now so
        // the next start begins at the reference level instead of fading in.
        if (!voice.playing) {
            voice.gain = target;
            voice.gainTarget = target;
            voice.rampRemaining = 0;
            return;
        }
        if (target == voice.gainTarget && (voice.rampRemaining || voice.gain == target)) return;
        voice.gainTarget = target;
        voice.rampRemaining = gainRampFrames;
        voice.rampIncrement = gainRampFrames != 0 ? (target - voice.gain) / static_cast<float>(gainRampFrames) : 0;
    }
    void updatePan(Voice& voice) noexcept {
        // Reference pan is 0..10 with 5 centre, mapped to -1 .. 1.
        const double pan = std::clamp(static_cast<double>(voice.pan) / 5.0 - 1.0, -1.0, 1.0);
        if (voice.mono) {
            // Web Audio's mono StereoPanner law is plain equal-power: centre is
            // 0.707 on both channels and a hard pan reaches one channel at unity.
            const double x = (pan + 1.0) * 0.5;
            voice.leftToLeft = static_cast<float>(std::cos(x * samplerPi / 2.0));
            voice.leftToRight = static_cast<float>(std::sin(x * samplerPi / 2.0));
            voice.rightToLeft = 0;
            voice.rightToRight = 0;
            return;
        }
        // Web Audio StereoPannerNode's stereo algorithm, pan -1 (left) .. 1 (right).
        const double x = pan <= 0 ? pan + 1.0 : pan;
        const double near = std::cos(x * samplerPi / 2.0);
        const double far = std::sin(x * samplerPi / 2.0);
        if (pan <= 0) {
            voice.leftToLeft = 1; voice.rightToLeft = static_cast<float>(near);
            voice.leftToRight = 0; voice.rightToRight = static_cast<float>(far);
        } else {
            voice.leftToLeft = static_cast<float>(near); voice.rightToLeft = 0;
            voice.leftToRight = static_cast<float>(far); voice.rightToRight = 1;
        }
    }
    void updateIncrement(Voice& voice) noexcept {
        if (voice.slot < 0) { voice.increment = static_cast<double>(voice.speed); return; }
        const auto& clip = clips[static_cast<std::size_t>(voice.slot)];
        const double clipRate = clip.sampleRate > 0 ? clip.sampleRate : rate;
        voice.increment = clipRate / rate * static_cast<double>(voice.speed);
    }
    void publishTransport(unsigned track, std::uint64_t serial, bool playing) noexcept {
        transportStampValue[track].store((serial << 1) | (playing ? 1u : 0u),
                                         std::memory_order_release);
    }
    void finishOneShot(unsigned track) noexcept {
        auto& voice = voices[track];
        if (!voice.playing) return;
        voice.playing = false;
        finishedSerial[track].fetch_add(1, std::memory_order_release);
        // Keep the take's own identity: only its playing bit becomes false.
        const auto stamp = transportStampValue[track].load(std::memory_order_relaxed);
        transportStampValue[track].store(stamp & ~std::uint64_t{1}, std::memory_order_release);
    }
    void apply(const SamplerCommand& command) noexcept {
        if (command.generation != generation()) return; // stale work never resurrects
        const unsigned track = command.track;
        if (track >= capacity) return;
        auto& voice = voices[track];
        switch (command.type) {
            case SamplerCommandType::load:
            case SamplerCommandType::reverse:
            case SamplerCommandType::normalize: {
                if (command.slot >= clips.size() || !clips[command.slot].occupied) return;
                voice.slot = static_cast<int>(command.slot);
                voice.clipId = command.clipId;
                voice.position = 0;
                voice.playing = false; // reference load stops first and reports stopped
                voice.mono = clips[command.slot].mono;
                updateIncrement(voice);
                updatePan(voice);
                updateGain(voice);     // stopped: adopt the audible level immediately
                adoptedClip[track].store(command.clipId, std::memory_order_release);
                publishTransport(track, command.serial, false);
                break;
            }
            case SamplerCommandType::play:
                if (voice.slot < 0) break;
                if (!voice.playing) updateGain(voice);
                voice.position = 0;
                voice.playing = true;
                publishTransport(track, command.serial, true);
                break;
            case SamplerCommandType::stop:
                voice.playing = false;
                publishTransport(track, command.serial, false);
                break;
            case SamplerCommandType::toggle:
                if (voice.slot < 0) break;
                if (voice.playing) voice.playing = false;
                else { updateGain(voice); voice.position = 0; voice.playing = true; }
                publishTransport(track, command.serial, voice.playing);
                break;
            case SamplerCommandType::loop: voice.looping = command.flag; break;
            case SamplerCommandType::speed: voice.speed = command.value; updateIncrement(voice); break;
            case SamplerCommandType::volume: voice.volume = command.value; updateGain(voice); break;
            case SamplerCommandType::pan: voice.pan = command.value; updatePan(voice); break;
            case SamplerCommandType::mute: voice.muted = command.flag; updateGain(voice); break;
            case SamplerCommandType::solo: {
                const int value = static_cast<int>(std::lround(command.value));
                soloId = value >= 0 && value < static_cast<int>(capacity) ? value : -1;
                for (auto& other : voices) updateGain(other);
                break;
            }
            case SamplerCommandType::clear:
                // The reference has no separate clear: a load replaces the
                // buffer and keeps speed/volume/pan/mute/loop. Retire only the
                // take so the next load starts from the same track settings.
                voice.slot = -1;
                voice.clipId = 0;
                voice.position = 0;
                voice.playing = false;
                voice.gain = 0;
                voice.gainTarget = 0;
                voice.rampIncrement = 0;
                voice.rampRemaining = 0;
                adoptedClip[track].store(0, std::memory_order_release);
                publishTransport(track, command.serial, false);
                break;
            // A clear must also let the message owner reclaim the retired slot;
            // that record is queued by control(), not here.
            case SamplerCommandType::stopAll:
                for (unsigned other = 0; other < capacity; ++other) {
                    voices[other].playing = false;
                    voices[other].position = 0;
                    publishTransport(other, command.serial, false);
                }
                break;
        }
    }

    double rate = 48000.0;
    std::uint32_t gainRampFrames = 960;
    std::uint64_t nextSerial = 0, nextClipId = 1;
    std::atomic<std::uint32_t> generationValue{1};
    std::atomic<std::uint64_t> appliedSerial{0};
    std::array<std::atomic<std::uint64_t>, capacity> adoptedClip{};
    std::array<std::atomic<std::uint64_t>, capacity> finishedSerial{};
    // (command serial << 1) | playing, published by the audio owner.
    std::array<std::atomic<std::uint64_t>, capacity> transportStampValue{};
    std::array<Voice, capacity> voices{};
    std::array<SamplerClip, samplerClipSlots> clips{};
    std::array<int, capacity> adoptedSlot{}, requestedSlot{};
    std::array<PendingLoad, samplerCommandCapacity> pending{};
    unsigned pendingCount = 0;
    int soloId = -1;
    SamplerCommand held{};
    bool hasHeld = false;
    SpscQueue<SamplerCommand, samplerCommandCapacity> commands;
};
} // namespace aion
