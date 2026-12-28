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
#include <string>
#include <thread>
#include <vector>

static std::vector<float> samplerRamp(unsigned frames, float scale, float sign) {
    std::vector<float> data(frames);
    for (unsigned i = 0; i < frames; ++i)
        data[i] = sign * scale * (0.25f + 0.75f * static_cast<float>(i) / static_cast<float>(frames));
    return data;
}

static void samplerFxTests() {
    for (int block : {64, 128}) {
        const std::vector<float> sourceLeft = {
            0.125f, -0.375f, 0.75f, 0.0625f, -0.5f, 0.25f, -0.125f, 0.375f,
            0.5f, -0.25f, 0.0625f, -0.75f, 0.25f, 0.125f, -0.375f, 0.5f};
        const std::vector<float> sourceRight = {
            -0.25f, 0.5f, -0.0625f, 0.375f, 0.125f, -0.75f, 0.0625f, -0.25f,
            0.375f, -0.125f, 0.5f, 0.0625f, -0.375f, 0.25f, -0.5f, 0.125f};
        auto renderBlocks = [&](aion::Engine& engine, unsigned blocks,
                                std::vector<float>& outLeft, std::vector<float>& outRight) {
            std::vector<float> blockLeft(static_cast<std::size_t>(block));
            std::vector<float> blockRight(static_cast<std::size_t>(block));
            for (unsigned n = 0; n < blocks; ++n) {
                std::fill(blockLeft.begin(), blockLeft.end(), 0.0f);
                std::fill(blockRight.begin(), blockRight.end(), 0.0f);
                float* channels[] = {blockLeft.data(), blockRight.data()};
                engine.process(channels, 2, block);
                outLeft.insert(outLeft.end(), blockLeft.begin(), blockLeft.end());
                outRight.insert(outRight.end(), blockRight.begin(), blockRight.end());
            }
        };

        auto loadSource = [&](aion::Engine& engine, unsigned track, std::uint64_t& id) {
            return engine.samplerBank().loadClip(track, std::vector<float>(sourceLeft),
                std::vector<float>(sourceRight), 8000.0, id);
        };
        // Non-destructive chain Reverse mirrors playback without mutating the
        // immutable stored clip and matches the destructive reversed clip PCM.
        auto chainEngine = std::make_unique<aion::Engine>();
        aion::SamplerBank::FxBank reverseFx{};
        reverseFx[0].reverse = true;
        reverseFx[0].revision = 1;
        chainEngine->publishSamplerFx(reverseFx);
        chainEngine->prepare(8000, 8192);
        chainEngine->enqueue({32, 1.0f});
        std::uint64_t clipId = 0;
        check(loadSource(*chainEngine, 0, clipId), "FX fixture clip loads");
        check(chainEngine->samplerBank().control(aion::SamplerCommandType::play, 0), "FX fixture plays");
        std::vector<float> chainLeft, chainRight;
        renderBlocks(*chainEngine, 8, chainLeft, chainRight);
        std::vector<float> savedLeft, savedRight;
        double savedRate = 0;
        std::uint64_t savedId = 0;
        check(chainEngine->samplerBank().copyAdoptedClip(0, savedLeft, savedRight, savedRate, savedId),
              "FX fixture adopted clip copy");
        check(savedLeft == sourceLeft && savedRight == sourceRight,
              "Chain Reverse does not mutate stored PCM");

        auto transformEngine = std::make_unique<aion::Engine>();
        transformEngine->prepare(8000, 8192);
        transformEngine->enqueue({32, 1.0f});
        std::uint64_t transformClip = 0;
        check(loadSource(*transformEngine, 0, transformClip), "Destructive reverse fixture loads");
        std::uint64_t reversedId = 0;
        check(transformEngine->samplerBank().transformClip(0, aion::SamplerCommandType::reverse, reversedId)
                  == aion::SamplerTransformStatus::replaced,
              "Destructive reverse fixture stages reversed PCM");
        check(transformEngine->samplerBank().control(aion::SamplerCommandType::play, 0),
              "Destructive reverse fixture plays");
        std::vector<float> destructiveLeft, destructiveRight;
        renderBlocks(*transformEngine, 8, destructiveLeft, destructiveRight);
        check(chainLeft == destructiveLeft && chainRight == destructiveRight,
              "Chain Reverse then FX matches exact destructive reversed clip PCM");

        // Shared-kernel FX chain with actual DRY/WET sampler stems. DRY is the
        // pre-FX source after chain Reverse; WET is the post-FX output. A second
        // sampler with the disabled default chain stays exact bypass so its pair
        // remains source-identical.
        auto fxEngine = std::make_unique<aion::Engine>();
        aion::SamplerBank::FxBank fx{};
        fx[0].chain = aion::normalizedSignalChain("QCTFODBKZG");
        fx[0].equalizer.enabled = true;
        fx[0].equalizer.values[2] = 6.0f;
        fx[0].compressor.enabled = true;
        fx[0].drives[0].enabled = true;
        fx[0].drives[1].enabled = true;
        fx[0].drives[2].enabled = true;
        fx[0].delay.enabled = true;
        fx[0].reverb.enabled = true;
        fx[0].reverb.values[0] = 1.0;
        fx[0].reverb.values[1] = 0.35;
        fx[0].dusk.enabled = true;
        fx[0].zigZ.enabled = true;
        fx[0].griz.enabled = true;
        fx[0].reverse = true;
        fx[0].revision = 1;
        fx[1].revision = 1;
        fxEngine->publishSamplerFx(fx);
        fxEngine->prepare(8000, 8192);
        fxEngine->enqueue({32, 1.0f});
        std::uint64_t fxClip0 = 0, fxClip1 = 0;
        check(loadSource(*fxEngine, 0, fxClip0), "FX chain clip loads into sampler 0");
        check(loadSource(*fxEngine, 1, fxClip1), "Bypass clip loads into sampler 1");
        check(fxEngine->samplerBank().control(aion::SamplerCommandType::play, 0)
                  && fxEngine->samplerBank().control(aion::SamplerCommandType::play, 1),
              "FX chain and bypass samplers play");
        std::array<float, aion::samplerCapacity> dryL{}, dryR{}, wetL{}, wetR{};
        double dryEnergy0 = 0, wetEnergy0 = 0, dryWetDiff0 = 0, bypassDiff1 = 0;
        fxEngine->samplerBank().beginBlock();
        allocations = 0;
        watch = true;
        std::uint64_t frame = 0;
        for (unsigned n = 0; n < 48 * static_cast<unsigned>(block); ++n, ++frame) {
            std::fill(dryL.begin(), dryL.end(), 0.0f);
            std::fill(dryR.begin(), dryR.end(), 0.0f);
            std::fill(wetL.begin(), wetL.end(), 0.0f);
            std::fill(wetR.begin(), wetR.end(), 0.0f);
            const auto mixed = fxEngine->samplerBank().renderWithStems(frame, 3u,
                dryL.data(), dryR.data(), wetL.data(), wetR.data());
            dryEnergy0 += std::abs(dryL[0]) + std::abs(dryR[0]);
            wetEnergy0 += std::abs(wetL[0]) + std::abs(wetR[0]);
            dryWetDiff0 += std::abs(dryL[0] - wetL[0]) + std::abs(dryR[0] - wetR[0]);
            bypassDiff1 += std::abs(dryL[1] - wetL[1]) + std::abs(dryR[1] - wetR[1]);
            if (!std::isfinite(mixed.left) || !std::isfinite(mixed.right)) dryWetDiff0 = 1e9;
            if (n == 3) fxEngine->samplerBank().beginBlock(); // mid-render unchanged snapshot
        }
        watch = false;
        check(allocations == 0, "Sampler FX chain callback allocation/free");
        check(dryEnergy0 > 1e-6, "Sampler DRY stem carries pre-FX source");
        check(wetEnergy0 > 1e-6, "Sampler WET stem carries post-FX output");
        check(dryWetDiff0 > 1e-4, "Sampler DRY/WET stems differ when FX are present");
        check(bypassDiff1 < 1e-6, "Bypassed sampler DRY/WET pair remains source-identical");

        // Isolated prepare-time activation for every shared kernel whose active
        // flag is applied through the beginBlock revision gate. Each configured
        // effect must already shape WET on the first callback after prepare and
        // after reprepare without any revision bump; DRY stays the exact source
        // bus and empty/disabled chains remain bit-identical.
        auto runIsolatedEffect = [&](const char* name, char code, auto configure) {
            auto isolated = std::make_unique<aion::Engine>();
            aion::SamplerBank::FxBank settings{};
            configure(settings[0]);
            settings[0].chain = aion::normalizedSignalChain(std::string(1, code));
            settings[0].revision = 1;
            settings[1].revision = 1; // disabled default chain stays exact dry
            settings[2].chain = aion::normalizedSignalChain(std::string(1, code));
            settings[2].revision = 1; // same letter, disabled bypass
            isolated->publishSamplerFx(settings);
            isolated->prepare(8000, 8192);
            isolated->enqueue({32, 1.0f});
            auto& bank = isolated->samplerBank();
            for (unsigned track = 0; track < 3; ++track) {
                std::uint64_t id = 0;
                check(bank.loadClip(track, std::vector<float>(sourceLeft),
                                    std::vector<float>(sourceRight), 8000.0, id),
                      (std::string(name) + " isolated fixture clip loads").c_str());
                check(bank.control(aion::SamplerCommandType::play, track),
                      (std::string(name) + " isolated fixture plays").c_str());
            }
            auto measure = [&](const char* phase, bool reprepare) {
                if (reprepare) {
                    isolated->prepare(8000, 8192);
                    isolated->enqueue({32, 1.0f});
                    for (unsigned track = 0; track < 3; ++track)
                        check(bank.control(aion::SamplerCommandType::play, track),
                              (std::string(name) + " " + phase + " replay admitted").c_str());
                }
                std::array<float, aion::samplerCapacity> dryL{}, dryR{}, wetL{}, wetR{};
                double dryEnergy = 0, wetEnergy = 0, diff = 0, bypassDiff = 0, sourceError = 0;
                float peak = 0;
                bool finite = true;
                allocations = 0;
                watch = true;
                bank.beginBlock(); // first callback after prepare/reprepare
                const std::uint64_t frames = 48u * static_cast<std::uint64_t>(block);
                for (std::uint64_t n = 0; n < frames; ++n) {
                    if (n == 3) bank.beginBlock(); // unchanged snapshot must not reapply
                    std::fill(dryL.begin(), dryL.end(), 0.0f);
                    std::fill(dryR.begin(), dryR.end(), 0.0f);
                    std::fill(wetL.begin(), wetL.end(), 0.0f);
                    std::fill(wetR.begin(), wetR.end(), 0.0f);
                    const auto mixed = bank.renderWithStems(n, 7u, dryL.data(), dryR.data(),
                                                           wetL.data(), wetR.data());
                    const float expectedL = sourceLeft[static_cast<std::size_t>(n) % sourceLeft.size()];
                    const float expectedR = sourceRight[static_cast<std::size_t>(n) % sourceRight.size()];
                    if (!std::isfinite(mixed.left) || !std::isfinite(mixed.right)) finite = false;
                    for (unsigned track = 0; track < 3; ++track) {
                        if (!std::isfinite(dryL[track]) || !std::isfinite(dryR[track])
                            || !std::isfinite(wetL[track]) || !std::isfinite(wetR[track])) finite = false;
                        sourceError += std::abs(dryL[track] - expectedL)
                            + std::abs(dryR[track] - expectedR);
                        peak = std::max(peak, std::max(std::abs(dryL[track]), std::abs(dryR[track])));
                        peak = std::max(peak, std::max(std::abs(wetL[track]), std::abs(wetR[track])));
                    }
                    dryEnergy += std::abs(dryL[0]) + std::abs(dryR[0]);
                    wetEnergy += std::abs(wetL[0]) + std::abs(wetR[0]);
                    diff += std::abs(dryL[0] - wetL[0]) + std::abs(dryR[0] - wetR[0]);
                    for (unsigned bypassTrack = 1; bypassTrack < 3; ++bypassTrack)
                        bypassDiff += std::abs(dryL[bypassTrack] - wetL[bypassTrack])
                            + std::abs(dryR[bypassTrack] - wetR[bypassTrack]);
                }
                watch = false;
                const std::string prefix = std::string(name) + " " + phase;
                check(allocations == 0, (prefix + " active callback allocation/free").c_str());
                check(finite && peak < 16.0f, (prefix + " finite bounded output").c_str());
                check(sourceError < 1e-7, (prefix + " DRY remains exact source bus").c_str());
                check(dryEnergy > 1e-6 && wetEnergy > 1e-6, (prefix + " stems stay audible").c_str());
                check(diff > 1e-4, (prefix + " effect changes sampler WET").c_str());
                check(bypassDiff < 1e-7, (prefix + " default-disabled chains stay identical").c_str());
            };
            measure("prepare", false);
            measure("reprepare", true);
        };
        runIsolatedEffect("Delay D", 'D', [](aion::SamplerFxSettings& effect) {
            effect.delay.enabled = true;
            effect.delay.values = {0.05, 4, 3000, 0.4, 0, 0.8, 0};
        });
        runIsolatedEffect("Reverb B", 'B', [](aion::SamplerFxSettings& effect) {
            effect.reverb.enabled = true;
            effect.reverb.engine = aion::ReverbEngine::convolution;
            effect.reverb.values = {1, 0.35, 0.5, 1.8, 20000, 0};
        });
        runIsolatedEffect("Dusk K", 'K', [](aion::SamplerFxSettings& effect) {
            effect.dusk.enabled = true;
        });
        runIsolatedEffect("ZigZ Z", 'Z', [](aion::SamplerFxSettings& effect) {
            effect.zigZ.enabled = true;
        });
        runIsolatedEffect("Griz G", 'G', [](aion::SamplerFxSettings& effect) {
            effect.griz.enabled = true;
        });
    }
}
static void samplerFxReverbBypassTests() {
    for (int block : {64, 128}) {
        std::vector<float> sourceLeft(256), sourceRight(256);
        for (std::size_t i = 0; i < sourceLeft.size(); ++i) {
            sourceLeft[i] = 0.35f * std::sin(0.11f * static_cast<float>(i))
                + 0.1f * std::cos(0.031f * static_cast<float>(i));
            sourceRight[i] = 0.3f * std::cos(0.09f * static_cast<float>(i))
                - 0.12f * std::sin(0.047f * static_cast<float>(i));
        }
        aion::ReverbSettings shape;
        shape.enabled = true;
        shape.engine = aion::ReverbEngine::convolution;
        shape.preset = shape.convolutionPreset = 0;
        shape.room = aion::ReverbRoom::studio;
        // Same prepared duration/decay shape as the defaults; only the live mix
        // differs. This reproduces disable/B-removal/chainReset where set()
        // succeeds without resetting the existing convolution history.
        shape.values = {1.0, 0.8, 1.2, 1.8, 20000.0, 0.0};
        auto settings = [&](const char* order, bool enabled) {
            aion::SamplerFxSettings fx{};
            fx.chain = aion::normalizedSignalChain(order);
            fx.reverb = shape;
            fx.reverb.enabled = enabled;
            return fx;
        };
        auto makeEngine = [&](const std::string& label, const aion::SamplerFxSettings& fx) {
            auto engine = std::make_unique<aion::Engine>();
            aion::SamplerBank::FxBank bank{};
            for (unsigned track = 0; track < aion::samplerCapacity; ++track)
                bank[track].revision = 1;
            bank[0] = fx;
            bank[0].revision = 1;
            engine->publishSamplerFx(bank);
            engine->prepare(8000, 8192);
            std::uint64_t clipId = 0;
            check(engine->samplerBank().loadClip(0, std::vector<float>(sourceLeft),
                                                std::vector<float>(sourceRight), 8000.0, clipId),
                  (label + " reverb fixture clip loads").c_str());
            check(engine->samplerBank().control(aion::SamplerCommandType::play, 0),
                  (label + " reverb fixture plays").c_str());
            return engine;
        };
        auto publish = [&](aion::Engine& engine, const aion::SamplerFxSettings& fx,
                           std::uint32_t revision) {
            aion::SamplerBank::FxBank bank{};
            for (unsigned track = 0; track < aion::samplerCapacity; ++track)
                bank[track].revision = 1;
            bank[0] = fx;
            bank[0].revision = revision;
            engine.publishSamplerFx(bank);
        };
        struct Metrics {
            double dryMismatchA = 0, dryMismatchB = 0, diffAB = 0;
            double wetDifferenceA = 0, wetDifferenceB = 0;
            bool finite = true;
        };
        auto renderPair = [&](aion::Engine& a, aion::Engine& b, unsigned frames,
                              std::uint64_t& frame) {
            Metrics metrics;
            std::array<float, aion::samplerCapacity> dryAL{}, dryAR{}, wetAL{}, wetAR{};
            std::array<float, aion::samplerCapacity> dryBL{}, dryBR{}, wetBL{}, wetBR{};
            for (unsigned n = 0; n < frames; ++n, ++frame) {
                if (frame % static_cast<std::uint64_t>(block) == 0) {
                    a.samplerBank().beginBlock();
                    b.samplerBank().beginBlock();
                }
                std::fill(dryAL.begin(), dryAL.end(), 0.0f);
                std::fill(dryAR.begin(), dryAR.end(), 0.0f);
                std::fill(wetAL.begin(), wetAL.end(), 0.0f);
                std::fill(wetAR.begin(), wetAR.end(), 0.0f);
                std::fill(dryBL.begin(), dryBL.end(), 0.0f);
                std::fill(dryBR.begin(), dryBR.end(), 0.0f);
                std::fill(wetBL.begin(), wetBL.end(), 0.0f);
                std::fill(wetBR.begin(), wetBR.end(), 0.0f);
                const auto mixedA = a.samplerBank().renderWithStems(frame, 1u,
                    dryAL.data(), dryAR.data(), wetAL.data(), wetAR.data());
                const auto mixedB = b.samplerBank().renderWithStems(frame, 1u,
                    dryBL.data(), dryBR.data(), wetBL.data(), wetBR.data());
                if (!std::isfinite(mixedA.left) || !std::isfinite(mixedA.right)
                    || !std::isfinite(mixedB.left) || !std::isfinite(mixedB.right))
                    metrics.finite = false;
                metrics.dryMismatchA += std::abs(wetAL[0] - dryAL[0])
                    + std::abs(wetAR[0] - dryAR[0]);
                metrics.dryMismatchB += std::abs(wetBL[0] - dryBL[0])
                    + std::abs(wetBR[0] - dryBR[0]);
                metrics.diffAB += std::abs(wetAL[0] - wetBL[0])
                    + std::abs(wetAR[0] - wetBR[0]);
                metrics.wetDifferenceA += std::abs(wetAL[0] - dryAL[0])
                    + std::abs(wetAR[0] - dryAR[0]);
                metrics.wetDifferenceB += std::abs(wetBL[0] - dryBL[0])
                    + std::abs(wetBR[0] - dryBR[0]);
            }
            return metrics;
        };
        // 1. Disable then re-enable the active effect while the sampler plays.
        {
            auto active = makeEngine("disable active", settings("B", true));
            auto control = makeEngine("disable control", settings("B", false));
            std::uint64_t frame = 0;
            const auto warm = renderPair(*active, *control, 24u * static_cast<unsigned>(block), frame);
            check(warm.finite && warm.wetDifferenceA > 1e-3,
                  "Reverb warmup builds wet convolution history");
            check(warm.dryMismatchB == 0, "Disabled Reverb stays exact dry during warmup");
            publish(*active, settings("B", false), 2);
            const auto disabled = renderPair(*active, *control, 8u * static_cast<unsigned>(block), frame);
            check(disabled.finite && disabled.dryMismatchA == 0 && disabled.dryMismatchB == 0,
                  "Disabling Reverb bypasses to clean dry output at 64/128");
            publish(*active, settings("B", true), 3);
            publish(*control, settings("B", true), 2);
            const auto enabled = renderPair(*active, *control, 16u * static_cast<unsigned>(block), frame);
            check(enabled.finite && enabled.wetDifferenceA > 1e-4
                      && enabled.wetDifferenceB > 1e-4,
                  "Re-enabled Reverb processes the source again");
            check(enabled.diffAB < 1e-9,
                  "Re-enabled Reverb starts a fresh tail matching a never-active control");
        }
        // 2. Remove B from the chain, then add the same Reverb shape back.
        {
            auto active = makeEngine("remove active", settings("B", true));
            auto control = makeEngine("remove control", settings("Q", true));
            std::uint64_t frame = 0;
            const auto warm = renderPair(*active, *control, 24u * static_cast<unsigned>(block), frame);
            check(warm.finite && warm.wetDifferenceA > 1e-3, "B-removal warmup builds Reverb history");
            check(warm.dryMismatchB == 0, "Absent B chain runs exact dry");
            publish(*active, settings("Q", true), 2);
            const auto removed = renderPair(*active, *control, 8u * static_cast<unsigned>(block), frame);
            check(removed.finite && removed.dryMismatchA == 0 && removed.dryMismatchB == 0,
                  "Removing B clears Reverb and bypasses to clean dry output");
            publish(*active, settings("B", true), 3);
            publish(*control, settings("B", true), 2);
            const auto readded = renderPair(*active, *control, 16u * static_cast<unsigned>(block), frame);
            check(readded.finite && readded.diffAB < 1e-9,
                  "Re-adding B uses a fresh convolution tail");
            check(readded.wetDifferenceA > 1e-4 && readded.wetDifferenceB > 1e-4,
                  "Re-added B processes audio again");
        }
        // 3. chainReset while playing clears history and returns to exact bypass.
        {
            auto active = makeEngine("reset active", settings("B", true));
            auto control = makeEngine("reset control", settings("B", false));
            std::uint64_t frame = 0;
            const auto warm = renderPair(*active, *control, 24u * static_cast<unsigned>(block), frame);
            check(warm.finite && warm.wetDifferenceA > 1e-3, "Chain-reset warmup builds Reverb history");
            aion::SamplerFxSettings reset{};
            reset.chain = aion::SignalChain{{}, 0}; // chainReset explicit empty bypass
            publish(*active, reset, 2);
            publish(*control, reset, 2);
            const auto cleared = renderPair(*active, *control, 8u * static_cast<unsigned>(block), frame);
            check(cleared.finite && cleared.dryMismatchA == 0 && cleared.dryMismatchB == 0,
                  "chainReset clears Reverb and bypasses to clean dry output");
            publish(*active, settings("B", true), 3);
            publish(*control, settings("B", true), 3);
            const auto readded = renderPair(*active, *control, 16u * static_cast<unsigned>(block), frame);
            check(readded.finite && readded.diffAB < 1e-9,
                  "Re-enabling after chainReset starts a fresh tail");
            check(readded.wetDifferenceA > 1e-4 && readded.wetDifferenceB > 1e-4,
                  "Re-enabling after chainReset processes audio again");
        }
    }
}
static void samplerTests() {
    // Stable inventory: ten samplers, IDs 0..9, matching the reference manager.
    check(aion::samplerCapacity == 10, "Sampler inventory is ten stable IDs");
    {
        std::string expectedDefault;
        for (const char code : aion::defaultSignalChain)
            if (aion::samplerEffectSupported(code)) expectedDefault.push_back(code);
        const aion::SamplerFxSettings defaults{};
        check(expectedDefault == "QCTFODBKZG", "Sampler default derives from shared loop default and supported letters");
        check(defaults.chain.text() == expectedDefault,
              "New sampler starts with the derived regular loop default chain");
        check(!defaults.equalizer.enabled && !defaults.compressor.enabled
                  && !defaults.drives[0].enabled && !defaults.drives[1].enabled && !defaults.drives[2].enabled
                  && !defaults.delay.enabled && !defaults.reverb.enabled && !defaults.dusk.enabled
                  && !defaults.zigZ.enabled && !defaults.griz.enabled && !defaults.reverse,
              "Default sampler chain starts neutral with every effect bypassed");
        check(aion::validSamplerFxSettings(defaults), "Default sampler chain settings are valid");
        aion::SamplerFxSettings cleared{};
        cleared.chain = aion::SignalChain{{}, 0};
        check(aion::validSamplerFxSettings(cleared) && cleared.chain.text().empty(),
              "Explicitly empty sampler chain remains valid exact bypass");
    }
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
    samplerFxTests();
    samplerFxReverbBypassTests();
    std::cout << "PASS: sampler inventory, stereo playback, one-shot/loop, speed/rate, pan/mute, absolute solo, clear ownership, mono pan law, take identity, transactional retire, regular FX chain/Reverse/stems, Reverb bypass/reset history and callback allocation at 64/128\n";
}
