// SPDX-License-Identifier: AGPL-3.0-only
// Focused native sampler foundation checks, included by CoreTests.cpp so the
// protected CMake source list stays unchanged.
#include "core/SamplerBank.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

static std::vector<float> samplerRamp(unsigned frames, float scale, float sign) {
    std::vector<float> data(frames);
    for (unsigned i = 0; i < frames; ++i)
        data[i] = sign * scale * (0.25f + 0.75f * static_cast<float>(i) / static_cast<float>(frames));
    return data;
}

static void samplerTests() {
    // Stable inventory: ten samplers, IDs 0..9, matching the reference manager.
    check(aion::samplerCapacity == 10, "Sampler inventory is ten stable IDs");
    for (int block : {64, 128}) {
        {
            auto engine = std::make_unique<aion::Engine>();
            engine->prepare(8000, 8192);
            engine->enqueue({32, 1.0f}); // Master gain starts at zero until commanded.
            auto& bank = engine->samplerBank();
            const unsigned initialFree = bank.freeSlots();
            std::uint64_t clipId = 0;
            check(bank.loadClip(0, samplerRamp(2000, 0.5f, 1.0f), samplerRamp(2000, 0.25f, -1.0f),
                                8000.0, clipId), "Stereo clip load");
            check(clipId != 0, "Clip identity assigned");
            check(bank.control(aion::SamplerCommandType::play, 0), "Play command admitted");
            std::vector<float> outLeft(static_cast<std::size_t>(block)), outRight(static_cast<std::size_t>(block));
            // The Engine's stereo pointers are both input and output. Clear them every
            // block so the input-monitor path cannot feed old output back in.
            auto runBlock = [&] {
                std::fill(outLeft.begin(), outLeft.end(), 0.0f);
                std::fill(outRight.begin(), outRight.end(), 0.0f);
                float* channels[] = {outLeft.data(), outRight.data()};
                engine->process(channels, 2, block);
            };
            double energy = 0, stereo = 0;
            allocations = 0;
            watch = true;
            for (unsigned n = 0; n < 4; ++n) {
                runBlock();
                for (int i = 0; i < block; ++i) {
                    energy += double(outLeft[i]) * outLeft[i] + double(outRight[i]) * outRight[i];
                    stereo += std::abs(outLeft[i] - outRight[i]);
                }
            }
            watch = false;
            check(allocations == 0, "Sampler callback allocation/free");
            check(energy > 0, "Sampler produces audible output");
            check(stereo > 0, "Stereo source keeps independent channels");
            check(bank.voicePlaying(0), "Looping sampler keeps playing");
            check(!bank.voicePlaying(1), "Idle sampler owns no voice");
            bank.service();
            check(bank.hasAdoptedClip(0), "Adopted clip published to message owner");
            std::vector<float> savedLeft, savedRight;
            double savedRate = 0;
            std::uint64_t savedId = 0;
            bool savedMono = true;
            check(bank.copyAdoptedClip(0, savedLeft, savedRight, savedRate, savedId, &savedMono), "Adopted PCM copy");
            check(!savedMono, "Stereo source identity stays stereo");
            check(savedLeft.size() == 2000 && savedId == clipId && savedRate == 8000,
                  "Adopted clip identity and length");

            // Failed replacement is atomic: the sounding take is untouched.
            std::uint64_t ignored = 0;
            check(!bank.loadClip(0, std::vector<float>(3, 1.0f), std::vector<float>(2, 1.0f), 8000.0, ignored),
                  "Mismatched stereo rejected");
            auto nonfinite = std::vector<float>(4, 1.0f);
            nonfinite[2] = std::numeric_limits<float>::quiet_NaN();
            check(!bank.loadClip(0, std::move(nonfinite), std::vector<float>(4, 1.0f), 8000.0, ignored),
                  "Nonfinite clip rejected");
            check(!bank.loadClip(0, {}, {}, 8000.0, ignored), "Empty clip rejected");
            bank.service();
            check(bank.copyAdoptedClip(0, savedLeft, savedRight, savedRate, savedId) && savedId == clipId,
                  "Rejected load preserves the existing take");

            // Speed scales the read position; pan is equal-power and reaches one side.
            check(bank.control(aion::SamplerCommandType::speed, 0, 2.0f), "Speed admitted");
            const double before = bank.voicePosition(0);
            for (unsigned n = 0; n < 2; ++n) runBlock();
            check(std::abs((bank.voicePosition(0) - before) - 2.0 * block * 2.0) < 1.0,
                  "Speed scales the read position");
            check(bank.control(aion::SamplerCommandType::pan, 0, 0.0f), "Pan admitted");
            runBlock();
            double leftEnergy = 0, rightEnergy = 0;
            for (int i = 0; i < block; ++i) {
                leftEnergy += double(outLeft[i]) * outLeft[i];
                rightEnergy += double(outRight[i]) * outRight[i];
            }
            check(leftEnergy > 0 && rightEnergy < 1e-9,
                  "Hard-left pan folds into the left channel with no right residue");

            // Solo is an absolute owner, so a restored session states its solo
            // instead of toggling whatever the callback held before.
            check(bank.control(aion::SamplerCommandType::solo, 0, 1.0f, true), "Solo owner admitted");
            runBlock();
            check(bank.solo() == 1, "Solo owner is set absolutely");
            check(bank.control(aion::SamplerCommandType::solo, 0, -1.0f, true), "Solo clear admitted");
            runBlock();
            check(bank.solo() == -1, "Solo owner clears absolutely");
            check(!bank.control(aion::SamplerCommandType::solo, 0, 10.0f, true),
                  "Out-of-inventory solo rejected");

            // Mute ramps to silence; unmute restores.
            check(bank.control(aion::SamplerCommandType::mute, 0, 0, true), "Mute admitted");
            for (unsigned n = 0; n < 8; ++n) runBlock(); // 20 ms ramp
            runBlock();
            double muted = 0;
            for (int i = 0; i < block; ++i) muted += std::abs(outLeft[i]) + std::abs(outRight[i]);
            check(muted < 1e-6, "Mute silences after its ramp");
            check(bank.control(aion::SamplerCommandType::mute, 0, 0, false), "Unmute admitted");
            for (unsigned n = 0; n < 8; ++n) runBlock();
            runBlock();
            double unmuted = 0;
            for (int i = 0; i < block; ++i) unmuted += std::abs(outLeft[i]) + std::abs(outRight[i]);
            check(unmuted > 0, "Unmute restores output");

            // Clear stops the voice and lets the message owner reclaim its slot.
            check(bank.control(aion::SamplerCommandType::clear, 0), "Clear admitted");
            for (unsigned n = 0; n < 2; ++n) runBlock();
            bank.service();
            check(!bank.voicePlaying(0) && bank.adoptedClipId(0) == 0, "Clear stops and retires the clip");
            check(!bank.hasAdoptedClip(0) && bank.freeSlots() == initialFree, "Clear reclaims the slot");
            check(bank.control(aion::SamplerCommandType::speed, 0, 2.0f), "Speed after clear admitted");
            std::uint64_t reloaded = 0;
            check(bank.loadClip(0, samplerRamp(2000, 0.5f, 1.0f), {}, 8000.0, reloaded),
                  "Reload after clear");
            check(bank.control(aion::SamplerCommandType::play, 0), "Replay after clear");
            runBlock();
            const double replayBefore = bank.voicePosition(0);
            runBlock();
            check(std::abs((bank.voicePosition(0) - replayBefore) - 2.0 * block) < 1.0,
                  "Clear keeps the track speed setting");
            // Prepare is a lifecycle boundary for queued work, not for loaded
            // PCM: a same-rate device/buffer change keeps the immutable clip
            // and its adopted identity while stopping playback.
            const auto oldGeneration = bank.generation();
            const auto freeBeforePrepare = bank.freeSlots();
            engine->prepare(8000, 8192);
            engine->enqueue({32, 1.0f});
            runBlock();
            check(bank.generation() != oldGeneration, "Prepare advances the sampler generation");
            check(!bank.voicePlaying(0) && bank.hasAdoptedClip(0), "Prepare stops voices but retains clips");
            check(bank.freeSlots() == freeBeforePrepare, "Prepare retains every loaded clip slot");
            {
                std::vector<float> keptLeft, keptRight;
                double keptRate = 0;
                std::uint64_t keptId = 0;
                check(bank.copyAdoptedClip(0, keptLeft, keptRight, keptRate, keptId)
                          && keptId == reloaded && keptRate == 8000.0 && keptLeft.size() == 2000,
                      "Prepare retains the adopted clip identity and PCM");
            }
            check(bank.control(aion::SamplerCommandType::speed, 0, 1.0f), "Speed reset admitted");
            check(bank.control(aion::SamplerCommandType::play, 0), "Replay after prepare admitted");
            runBlock();
            check(bank.voicePlaying(0), "Retained clip replays after prepare");
            // A real sample-rate change keeps the content and recomputes the
            // playback increment instead of silently discarding samples.
            engine->prepare(16000, 8192);
            engine->enqueue({32, 1.0f});
            check(bank.sampleRate() == 16000.0, "Rate change reprepares the sampler");
            check(bank.hasAdoptedClip(0), "Rate change retains the clip");
            check(bank.control(aion::SamplerCommandType::play, 0), "Replay after rate change admitted");
            runBlock();
            const double ratePosition = bank.voicePosition(0);
            runBlock();
            check(std::abs((bank.voicePosition(0) - ratePosition) - 0.5 * block) < 1.0,
                  "Rate change recomputes the playback increment");
            check(bank.control(aion::SamplerCommandType::clear, 0), "Clear before rapid lifecycle");
            runBlock();
            bank.service();
            // Rapid prepare/load/clear interleavings never leak a staged slot
            // and never resurrect a take the owner explicitly cleared.
            for (unsigned n = 0; n < 3; ++n) {
                std::uint64_t rapid = 0;
                check(bank.loadClip(0, samplerRamp(256, 0.3f, 1.0f), {}, 8000.0, rapid),
                      "Rapid load admitted");
                runBlock(); // the load is adopted
                check(bank.control(aion::SamplerCommandType::clear, 0), "Rapid clear admitted");
                engine->prepare(8000, 8192); // before the clear reaches audio
                engine->enqueue({32, 1.0f});
                check(!bank.hasAdoptedClip(0), "Prepare honours an unapplied clear");
                runBlock();
            }
            // An unapplied load is discarded; the previous adopted take stays
            // coherent and the staged slot is released.
            std::uint64_t keptLoad = 0;
            check(bank.loadClip(0, samplerRamp(512, 0.4f, 1.0f), {}, 8000.0, keptLoad), "Kept load admitted");
            runBlock();
            std::uint64_t droppedLoad = 0;
            check(bank.loadClip(0, samplerRamp(128, 0.9f, 1.0f), {}, 8000.0, droppedLoad), "Dropped load queued");
            engine->prepare(8000, 8192);
            engine->enqueue({32, 1.0f});
            check(bank.hasAdoptedClip(0) && bank.adoptedClipId(0) == keptLoad,
                  "Prepare discards an unapplied load and keeps the adopted take");
            runBlock();
            check(bank.freeSlots() == aion::samplerClipSlots - 1, "Discarded load releases its staged slot");
        }
        {
            // Mono sources use Web Audio's equal-power mono pan law, not the
            // stereo law applied to duplicated channels.
            auto engine = std::make_unique<aion::Engine>();
            engine->prepare(8000, 8192);
            engine->enqueue({32, 1.0f});
            auto& bank = engine->samplerBank();
            std::uint64_t id = 0;
            check(bank.loadClip(5, std::vector<float>(1024, 1.0f), {}, 8000.0, id), "Mono clip load");
            {
                std::vector<float> monoLeft, monoRight;
                double monoRate = 0;
                std::uint64_t monoId = 0;
                bool monoFlag = false;
                check(bank.copyAdoptedClip(5, monoLeft, monoRight, monoRate, monoId, &monoFlag)
                          && monoFlag && monoId == id,
                      "Mono source identity is published for project persistence");
            }
            check(bank.control(aion::SamplerCommandType::play, 5), "Mono play admitted");
            std::vector<float> left(static_cast<std::size_t>(block)), right(static_cast<std::size_t>(block));
            auto runMono = [&] {
                std::fill(left.begin(), left.end(), 0.0f);
                std::fill(right.begin(), right.end(), 0.0f);
                float* channels[] = {left.data(), right.data()};
                engine->process(channels, 2, block);
            };
            for (unsigned n = 0; n < 8; ++n) runMono(); // finish both 20 ms ramps
            auto blockEnergy = [](const std::vector<float>& data) {
                double total = 0;
                for (const auto value : data) total += std::abs(value);
                return total;
            };
            const double centreLeft = blockEnergy(left), centreRight = blockEnergy(right);
            check(std::abs(centreLeft - centreRight) < 1e-3, "Mono centre is symmetric");
            const double expected = 0.8 * std::sqrt(0.5) * block;
            check(std::abs(centreLeft - expected) < 0.02 * block,
                  "Mono centre uses the equal-power law");
            check(bank.control(aion::SamplerCommandType::pan, 5, 0.0f), "Mono hard-left pan admitted");
            runMono();
            const double hardLeft = blockEnergy(left), hardRight = blockEnergy(right);
            check(std::abs(hardLeft - 0.8 * block) < 0.02 * block && hardRight < 1e-6,
                  "Mono hard pan reaches one channel at unity");
        }
        {
            // One-shot completion, rate conversion and bounded slot ownership.
            auto engine = std::make_unique<aion::Engine>();
            engine->prepare(8000, 8192);
            engine->enqueue({32, 1.0f});
            auto& bank = engine->samplerBank();
            std::uint64_t id = 0;
            check(bank.loadClip(3, samplerRamp(16, 1.0f, 1.0f), {}, 4000.0, id), "Mono clip load at half rate");
            check(bank.control(aion::SamplerCommandType::loop, 3, 0, false), "One-shot mode admitted");
            check(bank.control(aion::SamplerCommandType::play, 3), "One-shot play admitted");
            std::vector<float> left(static_cast<std::size_t>(block)), right(static_cast<std::size_t>(block));
            for (unsigned n = 0; n < 2; ++n) {
                float* channels[] = {left.data(), right.data()};
                engine->process(channels, 2, block);
            }
            check(!bank.voicePlaying(3), "One-shot stops at the end of the clip");
            check(bank.finishedCount(3) > 0, "One-shot completion is published");
            // The completion keeps its own take identity: a later take always
            // carries a strictly newer stamp, so it cannot be cleared as stale.
            const auto completedStamp = bank.transportStamp(3);
            check((completedStamp & 1) == 0, "One-shot completion publishes stopped transport");
            std::uint64_t restartedId = 0;
            check(bank.loadClip(3, samplerRamp(2000, 0.5f, 1.0f), {}, 8000.0, restartedId),
                  "Long take reload for restart identity");
            check(bank.control(aion::SamplerCommandType::play, 3), "Restart after completion admitted");
            { float* channels[] = {left.data(), right.data()}; engine->process(channels, 2, block); }
            const auto restartedStamp = bank.transportStamp(3);
            check((restartedStamp & 1) != 0, "New take publishes playing transport");
            check((restartedStamp >> 1) > (completedStamp >> 1),
                  "Take identity is newer than the previous completion");
            // Bounded storage refuses a new clip instead of growing on demand.
            unsigned loaded = 0;
            for (unsigned n = 0; n < aion::samplerClipSlots + 4; ++n) {
                std::uint64_t next = 0;
                if (!bank.loadClip(4, samplerRamp(4, 0.1f, 1.0f), {}, 8000.0, next)) break;
                ++loaded;
            }
            check(loaded >= 1 && loaded <= aion::samplerClipSlots, "Clip storage is bounded");
            { float* channels[] = {left.data(), right.data()}; engine->process(channels, 2, block); }
            bank.service();
            check(bank.freeSlots() > 0, "Slot pool remains usable after retirement");
            check(bank.hasAdoptedClip(4), "Latest bounded load is the adopted one");
            // A retire batch is preflighted as one transaction: a saturated
            // queue refuses it without touching the current take, and the same
            // batch succeeds after the audio owner drains the queue.
            const auto beforeRetireId = bank.adoptedClipId(4);
            unsigned queued = 0;
            while (bank.control(aion::SamplerCommandType::volume, 4, 0.5f)) ++queued;
            check(queued > 0, "Sampler command queue accepts bounded work");
            check(!bank.canQueue(aion::samplerCapacity, aion::samplerCapacity),
                  "Full queue cannot reserve a retire batch");
            check(bank.retireAll() == 0, "Saturated retire batch is refused atomically");
            check(bank.hasAdoptedClip(4) && bank.adoptedClipId(4) == beforeRetireId,
                  "Refused retire batch preserves the adopted take");
            for (unsigned n = 0; n < 8; ++n) {
                float* channels[] = {left.data(), right.data()};
                engine->process(channels, 2, block);
            }
            bank.service();
            check(bank.retireAll() != 0, "Drained queue admits the retire batch");
        }
    }
    {
        // Producer/consumer ownership stress: the message owner loads, drives
        // and retires takes while the audio owner renders continuously. A slot
        // may be freed only after the applied serial proves the voice moved on,
        // so the renderer must never read reclaimed storage.
        auto engine = std::make_unique<aion::Engine>();
        engine->prepare(48000, 8192);
        engine->enqueue({32, 1.0f});
        auto& bank = engine->samplerBank();
        std::atomic<bool> done{false};
        std::atomic<bool> finite{true};
        std::thread consumer([&] {
            std::vector<float> left(128), right(128);
            while (!done.load(std::memory_order_acquire)) {
                std::fill(left.begin(), left.end(), 0.0f);
                std::fill(right.begin(), right.end(), 0.0f);
                float* channels[] = {left.data(), right.data()};
                engine->process(channels, 2, 128);
                for (int i = 0; i < 128; ++i)
                    if (!std::isfinite(left[static_cast<std::size_t>(i)])
                        || !std::isfinite(right[static_cast<std::size_t>(i)]))
                        finite.store(false, std::memory_order_release);
            }
        });
        for (unsigned n = 0; n < 300; ++n) {
            const unsigned track = n % aion::samplerCapacity;
            std::uint64_t id = 0;
            if (n % 3 == 0)
                (void)bank.loadClip(track, samplerRamp(64 + n % 97, 0.2f, 1.0f), {}, 48000.0, id);
            else if (n % 3 == 1)
                (void)bank.control(aion::SamplerCommandType::play, track);
            else
                (void)bank.control(aion::SamplerCommandType::clear, track);
            bank.service();
            if (n % 17 == 0) std::this_thread::yield();
        }
        done.store(true, std::memory_order_release);
        consumer.join();
        bank.service();
        check(finite.load(std::memory_order_acquire),
              "Concurrent render never reads reclaimed or torn sampler storage");
    }
    std::cout << "PASS: sampler inventory, stereo playback, one-shot/loop, speed/rate, pan/mute, absolute solo, clear ownership, mono pan law, take identity, transactional retire and callback allocation at 64/128\n";
}
