// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/LocalCommandServer.h"
#include "plugin/Processor.h"
#include "core/MusicalPresetCatalog.h"
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <juce_gui_extra/juce_gui_extra.h>
#include <memory>
#include <thread>
#include <vector>
#include "ProcessorTestSupport.h"
#ifndef AION_PROCESSOR_TESTS_SPLIT_UNITS
// The protected CMake target list is frozen, so the normal build compiles the
// focused processor suites into this existing production-processor test unit.
// The opt-in development overlay defines AION_PROCESSOR_TESTS_SPLIT_UNITS and
// compiles each suite separately against ProcessorTestSupport.h.
#define AION_LOAD_PROCESSOR_EMBEDDED
#include "LoadProcessorTests.cpp"
#undef AION_LOAD_PROCESSOR_EMBEDDED
#define AION_PROJECT_SAVE_TESTS_EMBEDDED
#include "ProjectSaveTests.cpp"
#undef AION_PROJECT_SAVE_TESTS_EMBEDDED
#define AION_MASTER_RECORD_TESTS_EMBEDDED
#include "MasterRecordTests.cpp"
#undef AION_MASTER_RECORD_TESTS_EMBEDDED
#include "HostedInstrumentTests.cpp"
#endif
// Native test access only: observe the production drone bank restore/staging
// path without adding RPC, product controls or a second DSP path.
struct AionDroneProcessorTestAccess {
    static aion::DroneBank& droneBank(AionProcessor& processor) {
        return processor.engine.droneBank();
    }
    static void setDroneFreezeManualWorkerForTest(AionProcessor& processor,bool manual) noexcept {
        processor.droneFreezeManualWorkerForTest.store(manual,std::memory_order_release);
    }
    static bool serviceDroneFreezeWorkerOnceForTest(AionProcessor& processor) {
        return processor.engine.droneBank().serviceSpectralFreezeWorkerOnce();
    }
    static void setDroneFreezeAfterPinHookForTest(AionProcessor& processor,std::function<void()> hook) {
        processor.droneFreezeAfterPinHookForTest=std::move(hook);
    }
};
// Native sampler foundation. Embedded here because the CMake target list is
// protected; the development overlay compiles it as its own unit.
#ifndef AION_PROCESSOR_TESTS_SPLIT_UNITS
#define AION_SAMPLER_PROCESSOR_TESTS_EMBEDDED
#include "SamplerProcessorTests.cpp"
#undef AION_SAMPLER_PROCESSOR_TESTS_EMBEDDED
#endif
// Core drone FX bus: whole 64/128-sample callbacks with beginBlock() once per
// block, as the audio owner runs it. Both banks share identical voice evolution,
// so any output difference is the published chain's own DSP and a cleared chain
// must return to bit-identical passthrough.
struct DroneBusHarness {
    aion::DroneBank processed, reference;
    int blockSize;
    std::uint64_t frame = 0;
    double maxDifference = 0;
    explicit DroneBusHarness(int block) : blockSize(block) {}
    void prepare(double rate) { processed.prepare(rate); reference.prepare(rate); }
    void publishBoth(const aion::DroneBank::Settings& settings) { processed.publish(settings); reference.publish(settings); }
    void measure(int blocks, double& difference, double& energy) {
        difference = 0; energy = 0; maxDifference = 0;
        for (int b = 0; b < blocks; ++b) {
            processed.beginBlock(); reference.beginBlock();
            for (int n = 0; n < blockSize; ++n, ++frame) {
                const auto a = processed.render(frame);
                const auto r = reference.render(frame);
                const double delta = std::abs(static_cast<double>(a.left) - r.left)
                                   + std::abs(static_cast<double>(a.right) - r.right);
                difference += delta;
                maxDifference = std::max(maxDifference, delta);
                energy += std::abs(static_cast<double>(r.left)) + std::abs(static_cast<double>(r.right));
            }
        }
    }
};
// A single fresh bank rendered from frame zero. Every run keeps the same drone
// synth settings and only varies FX/mute, so the voice buses are bit-identical
// across runs and any difference is the FX runtime's own state.
struct DroneRenderRun {
    aion::DroneBank bank;
    int blockSize;
    std::uint64_t frame = 0;
    explicit DroneRenderRun(int block) : blockSize(block) {}
    void prepare(double rate) { bank.prepare(rate); }
    std::vector<float> render(const aion::DroneBank::Settings& settings, int blocks) {
        bank.publish(settings);
        std::vector<float> out;
        out.reserve(static_cast<std::size_t>(blocks) * static_cast<std::size_t>(blockSize) * 2);
        for (int b = 0; b < blocks; ++b) {
            bank.beginBlock();
            for (int n = 0; n < blockSize; ++n, ++frame) {
                const auto sample = bank.render(frame);
                out.push_back(sample.left);
                out.push_back(sample.right);
            }
        }
        return out;
    }
};
static aion::DroneBank::Settings droneBusBase(unsigned track) {
    using namespace aion;
    DroneBank::Settings settings{};
    DroneRenderSettings drone{};
    drone.playing = true; drone.stepsCount = 4; drone.rate = 8; drone.volume = 0.25f;
    for (int i = 0; i < 4; ++i) { drone.steps[i] = 0.5f; drone.gates[i] = 1.0f; drone.vels[i] = 1.0f; }
    settings[track] = drone;
    return settings;
}
// Builds one chain entry with strong, valid settings for its stage. The chain is
// always non-empty so both banks take the identical per-drone bus summation path;
// `enabled` decides whether that stage actually processes.
static void configureDroneStage(aion::DroneFxSettings& fx, char code, bool enabled) {
    using namespace aion;
    fx.chain = SignalChain{{code}, 1};
    switch (code) {
        case 'Q':
            fx.equalizer.enabled = enabled;
            fx.equalizer.values[2] = 24.0f;
            break;
        case 'A':
            fx.arp.values = ArpControlValues{0.30, 4.0, 0.75, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 0.0};
            fx.arp.enabled = enabled;
            fx.arp.preset = 0;
            fx.arp.voicing = ArpVoicing::original;
            break;
        case 'K':
            fx.dusk.enabled = enabled;
            setDuskControl(fx.dusk, 0, 5000); setDuskControl(fx.dusk, 1, 1); setDuskControl(fx.dusk, 4, 1);
            setDuskControl(fx.dusk, 5, 1); setDuskControl(fx.dusk, 7, 1);
            break;
        case 'Z':
            fx.zigZ.enabled = enabled;
            setZigZControl(fx.zigZ, 0, 32); setZigZControl(fx.zigZ, 1, 1);
            break;
        case 'D':
            fx.delay.enabled = enabled;
            setDelayControl(fx.delay, 0, 0.02); setDelayControl(fx.delay, 1, 6);
            setDelayControl(fx.delay, 2, 12000); setDelayControl(fx.delay, 3, 0.5);
            break;
        case 'B':
            fx.reverb.enabled = enabled;
            setReverbControl(fx.reverb, 1, 0.8);
            setReverbControl(fx.reverb, 2, 1.5);
            break;
        case 'G':
            fx.griz.enabled = enabled;
            setGrizControl(fx.griz, 0, 20); setGrizControl(fx.griz, 2, 1); setGrizControl(fx.griz, 4, 50);
            break;
        default: {
            const unsigned index = code == 'T' ? 0u : code == 'O' ? 1u : 2u;
            auto& drive = fx.drives[index];
            drive.enabled = enabled;
            setDriveControl(static_cast<DriveKind>(index), drive, 0,
                driveControls(static_cast<DriveKind>(index))[0].maximum);
            break;
        }
    }
}
// Every native drone stage must audibly change its bus and, once cleared, return
// exactly to the untouched bus. Dusk, ZigZ, Griz and all three Drive kinds are
// driven here through DroneBank, not through their standalone kernels.
static void droneFxStageTests(int block) {
    using namespace aion;
    for (const char code : {'Q', 'A', 'K', 'Z', 'G', 'D', 'T', 'O', 'F'}) {
        DroneBusHarness harness(block);
        harness.prepare(8000.0);
        const auto base = droneBusBase(0);
        harness.publishBoth(base);
        double difference = 0, energy = 0;
        harness.measure(2, difference, energy); // Attack and filter settle.
        auto chained = base;
        configureDroneStage(chained[0].fx, code, true);
        chained[0].fx.revision = 1;
        harness.processed.publish(chained);
        harness.measure(4, difference, energy);
        std::cerr << "AUDIT drone fx stage " << code << " block=" << block
                  << " difference=" << difference << " energy=" << energy << '\n';
        check(difference > 1e-5 && energy > 1e-6, "Drone FX stage audibly processes the bus");
        auto cleared = chained;
        cleared[0].fx = DroneFxSettings{};
        cleared[0].fx.revision = 2;
        harness.processed.publish(cleared);
        harness.measure(2, difference, energy);
        check(difference == 0, "Cleared drone FX stage restores exact passthrough");
    }
}
// Per-drone bus isolation beyond track 0: a chain on drone N may only process
// drone N's own bus. Both banks keep a non-empty chain on the same target (one
// enabled, one bypassed), so the bus summation arithmetic is identical and any
// difference is exactly that stage's processing.
static void droneFxIsolationTests(int block) {
    using namespace aion;
    for (const unsigned playing : {0u, 19u}) {
        for (const unsigned chained : {0u, 19u}) {
            auto harness = std::make_unique<DroneBusHarness>(block);
            harness->prepare(8000.0);
            const auto base = droneBusBase(playing);
            harness->publishBoth(base);
            double difference = 0, energy = 0;
            harness->measure(2, difference, energy);
            auto processedSettings = base, referenceSettings = base;
            configureDroneStage(processedSettings[chained].fx, 'K', true);
            configureDroneStage(referenceSettings[chained].fx, 'K', false);
            processedSettings[chained].fx.revision = 1;
            referenceSettings[chained].fx.revision = 1;
            harness->processed.publish(processedSettings);
            harness->reference.publish(referenceSettings);
            harness->measure(4, difference, energy);
            std::cerr << "AUDIT drone isolation block=" << block << " playing=" << playing
                      << " chained=" << chained << " difference=" << difference << '\n';
            if (playing == chained) check(difference > 1e-5, "The chain processes its own drone bus");
            else check(harness->maxDifference == 0, "A chain on another drone leaves this bus untouched");
        }
    }
    // Every intermediate DroneId, not just the pool edges: a chain enabled on a
    // silent drone must contribute exactly zero samples to the playing bus.
    for (const unsigned playing : {0u, 19u}) {
        for (unsigned chained = 1; chained <= 18; ++chained) {
            auto harness = std::make_unique<DroneBusHarness>(block);
            harness->prepare(8000.0);
            const auto base = droneBusBase(playing);
            harness->publishBoth(base);
            double difference = 0, energy = 0;
            harness->measure(2, difference, energy);
            auto processedSettings = base, referenceSettings = base;
            configureDroneStage(processedSettings[chained].fx, 'K', true);
            configureDroneStage(referenceSettings[chained].fx, 'K', false);
            processedSettings[chained].fx.revision = 1;
            referenceSettings[chained].fx.revision = 1;
            harness->processed.publish(processedSettings);
            harness->reference.publish(referenceSettings);
            harness->measure(4, difference, energy);
            std::cerr << "AUDIT drone crosstalk block=" << block << " playing=" << playing
                      << " chained=" << chained << " difference=" << difference
                      << " max=" << harness->maxDifference << '\n';
            check(harness->maxDifference == 0, "A chain on a silent drone never reaches the playing bus");
        }
    }
    // Direct zero of the silent chained bus: the only playing drone is muted, so
    // the whole output is the chained-but-voiceless bus. It must be exactly zero
    // samples, not merely equal to another bank's sum.
    {
        // DroneBank is large; keep it off the stack in a frame that already
        // holds the two-bank harness.
        auto run = std::make_unique<DroneRenderRun>(block);
        run->prepare(8000.0);
        auto settings = droneBusBase(0);
        settings[0].muted = true;
        configureDroneStage(settings[19].fx, 'K', true);
        settings[19].fx.revision = 1;
        const auto pcm = run->render(settings, 4);
        double peak = 0;
        for (const float sample : pcm) peak = std::max(peak, std::abs(static_cast<double>(sample)));
        std::cerr << "AUDIT drone silent bus block=" << block << " peak=" << peak << '\n';
        check(peak == 0, "The chained bus with no voices is exactly zero");
    }
}
// Two drones sound at once with the same chain on both. Rendering each bus in
// isolation (the other drone muted; mute does not touch voice generation) must
// sum exactly to the combined render. Shared filter/drive state would make the
// combined render diverge from that sum.
static void droneFxIndependenceTests(int block) {
    using namespace aion;
    for (const char code : {'K', 'T', 'D'}) {
        auto base = droneBusBase(0);
        base[19] = base[0];
        auto both = base, firstOnly = base, secondOnly = base;
        configureDroneStage(both[0].fx, code, true);
        configureDroneStage(both[19].fx, code, true);
        both[0].fx.revision = both[19].fx.revision = 1;
        configureDroneStage(firstOnly[0].fx, code, true);
        firstOnly[0].fx.revision = 1;
        firstOnly[19].muted = true;
        configureDroneStage(secondOnly[19].fx, code, true);
        secondOnly[19].fx.revision = 1;
        secondOnly[0].muted = true;
        // Three full DroneBanks do not fit in a debug stack frame; own them on
        // the heap like the production Engine does.
        auto combinedRun = std::make_unique<DroneRenderRun>(block);
        auto firstRun = std::make_unique<DroneRenderRun>(block);
        auto secondRun = std::make_unique<DroneRenderRun>(block);
        combinedRun->prepare(8000.0); firstRun->prepare(8000.0); secondRun->prepare(8000.0);
        const auto combined = combinedRun->render(both, 8);
        const auto first = firstRun->render(firstOnly, 8);
        const auto second = secondRun->render(secondOnly, 8);
        double maxError = 0, peak = 0, energy = 0;
        for (std::size_t i = 0; i < combined.size(); ++i) {
            const double expected = static_cast<double>(first[i]) + second[i];
            maxError = std::max(maxError, std::abs(static_cast<double>(combined[i]) - expected));
            peak = std::max(peak, std::abs(static_cast<double>(combined[i])));
            energy += std::abs(static_cast<double>(combined[i]));
        }
        std::cerr << "AUDIT drone independence block=" << block << " stage=" << code
                  << " maxError=" << maxError << " peak=" << peak << " energy=" << energy << '\n';
        check(energy > 1e-6, "Both simultaneous drone buses produce audio");
        check(maxError < 1e-5, "Simultaneous drone buses keep independent FX state");
    }
}
// Exact-mode D capacity is prepare-time storage. A ring prepared for exact N
// renders that mode audibly, and the message owner may only accept edits the
// installed ring can render - never a mode/count the audio owner would bypass.
static void droneDelayCapacityTest(int block) {
    using namespace aion;
    auto harness = std::make_unique<DroneBusHarness>(block);
    auto processed = droneBusBase(0), reference = droneBusBase(0);
    configureDroneStage(processed[0].fx, 'D', true);
    configureDroneStage(reference[0].fx, 'D', false);
    check(setDelayRepeats(processed[0].fx.delay, DelayRepeatMode::exact, 3), "Exact repeat scene is valid");
    processed[0].fx.revision = reference[0].fx.revision = 1;
    // Publish before prepare so the ring is sized for the exact count rendered.
    harness->processed.publish(processed);
    harness->reference.publish(reference);
    harness->prepare(8000.0);
    double difference = 0, energy = 0;
    harness->measure(6, difference, energy);
    std::cerr << "AUDIT drone D exact capacity block=" << block << " difference=" << difference
              << " energy=" << energy << '\n';
    check(difference > 1e-5 && energy > 1e-6, "Prepared exact-mode D audibly processes the bus instead of bypassing");
    check(harness->processed.canRenderDelay(0, processed[0].fx.delay), "Prepared exact count is renderable");
    auto larger = processed[0].fx.delay; larger.repeatCount = 4;
    check(!harness->processed.canRenderDelay(0, larger), "Exact count beyond the prepared ring is not yet renderable");
    // A bounded candidate is prepared off audio and adopted at the next block
    // boundary. Until then the old ring/mirror stay authoritative.
    check(harness->processed.prepareDelayReplacement(0, larger), "Off-audio exact/4 candidate prepared");
    check(!harness->processed.prepareDelayReplacement(0, larger), "A second candidate is refused while one is in flight");
    check(!harness->processed.canRenderDelay(0, larger), "Candidate is not published before the audio swap");
    harness->processed.beginBlock();
    check(harness->processed.delayReplacementRetired(0), "Audio owner adopted the prepared ring");
    aion::DelaySettings adopted;
    check(harness->processed.commitDelayReplacement(0, adopted) && adopted == larger, "Message owner commits the adopted exact/4 ring");
    check(harness->processed.canRenderDelay(0, larger), "Adopted exact count is renderable");
    double replacedDifference = 0, replacedEnergy = 0;
    harness->measure(4, replacedDifference, replacedEnergy);
    std::cerr << "AUDIT drone D replaced exact block=" << block << " difference=" << replacedDifference
              << " energy=" << replacedEnergy << '\n';
    check(replacedDifference > 1e-5 && replacedEnergy > 1e-6, "Replaced exact-mode D still audibly processes the bus");
    auto feedback = larger; feedback.repeatMode = DelayRepeatMode::feedback; feedback.repeatCount = 1;
    check(!harness->processed.canRenderDelay(0, feedback), "Repeat-mode change is not renderable without a replacement ring");
    check(harness->processed.prepareDelayReplacement(0, feedback), "Off-audio feedback candidate prepared");
    harness->processed.beginBlock();
    check(harness->processed.commitDelayReplacement(0, adopted) && adopted == feedback, "Message owner commits the adopted feedback ring");
    check(harness->processed.canRenderDelay(0, feedback), "Adopted feedback mode is renderable");
    double feedbackDifference = 0, feedbackEnergy = 0;
    harness->measure(4, feedbackDifference, feedbackEnergy);
    std::cerr << "AUDIT drone D replaced feedback block=" << block << " difference=" << feedbackDifference
              << " energy=" << feedbackEnergy << '\n';
    check(feedbackDifference > 1e-5 && feedbackEnergy > 1e-6, "Replaced feedback-mode D still audibly processes the bus");
    // The full supported exact range is bounded by delayMaximumRepeats.
    auto maximum = feedback; maximum.repeatMode = DelayRepeatMode::exact; maximum.repeatCount = aion::delayMaximumRepeats;
    check(harness->processed.prepareDelayReplacement(0, maximum), "Maximum exact candidate prepared");
    harness->processed.beginBlock();
    check(harness->processed.commitDelayReplacement(0, adopted) && adopted == maximum, "Maximum exact ring adopted");
    check(harness->processed.canRenderDelay(0, maximum), "Maximum exact count is renderable");
    auto smaller = processed[0].fx.delay; smaller.repeatCount = 2;
    check(harness->processed.canRenderDelay(0, smaller), "Exact count within the prepared ring is accepted");
    // Copy capacity: Processor.cpp's copy guard asks the destination ring to
    // render the source's D settings. A feedback/1 target ring cannot take an
    // exact ring source, so the copy must be refused rather than silently bypass D.
    aion::DelaySettings activeSource;
    check(harness->processed.preparedDelaySettings(0, activeSource), "Prepared source D settings are readable");
    check(harness->processed.canRenderDelay(1, aion::DelaySettings{}), "Default feedback target ring is renderable");
    check(!harness->processed.canRenderDelay(1, activeSource), "Copying an exact source into a feedback target is refused");
}
// Native B Reverb through the shared convolution kernel: prepare-time storage,
// audible processing, exact bypass/reset, aligned pre/post-FX stems and bounded
// two-phase replacement staging.
static void droneReverbBusTests(int block) {
    using namespace aion;
    {
        auto harness = std::make_unique<DroneBusHarness>(block);
        auto processed = droneBusBase(0), reference = droneBusBase(0);
        configureDroneStage(processed[0].fx, 'B', true);
        configureDroneStage(reference[0].fx, 'B', false);
        processed[0].fx.revision = reference[0].fx.revision = 1;
        harness->processed.publish(processed);
        harness->reference.publish(reference);
        harness->prepare(8000.0);
        check(harness->processed.canRenderReverb(0, processed[0].fx.reverb),
              "Prepared drone B Reverb storage is renderable");
        double difference = 0, energy = 0;
        harness->measure(8, difference, energy);
        check(difference > 1e-5 && energy > 1e-6,
              "Prepared drone B Reverb audibly processes the bus");
        auto bypass = processed;
        configureDroneStage(bypass[0].fx, 'B', false);
        bypass[0].fx.revision = 2;
        harness->processed.publish(bypass);
        harness->measure(3, difference, energy);
        check(difference == 0.0, "Drone B Reverb bypass returns exact dry output");
        // Two-phase staging: a failed Reverb candidate leaves the accepted
        // Delay candidate staged-but-not-activated and the old storage intact.
        auto exact = processed[0].fx.delay;
        auto small = processed[0].fx.reverb;
        check(setDelayRepeats(exact, DelayRepeatMode::exact, 4), "Drone B fixture exact Delay");
        check(applyReverbPreset(small, 1), "Drone B fixture small Reverb preset");
        small.enabled = true;
        harness->processed.injectNextReverbReplacementFailureForTest();
        const bool delayStaged = harness->processed.stageDelayReplacement(0, exact);
        const bool reverbStaged = harness->processed.stageReverbReplacement(0, small);
        check(delayStaged && !reverbStaged, "Failed Reverb staging consumes its bounded failure seam");
        check(harness->processed.delayReplacementState(0) == 5
              && harness->processed.reverbReplacementState(0) == 0,
              "Staged Delay is invisible while failed Reverb staging leaves no candidate");
        harness->processed.discardDelayReplacement(0);
        check(harness->processed.delayReplacementState(0) == 0
              && harness->processed.canRenderReverb(0, processed[0].fx.reverb),
              "Discarding a staged Delay preserves accepted Reverb storage");
    }
    {
        // EXP ALL drone stems tap one render pass: DRY is pre-FX and WET is the
        // actual post-FX bus, so a B Reverb tail changes only the aligned WET tap.
        auto bank = std::make_unique<DroneBank>();
        DroneBank::Settings settings = droneBusBase(0);
        configureDroneStage(settings[0].fx, 'B', true);
        settings[0].fx.revision = 1;
        bank->messageSettings() = settings;
        bank->publishMessageSettings();
        bank->prepare(8000.0);
        bank->beginBlock();
        double dryEnergy = 0, wetEnergy = 0, dryWetDifference = 0, mixError = 0;
        std::uint64_t frame = 0;
        for (unsigned n = 0; n < 6u * static_cast<unsigned>(block); ++n, ++frame) {
            float dryLeft[droneCapacity]{}, dryRight[droneCapacity]{};
            float wetLeft[droneCapacity]{}, wetRight[droneCapacity]{};
            const auto mix = bank->renderWithStems(frame, 1u, dryLeft, dryRight, wetLeft, wetRight);
            dryEnergy += std::abs(dryLeft[0]) + std::abs(dryRight[0]);
            wetEnergy += std::abs(wetLeft[0]) + std::abs(wetRight[0]);
            dryWetDifference += std::abs(static_cast<double>(wetLeft[0]) - dryLeft[0])
                + std::abs(static_cast<double>(wetRight[0]) - dryRight[0]);
            mixError += std::abs(static_cast<double>(mix.left) - wetLeft[0])
                + std::abs(static_cast<double>(mix.right) - wetRight[0]);
        }
        check(dryEnergy > 1e-6 && wetEnergy > 1e-6,
              "Drone B stems contain aligned dry and wet signal");
        check(dryWetDifference > 1e-5, "Drone B Reverb changes only the post-FX wet stem");
        check(mixError < 1e-6, "Drone B stem wet tap matches the performed mix");
    }
}
// Native A Arp through the shared drone chain: prepared storage, audible live
// edits, exact disable/clear bypass, mute/solo gating and aligned dry/wet stems.
static void droneArpBusTests(int block) {
    using namespace aion;
    {
        auto harness = std::make_unique<DroneBusHarness>(block);
        auto processed = std::make_unique<DroneBank::Settings>(droneBusBase(0));
        auto reference = std::make_unique<DroneBank::Settings>(droneBusBase(0));
        configureDroneStage((*processed)[0].fx, 'A', true);
        configureDroneStage((*reference)[0].fx, 'A', false);
        (*processed)[0].fx.revision = (*reference)[0].fx.revision = 1;
        harness->processed.publish(*processed);
        harness->reference.publish(*reference);
        harness->prepare(8000.0);
        double difference = 0, energy = 0;
        harness->measure(8, difference, energy);
        check(difference > 1e-5 && energy > 1e-6, "Prepared drone A Arp audibly processes the bus");
        (*processed)[0].fx.arp.enabled = false;
        (*processed)[0].fx.revision = 2;
        harness->processed.publish(*processed);
        harness->measure(2, difference, energy);
        check(harness->maxDifference == 0, "Disabled drone Arp returns exact dry output");
        (*processed)[0].fx.arp.enabled = true;
        (*processed)[0].fx.revision = 3;
        harness->processed.publish(*processed);
        harness->measure(4, difference, energy);
        check(difference > 1e-5, "Re-enabled drone Arp returns audible processing");
        (*processed)[0].fx.arp.values[2] = 0.25;
        (*processed)[0].fx.revision = 4;
        harness->processed.publish(*processed);
        harness->measure(4, difference, energy);
        check(difference > 1e-5, "Live Arp mix edit remains audible");
        (*processed)[0].fx = DroneFxSettings{};
        (*processed)[0].fx.revision = 5;
        harness->processed.publish(*processed);
        harness->measure(2, difference, energy);
        check(harness->maxDifference == 0, "Cleared drone Arp chain restores exact dry output");
    }
    {
        auto bank = std::make_unique<DroneBank>();
        auto settings = std::make_unique<DroneBank::Settings>(droneBusBase(0));
        configureDroneStage((*settings)[0].fx, 'A', true);
        (*settings)[0].fx.revision = 1;
        bank->messageSettings() = *settings;
        bank->publishMessageSettings();
        bank->prepare(8000.0);
        bank->beginBlock(0);
        std::uint64_t frame = 0;
        double dryEnergy = 0, wetEnergy = 0, difference = 0, mixError = 0, side = 0;
        auto measure = [&](int samples) {
            dryEnergy = wetEnergy = difference = mixError = side = 0;
            for (int n = 0; n < samples; ++n, ++frame) {
                if (n % block == 0) bank->beginBlock(frame);
                float dryLeft[droneCapacity]{}, dryRight[droneCapacity]{};
                float wetLeft[droneCapacity]{}, wetRight[droneCapacity]{};
                const auto mix = bank->renderWithStems(frame, 1u, dryLeft, dryRight, wetLeft, wetRight);
                dryEnergy += std::abs(dryLeft[0]) + std::abs(dryRight[0]);
                wetEnergy += std::abs(wetLeft[0]) + std::abs(wetRight[0]);
                difference += std::abs(static_cast<double>(wetLeft[0]) - dryLeft[0])
                    + std::abs(static_cast<double>(wetRight[0]) - dryRight[0]);
                mixError += std::abs(static_cast<double>(mix.left) - wetLeft[0])
                    + std::abs(static_cast<double>(mix.right) - wetRight[0]);
                side += std::abs(static_cast<double>(wetLeft[0]) - wetRight[0]);
            }
        };
        measure(6 * block);
        check(dryEnergy > 1e-6 && wetEnergy > 1e-6 && difference > 1e-5 && mixError < 1e-6 && side > 1e-6,
              "Drone A Arp dry/wet stems align with the performed mix and stereo movement");
        (*settings)[0].muted = true;
        bank->publish(*settings);
        double mutedEnergy = 0;
        for (int n = 0; n < block; ++n, ++frame) {
            if (n % block == 0) bank->beginBlock(frame);
            const auto out = bank->render(frame);
            mutedEnergy += std::abs(out.left) + std::abs(out.right);
        }
        check(mutedEnergy == 0.0, "Drone A mute gates the Arp bus");
        (*settings)[0].muted = false;
        bank->publish(*settings);
        measure(4 * block);
        check(wetEnergy > 1e-6 && difference > 1e-5, "Drone A Arp recovers after unmute");
        (*settings).soloId = 1;
        bank->publish(*settings);
        double soloEnergy = 0;
        for (int n = 0; n < block; ++n, ++frame) {
            if (n % block == 0) bank->beginBlock(frame);
            const auto out = bank->render(frame);
            soloEnergy += std::abs(out.left) + std::abs(out.right);
        }
        check(soloEnergy == 0.0, "Drone A output is gated while another drone is soloed");
        (*settings).soloId = -1;
        bank->publish(*settings);
        measure(4 * block);
        check(wetEnergy > 1e-6 && difference > 1e-5, "Drone A Arp returns after solo clears");
        bank->setLoopSolo(true);
        measure(block);
        check(wetEnergy == 0.0, "Drone A wet stem is gated by loop solo");
        bank->setLoopSolo(false);
        measure(4 * block);
        check(wetEnergy > 1e-6 && difference > 1e-5, "Drone A Arp returns after loop solo clears");
    }
}
static void droneFxBusTests(int block) {
    droneFxStageTests(block);
    droneFxIsolationTests(block);
    droneFxIndependenceTests(block);
    droneDelayCapacityTest(block);
    droneReverbBusTests(block);
    droneArpBusTests(block);
}
// D bypass: an enabled delay must audibly change the bus, and disabling it must
// return exactly to the dry signal (the kernel resets its runtime on bypass).
static void droneDelayBypassTest(int block) {
    using namespace aion;
    DroneBusHarness harness(block);
    harness.prepare(8000.0);
    const auto base = droneBusBase(0);
    auto processed = base, reference = base;
    configureDroneStage(processed[0].fx, 'D', true);
    configureDroneStage(reference[0].fx, 'D', false);
    processed[0].fx.revision = reference[0].fx.revision = 1;
    harness.processed.publish(processed);
    harness.reference.publish(reference);
    double difference = 0, energy = 0;
    harness.measure(4, difference, energy);
    std::cerr << "AUDIT drone D bypass block=" << block << " difference=" << difference << " energy=" << energy << '\n';
    check(difference > 1e-5 && energy > 1e-6, "D Delay audibly processes the drone bus");
    processed[0].fx.delay.enabled = false;
    processed[0].fx.revision = 2;
    harness.processed.publish(processed);
    harness.measure(2, difference, energy);
    check(harness.maxDifference == 0, "Disabled D returns to exact dry output");
}
// Consecutive restores with equal chain order but different values: the second
// restore's values must reach the audio stage. The FxRuntime keeps the revision
// it last applied, so a restore that reused a revision would silently keep the
// previous stage values and only its saved values would appear in the 'drone get'
// metadata. Exercised for EQ, Dusk, ZigZ and Griz, beyond the original EQ-only
// case: each stage has its own restore owner and applied-revision bookkeeping.
struct DroneLevel { double absSum = 0, power = 0, side = 0; };
static void droneRestoreRevisionCase(int block, int droneId, char code) {
    using namespace aion;
    const auto id=juce::String(droneId);
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-drone-revision-"+juce::Uuid().toString());
    auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    p->setPlayConfigDetails(2,2,8000,block);
    p->prepareToPlay(8000,block);
    juce::AudioBuffer<float> audio(2,block);
    juce::MidiBuffer midi;
    auto pump=[&]{audio.clear();p->processBlock(audio,midi);midi.clear();};
    auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    pump();
    auto s=snap();
    auto req=[&](juce::var r){
        r.getDynamicObject()->setProperty("generation",s["generation"]);
        r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({r});
    };
    auto command=[&](const juce::String& json){return req(juce::JSON::parse(json));};
    // This fixture compares effect stages and saved-state restore, not transport:
    // run it with sync off so play/stop are immediate instead of waiting for the
    // dynamic master-grid boundary. Transport stages are covered separately.
    command(R"({"operation":"setParameter","id":"syncMode","value":0})");
    while (static_cast<int>(snap()["droneCount"]) <= droneId) {
        auto expanded=command(R"({"operation":"drone","action":"add","id":0})");
        check(static_cast<bool>(expanded["ok"]),"Drone inventory expands for the restore target");
    }
    // variantA selects the strong setting; variantB the contrasting one.
    auto stageEdit=[&](bool variantA){
        juce::Array<juce::var> values;
        juce::String order, effect;
        if(code=='Q'){
            for(const float value:eqDefaults())values.add(value);
            values.set(2,juce::var(variantA?24.0:-24.0)); // Low-shelf gain; fundamental is C2.
            order="Q"; effect="eq";
        }else if(code=='K'){
            auto v=duskDefaults();
            v[0]=variantA?5000:10; v[1]=variantA?1:0; v[2]=variantA?.95:.01;
            v[3]=variantA?880:0; v[4]=variantA?1:0; v[5]=variantA?1:0; v[6]=variantA?5:0; v[7]=variantA?1:0;
            for(double x:v)values.add(x);
            order="K"; effect="dusk";
        }else if(code=='Z'){
            auto v=zigZDefaults();
            v[0]=variantA?32:0.05; v[1]=variantA?1:0; v[2]=0;
            for(double x:v)values.add(x);
            order="Z"; effect="zigZ";
        }else if(code=='D'){
            auto v=delayDefaults();
            v[0]=variantA?0.02:0.5; v[1]=variantA?8:1; v[2]=variantA?18000:500;
            v[3]=variantA?0.8:0.1; v[5]=variantA?0.9:0.1;
            for(double x:v)values.add(x);
            order="D"; effect="delay";
        }else if(code=='B'){
            auto v=reverbDefaults();
            v[0]=variantA?3.0:0.1; v[1]=variantA?0.9:0.0; v[2]=variantA?3.0:0.3;
            v[3]=variantA?2.5:0.5; v[4]=variantA?15000:800; v[5]=variantA?0.02:0.0;
            for(double x:v)values.add(x);
            order="B"; effect="reverb";
        }else{
            auto v=grizDefaults();
            v[0]=variantA?20:0.1; v[1]=variantA?3:0; v[2]=variantA?1:0;
            v[4]=variantA?50:1; v[5]=0; v[8]=1;
            for(double x:v)values.add(x);
            order="G"; effect="griz";
        }
        auto* edit=new juce::DynamicObject;
        edit->setProperty("operation","drone");edit->setProperty("action","chainSet");
        edit->setProperty("id",droneId);edit->setProperty("order",order);
        edit->setProperty("effect",effect);edit->setProperty("enabled",true);
        edit->setProperty("values",juce::var(values));
        return req(juce::var(edit));
    };
    command(R"({"operation":"setParameter","id":"masterGain","value":1})");
    command("{\"operation\":\"drone\",\"action\":\"param\",\"id\":"+id+",\"key\":\"stepsCount\",\"value\":1}");
    command("{\"operation\":\"drone\",\"action\":\"step\",\"id\":"+id+",\"index\":0,\"field\":\"pitch\",\"value\":0.5}");
    command("{\"operation\":\"drone\",\"action\":\"step\",\"id\":"+id+",\"index\":0,\"field\":\"gate\",\"value\":1}");
    command("{\"operation\":\"drone\",\"action\":\"param\",\"id\":"+id+",\"key\":\"rate\",\"value\":0.25}");
    command("{\"operation\":\"drone\",\"action\":\"param\",\"id\":"+id+",\"key\":\"release\",\"value\":0.01}");
    // Empty the chain and pump so the next measurement starts from reset stage
    // state. Saved states are untouched; this only removes the previous take's
    // filter/reverb tail from the following render.
    auto flushChain=[&]{
        command("{\"operation\":\"drone\",\"action\":\"chainReset\",\"id\":"+id+"}");
        for(int n=0;n<4;++n)pump();
    };
    // D/B replacement storage is adopted at the audio boundary and committed by
    // the message owner on its next service; settle both before saving/measuring.
    auto settleFx=[&]{
        for(unsigned n=0;n<600;++n){
            const auto current=snap();
            const auto drone=current["drones"][droneId];
            if(!static_cast<bool>(drone["delayPending"])
                &&!static_cast<bool>(drone["reverbPending"])){
                pump();
                return;
            }
            pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(false,"Drone restore fixture replacement settle timeout");
    };
    auto renderLevel=[&]{
        command("{\"operation\":\"drone\",\"action\":\"play\",\"id\":"+id+"}");
        for(int n=0;n<8;++n)pump(); // Attack and filter settle.
        DroneLevel level;
        for(int n=0;n<48;++n){
            pump();
            for(int i=0;i<block;++i){
                const double left=audio.getSample(0,i), right=audio.getSample(1,i);
                level.absSum+=std::abs(left)+std::abs(right);
                level.power+=left*left+right*right;
                level.side+=(left-right)*(left-right);
            }
        }
        command("{\"operation\":\"drone\",\"action\":\"stop\",\"id\":"+id+"}");
        for(int n=0;n<8;++n)pump();
        return level;
    };
    check(static_cast<bool>(stageEdit(true)),"Drone stage A accepted");
    settleFx();
    juce::MemoryBlock stateA;p->getStateInformation(stateA);
    const auto levelA=renderLevel();
    flushChain();
    check(static_cast<bool>(stageEdit(false)),"Drone stage B accepted");
    settleFx();
    const auto levelBLive=renderLevel();
    juce::MemoryBlock stateB;p->getStateInformation(stateB);
    // Each stage is judged by a metric it actually moves: EQ by level, the
    // ZigZ panner by stereo side energy, the others by signal power.
    auto metric=[&](const DroneLevel& level){
        if(code=='Q')return level.absSum;
        if(code=='Z')return level.side;
        return level.power;
    };
    const double valueA=metric(levelA), valueB=metric(levelBLive);
    check(std::max(valueA,valueB)>1e-9,"Drone stage fixture renders audio");
    check(std::max(valueA,valueB)>std::min(valueA,valueB)*1.5,
          "The two stage settings are audibly distinct");
    flushChain();
    p->setStateInformation(stateA.getData(),static_cast<int>(stateA.getSize()));
    pump();settleFx();
    const auto levelARestored=renderLevel();
    flushChain();
    p->setStateInformation(stateB.getData(),static_cast<int>(stateB.getSize()));
    pump();settleFx();
    const auto levelBRestored=renderLevel();
    const double valueARestored=metric(levelARestored), valueBRestored=metric(levelBRestored);
    std::cerr<<"AUDIT drone "<<droneId<<" stage "<<code<<" restore A="<<valueA
             <<" B="<<valueB<<" restoredA="<<valueARestored<<" restoredB="<<valueBRestored
             <<" abs A="<<levelA.absSum<<" B="<<levelBLive.absSum
             <<" power A="<<levelA.power<<" B="<<levelBLive.power
             <<" side A="<<levelA.side<<" B="<<levelBLive.side<<'\n';
    // Voice detune draws advance across takes, so compare error against a common
    // scale: a restore that failed to apply would land near the other setting.
    const double scale=std::max({valueA,valueB,1e-12});
    check(std::abs(valueARestored-valueA)/scale<std::abs(valueARestored-valueB)/scale,
          "Restored A keeps its stage values");
    check(std::abs(valueBRestored-valueB)/scale<std::abs(valueBRestored-valueA)/scale,
          "Consecutive restore applies the second stage values");
    recoveryDirectory.deleteRecursively();
}
static void droneRestoreRevisionTest(int block) {
    droneRestoreRevisionCase(block, 0, 'Q');
    droneRestoreRevisionCase(block, 19, 'Q');
    droneRestoreRevisionCase(block, 19, 'K');
    droneRestoreRevisionCase(block, 19, 'Z');
    droneRestoreRevisionCase(block, 19, 'G');
    droneRestoreRevisionCase(block, 19, 'D');
    droneRestoreRevisionCase(block, 19, 'B');
}
// Fresh-session B Reverb restore uses the bounded replacement handoff: success
// adopts the saved convolution shape, while injected preparation failure keeps
// the saved chain position but honestly disables the unrenderable effect and
// reports refusal until a later edit restages it.
static void droneReverbRestoreTests(int block) {
    using namespace aion;
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-drone-reverb-"+juce::Uuid().toString());
    juce::AudioBuffer<float> audio(2,block);
    juce::MidiBuffer midi;
    auto makeProcessor=[&](const char* tag){
        auto q=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},
            recoveryDirectory.getChildFile(tag));
        q->setPlayConfigDetails(2,2,8000,block);
        q->prepareToPlay(8000,block);
        return q;
    };
    auto pump=[&](AionProcessor& q){audio.clear();q.processBlock(audio,midi);midi.clear();};
    auto snapshot=[&](AionProcessor& q){return q.request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto command=[&](AionProcessor& q,const char* json){
        const auto state=snapshot(q);
        auto r=juce::JSON::parse(json);
        r.getDynamicObject()->setProperty("generation",state["generation"]);
        r.getDynamicObject()->setProperty("expiresAt",
            static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return q.request({r});
    };
    auto p=makeProcessor("author");
    pump(*p);
    auto reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"order":"B","effect":"reverb","enabled":true,"preset":"small"})");
    check(static_cast<bool>(reply["ok"])&&static_cast<bool>(reply["queued"]),
          "B Reverb restore author prepares small convolution storage");
    juce::var authored;
    for(unsigned n=0;n<2000;++n){
        pump(*p);
        authored=snapshot(*p);
        const auto& d=authored["drones"][0];
        if(static_cast<bool>(d["chain"]["reverb"]["enabled"])
            &&!static_cast<bool>(d["reverbPending"])
            &&static_cast<int>(d["chain"]["reverb"]["preset"])==1)break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(authored["drones"][0]["signalChain"].toString()=="B"
          &&static_cast<bool>(authored["drones"][0]["chain"]["reverb"]["enabled"])
          &&authored["drones"][0]["chain"]["reverb"]["room"].toString()=="small",
          "B Reverb restore author publishes adopted small preset");
    juce::MemoryBlock saved;
    p->getStateInformation(saved);
    ReverbSettings expectedSmall{};
    check(applyReverbPreset(expectedSmall,1),"B Reverb restore oracle small preset");
    // Host sequence: state restore before the first audio prepare. The saved
    // convolution shape must stay intact so prepare builds it at the real rate
    // instead of being refused against storage that has not been installed.
    {
        auto prePrepare=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},
            recoveryDirectory.getChildFile("restore-before-prepare"));
        prePrepare->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
        const auto stagedSnapshot=snapshot(*prePrepare);
        check(stagedSnapshot["drones"][0]["signalChain"].toString()=="B"
              &&static_cast<bool>(stagedSnapshot["drones"][0]["chain"]["reverb"]["enabled"])
              &&static_cast<int>(stagedSnapshot["drones"][0]["chain"]["reverb"]["preset"])==1
              &&stagedSnapshot["drones"][0]["chain"]["reverb"]["room"].toString()=="small"
              &&!static_cast<bool>(stagedSnapshot["drones"][0]["reverbPending"])
              &&!static_cast<bool>(stagedSnapshot["drones"][0]["reverbRestoreRefused"]),
              "State restore before prepare keeps saved B Reverb enabled and exact");
        prePrepare->setPlayConfigDetails(2,2,8000,block);
        prePrepare->prepareToPlay(8000,block);
        pump(*prePrepare);
        const auto prepared=snapshot(*prePrepare);
        ReverbSettings preparedReverb{};
        check(prepared["drones"][0]["signalChain"].toString()=="B"
              &&static_cast<bool>(prepared["drones"][0]["chain"]["reverb"]["enabled"])
              &&!static_cast<bool>(prepared["drones"][0]["reverbPending"])
              &&!static_cast<bool>(prepared["drones"][0]["reverbRestoreRefused"])
              &&AionDroneProcessorTestAccess::droneBank(*prePrepare).canRenderReverb(0,expectedSmall)
              &&AionDroneProcessorTestAccess::droneBank(*prePrepare).preparedReverbSettings(0,preparedReverb)
              &&preparedReverb.room==ReverbRoom::small
              &&AionDroneProcessorTestAccess::droneBank(*prePrepare).reverbReplacementState(0)==0,
              "First prepare builds restored B Reverb storage from the saved shape");
    }
    // Successful fresh-session restore adopts the saved shape through a new graph.
    auto good=makeProcessor("restore-ok");
    pump(*good);
    good->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    pump(*good);
    juce::var restored;
    bool adoptedGood=false;
    for(unsigned n=0;n<2000;++n){
        pump(*good);
        restored=snapshot(*good);
        const auto& d=restored["drones"][0];
        if(static_cast<bool>(d["chain"]["reverb"]["enabled"])
            &&!static_cast<bool>(d["reverbPending"])
            &&!static_cast<bool>(d["reverbRestoreRefused"])
            &&static_cast<int>(d["chain"]["reverb"]["preset"])==1
            &&d["chain"]["reverb"]["room"].toString()=="small"){
            adoptedGood=true;break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(adoptedGood
          &&AionDroneProcessorTestAccess::droneBank(*good).canRenderReverb(0,expectedSmall)
          &&AionDroneProcessorTestAccess::droneBank(*good).reverbReplacementState(0)==0,
          "Fresh-session B Reverb restore adopts saved convolution shape");
    // Failed staging keeps the chain order, surfaces refusal and never claims
    // an enabled effect this audio generation cannot render.
    auto bad=makeProcessor("restore-failed");
    pump(*bad);
    AionDroneProcessorTestAccess::droneBank(*bad).injectNextReverbReplacementFailureForTest();
    bad->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    pump(*bad);
    const auto failed=snapshot(*bad);
    check(failed["drones"][0]["signalChain"].toString()=="B"
          &&!static_cast<bool>(failed["drones"][0]["chain"]["reverb"]["enabled"])
          &&static_cast<bool>(failed["drones"][0]["reverbRestoreRefused"])
          &&!static_cast<bool>(failed["drones"][0]["reverbPending"])
          &&AionDroneProcessorTestAccess::droneBank(*bad).reverbReplacementState(0)==0,
          "Failed restored B Reverb stays honestly disabled with refusal status");
    // A later valid live edit retires the refusal and adopts prepared storage.
    reply=command(*bad,R"({"operation":"drone","action":"chainSet","id":0,"effect":"reverb","enabled":true,"preset":"small"})");
    check(static_cast<bool>(reply["ok"])&&static_cast<bool>(reply["queued"]),
          "Recovered B Reverb edit restages convolution storage");
    pump(*bad);
    const auto recovered=snapshot(*bad);
    check(static_cast<bool>(recovered["drones"][0]["chain"]["reverb"]["enabled"])
          &&!static_cast<bool>(recovered["drones"][0]["reverbRestoreRefused"])
          &&!static_cast<bool>(recovered["drones"][0]["reverbPending"])
          &&AionDroneProcessorTestAccess::droneBank(*bad).canRenderReverb(0,expectedSmall),
          "Recovered B Reverb edit adopts storage and clears refusal");
    // Two restored drones needing replacement B storage promote through the
    // bounded single-flight deferred queue and both finish enabled on their
    // prepared convolution graphs.
    {
        auto settle=[&](AionProcessor& q,unsigned count)->juce::var{
            for(unsigned n=0;n<2000;++n){
                pump(q);
                auto state=snapshot(q);
                bool ready=true;
                for(unsigned d=0;d<count;++d)
                    ready=ready&&static_cast<bool>(state["drones"][d]["chain"]["reverb"]["enabled"])
                        &&!static_cast<bool>(state["drones"][d]["reverbPending"])
                        &&!static_cast<bool>(state["drones"][d]["reverbRestoreRefused"]);
                if(ready)return state;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(false,"Multi-drone B Reverb replacement settle timeout");
            return {};
        };
        auto author=makeProcessor("multi-author");
        pump(*author);
        auto multiReply=command(*author,R"({"operation":"drone","action":"chainSet","id":0,"order":"B","effect":"reverb","enabled":true,"preset":"small"})");
        check(static_cast<bool>(multiReply["ok"]),"Multi-drone author accepts drone 0 B");
        (void)settle(*author,1);
        multiReply=command(*author,R"({"operation":"drone","action":"chainSet","id":1,"order":"B","effect":"reverb","enabled":true,"preset":"small"})");
        check(static_cast<bool>(multiReply["ok"]),"Multi-drone author accepts drone 1 B");
        (void)settle(*author,2);
        juce::MemoryBlock multiSaved;
        author->getStateInformation(multiSaved);
        auto restoredProcessor=makeProcessor("multi-restore");
        pump(*restoredProcessor);
        restoredProcessor->setStateInformation(multiSaved.getData(),static_cast<int>(multiSaved.getSize()));
        pump(*restoredProcessor);
        const auto bothRestored=settle(*restoredProcessor,2);
        check(static_cast<bool>(bothRestored["drones"][0]["chain"]["reverb"]["enabled"])
              &&static_cast<bool>(bothRestored["drones"][1]["chain"]["reverb"]["enabled"])
              &&AionDroneProcessorTestAccess::droneBank(*restoredProcessor).canRenderReverb(0,expectedSmall)
              &&AionDroneProcessorTestAccess::droneBank(*restoredProcessor).canRenderReverb(1,expectedSmall)
              &&AionDroneProcessorTestAccess::droneBank(*restoredProcessor).reverbReplacementState(0)==0
              &&AionDroneProcessorTestAccess::droneBank(*restoredProcessor).reverbReplacementState(1)==0,
              "Two restored B Reverbs finish enabled through the deferred replacement queue");
    }
    recoveryDirectory.deleteRecursively();
}
struct DroneExportPickerState {
    struct Choice {juce::String filename;std::function<void(juce::File)> complete;};
    std::vector<Choice> choices;
};
static std::vector<std::uint8_t> readDroneExportFile(const juce::File& file){
    juce::FileInputStream stream(file);
    check(stream.openedOk(),"drone export file opens");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(stream.getTotalLength()));
    check(stream.read(bytes.data(),static_cast<int>(bytes.size()))==static_cast<int>(bytes.size()),
          "drone export file reads fully");
    return bytes;
}
static void renderDroneExportOracle(const aion::DroneRenderSettings& source,unsigned track,
        double rate,double bpm,std::uint64_t frames,
        std::vector<std::uint8_t>& dry,std::vector<std::uint8_t>& wet){
    auto bank=std::make_unique<aion::DroneBank>();
    aion::DroneBank::Settings isolated{};
    auto settings=source;settings.playing=true;settings.stopEpoch=0;settings.editEpoch=0;
    isolated[track]=settings;
    auto& pending=bank->messageSettings();pending=isolated;bank->publishMessageSettings();
    bank->prepare(rate);
    check(!(settings.fx.chain.contains('D')&&settings.fx.delay.enabled&&!bank->delayStorageReady(track)),
          "drone export oracle delay storage");
    bank->setClock(bpm,0,false,0);bank->beginBlock();
    std::vector<float> dryLeft(frames),dryRight(frames),wetLeft(frames),wetRight(frames);
    for(std::uint64_t frame=0;frame<frames;++frame){
        aion::DroneBank::Sample drySample{};
        const auto wetSample=bank->renderWithDry(frame,track,drySample);
        const auto i=static_cast<std::size_t>(frame);
        dryLeft[i]=drySample.left;dryRight[i]=drySample.right;
        wetLeft[i]=wetSample.left;wetRight[i]=wetSample.right;
    }
    dry=aion::encodeWav(dryLeft,dryRight,rate,2,aion::WavEncoding::pcm16);
    wet=aion::encodeWav(wetLeft,wetRight,rate,2,aion::WavEncoding::pcm16);
}
// Native drone dry/wet WAV export through the shared production queue/chooser/
// worker path. Independent DroneBank rendering supplies the exact byte oracle;
// every callback below is the real production processor at 64/128 blocks.
static void droneExportTests(int block){
    using namespace aion;
    const auto tempDir=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-drone-export-"+juce::Uuid().toString());
    check(tempDir.createDirectory().wasOk(),"drone export temp directory");
    auto picker=std::make_shared<DroneExportPickerState>();
    auto p=std::make_unique<AionProcessor>([picker](const juce::String& filename,
            std::function<void(juce::File)> complete){
        picker->choices.push_back({filename,std::move(complete)});
    },AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},tempDir.getChildFile("recovery"));
    p->setPlayConfigDetails(2,2,8000,block);
    p->prepareToPlay(8000,block);
    juce::AudioBuffer<float> audio(2,block);
    juce::MidiBuffer midi;
    auto pump=[&]{audio.clear();p->processBlock(audio,midi);midi.clear();};
    auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    pump();
    auto s=snap();
    auto command=[&](const char* json){
        auto r=juce::JSON::parse(json);
        r.getDynamicObject()->setProperty("generation",s["generation"]);
        r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({r});
    };
    auto setEqGain=[&](double gain){
        juce::Array<juce::var> values;
        for(const float value:eqDefaults())values.add(value);
        values.set(2,juce::var(gain));
        auto* edit=new juce::DynamicObject();
        edit->setProperty("operation","drone");edit->setProperty("action","chainSet");edit->setProperty("id",0);
        edit->setProperty("order","Q");edit->setProperty("effect","equalizer");
        edit->setProperty("enabled",true);edit->setProperty("values",juce::var(values));
        edit->setProperty("generation",s["generation"]);
        edit->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({juce::var(edit)});
    };
    auto exportRequest=[&](int id,const juce::String& filename,
                           const std::function<void(juce::DynamicObject&)>& mutate={}){
        auto* object=new juce::DynamicObject();
        object->setProperty("operation","drone");object->setProperty("action","export");
        object->setProperty("id",id);object->setProperty("filename",filename);
        object->setProperty("generation",s["generation"]);
        object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        if(mutate)mutate(*object);
        return juce::var(object);
    };
    auto waitChoice=[&](const char* why)->DroneExportPickerState::Choice{
        for(unsigned n=0;n<8000;++n){
            (void)snap();
            if(!picker->choices.empty()){
                auto choice=std::move(picker->choices.front());
                picker->choices.erase(picker->choices.begin());
                return choice;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(false,why);return {};
    };
    auto waitExportDone=[&](const char* why){
        for(unsigned n=0;n<8000;++n){
            auto current=snap();
            if(!static_cast<bool>(current["exportBusy"]))return current;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(false,why);return juce::var{};
    };
    // Distinct notes, sequence rate/count, gates, velocities, synth settings and
    // an EQ chain. The independent oracle renders the same native path isolated.
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"stepsCount","value":4})")["ok"]),"drone export stepsCount");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"rate","value":16})")["ok"]),"drone export rate");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"volume","value":0.4})")["ok"]),"drone export volume");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"pan","value":0.25})")["ok"]),"drone export pan");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"cutoff","value":900})")["ok"]),"drone export cutoff");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"attack","value":0.01})")["ok"]),"drone export attack");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"release","value":0.05})")["ok"]),"drone export release");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"pitch","value":0.75})")["ok"]),"drone export step0");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":1,"field":"pitch","value":0.25})")["ok"]),"drone export step1 pitch");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":1,"field":"velocity","value":0.8})")["ok"]),"drone export step1 velocity");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":2,"field":"gate","value":0})")["ok"]),"drone export step2 gate");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":3,"field":"pitch","value":0.6})")["ok"]),"drone export step3 pitch");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":3,"field":"velocity","value":0.5})")["ok"]),"drone export step3 velocity");
    check(static_cast<bool>(setEqGain(18.0)["ok"]),"drone export EQ chain accepted");
    DroneRenderSettings expected;
    expected.stepsCount=4;expected.rate=16.0f;expected.volume=0.4f;expected.pan=0.25f;
    expected.cutoff=900.0f;expected.attack=0.01f;expected.release=0.05f;
    expected.steps[0]=0.75f;expected.steps[1]=0.25f;expected.vels[1]=0.8f;
    expected.gates[2]=0.0f;expected.steps[3]=0.6f;expected.vels[3]=0.5f;
    expected.fx.chain=normalizedSignalChain("Q");expected.fx.equalizer.enabled=true;
    expected.fx.equalizer.values=eqDefaults();expected.fx.equalizer.values[2]=18.0f;
    s=snap();
    const double gridSeconds=static_cast<double>(s["gridLength"]);
    const double bpm=static_cast<double>(s["syncBpm"]);
    check(std::abs(gridSeconds-4.0)<1e-9&&std::abs(bpm-120.0)<1e-9,"drone export default session timing");
    const auto frames=static_cast<std::uint64_t>(std::llround((gridSeconds+3.0)*8000.0));
    std::vector<std::uint8_t> expectedDry,expectedWet;
    renderDroneExportOracle(expected,0,8000.0,bpm,frames,expectedDry,expectedWet);
    double dryEnergy=0,wetEnergy=0,dryWetDiff=0;
    for(std::size_t i=44;i<expectedDry.size();++i)dryEnergy+=expectedDry[i];
    for(std::size_t i=44;i<expectedWet.size();++i)wetEnergy+=expectedWet[i];
    for(std::size_t i=0;i<std::min(expectedDry.size(),expectedWet.size());++i)
        dryWetDiff+=std::abs(static_cast<double>(expectedDry[i])-expectedWet[i]);
    check(expectedDry.size()==44+frames*4&&expectedWet.size()==44+frames*4,"drone oracle WAV extent");
    check(dryEnergy>0&&wetEnergy>0&&dryWetDiff>0,"drone dry/wet oracle is audible and FX-dependent");
    const auto unchangedDrone=snap()["drones"];
    check(static_cast<bool>(p->request({exportRequest(0,"Night_Export.wav")})["ok"]),"drone export admitted");
    auto preparing=snap();
    check(static_cast<bool>(preparing["exportBusy"])&&preparing["exportStatus"].toString()=="Preparing WAV"
          &&preparing["exportFilename"].toString()=="Night_Export.wav","drone export preparing state");
    const auto beforeCallbackOps=operations;
    watching=true;pump();watching=false;
    check(operations==beforeCallbackOps,"drone export zero callback allocation/free");
    auto choice=waitChoice("drone export first chooser timeout");
    check(choice.filename=="Night_Export.wav","drone export chooser gets suggested filename");
    const auto choosing=snap();
    check(choosing["exportStatus"].toString()=="Choose a WAV destination","drone export chooser status");
    const auto firstWet=tempDir.getChildFile("Night_Export.wav");
    const auto firstDry=tempDir.getChildFile("Night_Export.dry.wav");
    choice.complete(firstWet);
    const auto exported=waitExportDone("drone export completion timeout");
    check(exported["exportStatus"].toString()=="WAV saved","drone export saved status");
    check(juce::File(exported["exportWetPath"].toString())==firstWet
          &&juce::File(exported["exportDryPath"].toString())==firstDry,"drone export publishes both paths");
    const auto dryBytes=readDroneExportFile(firstDry);
    const auto wetBytes=readDroneExportFile(firstWet);
    check(dryBytes==expectedDry,"drone dry WAV exact native PCM bytes");
    check(wetBytes==expectedWet,"drone wet WAV exact native PCM bytes");
    check(std::memcmp(dryBytes.data(),"RIFF",4)==0&&std::memcmp(dryBytes.data()+8,"WAVE",4)==0
          &&dryBytes[20]==1&&dryBytes[22]==2&&dryBytes[34]==16,"drone dry WAV stereo PCM16 header");
    check(std::memcmp(wetBytes.data(),"RIFF",4)==0&&std::memcmp(wetBytes.data()+8,"WAVE",4)==0
          &&wetBytes[20]==1&&wetBytes[22]==2&&wetBytes[34]==16,"drone wet WAV stereo PCM16 header");
    const auto afterExport=snap();
    check(juce::JSON::toString(unchangedDrone,false)==juce::JSON::toString(afterExport["drones"],false),
          "drone export leaves notes, sequence, chain and transport state unchanged");
    // Another active drone with different notes/FX must not leak into this
    // drone's export; the isolated oracle bytes remain exact.
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":1,"key":"stepsCount","value":4})")["ok"]),"drone1 export isolation setup");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"generate","id":1,"rhythm":"Fill","seed":9})")["ok"]),"drone1 notes setup");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"chainSet","id":1,"order":"G","effect":"griz","enabled":true})")["ok"]),"drone1 chain setup");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"play","id":1})")["ok"]),"drone1 transport setup");
    check(static_cast<bool>(p->request({exportRequest(0,"Isolation_Export.wav")})["ok"]),"isolation export admitted");
    auto isolateChoice=waitChoice("isolation export chooser timeout");
    isolateChoice.complete(tempDir.getChildFile("Isolation_Export.wav"));
    check(waitExportDone("isolation export timeout")["exportStatus"].toString()=="WAV saved","isolation export saved");
    check(readDroneExportFile(tempDir.getChildFile("Isolation_Export.dry.wav"))==expectedDry
          &&readDroneExportFile(tempDir.getChildFile("Isolation_Export.wav"))==expectedWet,
          "selected drone dry/wet bytes isolated from another active drone and FX");
    // Natural model shares the exact dry/wet export path and independent oracle.
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"model","value":"natural"})")["ok"]),
          "natural export model");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"stepsCount","value":4})")["ok"]),
          "natural export stepsCount");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"rate","value":16})")["ok"]),
          "natural export rate");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"volume","value":0.8})")["ok"]),
          "natural export volume");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"pan","value":-0.2})")["ok"]),
          "natural export pan");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"strike","value":0.7})")["ok"]),
          "natural export strike");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"pitchAmount","value":15})")["ok"]),
          "natural export pitchAmount");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"pitchDecay","value":0.03})")["ok"]),
          "natural export pitchDecay");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"ampDecay","value":0.35})")["ok"]),
          "natural export ampDecay");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"tone","value":0.6})")["ok"]),
          "natural export tone");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"brightness","value":0.65})")["ok"]),
          "natural export brightness");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"variation","value":0.3})")["ok"]),
          "natural export variation");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"modal","value":0.6})")["ok"]),
          "natural export modal");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"noiseMix","value":0.5})")["ok"]),
          "natural export noiseMix");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"noiseType","value":1})")["ok"]),
          "natural export noiseType");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":2,"key":"drive","value":12})")["ok"]),
          "natural export drive");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":2,"index":0,"field":"pitch","value":0.6})")["ok"]),
          "natural export step0");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":2,"index":1,"field":"velocity","value":0.7})")["ok"]),
          "natural export step1 velocity");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":2,"index":2,"field":"gate","value":0})")["ok"]),
          "natural export step2 gate");
    {
        juce::Array<juce::var> values;
        for(const float value:eqDefaults())values.add(value);
        values.set(2,juce::var(15.0));
        auto* edit=new juce::DynamicObject();
        edit->setProperty("operation","drone");edit->setProperty("action","chainSet");edit->setProperty("id",2);
        edit->setProperty("order","Q");edit->setProperty("effect","equalizer");
        edit->setProperty("enabled",true);edit->setProperty("values",juce::var(values));
        edit->setProperty("generation",s["generation"]);
        edit->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        check(static_cast<bool>(p->request({juce::var(edit)})["ok"]),"natural export EQ chain accepted");
    }
    DroneRenderSettings naturalExpected;
    naturalExpected.model=5;naturalExpected.stepsCount=4;naturalExpected.rate=16.0f;
    naturalExpected.volume=0.8f;naturalExpected.pan=-0.2f;naturalExpected.strike=0.7f;
    naturalExpected.pitchAmount=15.0f;naturalExpected.pitchDecay=0.03f;naturalExpected.ampDecay=0.35f;
    naturalExpected.tone=0.6f;naturalExpected.brightness=0.65f;naturalExpected.variation=0.3f;
    naturalExpected.modal=0.6f;naturalExpected.noiseMix=0.5f;naturalExpected.noiseType=1;
    naturalExpected.drive=12.0f;naturalExpected.steps[0]=0.6f;naturalExpected.vels[1]=0.7f;
    naturalExpected.gates[2]=0.0f;
    naturalExpected.fx.chain=normalizedSignalChain("Q");naturalExpected.fx.equalizer.enabled=true;
    naturalExpected.fx.equalizer.values=eqDefaults();naturalExpected.fx.equalizer.values[2]=15.0f;
    std::vector<std::uint8_t> naturalDry,naturalWet;
    renderDroneExportOracle(naturalExpected,2,8000.0,bpm,frames,naturalDry,naturalWet);
    check(static_cast<bool>(p->request({exportRequest(2,"Natural_Export.wav")})["ok"]),
          "natural dry/wet export admitted");
    auto naturalChoice=waitChoice("natural export chooser timeout");
    naturalChoice.complete(tempDir.getChildFile("Natural_Export.wav"));
    check(waitExportDone("natural export timeout")["exportStatus"].toString()=="WAV saved",
          "natural export saved");
    const auto naturalDryBytes=readDroneExportFile(tempDir.getChildFile("Natural_Export.dry.wav"));
    const auto naturalWetBytes=readDroneExportFile(tempDir.getChildFile("Natural_Export.wav"));
    check(naturalDryBytes==naturalDry&&naturalWetBytes==naturalWet&&naturalWet!=naturalDry,
          "natural dry/wet WAV bytes match the independent native oracle");
    // Changing only the selected drone's chain leaves dry identical and changes
    // wet to the new native chain result.
    check(static_cast<bool>(setEqGain(-12.0)["ok"]),"drone export alternate EQ chain accepted");
    DroneRenderSettings alternate=expected;alternate.fx.equalizer.values[2]=-12.0f;
    std::vector<std::uint8_t> alternateDry,alternateWet;
    renderDroneExportOracle(alternate,0,8000.0,bpm,frames,alternateDry,alternateWet);
    check(alternateDry==dryBytes&&alternateWet!=wetBytes,"alternate chain oracle separates dry/wet");
    check(static_cast<bool>(p->request({exportRequest(0,"Alternate_Export.wav")})["ok"]),"alternate chain export admitted");
    auto alternateChoice=waitChoice("alternate chain chooser timeout");
    alternateChoice.complete(tempDir.getChildFile("Alternate_Export.wav"));
    check(waitExportDone("alternate chain export timeout")["exportStatus"].toString()=="WAV saved","alternate chain export saved");
    const auto alternateDryFile=readDroneExportFile(tempDir.getChildFile("Alternate_Export.dry.wav"));
    const auto alternateWetFile=readDroneExportFile(tempDir.getChildFile("Alternate_Export.wav"));
    check(alternateDryFile==dryBytes&&alternateDryFile==alternateDry,"chain edit preserves exact dry WAV bytes");
    check(alternateWetFile==alternateWet&&alternateWetFile!=wetBytes,"chain edit updates wet WAV bytes from native FX");
    // Native B Reverb on the export path: pre-FX DRY bytes stay identical while
    // the aligned post-FX WET matches the independent convolved oracle.
    auto reverbReply=command(R"({"operation":"drone","action":"chainSet","id":0,"order":"QB","effect":"reverb","enabled":true,"preset":"hall"})");
    check(static_cast<bool>(reverbReply["ok"]),"drone export reverb chain accepted");
    for(unsigned n=0;n<2000;++n){
        pump();
        const auto current=snap();
        const auto& drone=current["drones"][0];
        if(static_cast<bool>(drone["chain"]["reverb"]["enabled"])
            &&!static_cast<bool>(drone["reverbPending"]))break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    pump();
    s=snap();
    check(s["drones"][0]["signalChain"].toString()=="QB"
          &&static_cast<bool>(s["drones"][0]["chain"]["reverb"]["enabled"])
          &&static_cast<int>(s["drones"][0]["chain"]["reverb"]["preset"])==5
          &&!static_cast<bool>(s["drones"][0]["reverbPending"]),
          "drone export B reverb storage adopts and publishes before export");
    DroneRenderSettings reverbExpected=alternate;
    reverbExpected.fx.chain=normalizedSignalChain("QB");
    reverbExpected.fx.reverb.enabled=true;
    check(applyReverbPreset(reverbExpected.fx.reverb,5),"drone export B reverb oracle preset");
    std::vector<std::uint8_t> reverbDry,reverbWet;
    renderDroneExportOracle(reverbExpected,0,8000.0,bpm,frames,reverbDry,reverbWet);
    check(reverbDry==dryBytes&&reverbWet!=alternateWet&&reverbWet!=reverbDry,
          "drone B reverb export oracle keeps DRY and separates aligned WET");
    check(static_cast<bool>(p->request({exportRequest(0,"Reverb_Export.wav")})["ok"]),"reverb chain export admitted");
    auto reverbChoice=waitChoice("reverb chain chooser timeout");
    reverbChoice.complete(tempDir.getChildFile("Reverb_Export.wav"));
    check(waitExportDone("reverb chain export timeout")["exportStatus"].toString()=="WAV saved","reverb chain export saved");
    const auto reverbDryFile=readDroneExportFile(tempDir.getChildFile("Reverb_Export.dry.wav"));
    const auto reverbWetFile=readDroneExportFile(tempDir.getChildFile("Reverb_Export.wav"));
    check(reverbDryFile==dryBytes&&reverbDryFile==reverbDry,
          "B Reverb chain edit preserves exact pre-FX dry WAV bytes");
    check(reverbWetFile==reverbWet&&reverbWetFile!=alternateWet,
          "B Reverb chain edit updates wet WAV bytes from the native convolution kernel");
    check(static_cast<bool>(setEqGain(-12.0)["ok"]),"drone export restores alternate EQ after B Reverb");
    const auto reverbDisable=command(R"({"operation":"drone","action":"chainSet","id":0,"effect":"reverb","enabled":false})");
    check(static_cast<bool>(reverbDisable["ok"]),"drone export retires B Reverb after oracle checks");
    s=snap();
    // Request fence and filename validation reject atomically before a worker or
    // chooser can start.
    auto rejectedExport=[&](const char* why,const std::function<void(juce::DynamicObject&)>& mutate){
        const auto beforeChoices=picker->choices.size();
        const auto reply=p->request({exportRequest(0,"Valid_Name.wav",mutate)});
        check(!static_cast<bool>(reply["ok"]),why);
        const auto rejected=snap();
        check(!static_cast<bool>(rejected["exportBusy"])&&picker->choices.size()==beforeChoices,why);
    };
    rejectedExport("stale drone export generation rejected",[&](juce::DynamicObject& o){
        o.setProperty("generation",static_cast<int>(s["generation"])+1);
    });
    rejectedExport("missing drone export generation rejected",[&](juce::DynamicObject& o){o.removeProperty("generation");});
    rejectedExport("expired drone export request rejected",[&](juce::DynamicObject& o){
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()-1));
    });
    rejectedExport("overlong drone export expiry rejected",[&](juce::DynamicObject& o){
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+6001));
    });
    rejectedExport("missing drone export expiry rejected",[&](juce::DynamicObject& o){o.removeProperty("expiresAt");});
    rejectedExport("path traversal drone export filename rejected",[&](juce::DynamicObject& o){o.setProperty("filename","../Bad.wav");});
    rejectedExport("space drone export filename rejected",[&](juce::DynamicObject& o){o.setProperty("filename","Bad Name.wav");});
    rejectedExport("extension-only drone export filename rejected",[&](juce::DynamicObject& o){o.setProperty("filename",".wav");});
    rejectedExport("non-string drone export filename rejected",[&](juce::DynamicObject& o){o.setProperty("filename",17);});
    rejectedExport("unknown drone export id rejected",[&](juce::DynamicObject& o){o.setProperty("id",99);});
    rejectedExport("malformed drone export id rejected",[&](juce::DynamicObject& o){o.setProperty("id","0");});
    // Cancel while the worker is preparing a long render: no chooser, no file,
    // and another request is rejected with exportBusy while it is pending.
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncBars","value":16})")["ok"]),"long export bars");
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncBpm","value":30})")["ok"]),"long export bpm");
    pump();s=snap();
    check(static_cast<bool>(p->request({exportRequest(0,"Cancel_Prepare.wav")})["ok"]),"long prepare export admitted");
    const auto duplicate=p->request({exportRequest(0,"Duplicate.wav")});
    check(!static_cast<bool>(duplicate["ok"])&&static_cast<bool>(duplicate["exportBusy"]),
          "second drone export rejected while preparing");
    const auto cancelledPrepare=p->request({juce::JSON::parse(R"({"operation":"cancelExport"})")});
    check(static_cast<bool>(cancelledPrepare["ok"]),"cancel preparing drone export accepted");
    const auto afterPrepareCancel=snap();
    check(!static_cast<bool>(afterPrepareCancel["exportBusy"])
          &&afterPrepareCancel["exportStatus"].toString()=="WAV export cancelled",
          "cancel preparing drone export clears busy/status");
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    (void)snap();
    check(picker->choices.empty()&&!tempDir.getChildFile("Cancel_Prepare.wav").exists()
          &&!tempDir.getChildFile("Cancel_Prepare.dry.wav").exists(),
          "cancelled preparing export opens no chooser and writes no file");
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncBars","value":2})")["ok"]),"restore export bars");
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncBpm","value":120})")["ok"]),"restore export bpm");
    pump();s=snap();
    // Cancel an open chooser; a late old completion cannot write or disturb the
    // replacement chooser, which still saves the pinned snapshot.
    check(static_cast<bool>(p->request({exportRequest(0,"Old_Picker.wav")})["ok"]),"old chooser export admitted");
    auto oldChoice=waitChoice("old chooser timeout");
    check(static_cast<bool>(p->request({juce::JSON::parse(R"({"operation":"cancelExport"})")})["ok"]),"cancel chooser accepted");
    auto afterChooserCancel=snap();
    check(!static_cast<bool>(afterChooserCancel["exportBusy"])
          &&afterChooserCancel["exportStatus"].toString()=="WAV export cancelled","cancel chooser clears busy/status");
    const auto obsoleteTarget=tempDir.getChildFile("Obsolete.wav");
    oldChoice.complete(obsoleteTarget);
    check(!obsoleteTarget.exists(),"cancelled chooser callback cannot write");
    check(static_cast<bool>(p->request({exportRequest(0,"New_Picker.wav")})["ok"]),"replacement chooser admitted");
    auto newChoice=waitChoice("replacement chooser timeout");
    oldChoice.complete(obsoleteTarget);
    (void)snap();
    check(!obsoleteTarget.exists(),"late old chooser callback cannot write during replacement");
    const auto replacementPending=snap();
    check(static_cast<bool>(replacementPending["exportBusy"])
          &&replacementPending["exportFilename"].toString()=="New_Picker.wav"
          &&replacementPending["exportStatus"].toString()=="Choose a WAV destination",
          "late old callback leaves replacement chooser active");
    newChoice.complete(tempDir.getChildFile("New_Picker.wav"));
    check(waitExportDone("replacement chooser timeout")["exportStatus"].toString()=="WAV saved","replacement chooser saved");
    check(readDroneExportFile(tempDir.getChildFile("New_Picker.wav"))==alternateWet
          &&readDroneExportFile(tempDir.getChildFile("New_Picker.dry.wav"))==alternateDry,
          "replacement chooser saves exact pinned dry/wet bytes");
    // Empty picker result cancels; missing directory errors; both leave no wet file.
    check(static_cast<bool>(p->request({exportRequest(0,"Empty_Picker.wav")})["ok"]),"empty picker export admitted");
    auto emptyChoice=waitChoice("empty picker timeout");
    emptyChoice.complete(juce::File{});
    const auto emptyDone=waitExportDone("empty picker completion timeout");
    check(!static_cast<bool>(emptyDone["exportBusy"])&&emptyDone["exportStatus"].toString()=="WAV export cancelled"
          &&!tempDir.getChildFile("Empty_Picker.wav").exists(),"empty chooser cancels without files");
    check(static_cast<bool>(p->request({exportRequest(0,"Missing_Folder.wav")})["ok"]),"missing folder export admitted");
    auto missingChoice=waitChoice("missing folder chooser timeout");
    missingChoice.complete(tempDir.getChildFile("missing-subdir").getChildFile("Target.wav"));
    const auto missingDone=waitExportDone("missing folder completion timeout");
    check(!static_cast<bool>(missingDone["exportBusy"])&&missingDone["exportStatus"].toString().contains("failed")
          &&!tempDir.getChildFile("missing-subdir").exists(),"invalid destination fails without creating files");
    // Overwrite both existing pair targets atomically with fresh bytes.
    const auto overwriteWet=tempDir.getChildFile("Overwrite.wav");
    const auto overwriteDry=tempDir.getChildFile("Overwrite.dry.wav");
    overwriteWet.replaceWithText("old-wet");overwriteDry.replaceWithText("old-dry");
    check(static_cast<bool>(p->request({exportRequest(0,"Overwrite.wav")})["ok"]),"overwrite export admitted");
    auto overwriteChoice=waitChoice("overwrite chooser timeout");
    overwriteChoice.complete(overwriteWet);
    const auto overwriteDone=waitExportDone("overwrite completion timeout");
    check(overwriteDone["exportStatus"].toString()=="WAV saved","overwrite export saved");
    check(readDroneExportFile(overwriteWet)==alternateWet&&readDroneExportFile(overwriteDry)==alternateDry,
          "overwrite replaces both pair files with exact new WAV bytes");
    // Read-only pre-existing pair destinations are fully replaced with exact
    // bytes and leave no temporary or backup files.
    const auto readOnlyDir=tempDir.getChildFile("readonly");
    check(readOnlyDir.createDirectory().wasOk(),"readonly export fixture directory");
    const auto readOnlyWet=readOnlyDir.getChildFile("ReadOnly.wav");
    const auto readOnlyDry=readOnlyDir.getChildFile("ReadOnly.dry.wav");
    check(readOnlyWet.replaceWithText("old-wet")&&readOnlyDry.replaceWithText("old-dry"),
          "readonly export markers");
    check(readOnlyWet.setReadOnly(true)&&readOnlyDry.setReadOnly(true),
          "readonly export read-only attributes");
    check(static_cast<bool>(p->request({exportRequest(0,"ReadOnly.wav")})["ok"]),
          "readonly overwrite export admitted");
    auto readOnlyChoice=waitChoice("readonly overwrite chooser timeout");
    readOnlyChoice.complete(readOnlyWet);
    const auto readOnlyDone=waitExportDone("readonly overwrite completion timeout");
    check(readOnlyDone["exportStatus"].toString()=="WAV saved",
          "readonly overwrite export saved");
    check(readDroneExportFile(readOnlyWet)==alternateWet
          &&readDroneExportFile(readOnlyDry)==alternateDry,
          "readonly overwrite replaces both pair files with exact bytes");
    check(readOnlyDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty()
          &&readOnlyDir.findChildFiles(juce::File::findFiles,false,"*aion-backup*").isEmpty()
          &&readOnlyDir.getNumberOfChildFiles(juce::File::findFiles)==2,
          "readonly overwrite leaves only the exact pair");
    // A post-publication backup deletion failure keeps the exact published pair
    // and reports an explicit cleanup recovery status naming the leftover.
    const auto cleanupDir=tempDir.getChildFile("backup-cleanup");
    check(cleanupDir.createDirectory().wasOk(),"backup cleanup export fixture directory");
    const auto cleanupWet=cleanupDir.getChildFile("Cleanup.wav");
    const auto cleanupDry=cleanupDir.getChildFile("Cleanup.dry.wav");
    check(cleanupWet.replaceWithText("old-wet")&&cleanupDry.replaceWithText("old-dry"),
          "backup cleanup export markers");
    p->injectDroneExportFailureForTest(1);
    check(static_cast<bool>(p->request({exportRequest(0,"Cleanup.wav")})["ok"]),
          "backup cleanup export admitted");
    auto cleanupChoice=waitChoice("backup cleanup chooser timeout");
    cleanupChoice.complete(cleanupWet);
    const auto cleanupDone=waitExportDone("backup cleanup completion timeout");
    const auto cleanupStatus=cleanupDone["exportStatus"].toString();
    const auto cleanupLeftovers=cleanupDir.findChildFiles(
        juce::File::findFiles,false,"*aion-backup*");
    check(cleanupStatus.containsIgnoreCase("cleanup recovery")
          &&cleanupStatus.containsIgnoreCase("backup")
          &&cleanupStatus!="WAV saved",
          "backup cleanup failure reports explicit recovery status");
    check(readDroneExportFile(cleanupWet)==alternateWet
          &&readDroneExportFile(cleanupDry)==alternateDry,
          "backup cleanup failure keeps exact published pair");
    check(cleanupLeftovers.size()==1
          &&cleanupStatus.contains(cleanupLeftovers[0].getFileName())
          &&cleanupDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty(),
          "backup cleanup failure names the surviving backup and leaves no temporaries");
    if(cleanupLeftovers.size()==1){
        check(cleanupLeftovers[0].loadFileAsString()=="old-wet",
              "backup cleanup failure leaves the staged prior wet file");
        check(cleanupLeftovers[0].deleteFile()
              &&cleanupDir.getNumberOfChildFiles(juce::File::findFiles)==2,
              "backup cleanup failure fixture cleanup");
    }
    // A broken dry target must fail without overwriting the existing wet file.
    const auto keepWet=tempDir.getChildFile("Keep_Old.wav");
    const auto keepDry=tempDir.getChildFile("Keep_Old.dry.wav");
    keepWet.replaceWithText("keep-old-wet");check(keepDry.createDirectory().wasOk(),"dry directory fixture");
    check(static_cast<bool>(p->request({exportRequest(0,"Keep_Old.wav")})["ok"]),"failing pair export admitted");
    auto keepChoice=waitChoice("failing pair chooser timeout");
    keepChoice.complete(keepWet);
    const auto keepDone=waitExportDone("failing pair completion timeout");
    check(!static_cast<bool>(keepDone["exportBusy"])&&keepDone["exportStatus"].toString().contains("failed")
          &&readDroneExportFile(keepWet)==std::vector<std::uint8_t>{'k','e','e','p','-','o','l','d','-','w','e','t'},
          "failed dry publication preserves previous wet file");
    // Existing dry without an existing wet is not silently overwritten.
    const auto dryOnlyWet=tempDir.getChildFile("Dry_Only.wav");
    const auto dryOnlyDry=tempDir.getChildFile("Dry_Only.dry.wav");
    dryOnlyDry.replaceWithText("keep-old-dry");
    check(static_cast<bool>(p->request({exportRequest(0,"Dry_Only.wav")})["ok"]),"dry-only export admitted");
    auto dryOnlyChoice=waitChoice("dry-only chooser timeout");
    dryOnlyChoice.complete(dryOnlyWet);
    const auto dryOnlyDone=waitExportDone("dry-only completion timeout");
    check(dryOnlyDone["exportStatus"].toString().contains("dry destination exists")
          &&!dryOnlyWet.exists()
          &&readDroneExportFile(dryOnlyDry)==std::vector<std::uint8_t>{'k','e','e','p','-','o','l','d','-','d','r','y'},
          "existing dry sibling without wet refuses without writing");
    s=snap();
    // An audio-generation change while rendering cancels before any chooser.
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncBars","value":16})")["ok"]),"stale prepare bars");
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncBpm","value":30})")["ok"]),"stale prepare bpm");
    pump();s=snap();
    check(static_cast<bool>(p->request({exportRequest(0,"Stale_Prepare.wav")})["ok"]),"stale prepare export admitted");
    p->prepareToPlay(8000,block);pump();
    auto stalePrepare=snap();
    check(!static_cast<bool>(stalePrepare["exportBusy"])
          &&stalePrepare["exportStatus"].toString()=="WAV export cancelled",
          "generation change during render cancels export");
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    (void)snap();
    check(picker->choices.empty()&&!tempDir.getChildFile("Stale_Prepare.wav").exists()
          &&!tempDir.getChildFile("Stale_Prepare.dry.wav").exists(),
          "stale render never opens chooser or writes files");
    // A reopen/reprepare while the chooser is open retires the old callback.
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncBars","value":2})")["ok"]),"stale chooser bars");
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncBpm","value":120})")["ok"]),"stale chooser bpm");
    pump();s=snap();
    check(static_cast<bool>(p->request({exportRequest(0,"Stale_Chooser.wav")})["ok"]),"stale chooser export admitted");
    auto staleChoice=waitChoice("stale chooser timeout");
    p->prepareToPlay(8000,block);pump();
    const auto afterStaleChooser=snap();
    check(!static_cast<bool>(afterStaleChooser["exportBusy"])
          &&afterStaleChooser["exportStatus"].toString()=="WAV export cancelled",
          "generation change cancels an open drone export chooser");
    staleChoice.complete(tempDir.getChildFile("Stale_Ghost.wav"));
    check(!tempDir.getChildFile("Stale_Ghost.wav").exists()&&!tempDir.getChildFile("Stale_Ghost.dry.wav").exists(),
          "stale chooser completion cannot write after generation change");
    // Fresh generation recovers the shared export path.
    pump();s=snap();
    check(static_cast<bool>(p->request({exportRequest(0,"Recovered.wav")})["ok"]),"recovered export admitted");
    auto recovered=waitChoice("recovered chooser timeout");
    recovered.complete(tempDir.getChildFile("Recovered.wav"));
    check(waitExportDone("recovered export completion timeout")["exportStatus"].toString()=="WAV saved",
          "drone export recovers after generation change");
    check(tempDir.getChildFile("Recovered.wav").getSize()>44&&tempDir.getChildFile("Recovered.dry.wav").getSize()>44,
          "recovered export writes both WAV files");
    p.reset();
    check(tempDir.deleteRecursively(),"drone export temp cleanup");
    std::cout<<"PASS: native drone dry/wet WAV export exact bytes/isolation, chooser/cancel/error/overwrite, generation/expiry fences and zero callback allocation/free at "<<block<<'\n';
}
// Loop clip WAV export through the shared production chooser/worker path.
static int loopWavExportProcessorTests(int block){
    check(block==64||block==128,"loop WAV export 64/128 only");
    const auto tempDir=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-loop-wav-export-"+juce::Uuid().toString());
    check(tempDir.createDirectory().wasOk(),"loop WAV export temp directory");
    auto picker=std::make_shared<DroneExportPickerState>();
    auto p=std::make_unique<AionProcessor>([picker](const juce::String& filename,
            std::function<void(juce::File)> complete){
        picker->choices.push_back({filename,std::move(complete)});
    },AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},tempDir.getChildFile("recovery"));
    p->setPlayConfigDetails(2,2,48000,block);
    p->prepareToPlay(48000,block);
    juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
    auto pump=[&]{audio.clear();p->processBlock(audio,midi);midi.clear();};
    auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    pump();
    auto s=snap();
    check(static_cast<bool>(s["audioReady"]),"loop WAV export audio ready");
    const auto takeFile=tempDir.getChildFile("take.wav");
    const std::vector<std::int16_t> samples{-32768,-1,0,1,32767,4096,-4096,8192};
    writeFile(takeFile,wav(2,48000,samples));
    auto send=[&](juce::var request){
        auto* value=request.getDynamicObject();check(value!=nullptr,"loop WAV export request object");
        if(!value->hasProperty("generation"))value->setProperty("generation",s["generation"]);
        if(!value->hasProperty("expiresAt"))
            value->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({request});
    };
    loadCheck(send(object({{"operation","loadLoop"},{"track",0},
        {"path",takeFile.getFullPathName()},{"clearEpoch",s["tracks"][0]["clearEpoch"]}}))["ok"],
        "loop WAV export take load admitted");
    for(unsigned n=0;n<12000;++n){
        pump();s=snap();
        if(!static_cast<bool>(s["loadBusy"])&&static_cast<int>(s["tracks"][0]["length"])>0)break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(!static_cast<bool>(s["loadBusy"])&&static_cast<int>(s["tracks"][0]["length"])>0
        &&static_cast<double>(s["tracks"][0]["waveformId"])>0,"loop WAV export take loaded");
    const auto identity=s["tracks"][0]["waveformId"];
    auto exportRequest=[&](const juce::String& filename,const juce::String& format={}){
        auto* value=new juce::DynamicObject();
        value->setProperty("operation","exportLoop");value->setProperty("track",0);
        value->setProperty("generation",s["generation"]);
        value->setProperty("waveformId",identity);
        value->setProperty("filename",filename);
        if(format.isNotEmpty())value->setProperty("format",format);
        value->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({juce::var(value)});
    };
    auto waitChoice=[&](const char* why)->DroneExportPickerState::Choice{
        for(unsigned n=0;n<12000;++n){
            pump();(void)snap();
            if(!picker->choices.empty()){
                auto choice=std::move(picker->choices.front());
                picker->choices.erase(picker->choices.begin());
                return choice;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(false,why);return {};
    };
    auto waitDone=[&](const char* why){
        for(unsigned n=0;n<12000;++n){
            pump();auto current=snap();
            if(!static_cast<bool>(current["exportBusy"]))return current;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(false,why);return juce::var{};
    };
    // Baseline export supplies the exact bytes the loop clip export path emits.
    const auto referenceFile=tempDir.getChildFile("Reference.wav");
    check(static_cast<bool>(exportRequest("Reference.wav")["ok"]),"loop WAV reference export admitted");
    auto referenceChoice=waitChoice("loop WAV reference chooser timeout");
    check(referenceChoice.filename=="Reference.wav","loop WAV chooser gets suggested filename");
    referenceChoice.complete(referenceFile);
    auto referenceDone=waitDone("loop WAV reference completion timeout");
    check(referenceDone["exportStatus"].toString()=="WAV saved","loop WAV reference export saved");
    const auto referenceBytes=readDroneExportFile(referenceFile);
    check(referenceBytes.size()>44&&std::memcmp(referenceBytes.data(),"RIFF",4)==0
        &&std::memcmp(referenceBytes.data()+8,"WAVE",4)==0,"loop WAV reference is a complete RIFF/WAVE file");
    // A read-only existing destination is replaced with exact bytes and leaves
    // no staged temporary or backup file.
    const auto readOnlyDir=tempDir.getChildFile("readonly");
    check(readOnlyDir.createDirectory().wasOk(),"loop WAV read-only fixture directory");
    const auto readOnlyTarget=readOnlyDir.getChildFile("ReadOnly.wav");
    check(readOnlyTarget.replaceWithText("old-readonly-loop-wav"),"loop WAV read-only marker");
    check(readOnlyTarget.setReadOnly(true),"loop WAV read-only attribute");
    check(static_cast<bool>(exportRequest("ReadOnly.wav")["ok"]),"loop WAV read-only overwrite admitted");
    auto readOnlyChoice=waitChoice("loop WAV read-only chooser timeout");
    readOnlyChoice.complete(readOnlyTarget);
    auto readOnlyDone=waitDone("loop WAV read-only completion timeout");
    check(readOnlyDone["exportStatus"].toString()=="WAV saved","loop WAV read-only overwrite saved");
    check(readDroneExportFile(readOnlyTarget)==referenceBytes,
        "loop WAV read-only overwrite publishes exact new bytes");
    check(readOnlyDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty()
        &&readOnlyDir.findChildFiles(juce::File::findFiles,false,"*aion-backup*").isEmpty()
        &&readOnlyDir.getNumberOfChildFiles(juce::File::findFiles)==1,
        "loop WAV read-only overwrite leaves only the exact target");
    // A publication failure after staging a read-only previous target restores
    // it unchanged and leaves no temporary or backup file.
    const auto failDir=tempDir.getChildFile("publish-failure");
    check(failDir.createDirectory().wasOk(),"loop WAV publish failure fixture directory");
    const auto failTarget=failDir.getChildFile("PublishFailure.wav");
    check(failTarget.replaceWithText("old-publish-target"),"loop WAV publish failure marker");
    check(failTarget.setReadOnly(true),"loop WAV publish failure read-only attribute");
    const auto oldFailBytes=readDroneExportFile(failTarget);
    p->injectLoopExportFailureForTest(2);
    check(static_cast<bool>(exportRequest("PublishFailure.wav")["ok"]),
        "loop WAV publish failure overwrite admitted");
    auto failChoice=waitChoice("loop WAV publish failure chooser timeout");
    failChoice.complete(failTarget);
    auto failDone=waitDone("loop WAV publish failure completion timeout");
    check(failDone["exportStatus"].toString().containsIgnoreCase("failed"),
        "loop WAV publish failure reports failure");
    check(readDroneExportFile(failTarget)==oldFailBytes&&!failTarget.hasWriteAccess(),
        "loop WAV publish failure restores the read-only previous target unchanged");
    check(failDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty()
        &&failDir.findChildFiles(juce::File::findFiles,false,"*aion-backup*").isEmpty()
        &&failDir.getNumberOfChildFiles(juce::File::findFiles)==1,
        "loop WAV publish failure leaves no temporary or backup");
    check(failTarget.setReadOnly(false),"loop WAV publish failure fixture clears read-only");
    // Cancellation at the chooser preserves an existing destination unchanged.
    const auto cancelDir=tempDir.getChildFile("cancel-target");
    check(cancelDir.createDirectory().wasOk(),"loop WAV cancel fixture directory");
    const auto cancelTarget=cancelDir.getChildFile("CancelTarget.wav");
    check(cancelTarget.replaceWithText("old-cancel-target"),"loop WAV cancel marker");
    const auto oldCancelBytes=readDroneExportFile(cancelTarget);
    check(static_cast<bool>(exportRequest("CancelTarget.wav")["ok"]),
        "loop WAV cancel overwrite admitted");
    auto cancelChoice=waitChoice("loop WAV cancel chooser timeout");
    cancelChoice.complete(juce::File{});
    auto cancelDone=waitDone("loop WAV cancel completion timeout");
    check(cancelDone["exportStatus"].toString()=="WAV export cancelled",
        "loop WAV chooser cancel reports cancelled");
    check(readDroneExportFile(cancelTarget)==oldCancelBytes
        &&cancelDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty()
        &&cancelDir.findChildFiles(juce::File::findFiles,false,"*aion-backup*").isEmpty()
        &&cancelDir.getNumberOfChildFiles(juce::File::findFiles)==1,
        "loop WAV chooser cancel preserves the previous file unchanged");
    // A post-publication backup cleanup failure keeps the exact new bytes,
    // reports explicit recovery and names the surviving read-only backup.
    const auto cleanupDir=tempDir.getChildFile("cleanup-failure");
    check(cleanupDir.createDirectory().wasOk(),"loop WAV cleanup failure fixture directory");
    const auto cleanupTarget=cleanupDir.getChildFile("Cleanup.wav");
    check(cleanupTarget.replaceWithText("old-cleanup-loop-wav"),"loop WAV cleanup failure marker");
    check(cleanupTarget.setReadOnly(true),"loop WAV cleanup failure read-only attribute");
    const auto oldCleanupBytes=readDroneExportFile(cleanupTarget);
    p->injectLoopExportFailureForTest(1);
    check(static_cast<bool>(exportRequest("Cleanup.wav")["ok"]),
        "loop WAV cleanup failure overwrite admitted");
    auto cleanupChoice=waitChoice("loop WAV cleanup failure chooser timeout");
    cleanupChoice.complete(cleanupTarget);
    auto cleanupDone=waitDone("loop WAV cleanup failure completion timeout");
    const auto cleanupStatus=cleanupDone["exportStatus"].toString();
    const auto cleanupLeftovers=cleanupDir.findChildFiles(juce::File::findFiles,false,"*aion-backup*");
    check(cleanupStatus.containsIgnoreCase("cleanup recovery")
        &&cleanupStatus.containsIgnoreCase("backup")&&cleanupStatus!="WAV saved",
        "loop WAV backup cleanup failure reports explicit recovery status");
    check(readDroneExportFile(cleanupTarget)==referenceBytes,
        "loop WAV backup cleanup failure keeps the exact published bytes");
    check(cleanupLeftovers.size()==1
        &&cleanupStatus.contains(cleanupLeftovers[0].getFileName())
        &&cleanupDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty(),
        "loop WAV backup cleanup failure names the surviving backup and leaves no temporaries");
    if(cleanupLeftovers.size()==1){
        check(readDroneExportFile(cleanupLeftovers[0])==oldCleanupBytes,
            "loop WAV backup cleanup failure leaves the staged previous file");
        (void)cleanupLeftovers[0].setReadOnly(false);
        check(cleanupLeftovers[0].deleteFile()
            &&cleanupDir.getNumberOfChildFiles(juce::File::findFiles)==1,
            "loop WAV backup cleanup failure fixture cleanup");
    }
    p.reset();
    check(tempDir.deleteRecursively(),"loop WAV export temp cleanup");
    std::cout<<"PASS: loop clip WAV export read-only overwrite, publication rollback, cancellation, injected backup cleanup recovery, exact bytes and temporary cleanup at "<<block<<'\n';
    return 0;
}
// Focused production-processor coverage for native drone solo: shared request,
// snapshot state, actual Engine PCM at 64/128, mute precedence, repeat/transfer,
// stale/invalid rejection, loop-solo interaction and stop/clear/prepare/project
// ownership. Uses only the existing drone/LIVE controls' shared command.
static void droneSoloProcessorTests(int block) {
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-drone-solo-recovery-"+juce::Uuid().toString());
    auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    p->setPlayConfigDetails(2,2,8000,block);
    p->prepareToPlay(8000,block);
    {
        auto* object=new juce::DynamicObject();
        object->setProperty("operation","drone");object->setProperty("action","solo");
        object->setProperty("id",0);object->setProperty("generation",1);
        object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        const auto reply=p->request({juce::var(object)});
        check(!static_cast<bool>(reply["ok"])
              &&reply["error"].toString().containsIgnoreCase("audio is not ready"),
              "Drone solo rejects unprepared audio atomically");
        const auto before=p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
        check(static_cast<int>(before["droneSoloId"])==-1
              &&!static_cast<bool>(before["drones"][0]["solo"]),
              "Unprepared drone solo changes no state");
    }
    juce::AudioBuffer<float> audio(2,block);
    juce::MidiBuffer midi;
    auto pump=[&]{audio.clear();p->processBlock(audio,midi);midi.clear();};
    auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    pump();
    auto s=snap();
    check(static_cast<bool>(s["audioReady"]),"Drone solo fixture audio ready");
    auto setParameter=[&](const char* id,double value){
        auto* object=new juce::DynamicObject();
        object->setProperty("operation","setParameter");object->setProperty("id",id);
        object->setProperty("value",value);
        check(static_cast<bool>(p->request({juce::var(object)})["ok"]),"Drone solo fixture parameter");
        pump();
    };
    setParameter("syncMode",0);
    setParameter("masterGain",1.0);
    auto droneCommand=[&](const char* action,int id,
                          const std::function<void(juce::DynamicObject&)>& mutate={}){
        auto* object=new juce::DynamicObject();
        object->setProperty("operation","drone");object->setProperty("action",action);
        object->setProperty("id",id);
        object->setProperty("generation",s["generation"]);
        object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        if(mutate)mutate(*object);
        const auto reply=p->request({juce::var(object)});
        s=snap();
        return reply;
    };
    for(int id=0;id<2;++id){
        check(static_cast<bool>(droneCommand("param",id,[&](juce::DynamicObject& o){
            o.setProperty("key","stepsCount");o.setProperty("value",1);})["ok"]),"Drone solo steps");
        check(static_cast<bool>(droneCommand("param",id,[&](juce::DynamicObject& o){
            o.setProperty("key","rate");o.setProperty("value",0.25);})["ok"]),"Drone solo rate");
        check(static_cast<bool>(droneCommand("param",id,[&](juce::DynamicObject& o){
            o.setProperty("key","volume");o.setProperty("value",1.0);})["ok"]),"Drone solo volume");
        check(static_cast<bool>(droneCommand("param",id,[&](juce::DynamicObject& o){
            o.setProperty("key","attack");o.setProperty("value",0.001);})["ok"]),"Drone solo attack");
        check(static_cast<bool>(droneCommand("param",id,[&](juce::DynamicObject& o){
            o.setProperty("key","sustain");o.setProperty("value",0.8);})["ok"]),"Drone solo sustain");
        check(static_cast<bool>(droneCommand("param",id,[&](juce::DynamicObject& o){
            o.setProperty("key","release");o.setProperty("value",0.01);})["ok"]),"Drone solo release");
        check(static_cast<bool>(droneCommand("play",id)["ok"]),"Drone solo fixture play");
    }
    auto energy=[&](int blocks){
        double sum=0;
        for(int n=0;n<blocks;++n){
            pump();
            for(int channel=0;channel<2;++channel)
                for(int i=0;i<block;++i)sum+=std::abs(audio.getSample(channel,i));
        }
        return sum;
    };
    const auto baseline=energy(6);
    check(baseline>1e-6,"Two playing drones produce native PCM");
    const auto beforeCallbackOperations=operations;
    watching=true;pump();watching=false;
    check(operations==beforeCallbackOperations,"Drone solo callback allocation/free");
    // Solo toggle on, mute precedence, unmute recovery, idempotent explicit on
    // and repeat toggles off.
    auto reply=droneCommand("solo",0);
    check(static_cast<bool>(reply["ok"])&&static_cast<int>(reply["droneSoloId"])==0
          &&static_cast<int>(reply["soloId"])==0,"Drone solo command accepted");
    check(static_cast<int>(s["droneSoloId"])==0&&static_cast<bool>(s["drones"][0]["solo"])
          &&!static_cast<bool>(s["drones"][1]["solo"]),
          "Snapshot reports one accepted drone solo owner");
    check(energy(3)>1e-6,"Soloed drone stays audible");
    check(static_cast<bool>(droneCommand("mute",0,[&](juce::DynamicObject& o){
        o.setProperty("value",true);})["ok"]),"Soloed drone mute accepted");
    check(energy(3)==0,"Mute takes precedence over solo and silences the whole drone bus");
    check(static_cast<bool>(droneCommand("mute",0,[&](juce::DynamicObject& o){
        o.setProperty("value",false);})["ok"]),"Soloed drone unmute accepted");
    check(energy(3)>1e-6,"Unmuting the soloed drone recovers audible output");
    reply=droneCommand("solo",0,[&](juce::DynamicObject& o){o.setProperty("value",true);});
    check(static_cast<bool>(reply["ok"])&&static_cast<int>(reply["droneSoloId"])==0
          &&static_cast<int>(s["droneSoloId"])==0,
          "Duplicate explicit solo-on for the same drone is idempotent");
    reply=droneCommand("solo",0);
    check(static_cast<bool>(reply["ok"])&&static_cast<int>(reply["droneSoloId"])==-1
          &&static_cast<int>(s["droneSoloId"])==-1&&!static_cast<bool>(s["drones"][0]["solo"]),
          "Repeating the solo toggles it off");
    check(energy(3)>1e-6,"Solo release restores the two-drone mix");
    // Transfer to drone 1; its mute precedence is independent of drone 0.
    check(static_cast<bool>(droneCommand("solo",1)["ok"])
          &&static_cast<int>(s["droneSoloId"])==1&&static_cast<bool>(s["drones"][1]["solo"])
          &&!static_cast<bool>(s["drones"][0]["solo"]),
          "Solo transfers to a different drone");
    check(energy(3)>1e-6,"Transferred soloed drone is audible");
    check(static_cast<bool>(droneCommand("mute",1,[&](juce::DynamicObject& o){
        o.setProperty("value",true);})["ok"]),"Transferred soloed drone mute accepted");
    check(energy(2)==0,"Muting the transferred soloed drone silences all other drones");
    check(static_cast<bool>(droneCommand("mute",1,[&](juce::DynamicObject& o){
        o.setProperty("value",false);})["ok"]),"Transferred soloed drone unmute accepted");
    // Invalid/stale/prepared fences reject atomically without changing the owner.
    auto rejected=[&](const char* why,const std::function<void(juce::DynamicObject&)>& build){
        auto* object=new juce::DynamicObject();
        object->setProperty("operation","drone");object->setProperty("action","solo");
        object->setProperty("id",0);
        object->setProperty("generation",s["generation"]);
        object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        build(*object);
        const auto rejectedReply=p->request({juce::var(object)});
        check(!static_cast<bool>(rejectedReply["ok"]),why);
        s=snap();
        check(static_cast<int>(s["droneSoloId"])==1&&static_cast<bool>(s["drones"][1]["solo"])
              &&!static_cast<bool>(s["drones"][0]["solo"]),why);
    };
    rejected("Invalid drone solo id rejected atomically",[&](juce::DynamicObject& o){o.setProperty("id",99);});
    rejected("Malformed drone solo id rejected atomically",[&](juce::DynamicObject& o){o.setProperty("id","0");});
    rejected("Malformed drone solo value rejected atomically",[&](juce::DynamicObject& o){o.setProperty("value","on");});
    rejected("Stale drone solo generation rejected atomically",[&](juce::DynamicObject& o){
        o.setProperty("generation",static_cast<int>(s["generation"])+1);});
    rejected("Expired drone solo request rejected atomically",[&](juce::DynamicObject& o){
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()-1));});
    rejected("Missing drone solo expiration rejected atomically",[&](juce::DynamicObject& o){
        o.removeProperty("expiresAt");});
    rejected("False solo for a different drone rejected atomically",[&](juce::DynamicObject& o){
        o.setProperty("id",0);o.setProperty("value",false);});
    check(energy(2)>1e-6,"Rejected solo requests leave audible playback unchanged");
    // Loop solo interaction: a loop solo clears drone solo and silences every
    // drone; a new drone solo clears the active loop solo at the audio boundary.
    auto loopSolo=[&](int track){
        auto* object=new juce::DynamicObject();
        object->setProperty("operation","loop");object->setProperty("action","solo");
        object->setProperty("track",track);object->setProperty("value",0);
        object->setProperty("generation",s["generation"]);
        object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        const auto loopReply=p->request({juce::var(object)});
        pump();s=snap();
        return loopReply;
    };
    check(static_cast<bool>(loopSolo(0)["ok"]),"Loop solo command admitted");
    check(static_cast<bool>(s["tracks"][0]["solo"])&&static_cast<int>(s["droneSoloId"])==-1
          &&!static_cast<bool>(s["drones"][1]["solo"]),
          "Loop solo clears active drone solo state");
    check(energy(2)==0,"Active loop solo silences every playing drone");
    check(static_cast<bool>(loopSolo(0)["ok"])&&!static_cast<bool>(s["tracks"][0]["solo"]),
          "Repeating loop solo toggles it off");
    check(energy(3)>1e-6,"Drones resume after loop solo clears");
    check(static_cast<bool>(droneCommand("solo",0)["ok"])
          &&static_cast<int>(s["droneSoloId"])==0,"Drone solo re-engaged");
    check(static_cast<bool>(loopSolo(1)["ok"])&&static_cast<bool>(s["tracks"][1]["solo"])
          &&static_cast<int>(s["droneSoloId"])==-1,"Second loop solo stops drone solo");
    check(energy(2)==0,"Second loop solo silences all drones");
    check(static_cast<bool>(droneCommand("solo",0)["ok"])
          &&static_cast<int>(s["droneSoloId"])==0,"Drone solo requested after loop solo");
    pump();s=snap();
    check(!static_cast<bool>(s["tracks"][0]["solo"])&&!static_cast<bool>(s["tracks"][1]["solo"]),
          "Drone solo stops active loop solo in the audio owner");
    check(energy(3)>1e-6,"Drone solo is audible after clearing loop solo");
    // Prepare keeps the published transient owner; project restoration clears it.
    juce::MemoryBlock saved;
    p->getStateInformation(saved);
    {
        auto xml=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        check(xml!=nullptr,"Drone solo saved state is XML");
        const auto tree=juce::ValueTree::fromXml(*xml);
        check(!tree.getChildWithName("DroneState").hasProperty("soloId"),
              "Transient drone solo is never written to saved state");
    }
    p->prepareToPlay(8000,block);
    pump();s=snap();
    check(static_cast<int>(s["droneSoloId"])==0&&static_cast<bool>(s["drones"][0]["solo"]),
          "Drone solo survives a fresh audio prepare");
    check(energy(3)>1e-6,"Soloed drone remains audible after prepare");
    p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    pump();s=snap();
    check(static_cast<int>(s["droneSoloId"])==-1&&!static_cast<bool>(s["drones"][0]["solo"])
          &&!static_cast<bool>(s["drones"][1]["solo"]),
          "Project/host restoration clears transient drone solo");
    // Stop preserves the reference transient owner; CLR preserves it while
    // Clear All resets the complete drone bank including solo.
    check(static_cast<bool>(droneCommand("play",0)["ok"])
          &&static_cast<bool>(droneCommand("play",1)["ok"]),"Replay restored drones");
    check(energy(4)>1e-6,"Restored drones play");
    check(static_cast<bool>(droneCommand("solo",0)["ok"])
          &&static_cast<int>(s["droneSoloId"])==0,"Solo restored drone fixture");
    check(energy(3)>1e-6,"Soloed restored drone audible");
    check(static_cast<bool>(droneCommand("stopAll",0)["ok"])
          &&static_cast<int>(s["droneSoloId"])==0&&static_cast<bool>(s["drones"][0]["solo"]),
          "STOP ALL preserves the transient drone solo");
    (void)energy(8); // Let the stopped release envelope reach idle.
    check(energy(2)==0,"Stopped drones stay silent with solo retained");
    check(static_cast<bool>(droneCommand("play",0)["ok"])
          &&static_cast<bool>(droneCommand("play",1)["ok"]),"Play after STOP ALL");
    check(energy(4)>1e-6,"Soloed drone plays after STOP ALL");
    check(static_cast<bool>(droneCommand("mute",0,[&](juce::DynamicObject& o){
        o.setProperty("value",true);})["ok"]),"Mute after STOP ALL solo fixture");
    check(energy(2)==0,"Retained solo still isolates the soloed drone after STOP ALL");
    check(static_cast<bool>(droneCommand("mute",0,[&](juce::DynamicObject& o){
        o.setProperty("value",false);})["ok"]),"Unmute after STOP ALL solo fixture");
    check(static_cast<bool>(droneCommand("clear",0)["ok"])
          &&static_cast<int>(s["droneSoloId"])==0&&static_cast<bool>(s["drones"][0]["solo"]),
          "Sequence clear preserves the reference drone solo owner");
    check(static_cast<bool>(droneCommand("clearAll",0)["ok"])
          &&static_cast<int>(s["droneSoloId"])==-1&&!static_cast<bool>(s["drones"][0]["solo"])
          &&!static_cast<bool>(s["drones"][1]["solo"]),
          "Clear All resets the complete drone bank including solo");
    (void)energy(8); // Let the cleared release envelope reach idle.
    check(energy(2)==0,"Cleared drones are silent");
    p.reset();
    recoveryDirectory.deleteRecursively();
    std::cout<<"PASS: native drone solo shared command/snapshot, audible isolation at 64/128, mute/loop-solo precedence, stale/invalid atomic rejection and stop/clear/prepare/project ownership\n";
}
// Focused native drone command/state coverage through the same AionProcessor
// request path the GUI and CLI use. Runs inside the existing processor target.
static void droneFreezeDirectTests(int block) {
    using namespace aion;
    const double rate=48000.0;
    std::vector<float> stereoLeft(DroneSpectralFreeze::frames),stereoRight(DroneSpectralFreeze::frames);
    std::vector<float> monoLeft(DroneSpectralFreeze::frames);
    for(std::size_t i=0;i<DroneSpectralFreeze::frames;++i){
        const double t=static_cast<double>(i)/rate;
        stereoLeft[i]=static_cast<float>(0.35*std::sin(2.0*3.141592653589793*t*220.0)
            +0.18*std::sin(2.0*3.141592653589793*t*660.0));
        stereoRight[i]=static_cast<float>(0.32*std::sin(2.0*3.141592653589793*t*330.0)
            +0.12*std::sin(2.0*3.141592653589793*t*990.0));
        monoLeft[i]=static_cast<float>(0.38*std::sin(2.0*3.141592653589793*t*275.0));
    }
    auto makeSettings=[&]{
        DroneBank::Settings settings{};
        DroneRenderSettings drone{};
        drone.playing=false;drone.volume=0.8f;drone.pan=0;drone.muted=false;
        configureDroneStage(drone.fx,'Q',true);
        settings[0]=drone;
        return settings;
    };
    DroneSpectralFreeze::SourceIdentity id{};
    id.source=DroneSpectralFreeze::SourceKind::loop;id.track=0;id.revision=7;
    id.clearEpoch=3;id.projectEpoch=5;id.sampleRate=rate;
    auto settings=makeSettings();
    settings.freeze.valid=true;settings.freeze.serial=1;settings.freeze.source=id;
    auto bank=std::make_unique<DroneBank>();
    bank->publish(settings);bank->prepare(rate);bank->beginBlock(0);
    check(bank->pinSpectralFreeze(id,0,stereoLeft,stereoRight,DroneSpectralFreeze::CaptureControl{}),
        "Spectral freeze DroneBank pin");
    bank->beginBlock(0);
    for(unsigned n=0;n<16;++n)if(!bank->serviceSpectralFreezeWorkerOnce())break;
    bank->beginBlock(0);
    check(bank->spectralFreezeActive(),"Spectral freeze DroneBank adopts prepared capture");
    std::uint64_t frame=0;
    double energy=0,dryDifference=0,side=0;
    const auto beforeOperations=operations;
    watching=true;
    for(int b=0;b<48;++b){
        bank->beginBlock(frame);
        for(int n=0;n<block;++n,++frame){
            DroneBank::Sample dry{};
            const auto wet=bank->renderWithDry(frame,0,dry);
            energy+=std::abs(static_cast<double>(wet.left))+std::abs(static_cast<double>(wet.right));
            dryDifference+=std::abs(static_cast<double>(wet.left)-dry.left)
                +std::abs(static_cast<double>(wet.right)-dry.right);
            side+=std::abs(static_cast<double>(wet.left)-wet.right);
        }
    }
    watching=false;
    check(operations==beforeOperations,"Spectral freeze DroneBank callback zero allocation/free");
    check(energy>1e-3,"Spectral freeze DroneBank audible through FX");
    check(dryDifference>1e-4,"Spectral freeze DroneBank dry/wet FX separation");
    check(side>1e-4,"Spectral freeze DroneBank preserves stereo image");
    auto muted=settings;muted[0].muted=true;bank->publish(muted);bank->beginBlock(frame);
    double mutedEnergy=0;
    for(int b=0;b<4;++b){bank->beginBlock(frame);for(int n=0;n<block;++n,++frame){
        const auto out=bank->render(frame);mutedEnergy+=std::abs(out.left)+std::abs(out.right);
    }}
    check(mutedEnergy==0.0,"Spectral freeze DroneBank mute gates the bus");
    auto soloed=settings;soloed.soloId=1;bank->publish(soloed);bank->beginBlock(frame);
    double soloEnergy=0;
    for(int b=0;b<4;++b){bank->beginBlock(frame);for(int n=0;n<block;++n,++frame){
        const auto out=bank->render(frame);soloEnergy+=std::abs(out.left)+std::abs(out.right);
    }}
    check(soloEnergy==0.0,"Spectral freeze DroneBank solo on another id gates the bus");
    bank->publish(settings);bank->setLoopSolo(true);bank->beginBlock(frame);
    double loopSoloEnergy=0;
    for(int b=0;b<4;++b){bank->beginBlock(frame);for(int n=0;n<block;++n,++frame){
        const auto out=bank->render(frame);loopSoloEnergy+=std::abs(out.left)+std::abs(out.right);
    }}
    check(loopSoloEnergy==0.0,"Spectral freeze DroneBank loop solo gates the bus");
    bank->setLoopSolo(false);bank->beginBlock(frame);
    double recoveredEnergy=0;
    for(int b=0;b<8;++b){bank->beginBlock(frame);for(int n=0;n<block;++n,++frame){
        const auto out=bank->render(frame);recoveredEnergy+=std::abs(out.left)+std::abs(out.right);
    }}
    check(recoveredEnergy>1e-4,"Spectral freeze DroneBank recovers after mute/solo");
    // Mono source capture renders identically to both channels.
    DroneSpectralFreeze::SourceIdentity monoId=id;monoId.revision=11;
    auto mono=std::make_unique<DroneBank>();
    auto monoSettings=makeSettings();
    monoSettings.freeze.valid=true;monoSettings.freeze.serial=1;monoSettings.freeze.source=monoId;
    mono->publish(monoSettings);mono->prepare(rate);mono->beginBlock(0);
    check(mono->pinSpectralFreeze(monoId,0,monoLeft,{},DroneSpectralFreeze::CaptureControl{}),
        "Spectral freeze DroneBank mono pin");
    mono->beginBlock(0);
    for(unsigned n=0;n<16;++n)if(!mono->serviceSpectralFreezeWorkerOnce())break;
    mono->beginBlock(0);
    double monoEnergy=0,monoSide=0;frame=0;
    for(int b=0;b<24;++b){
        mono->beginBlock(frame);
        for(int n=0;n<block;++n,++frame){
            const auto out=mono->render(frame);
            monoEnergy+=std::abs(out.left)+std::abs(out.right);
            monoSide+=std::abs(static_cast<double>(out.left)-out.right);
        }
    }
    check(monoEnergy>1e-4,"Spectral freeze DroneBank mono capture is audible");
    check(monoSide<1e-9,"Spectral freeze DroneBank mono capture stays centred");
    {
        auto outcomes=std::make_unique<DroneBank>();
        outcomes->publish(settings);outcomes->prepare(rate);outcomes->beginBlock(0);
        check(outcomes->pinSpectralFreeze(id,0,stereoLeft,stereoRight,
                DroneSpectralFreeze::CaptureControl{},77),"Spectral freeze DroneBank token pin");
        outcomes->beginBlock(1);
        for(unsigned n=0;n<16;++n)if(!outcomes->serviceSpectralFreezeWorkerOnce())break;
        outcomes->beginBlock(2);
        DroneBank::SpectralFreezeOutcome outcome{};
        check(outcomes->popSpectralFreezeOutcome(outcome)&&outcome.token==77
            &&outcome.kind==DroneBank::SpectralFreezeOutcomeKind::installed,
            "Spectral freeze DroneBank publishes exact installed token");
        check(outcomes->pinSpectralFreeze(id,20,stereoLeft,stereoRight,
                DroneSpectralFreeze::CaptureControl{},88),"Spectral freeze DroneBank stale token pin");
        outcomes->beginBlock(3);
        for(unsigned n=0;n<16;++n)if(!outcomes->serviceSpectralFreezeWorkerOnce())break;
        check(outcomes->pinSpectralFreeze(id,40,stereoLeft,stereoRight,
                DroneSpectralFreeze::CaptureControl{},99),"Spectral freeze DroneBank fresh token pin");
        outcomes->beginBlock(4);
        check(outcomes->popSpectralFreezeOutcome(outcome)&&outcome.token==88
            &&outcome.kind==DroneBank::SpectralFreezeOutcomeKind::rejected,
            "Spectral freeze DroneBank attributes stale rejection to its token");
        for(unsigned n=0;n<16;++n)if(!outcomes->serviceSpectralFreezeWorkerOnce())break;
        outcomes->beginBlock(5);
        check(outcomes->popSpectralFreezeOutcome(outcome)&&outcome.token==99
            &&outcome.kind==DroneBank::SpectralFreezeOutcomeKind::installed,
            "Spectral freeze DroneBank attributes later install to its own token");
    }
}

static void droneFreezeProcessorTests(int block) {
    using namespace aion;
    const double rate=8000.0;
    const auto tempDir=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-drone-freeze-"+juce::Uuid().toString());
    check(tempDir.createDirectory().wasOk(),"drone freeze temp directory");
    auto clearDirectory=[&]{tempDir.deleteRecursively();};
    auto picker=std::make_shared<DroneExportPickerState>();
    auto makeProcessor=[&](const char* tag){
        return std::make_unique<AionProcessor>([picker](const juce::String& filename,
                std::function<void(juce::File)> complete){
            picker->choices.push_back({filename,std::move(complete)});
        },AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},
            tempDir.getChildFile(tag));
    };
    auto p=makeProcessor("primary");
    p->setPlayConfigDetails(2,2,rate,block);
    p->prepareToPlay(rate,block);
    juce::AudioBuffer<float> audio(2,block);
    juce::MidiBuffer midi;
    auto pump=[&](){audio.clear();p->processBlock(audio,midi);midi.clear();};
    auto snap=[&](){return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    pump();
    auto s=snap();
    auto req=[&](juce::var r){
        r.getDynamicObject()->setProperty("generation",s["generation"]);
        r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({r});
    };
    auto command=[&](const juce::String& json){return req(juce::JSON::parse(json));};
    auto blockEnergy=[&](int blocks){
        double energy=0;
        for(int b=0;b<blocks;++b){
            pump();
            for(int i=0;i<block;++i){
                const double left=audio.getSample(0,i),right=audio.getSample(1,i);
                energy+=std::abs(left)+std::abs(right);
            }
        }
        return energy;
    };
    // Fixtures: one stereo loop (two distinct regions) and one mono sampler clip.
    const std::size_t loopFrames=16384;
    std::vector<float> loopLeft(loopFrames),loopRight(loopFrames);
    for(std::size_t i=0;i<loopFrames;++i){
        const double t=static_cast<double>(i)/rate;
        const double hz=i<8192?220.0:330.0;
        loopLeft[i]=static_cast<float>(0.42*std::sin(2.0*3.141592653589793*t*hz)
            +0.15*std::sin(2.0*3.141592653589793*t*hz*2.0));
        loopRight[i]=static_cast<float>(0.36*std::sin(2.0*3.141592653589793*t*hz*1.5)
            +0.10*std::sin(2.0*3.141592653589793*t*hz*3.0));
    }
    const auto loopFile=tempDir.getChildFile("freeze-loop.wav");
    const auto loopWav=encodeWav(loopLeft,loopRight,rate,2,WavEncoding::float32);
    check(loopFile.replaceWithData(loopWav.data(),loopWav.size()),"freeze loop fixture written");
    std::vector<float> samplerMono(DroneSpectralFreeze::frames+1024);
    for(std::size_t i=0;i<samplerMono.size();++i)
        samplerMono[i]=static_cast<float>(0.40*std::sin(2.0*3.141592653589793*(static_cast<double>(i)/rate)*220.0));
    const auto samplerFile=tempDir.getChildFile("freeze-mono.wav");
    const auto samplerWav=encodeWav(samplerMono,{},rate,1,WavEncoding::float32);
    check(samplerFile.replaceWithData(samplerWav.data(),samplerWav.size()),"freeze sampler fixture written");
    auto waitSnapshot=[&](const std::function<bool(const juce::var&)>& predicate,const char* why){
        for(unsigned n=0;n<30000;++n){
            pump();
            const auto current=snap();
            if(predicate(current))return current;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(false,why);
        return juce::var{};
    };
    auto loadLoop=[&](unsigned track,const juce::File& file,std::uint32_t frames){
        s=snap();
        auto* object=new juce::DynamicObject();
        object->setProperty("operation","loadLoop");
        object->setProperty("track",static_cast<int>(track));
        object->setProperty("path",file.getFullPathName());
        object->setProperty("clearEpoch",static_cast<double>(s["tracks"][track]["clearEpoch"]));
        const auto reply=req(juce::var(object));
        check(static_cast<bool>(reply["ok"]),reply["error"].toString().toRawUTF8());
        waitSnapshot([&](const juce::var& current){
            const auto& row=current["tracks"][track];
            return row["state"].toString()=="stopped"
                &&static_cast<juce::int64>(row["length"])==static_cast<juce::int64>(frames)
                &&static_cast<juce::int64>(row["waveformId"])!=0;
        },"freeze loop load commits");
    };
    auto loadSampler=[&](int id,const juce::File& file,unsigned frames){
        auto* object=new juce::DynamicObject();
        object->setProperty("operation","sampler");
        object->setProperty("action","load");
        object->setProperty("id",id);
        object->setProperty("path",file.getFullPathName());
        const auto reply=req(juce::var(object));
        check(static_cast<bool>(reply["ok"]),reply["error"].toString().toRawUTF8());
        waitSnapshot([&](const juce::var& current){
            const auto& row=current["samplers"][id];
            return static_cast<bool>(row["hasClip"])
                &&static_cast<juce::int64>(row["clipFrames"])==static_cast<juce::int64>(frames);
        },"freeze sampler load commits");
        pump(); // adopt the clip into the audio bank before capture.
        (void)snap();
    };
    auto setEqGain=[&](double gain){
        juce::Array<juce::var> values;
        for(const float value:eqDefaults())values.add(value);
        values.set(2,juce::var(gain));
        auto* edit=new juce::DynamicObject();
        edit->setProperty("operation","drone");edit->setProperty("action","chainSet");edit->setProperty("id",0);
        edit->setProperty("order","Q");edit->setProperty("effect","equalizer");
        edit->setProperty("enabled",true);edit->setProperty("values",juce::var(values));
        return req(juce::var(edit));
    };
    auto waitFreeze=[&](bool wantActive,const char* why){
        const auto snapshot=waitSnapshot([&](const juce::var& current){
            const auto status=current["droneFreezeStatus"];
            if(!status.isObject())return false;
            if(status["error"].toString().isNotEmpty())return false;
            return !static_cast<bool>(status["pending"])
                &&!static_cast<bool>(status["fading"])
                &&static_cast<bool>(status["active"])==wantActive;
        },why);
        return snapshot["droneFreezeStatus"];
    };
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"]),"freeze sync off");
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),"freeze master gain");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"volume","value":1})")["ok"]),"freeze drone volume");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"clear","id":0})")["ok"]),"freeze silences analog notes");
    check(static_cast<bool>(setEqGain(18.0)["ok"]),"freeze chain EQ accepted");
    loadLoop(0,loopFile,static_cast<std::uint32_t>(loopFrames));
    loadSampler(0,samplerFile,static_cast<std::uint32_t>(samplerMono.size()));
    // Loop capture start, master/FX routing, mute/solo/master gating.
    auto reply=command(R"({"operation":"drone","action":"freezeStart","id":0,"source":"loop","sourceTrack":0,"regionStart":0,"originalPitch":true,"morphMs":0})");
    check(static_cast<bool>(reply["ok"])&&static_cast<bool>(reply["queued"]),"freeze loop start accepted");
    auto state=waitFreeze(true,"freeze loop active");
    check(state["error"].toString().isEmpty()&&static_cast<bool>(state["active"])
        &&static_cast<bool>(state["modelActive"])&&!static_cast<bool>(state["pending"]),
        "freeze loop becomes active");
    auto current=snap();
    check(static_cast<bool>(current["drones"][0]["freeze"]["active"])
        &&current["drones"][0]["freeze"]["source"].toString()=="loop"
        &&static_cast<int>(current["drones"][0]["freeze"]["sourceTrack"])==0,
        "freeze loop model published");
    check(blockEnergy(24)>1e-4,"freeze loop is audible on the master bus through EQ");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"mute","id":0,"value":true})")["ok"]),"freeze drone mute on");
    pump();
    check(blockEnergy(4)==0.0,"freeze drone mute gates output");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"mute","id":0,"value":false})")["ok"]),"freeze drone mute off");
    check(blockEnergy(4)>1e-4,"freeze audible after unmute");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"solo","id":1,"value":true})")["ok"]),"freeze other drone solo");
    pump();
    check(blockEnergy(4)==0.0,"freeze other drone solo gates output");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"solo","id":1,"value":false})")["ok"]),"freeze other drone solo off");
    check(blockEnergy(4)>1e-4,"freeze audible after solo cleared");
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"masterGain","value":0})")["ok"]),"freeze master gain zero");
    for(int n=0;n<8;++n)pump();
    check(blockEnergy(3)==0.0,"freeze master gain gates output");
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),"freeze master gain restore");
    for(int n=0;n<8;++n)pump();
    check(blockEnergy(4)>1e-4,"freeze audible after master restore");
    // Morph to the adjacent region with bounded duration.
    reply=command(R"({"operation":"drone","action":"freezeStart","id":0,"source":"loop","sourceTrack":0,"regionStart":8192,"originalPitch":true,"morphMs":120})");
    check(static_cast<bool>(reply["ok"])&&static_cast<bool>(reply["queued"]),"freeze morph start accepted");
    bool sawMorph=false;
    for(unsigned n=0;n<30000;++n){
        pump();
        const auto observed=snap();
        const auto status=observed["droneFreezeStatus"];
        if(status["error"].toString().isNotEmpty())break;
        if(static_cast<bool>(status["morphing"]))sawMorph=true;
        if(!static_cast<bool>(status["pending"])&&static_cast<bool>(status["active"])
            &&!static_cast<bool>(status["morphing"])
            &&static_cast<int>(observed["drones"][0]["freeze"]["morphMs"])==120
            &&static_cast<juce::int64>(observed["drones"][0]["freeze"]["regionStart"])==8192){
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(sawMorph,"freeze morph reports bounded morph phase");
    auto morphed=snap();
    check(static_cast<bool>(morphed["drones"][0]["freeze"]["active"])
        &&static_cast<int>(morphed["drones"][0]["freeze"]["morphMs"])==120
        &&static_cast<juce::int64>(morphed["drones"][0]["freeze"]["regionStart"])==8192,
        "freeze morph model committed");
    check(blockEnergy(8)>1e-4,"freeze morph settles audible");
    // Mono sampler capture with explicit drone tuning mapping.
    reply=command(R"({"operation":"drone","action":"freezeStart","id":0,"source":"sampler","sourceTrack":0,"regionStart":0,"originalPitch":false,"scale":21,"midiNote":69,"morphMs":0})");
    check(static_cast<bool>(reply["ok"])&&static_cast<bool>(reply["queued"]),"freeze sampler start accepted");
    state=waitFreeze(true,"freeze sampler active");
    check(state["error"].toString().isEmpty(),"freeze sampler active error free");
    current=snap();
    check(current["drones"][0]["freeze"]["source"].toString()=="sampler"
        &&!static_cast<bool>(current["drones"][0]["freeze"]["originalPitch"])
        &&static_cast<int>(current["drones"][0]["freeze"]["scale"])==21
        &&std::abs(static_cast<double>(current["drones"][0]["freeze"]["midiNote"])-69.0)<1e-9,
        "freeze sampler tuning model published");
    // Start from an empty chain so earlier stereo loop capture state cannot
    // remain in the EQ memory while checking the mono capture itself.
    check(static_cast<bool>(command(R"({"operation":"drone","action":"chainReset","id":0})")["ok"]),"freeze mono chain reset");
    pump();pump();
    {
        double energy=0,side=0;
        for(int b=0;b<24;++b){
            pump();
            for(int i=0;i<block;++i){
                const double left=audio.getSample(0,i),right=audio.getSample(1,i);
                energy+=std::abs(left)+std::abs(right);side+=std::abs(left-right);
            }
        }
        check(energy>1e-4,"freeze mono sampler capture audible");
        check(side<1e-9,"freeze mono sampler capture stays centred");
    }
    check(static_cast<bool>(setEqGain(18.0)["ok"]),"freeze EQ restored after mono check");
    pump();pump();
    // Invalid edits reject atomically and preserve the active capture.
    const auto beforeRejects=snap();
    const auto preserveActive=[&](const char* why){
        const auto after=snap();
        check(juce::JSON::toString(beforeRejects["drones"][0]["freeze"],false)
            ==juce::JSON::toString(after["drones"][0]["freeze"],false)
            &&static_cast<bool>(after["droneFreezeStatus"]["active"]),why);
    };
    reply=command(R"({"operation":"drone","action":"freezeStart","id":1,"source":"sampler","sourceTrack":0,"regionStart":0})");
    check(!static_cast<bool>(reply["ok"])&&juce::JSON::toString(snap()["drones"][0]["freeze"],false)
        ==juce::JSON::toString(beforeRejects["drones"][0]["freeze"],false),"freeze rejects non-zero drone id");
    reply=command(R"({"operation":"drone","action":"freezeStart","id":0,"source":"sampler","sourceTrack":0,"regionStart":0,"originalPitch":false,"scale":38,"midiNote":69})");
    check(!static_cast<bool>(reply["ok"]),"freeze rejects unknown scale");
    preserveActive("freeze scale rejection preserves active sound");
    reply=command(R"({"operation":"drone","action":"freezeStart","id":0,"source":"sampler","sourceTrack":0,"regionStart":0,"morphMs":4001})");
    check(!static_cast<bool>(reply["ok"]),"freeze rejects unbounded morph");
    preserveActive("freeze morph rejection preserves active sound");
    reply=command(R"({"operation":"drone","action":"freezeStart","id":0,"source":"sampler","sourceTrack":0,"regionStart":100000})");
    check(!static_cast<bool>(reply["ok"]),"freeze rejects out-of-range region");
    preserveActive("freeze region rejection preserves active sound");
    // Source clear keeps the immutable capture playing but rejects new captures.
    check(static_cast<bool>(command(R"({"operation":"sampler","action":"clear","id":0})")["ok"]),"freeze sampler clear accepted");
    pump();pump();
    current=snap();
    check(static_cast<bool>(current["droneFreezeStatus"]["active"])
        &&blockEnergy(4)>1e-4,"freeze immutable capture survives sampler clear");
    reply=command(R"({"operation":"drone","action":"freezeStart","id":0,"source":"sampler","sourceTrack":0,"regionStart":0})");
    check(!static_cast<bool>(reply["ok"]),"freeze rejects cleared sampler source");
    check(static_cast<bool>(snap()["droneFreezeStatus"]["active"])&&blockEnergy(4)>1e-4,
        "cleared sampler source rejection preserves active sound");
    // Pending loop capture invalidated by clear before completion preserves old sound.
    reply=command(R"({"operation":"drone","action":"freezeStart","id":0,"source":"loop","sourceTrack":0,"regionStart":0})");
    check(static_cast<bool>(reply["ok"])&&static_cast<bool>(reply["queued"]),"freeze pending loop capture accepted");
    check(static_cast<bool>(command(R"({"operation":"loop","track":0,"action":"clear"})")["ok"]),"freeze loop clear during pending accepted");
    bool sawRejection=false;
    for(unsigned n=0;n<30000;++n){
        pump();
        const auto observed=snap();
        const auto status=observed["droneFreezeStatus"];
        if(status["error"].toString().isNotEmpty()){
            sawRejection=true;
            check(observed["drones"][0]["freeze"]["source"].toString()=="sampler"
                &&static_cast<bool>(observed["droneFreezeStatus"]["active"]),
                "stale loop pending preserves previous active sampler capture");
            break;
        }
        if(!static_cast<bool>(status["pending"]))break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(sawRejection,"stale loop pending capture rejected after source clear");
    check(blockEnergy(4)>1e-4,"active capture still audible after stale pending rejection");
    // Stop keeps selection; clear erases it; both stop audio. Empty the chain
    // first so its existing filter-memory tail cannot mask the stopped source.
    check(static_cast<bool>(command(R"({"operation":"drone","action":"chainReset","id":0})")["ok"]),"freeze stop chain reset");
    pump();pump();
    reply=command(R"({"operation":"drone","action":"freezeStop","id":0})");
    check(static_cast<bool>(reply["ok"]),"freeze stop accepted");
    state=waitFreeze(false,"freeze stop silences audio");
    check(!static_cast<bool>(snap()["drones"][0]["freeze"]["active"]),"freeze stop deactivates model");
    check(blockEnergy(3)==0.0,"freeze stop produces silence");
    reply=command(R"({"operation":"drone","action":"freezeClear","id":0})");
    check(static_cast<bool>(reply["ok"]),"freeze clear accepted");
    current=snap();
    check(!static_cast<bool>(current["drones"][0]["freeze"]["active"]),
        "freeze clear resets model");
    check(static_cast<bool>(setEqGain(18.0)["ok"]),"freeze EQ restored after clear");
    pump();pump();
    // State roundtrip: active sampler capture with tuning survives exact host restore.
    reply=command(R"({"operation":"drone","action":"freezeStart","id":0,"source":"loop","sourceTrack":0,"regionStart":0})");
    check(!static_cast<bool>(reply["ok"]),"cleared loop source remains rejected");
    // Restore a fresh sampler clip and start again for state/export evidence.
    loadSampler(0,samplerFile,static_cast<std::uint32_t>(samplerMono.size()));
    reply=command(R"({"operation":"drone","action":"freezeStart","id":0,"source":"sampler","sourceTrack":0,"regionStart":0,"originalPitch":false,"scale":21,"midiNote":69,"morphMs":0})");
    check(static_cast<bool>(reply["ok"]),"freeze sampler restart accepted");
    (void)waitFreeze(true,"freeze sampler restart active");
    const auto activeModel=snap()["drones"][0]["freeze"];
    juce::MemoryBlock saved;
    p->getStateInformation(saved);
    check(saved.getSize()>0&&saved.getSize()<1024u*1024u,"freeze state fits host state bound");
    auto xml=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    check(xml!=nullptr,"freeze state XML");
    auto tree=juce::ValueTree::fromXml(*xml);
    check(tree.getChildWithName("DroneState").getProperty("version").toString()=="7"
        &&tree.getChildWithName("DroneState").getChild(0).getChildWithName("Freeze").isValid()
        &&tree.getChildWithName("DroneState").getChild(0).getChildWithName("Freeze").getProperty("version").toString()=="1",
        "DroneState v7 carries Freeze v1 for DroneId 0");
    auto restored=makeProcessor("restored");
    restored->setPlayConfigDetails(2,2,rate,block);
    restored->prepareToPlay(rate,block);
    juce::AudioBuffer<float> restoredAudio(2,block);
    juce::MidiBuffer restoredMidi;
    auto pumpRestored=[&](){restoredAudio.clear();restored->processBlock(restoredAudio,restoredMidi);restoredMidi.clear();};
    pumpRestored();
    restored->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    juce::var restoredStatus;
    for(unsigned n=0;n<30000;++n){
        pumpRestored();
        const auto observed=restored->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
        const auto status=observed["droneFreezeStatus"];
        if(status["error"].toString().isEmpty()&&!static_cast<bool>(status["pending"])
            &&static_cast<bool>(status["active"])){
            restoredStatus=status;
            check(juce::JSON::toString(observed["drones"][0]["freeze"],false)
                ==juce::JSON::toString(activeModel,false),"freeze model roundtrips exactly");
            break;
        }
        if(status["error"].toString().isNotEmpty())break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(restoredStatus.isObject(),"restored active freeze becomes active");
    {
        double energy=0;
        for(int b=0;b<16;++b){
            pumpRestored();
            for(int i=0;i<block;++i)
                energy+=std::abs(restoredAudio.getSample(0,i))+std::abs(restoredAudio.getSample(1,i));
        }
        check(energy>1e-4,"restored active freeze is audible");
    }
    // Older DroneState v3 without Freeze stays backward compatible and silent.
    {
        auto older=tree.createCopy();
        auto stateNode=older.getChildWithName("DroneState");
        stateNode.setProperty("version",3,nullptr);
        stateNode.getChild(0).removeChild(stateNode.getChild(0).getChildWithName("Freeze"),nullptr);
        juce::MemoryBlock oldState;p->copyXmlToBinary(*older.createXml(),oldState);
        auto legacy=makeProcessor("legacy");
        legacy->setPlayConfigDetails(2,2,rate,block);
        legacy->prepareToPlay(rate,block);
        juce::AudioBuffer<float> legacyAudio(2,block);juce::MidiBuffer legacyMidi;
        legacyAudio.clear();legacy->processBlock(legacyAudio,legacyMidi);legacyMidi.clear();
        legacy->setStateInformation(oldState.getData(),static_cast<int>(oldState.getSize()));
        legacyAudio.clear();legacy->processBlock(legacyAudio,legacyMidi);legacyMidi.clear();
        const auto legacySnap=legacy->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
        check(!static_cast<bool>(legacySnap["drones"][0]["freeze"]["active"]),
            "older DroneState v3 keeps freeze inactive");
    }
    // Malformed v4 Freeze rejects atomically before mutating the live session.
    {
        auto bad=tree.createCopy();
        auto freeze=bad.getChildWithName("DroneState").getChild(0).getChildWithName("Freeze");
        freeze.setProperty("left","not-base64!",nullptr);
        juce::MemoryBlock badState;p->copyXmlToBinary(*bad.createXml(),badState);
        const auto before=snap();
        p->setStateInformation(badState.getData(),static_cast<int>(badState.getSize()));
        pump();
        check(juce::JSON::toString(before["drones"][0]["freeze"],false)
            ==juce::JSON::toString(snap()["drones"][0]["freeze"],false),
            "malformed Freeze state preserves active server model");
        auto missing=tree.createCopy();
        auto droneNode=missing.getChildWithName("DroneState").getChild(0);
        droneNode.removeChild(droneNode.getChildWithName("Freeze"),nullptr);
        juce::MemoryBlock missingState;p->copyXmlToBinary(*missing.createXml(),missingState);
        p->setStateInformation(missingState.getData(),static_cast<int>(missingState.getSize()));
        pump();
        check(juce::JSON::toString(before["drones"][0]["freeze"],false)
            ==juce::JSON::toString(snap()["drones"][0]["freeze"],false),
            "DroneState v4 missing Freeze rejects atomically");
    }
    // Exact DRY/WET export oracle for active freeze through the existing EQ chain.
    const auto dryWetFrames=static_cast<std::uint64_t>(std::llround(
        (static_cast<double>(snap()["gridLength"])+3.0)*rate));
    std::vector<float> expectedDryLeft(dryWetFrames),expectedDryRight(dryWetFrames);
    std::vector<float> expectedWetLeft(dryWetFrames),expectedWetRight(dryWetFrames);
    {
        SpectralDrone reference;
        SpectralPitchMap pitchMap{false,21,69.0};
        check(reference.prepare(std::span<const float>(samplerMono.data(),DroneSpectralFreeze::frames),{},
                rate,pitchMap),"freeze export reference prepare");
        reference.gate(true);
        Equalizer eq;
        const auto eqValues=eqDefaults();
        std::array<float,eqValues.size()> exportEqValues{};
        for(std::size_t i=0;i<eqValues.size();++i)exportEqValues[i]=eqValues[i];
        exportEqValues[2]=18.0f;
        check(eq.prepare(rate,exportEqValues),"freeze export EQ oracle prepare");
        for(std::uint64_t frame=0;frame<dryWetFrames;++frame){
            const auto spectral=reference.next();
            const float dryL=spectral.left,dryR=spectral.right;
            float wetL=dryL,wetR=dryR;
            eq.process(&wetL,&wetR,&wetL,&wetR,1);
            expectedDryLeft[frame]=dryL;expectedDryRight[frame]=dryR;
            expectedWetLeft[frame]=wetL;expectedWetRight[frame]=wetR;
        }
    }
    const auto expectedDry=encodeWav(expectedDryLeft,expectedDryRight,rate,2,WavEncoding::pcm16);
    const auto expectedWet=encodeWav(expectedWetLeft,expectedWetRight,rate,2,WavEncoding::pcm16);
    const auto beforeExport=snap();
    auto* exportObject=new juce::DynamicObject();
    exportObject->setProperty("operation","drone");exportObject->setProperty("action","export");
    exportObject->setProperty("id",0);exportObject->setProperty("filename","Freeze_Export.wav");
    exportObject->setProperty("generation",beforeExport["generation"]);
    exportObject->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
    check(static_cast<bool>(p->request({juce::var(exportObject)})["ok"]),"freeze export admitted");
    DroneExportPickerState::Choice choice;
    for(unsigned n=0;n<30000;++n){
        pump();(void)snap();
        if(!picker->choices.empty()){
            choice=std::move(picker->choices.front());picker->choices.erase(picker->choices.begin());break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(choice.filename=="Freeze_Export.wav","freeze export chooser filename");
    const auto wetDestination=tempDir.getChildFile("Freeze_Export.wav");
    const auto dryDestination=tempDir.getChildFile("Freeze_Export.dry.wav");
    choice.complete(wetDestination);
    juce::var exportDone;
    for(unsigned n=0;n<30000;++n){
        pump();
        exportDone=snap();
        if(!static_cast<bool>(exportDone["exportBusy"]))break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(exportDone["exportStatus"].toString()=="WAV saved","freeze export saved");
    check(readDroneExportFile(dryDestination)==expectedDry,"freeze export dry WAV exact PCM");
    check(readDroneExportFile(wetDestination)==expectedWet,"freeze export wet WAV exact post-EQ PCM");
    check(readDroneExportFile(dryDestination)!=readDroneExportFile(wetDestination),
        "freeze export dry differs from wet through EQ");
    // Stop/clear leave exact silence in export pipeline state and rate changes fence stale captures.
    check(static_cast<bool>(command(R"({"operation":"drone","action":"freezeStop","id":0})")["ok"]),"freeze stop before rate fence");
    (void)waitFreeze(false,"freeze stop before rate change");
    p->prepareToPlay(rate*2.0,block);
    pump();
    const auto rateChanged=snap();
    check(!static_cast<bool>(rateChanged["droneFreezeStatus"]["active"])
        &&!static_cast<bool>(rateChanged["droneFreezeStatus"]["pending"]),
        "rate change retires active freeze and pending capture");
    // Deterministic pending handoff: superseded and stop/start captures settle
    // through a manual worker without rejecting or starving the newer capture.
    const std::size_t silentSize=DroneSpectralFreeze::frames+1024;
    std::vector<float> silentSamples(silentSize,0.0f);
    const auto silentFile=tempDir.getChildFile("freeze-silence.wav");
    const auto silentWav=encodeWav(silentSamples,{},rate,1,WavEncoding::float32);
    check(silentFile.replaceWithData(silentWav.data(),silentWav.size()),
        "freeze silent sampler fixture written");
    auto runHandoff=[&](const char* tag,int mode){
        auto h=makeProcessor(tag);
        h->setPlayConfigDetails(2,2,rate,block);
        h->prepareToPlay(rate,block);
        juce::AudioBuffer<float> hAudio(2,block);
        juce::MidiBuffer hMidi;
        auto pumpH=[&]{hAudio.clear();h->processBlock(hAudio,hMidi);hMidi.clear();};
        auto snapH=[&]{return h->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
        auto commandH=[&](const char* json){
            auto state=snapH();
            auto request=juce::JSON::parse(json);
            request.getDynamicObject()->setProperty("generation",state["generation"]);
            request.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return h->request({request});
        };
        auto energyH=[&](int blocks){
            double energy=0;
            for(int b=0;b<blocks;++b){
                pumpH();
                for(int i=0;i<block;++i)
                    energy+=std::abs(hAudio.getSample(0,i))+std::abs(hAudio.getSample(1,i));
            }
            return energy;
        };
        auto loadSamplerH=[&](int id,const juce::File& file,unsigned frames){
            const auto state=snapH();
            auto* object=new juce::DynamicObject();
            object->setProperty("operation","sampler");
            object->setProperty("action","load");
            object->setProperty("id",id);
            object->setProperty("path",file.getFullPathName());
            object->setProperty("generation",state["generation"]);
            object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            const auto reply=h->request({juce::var(object)});
            check(static_cast<bool>(reply["ok"]),"freeze handoff sampler load accepted");
            for(unsigned n=0;n<30000;++n){
                pumpH();
                const auto current=snapH();
                const auto& row=current["samplers"][id];
                if(static_cast<bool>(row["hasClip"])
                    &&static_cast<juce::int64>(row["clipFrames"])==static_cast<juce::int64>(frames))break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            pumpH();(void)snapH();
        };
        pumpH();
        check(static_cast<bool>(commandH(R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),
            "freeze handoff master gain");
        check(static_cast<bool>(commandH(R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"]),
            "freeze handoff sync off");
        check(static_cast<bool>(commandH(R"({"operation":"drone","action":"param","id":0,"key":"volume","value":1})")["ok"]),
            "freeze handoff drone volume");
        check(static_cast<bool>(commandH(R"({"operation":"drone","action":"clear","id":0})")["ok"]),
            "freeze handoff drone clear");
        loadSamplerH(0,samplerFile,static_cast<unsigned>(samplerMono.size()));
        if(mode==3)loadSamplerH(1,silentFile,static_cast<unsigned>(silentSize));
        AionDroneProcessorTestAccess::setDroneFreezeManualWorkerForTest(*h,true);
        auto commitB=[&](){
            const auto reply=commandH(R"({"operation":"drone","action":"freezeStart","id":0,"source":"sampler","sourceTrack":0,"regionStart":512,"originalPitch":false,"scale":21,"midiNote":69,"morphMs":0})");
            check(static_cast<bool>(reply["ok"])&&static_cast<bool>(reply["queued"]),
                "freeze handoff capture B accepted");
            pumpH();
            (void)snapH();
            pumpH();
            check(AionDroneProcessorTestAccess::serviceDroneFreezeWorkerOnceForTest(*h),
                "freeze handoff capture B worker step");
            pumpH();
            const auto committed=snapH();
            const auto status=committed["droneFreezeStatus"];
            check(status["error"].toString().isEmpty()
                &&static_cast<bool>(status["active"])
                &&static_cast<bool>(committed["drones"][0]["freeze"]["active"])
                &&committed["drones"][0]["freeze"]["source"].toString()=="sampler"
                &&static_cast<juce::int64>(committed["drones"][0]["freeze"]["regionStart"])==512
                &&static_cast<int>(committed["drones"][0]["freeze"]["scale"])==21
                &&std::abs(static_cast<double>(committed["drones"][0]["freeze"]["midiNote"])-69.0)<1e-9,
                "freeze handoff capture B commits model/state without stale error");
            check(energyH(8)>1e-4,"freeze handoff capture B remains audible");
            return committed;
        };
        if(mode==0||mode==1){
            const auto replyA=commandH(R"({"operation":"drone","action":"freezeStart","id":0,"source":"sampler","sourceTrack":0,"regionStart":0,"originalPitch":true,"scale":0,"midiNote":60,"morphMs":0})");
            check(static_cast<bool>(replyA["ok"])&&static_cast<bool>(replyA["queued"]),
                "freeze handoff capture A accepted");
            pumpH();
            (void)snapH();
            pumpH();
            if(mode==1){
                const auto stop=commandH(R"({"operation":"drone","action":"freezeStop","id":0})");
                check(static_cast<bool>(stop["ok"]),"freeze handoff stop during pending A accepted");
                pumpH();
            }
            const auto replyB=commandH(R"({"operation":"drone","action":"freezeStart","id":0,"source":"sampler","sourceTrack":0,"regionStart":512,"originalPitch":false,"scale":21,"midiNote":69,"morphMs":0})");
            check(static_cast<bool>(replyB["ok"])&&static_cast<bool>(replyB["queued"]),
                "freeze handoff superseding capture B accepted");
            pumpH();
            (void)snapH();
            pumpH();
            check(AionDroneProcessorTestAccess::serviceDroneFreezeWorkerOnceForTest(*h),
                "freeze handoff superseded A settles after B baseline");
            pumpH();
            const auto mid=snapH();
            const auto midStatus=mid["droneFreezeStatus"];
            check(midStatus["error"].toString().isEmpty()
                &&static_cast<bool>(midStatus["pending"]),
                "freeze handoff stale A outcome cannot reject pending B");
            check(AionDroneProcessorTestAccess::serviceDroneFreezeWorkerOnceForTest(*h),
                "freeze handoff pending B worker prepares");
            pumpH();
            const auto committed=snapH();
            const auto status=committed["droneFreezeStatus"];
            check(status["error"].toString().isEmpty()
                &&static_cast<bool>(status["active"])
                &&static_cast<bool>(committed["drones"][0]["freeze"]["active"])
                &&false==static_cast<bool>(committed["drones"][0]["freeze"]["originalPitch"])
                &&static_cast<int>(committed["drones"][0]["freeze"]["scale"])==21
                &&std::abs(static_cast<double>(committed["drones"][0]["freeze"]["midiNote"])-69.0)<1e-9
                &&static_cast<juce::int64>(committed["drones"][0]["freeze"]["regionStart"])==512,
                "freeze handoff pending B commits its own model/state");
            check(energyH(8)>1e-4,"freeze handoff pending B remains audible");
        }else if(mode==2){
            bool hookRan=false;
            AionDroneProcessorTestAccess::setDroneFreezeAfterPinHookForTest(*h,[&]{
                hookRan=true;
                pumpH();
                check(AionDroneProcessorTestAccess::serviceDroneFreezeWorkerOnceForTest(*h),
                    "freeze handoff immediate worker completion");
                pumpH();
            });
            const auto replyB=commandH(R"({"operation":"drone","action":"freezeStart","id":0,"source":"sampler","sourceTrack":0,"regionStart":512,"originalPitch":false,"scale":21,"midiNote":69,"morphMs":0})");
            check(static_cast<bool>(replyB["ok"])&&static_cast<bool>(replyB["queued"]),
                "freeze handoff immediate capture B accepted");
            pumpH();
            const auto pinned=snapH();
            check(hookRan,"freeze handoff immediate worker/audio hook ran at pin");
            const auto status=pinned["droneFreezeStatus"];
            check(status["error"].toString().isEmpty()
                &&!static_cast<bool>(status["pending"])
                &&static_cast<bool>(status["active"])
                &&static_cast<bool>(pinned["drones"][0]["freeze"]["active"])
                &&static_cast<juce::int64>(pinned["drones"][0]["freeze"]["regionStart"])==512,
                "freeze handoff immediate installation commits in the pin handoff");
            check(energyH(8)>1e-4,"freeze handoff immediate capture remains audible");
        }else{
            const auto before=commitB();
            const auto beforeModel=juce::JSON::toString(before["drones"][0]["freeze"],false);
            const auto replyC=commandH(R"({"operation":"drone","action":"freezeStart","id":0,"source":"sampler","sourceTrack":1,"regionStart":0,"originalPitch":true,"scale":0,"midiNote":60,"morphMs":0})");
            check(static_cast<bool>(replyC["ok"])&&static_cast<bool>(replyC["queued"]),
                "freeze handoff silent capture admitted");
            pumpH();
            (void)snapH();
            pumpH();
            check(AionDroneProcessorTestAccess::serviceDroneFreezeWorkerOnceForTest(*h),
                "freeze handoff silent capture worker step");
            pumpH();
            const auto failed=snapH();
            const auto status=failed["droneFreezeStatus"];
            check(status["error"].toString().contains("Freeze preparation failed")
                &&static_cast<bool>(status["active"])
                &&static_cast<bool>(failed["drones"][0]["freeze"]["active"])
                &&juce::JSON::toString(failed["drones"][0]["freeze"],false)==beforeModel,
                "freeze handoff silent failure preserves previous active model atomically");
            check(energyH(8)>1e-4,"freeze handoff silent failure preserves previous sound");
        }
    };
    runHandoff("handoff-supersede",0);
    runHandoff("handoff-stopstart",1);
    runHandoff("handoff-immediate",2);
    runHandoff("handoff-silent",3);
    clearDirectory();
}

// Fresh-drone default order must agree across the displayed signalChain and
// the native chain used by effect-only commands. Explicit empty/reset chains
// stay empty, while custom and legacy orders remain compatible.
static void droneDefaultChainRepairTests(int block) {
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-drone-default-chain-"+juce::Uuid().toString());
    juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
    auto makeProcessor=[&](const char* tag){
        auto q=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},
            recoveryDirectory.getChildFile(tag));
        q->setPlayConfigDetails(2,2,8000,block);
        q->prepareToPlay(8000,block);
        return q;
    };
    auto pump=[&](AionProcessor& q){audio.clear();q.processBlock(audio,midi);midi.clear();};
    auto snapshot=[&](AionProcessor& q){return q.request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto send=[&](AionProcessor& q,juce::var r){
        const auto state=snapshot(q);
        r.getDynamicObject()->setProperty("generation",state["generation"]);
        r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return q.request({r});
    };
    auto command=[&](AionProcessor& q,const char* json){return send(q,juce::JSON::parse(json));};
    auto effectEdit=[&](AionProcessor& q,int id,const char* effect,int driveIndex,bool enabled){
        auto* edit=new juce::DynamicObject;
        edit->setProperty("operation","drone");edit->setProperty("action","chainSet");
        edit->setProperty("id",id);edit->setProperty("effect",effect);
        edit->setProperty("enabled",enabled);
        if(driveIndex>=0)edit->setProperty("index",driveIndex);
        return send(q,juce::var(edit));
    };
    const auto defaultOrder=aion::defaultSignalChain;
    const auto defaultOrderText=juce::String::fromUTF8(defaultOrder.data(),static_cast<int>(defaultOrder.size()));
    auto letterEnabled=[](const juce::var& drone,char letter)->bool{
        if(letter=='Q')return static_cast<bool>(drone["chain"]["equalizer"]["enabled"]);
        if(letter=='C')return static_cast<bool>(drone["chain"]["compressor"]["enabled"]);
        if(letter=='T')return static_cast<bool>(drone["chain"]["drives"][0]["enabled"]);
        if(letter=='O')return static_cast<bool>(drone["chain"]["drives"][1]["enabled"]);
        if(letter=='F')return static_cast<bool>(drone["chain"]["drives"][2]["enabled"]);
        if(letter=='D')return static_cast<bool>(drone["chain"]["delay"]["enabled"]);
        if(letter=='B')return static_cast<bool>(drone["chain"]["reverb"]["enabled"]);
        if(letter=='K')return static_cast<bool>(drone["chain"]["dusk"]["enabled"]);
        if(letter=='Z')return static_cast<bool>(drone["chain"]["zigZ"]["enabled"]);
        if(letter=='G')return static_cast<bool>(drone["chain"]["griz"]["enabled"]);
        return false;
    };
    auto p=makeProcessor("fresh");
    pump(*p);
    const auto fresh=snapshot(*p);
    check(juce::String::fromUTF8(aion::defaultDroneChain.text().data(),
              static_cast<int>(aion::defaultDroneChain.text().size()))==defaultOrderText,
          "Default drone chain constant matches the canonical displayed order");
    for(int id=0;id<fresh["drones"].size();++id){
        const auto d=fresh["drones"][id];
        const bool neutral=!static_cast<bool>(d["chain"]["equalizer"]["enabled"])
            &&!static_cast<bool>(d["chain"]["compressor"]["enabled"])
            &&!static_cast<bool>(d["chain"]["delay"]["enabled"])
            &&!static_cast<bool>(d["chain"]["reverb"]["enabled"])
            &&!static_cast<bool>(d["chain"]["dusk"]["enabled"])
            &&!static_cast<bool>(d["chain"]["zigZ"]["enabled"])
            &&!static_cast<bool>(d["chain"]["griz"]["enabled"])
            &&!static_cast<bool>(d["chain"]["drives"][0]["enabled"])
            &&!static_cast<bool>(d["chain"]["drives"][1]["enabled"])
            &&!static_cast<bool>(d["chain"]["drives"][2]["enabled"])
            &&static_cast<int>(d["fxMask"])==0;
        check(d["signalChain"].toString()==defaultOrderText
              &&d["chain"]["order"].toString()==defaultOrderText&&neutral,
              "Fresh drone snapshot shows and stores the canonical neutral QCATFODBVKZG chain");
    }
    struct EffectCase{int id;char letter;const char* effect;int driveIndex;};
    const EffectCase cases[]={
        {0,'Q',"equalizer",-1},{1,'C',"compressor",-1},{2,'T',"drive",0},
        {3,'O',"drive",1},{4,'F',"drive",2},{5,'D',"delay",-1},
        {6,'B',"reverb",-1},{7,'K',"dusk",-1},{8,'Z',"zigZ",-1},{9,'G',"griz",-1}};
    for(const auto& c:cases){
        const auto enableReply=effectEdit(*p,c.id,c.effect,c.driveIndex,true);
        check(static_cast<bool>(enableReply["ok"]),"Effect-only enable accepted on fresh default drone");
        bool enabled=false;
        for(unsigned n=0;n<400;++n){
            pump(*p);
            const auto state=snapshot(*p);
            const auto d=state["drones"][c.id];
            if(letterEnabled(d,c.letter)&&!static_cast<bool>(d["delayPending"])
                &&!static_cast<bool>(d["reverbPending"])){enabled=true;break;}
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto afterEnable=snapshot(*p);
        const auto enabledDrone=afterEnable["drones"][c.id];
        check(enabled&&enabledDrone["signalChain"].toString()==defaultOrderText
              &&enabledDrone["chain"]["order"].toString()==defaultOrderText
              &&(static_cast<int>(enabledDrone["fxMask"])&static_cast<int>(aion::signalChainLetterBit(c.letter)))!=0,
              "Effect-only enable preserves canonical order and enables its target");
        bool isolated=true;
        for(int id=0;id<afterEnable["drones"].size();++id){
            if(id==c.id)continue;
            const auto other=afterEnable["drones"][id];
            isolated=isolated&&other["signalChain"].toString()==defaultOrderText
                &&other["chain"]["order"].toString()==defaultOrderText
                &&static_cast<int>(other["fxMask"])==0;
        }
        check(isolated,"Default-chain effect edits stay isolated to one drone");
        const auto disableReply=effectEdit(*p,c.id,c.effect,c.driveIndex,false);
        check(static_cast<bool>(disableReply["ok"]),"Effect-only disable accepted on default drone");
        bool disabled=false;
        for(unsigned n=0;n<100;++n){
            pump(*p);
            const auto state=snapshot(*p);
            const auto d=state["drones"][c.id];
            if(!letterEnabled(d,c.letter)&&!static_cast<bool>(d["delayPending"])
                &&!static_cast<bool>(d["reverbPending"])){disabled=true;break;}
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto afterDisable=snapshot(*p);
        const auto disabledDrone=afterDisable["drones"][c.id];
        check(disabled&&disabledDrone["signalChain"].toString()==defaultOrderText
              &&disabledDrone["chain"]["order"].toString()==defaultOrderText
              &&static_cast<int>(disabledDrone["fxMask"])==0,
              "Effect-only disable preserves canonical order and restores neutral bypass");
    }
    // Explicit empty order and chainReset remain exact empty bypass instead of
    // regaining the canonical default after a later effect-only edit.
    check(static_cast<bool>(command(*p,R"({"operation":"drone","action":"chainSet","id":0,"order":""})")["ok"]),
          "Explicit empty drone chain order accepted");
    {
        const auto empty=snapshot(*p)["drones"][0];
        check(empty["signalChain"].toString().isEmpty()&&empty["chain"]["order"].toString().isEmpty()
              &&static_cast<int>(empty["fxMask"])==0,"Explicit empty chain clears both displayed and native order");
    }
    check(static_cast<bool>(effectEdit(*p,0,"equalizer",-1,true)["ok"]),
          "Effect-only enable on explicit empty chain accepted without repopulating");
    {
        const auto after=snapshot(*p)["drones"][0];
        check(after["signalChain"].toString().isEmpty()&&after["chain"]["order"].toString().isEmpty()
              &&letterEnabled(after,'Q'),"Effect-only edit cannot restore an explicit empty chain");
    }
    check(static_cast<bool>(effectEdit(*p,0,"equalizer",-1,false)["ok"]),
          "Effect-only disable on explicit empty chain accepted");
    check(static_cast<bool>(command(*p,R"({"operation":"drone","action":"chainReset","id":0})")["ok"]),
          "Explicit drone chainReset accepted");
    {
        const auto reset=snapshot(*p)["drones"][0];
        check(reset["signalChain"].toString().isEmpty()&&reset["chain"]["order"].toString().isEmpty()
              &&static_cast<int>(reset["fxMask"])==0,"chainReset produces an empty neutral chain");
    }
    check(static_cast<bool>(effectEdit(*p,0,"compressor",-1,true)["ok"]),
          "Effect-only enable after chainReset accepted");
    {
        const auto after=snapshot(*p)["drones"][0];
        check(after["signalChain"].toString().isEmpty()&&after["chain"]["order"].toString().isEmpty()
              &&letterEnabled(after,'C'),"chainReset empty chain stays empty after an effect-only edit");
    }
    command(*p,R"({"operation":"drone","action":"chainReset","id":0})");
    // Custom saved order is preserved by effect-only enable/disable edits.
    check(static_cast<bool>(command(*p,R"({"operation":"drone","action":"chainSet","id":1,"order":"CQ"})")["ok"]),
          "Custom drone chain order accepted");
    check(static_cast<bool>(effectEdit(*p,1,"compressor",-1,true)["ok"]),
          "Effect-only enable on custom drone order accepted");
    {
        const auto custom=snapshot(*p)["drones"][1];
        check(custom["signalChain"].toString()=="CQ"&&custom["chain"]["order"].toString()=="CQ"
              &&letterEnabled(custom,'C'),"Custom order survives effect-only enable");
    }
    check(static_cast<bool>(effectEdit(*p,1,"compressor",-1,false)["ok"]),
          "Effect-only disable on custom drone order accepted");
    {
        const auto custom=snapshot(*p)["drones"][1];
        check(custom["signalChain"].toString()=="CQ"&&custom["chain"]["order"].toString()=="CQ"
              &&static_cast<int>(custom["fxMask"])==0,"Custom order survives effect-only disable");
    }
    command(*p,R"({"operation":"drone","action":"chainReset","id":1})");
    check(static_cast<bool>(command(*p,R"({"operation":"drone","action":"chainSet","id":0,"order":"QCATFODBVKZG"})")["ok"]),
          "Drone 0 restored to canonical neutral default before roundtrip");
    // Save/reload roundtrip preserves default, custom and explicit-empty chains.
    check(static_cast<bool>(command(*p,R"({"operation":"drone","action":"chainSet","id":2,"order":"CQ"})")["ok"])
          &&static_cast<bool>(effectEdit(*p,2,"equalizer",-1,true)["ok"]),
          "Custom chain fixture saved with an enabled effect");
    check(static_cast<bool>(command(*p,R"({"operation":"drone","action":"chainReset","id":3})")["ok"])
          &&static_cast<bool>(effectEdit(*p,3,"compressor",-1,true)["ok"]),
          "Explicit empty chain fixture saved with an effect setting");
    pump(*p);
    const auto beforeReload=snapshot(*p);
    juce::MemoryBlock saved;
    p->getStateInformation(saved);
    auto restored=makeProcessor("restore-roundtrip");
    pump(*restored);
    restored->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    pump(*restored);
    const auto afterReload=snapshot(*restored);
    check(juce::JSON::toString(beforeReload["drones"],false)
          ==juce::JSON::toString(afterReload["drones"],false),
          "Default, custom and explicit-empty drone chains roundtrip exactly");
    check(afterReload["drones"][2]["signalChain"].toString()=="CQ"
          &&afterReload["drones"][2]["chain"]["order"].toString()=="CQ"
          &&letterEnabled(afterReload["drones"][2],'Q'),
          "Reload keeps a custom drone order and enabled effect");
    check(afterReload["drones"][3]["signalChain"].toString().isEmpty()
          &&afterReload["drones"][3]["chain"]["order"].toString().isEmpty()
          &&letterEnabled(afterReload["drones"][3],'C'),
          "Reload keeps an explicit empty drone chain without restoring the default");
    check(afterReload["drones"][0]["signalChain"].toString()==defaultOrderText
          &&afterReload["drones"][0]["chain"]["order"].toString()==defaultOrderText
          &&static_cast<int>(afterReload["drones"][0]["fxMask"])==0,
          "Reload keeps untouched drones on the neutral canonical default");
    auto xml=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    check(xml!=nullptr,"Drone default-chain state is XML");
    auto tree=juce::ValueTree::fromXml(*xml);
    check(tree.isValid()&&tree.getChildWithName("DroneState").isValid(),"Drone default-chain state tree is valid");
    // Legacy pre-repair v4 state: untouched default stored signalChain
    // canonical with an empty Chain order. Load reconciles that mismatch while
    // explicit empty and custom matching chains stay unchanged.
    {
        auto legacyV4=tree.createCopy();
        auto root=legacyV4.getChildWithName("DroneState");
        root.setProperty("version",4,nullptr);
        for(int i=0;i<root.getNumChildren();++i){
            auto droneNode=root.getChild(i);
            if(!droneNode.hasType("Drone"))continue;
            for(const char* key:{"model","strike","pitchAmount","pitchDecay","ampDecay","tone","brightness","variation","modal","textureMorph","textureMotion","textureGrain"})
                droneNode.removeProperty(key,nullptr);
        }
        juce::ValueTree neutral;
        for(int i=0;i<root.getNumChildren();++i){
            auto droneNode=root.getChild(i);
            if(droneNode.hasType("Drone")&&static_cast<int>(droneNode.getProperty("id",-1))==0){
                neutral=droneNode;break;
            }
        }
        check(neutral.isValid(),"Legacy v4 fixture has drone 0");
        neutral.setProperty("signalChain",defaultOrderText,nullptr);
        neutral.getChildWithName("Chain").setProperty("order",juce::String(),nullptr);
        juce::MemoryBlock legacyBlock;p->copyXmlToBinary(*legacyV4.createXml(),legacyBlock);
        auto legacy=makeProcessor("restore-legacy-v4");
        pump(*legacy);
        legacy->setStateInformation(legacyBlock.getData(),static_cast<int>(legacyBlock.getSize()));
        pump(*legacy);
        auto state=snapshot(*legacy);
        check(state["drones"][0]["signalChain"].toString()==defaultOrderText
              &&state["drones"][0]["chain"]["order"].toString()==defaultOrderText
              &&static_cast<int>(state["drones"][0]["fxMask"])==0,
              "Legacy v4 signalChain nonempty with empty Chain heals to the canonical native order on load");
        check(static_cast<bool>(effectEdit(*legacy,0,"equalizer",-1,true)["ok"]),
              "First effect edit on healed legacy v4 drone accepted");
        pump(*legacy);
        state=snapshot(*legacy);
        check(state["drones"][0]["signalChain"].toString()==defaultOrderText
              &&state["drones"][0]["chain"]["order"].toString()==defaultOrderText
              &&letterEnabled(state["drones"][0],'Q'),
              "First effect edit keeps healed legacy v4 canonical order and enables Q");
        check(state["drones"][2]["signalChain"].toString()=="CQ"
              &&state["drones"][2]["chain"]["order"].toString()=="CQ"
              &&letterEnabled(state["drones"][2],'Q')
              &&state["drones"][3]["signalChain"].toString().isEmpty()
              &&state["drones"][3]["chain"]["order"].toString().isEmpty()
              &&letterEnabled(state["drones"][3],'C'),
              "Legacy v4 load keeps custom matching and explicit empty chains");
    }
    // Older v2 state keeps explicit empty and custom Chain children.
    {
        auto v2=tree.createCopy();
        auto root=v2.getChildWithName("DroneState");
        root.removeChild(root.getChildWithName("DroneSynthPresetLibrary"),nullptr);
        for(int i=root.getNumChildren()-1;i>=0;--i){
            auto droneNode=root.getChild(i);
            if(droneNode.hasType("Drone")){
                auto freeze=droneNode.getChildWithName("Freeze");
                if(freeze.isValid())droneNode.removeChild(freeze,nullptr);
            }
        }
        root.setProperty("version",2,nullptr);
        juce::MemoryBlock legacyBlock;p->copyXmlToBinary(*v2.createXml(),legacyBlock);
        auto legacy=makeProcessor("restore-v2");
        pump(*legacy);
        legacy->setStateInformation(legacyBlock.getData(),static_cast<int>(legacyBlock.getSize()));
        pump(*legacy);
        const auto state=snapshot(*legacy);
        check(state["drones"][2]["signalChain"].toString()=="CQ"
              &&state["drones"][2]["chain"]["order"].toString()=="CQ"
              &&letterEnabled(state["drones"][2],'Q')
              &&state["drones"][3]["signalChain"].toString().isEmpty()
              &&state["drones"][3]["chain"]["order"].toString().isEmpty()
              &&letterEnabled(state["drones"][3],'C'),
              "Older v2 drone state preserves custom and explicit-empty saved chains");
    }
    // Older v1 state without Chain children loads the neutral default order.
    {
        auto v1=tree.createCopy();
        auto root=v1.getChildWithName("DroneState");
        root.removeChild(root.getChildWithName("DroneSynthPresetLibrary"),nullptr);
        for(int i=root.getNumChildren()-1;i>=0;--i){
            auto droneNode=root.getChild(i);
            if(!droneNode.hasType("Drone"))continue;
            auto chain=droneNode.getChildWithName("Chain");
            if(chain.isValid())droneNode.removeChild(chain,nullptr);
            auto freeze=droneNode.getChildWithName("Freeze");
            if(freeze.isValid())droneNode.removeChild(freeze,nullptr);
            droneNode.removeProperty("signalChain",nullptr);
            droneNode.removeProperty("fxStateMask",nullptr);
        }
        root.setProperty("version",1,nullptr);
        juce::MemoryBlock legacyBlock;p->copyXmlToBinary(*v1.createXml(),legacyBlock);
        auto legacy=makeProcessor("restore-v1");
        pump(*legacy);
        legacy->setStateInformation(legacyBlock.getData(),static_cast<int>(legacyBlock.getSize()));
        pump(*legacy);
        const auto state=snapshot(*legacy);
        bool allDefault=state["drones"].size()==10;
        for(int id=0;id<state["drones"].size();++id){
            const auto d=state["drones"][id];
            allDefault=allDefault&&d["signalChain"].toString()==defaultOrderText
                &&d["chain"]["order"].toString()==defaultOrderText
                &&static_cast<int>(d["fxMask"])==0;
        }
        check(allDefault,"Older v1 drone state without Chain loads the neutral canonical default order");
    }
    // Neutral default chain is exact wet==dry bypass; enabling an effect on it
    // processes the bus and disabling returns exact bypass.
    auto renderDefault=[&](bool eqEnabled,double& wetDryDifference,double& energy){
        auto bank=std::make_unique<aion::DroneBank>();
        auto settings=droneBusBase(0);
        settings[0].fx.equalizer.enabled=eqEnabled;
        if(eqEnabled){
            settings[0].fx.equalizer.values=aion::eqDefaults();
            settings[0].fx.equalizer.values[2]=24.0f;
        }
        settings[0].fx.revision=1;
        bank->messageSettings()=settings;
        bank->publishMessageSettings();
        bank->prepare(8000.0);
        bank->beginBlock();
        wetDryDifference=0;energy=0;
        std::uint64_t frame=0;
        for(unsigned n=0;n<4u*static_cast<unsigned>(block);++n,++frame){
            float dryLeft[aion::droneCapacity]{},dryRight[aion::droneCapacity]{};
            float wetLeft[aion::droneCapacity]{},wetRight[aion::droneCapacity]{};
            (void)bank->renderWithStems(frame,1u,dryLeft,dryRight,wetLeft,wetRight);
            wetDryDifference+=std::abs(static_cast<double>(wetLeft[0])-dryLeft[0])
                +std::abs(static_cast<double>(wetRight[0])-dryRight[0]);
            energy+=std::abs(static_cast<double>(dryLeft[0]))+std::abs(static_cast<double>(dryRight[0]));
        }
    };
    double neutralDifference=0,neutralEnergy=0,wetDifference=0,wetEnergy=0;
    renderDefault(false,neutralDifference,neutralEnergy);
    renderDefault(true,wetDifference,wetEnergy);
    check(neutralEnergy>1e-6&&neutralDifference==0,
          "Neutral default drone chain keeps exact wet==dry bypass");
    check(wetEnergy>1e-6&&wetDifference>1e-5&&wetDifference!=neutralDifference,
          "Effect enabled through the default chain processes audible wet output");
    // A neutral canonical chain must stay on the original direct voice-sum path
    // (bit-identical to explicit empty), not merely wet==dry inside the bus.
    auto renderNeutralChain=[&](bool canonical,std::vector<float>& output){
        auto bank=std::make_unique<aion::DroneBank>();
        auto settings=droneBusBase(0);
        settings[1]=settings[0];
        settings[1].detune=27.0f;settings[1].volume=0.31f;settings[1].pan=-0.6f;
        settings[1].steps[0]=0.7f;settings[1].steps[2]=0.3f;
        if(!canonical){
            settings[0].fx.chain=aion::SignalChain{{},0};
            settings[1].fx.chain=aion::SignalChain{{},0};
        }
        settings[0].fx.revision=settings[1].fx.revision=1;
        bank->messageSettings()=settings;
        bank->publishMessageSettings();
        bank->prepare(8000.0);
        bank->beginBlock();
        output.clear();
        for(unsigned n=0;n<8u*static_cast<unsigned>(block);++n){
            const auto sample=bank->render(n);
            output.push_back(sample.left);output.push_back(sample.right);
        }
    };
    std::vector<float> canonicalNeutral,explicitEmpty;
    renderNeutralChain(true,canonicalNeutral);
    renderNeutralChain(false,explicitEmpty);
    check(!canonicalNeutral.empty()&&canonicalNeutral==explicitEmpty,
          "Neutral canonical chain stays bit-identical to explicit empty direct-sum output");
    recoveryDirectory.deleteRecursively();
}

static void dronePercussionProcessorTests(int block) {
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-drone-percussion-"+juce::Uuid().toString());
    auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    constexpr double rate=48000.0;
    p->setPlayConfigDetails(2,2,static_cast<int>(rate),block);
    p->prepareToPlay(static_cast<int>(rate),block);
    juce::AudioBuffer<float> audio(2,block);
    juce::MidiBuffer midi;
    auto pump=[&]{audio.clear();p->processBlock(audio,midi);midi.clear();};
    auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    pump();
    auto state=snap();
    auto req=[&](juce::var r){
        r.getDynamicObject()->setProperty("generation",state["generation"]);
        r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({r});
    };
    auto command=[&](const char* json){return req(juce::JSON::parse(json));};
    auto droneState=[&](int id){return snap()["drones"][id];};
    auto param=[&](int id,const char* key,const juce::var& value){
        auto* edit=new juce::DynamicObject;
        edit->setProperty("operation","drone");edit->setProperty("action","param");
        edit->setProperty("id",id);edit->setProperty("key",key);edit->setProperty("value",value);
        return req(juce::var(edit));
    };
    auto blockEnergy=[&]{
        double energy=0;
        for(int c=0;c<2;++c)for(int i=0;i<block;++i)
            energy+=std::abs(static_cast<double>(audio.getSample(c,i)));
        return energy;
    };
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"]),
          "Percussion test sync off");
    check(static_cast<bool>(param(0,"stepsCount",1)["ok"]),"Percussion single-step length");
    check(static_cast<bool>(param(0,"rate",32)["ok"]),"Percussion step rate");
    check(static_cast<bool>(param(0,"volume",1)["ok"]),"Percussion volume");
    check(static_cast<bool>(param(0,"pan",0)["ok"]),"Percussion centre pan");
    check(static_cast<bool>(param(0,"variation",0)["ok"]),"Percussion zero variation");
    check(static_cast<bool>(param(0,"ampDecay",0.12)["ok"]),"Percussion short decay");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"pitch","value":0.5})")["ok"]),
          "Percussion step pitch");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"gate","value":1})")["ok"]),
          "Percussion step gate");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"velocity","value":1})")["ok"]),
          "Percussion step velocity");
    const struct { const char* name; int id; } models[]={{"kick",1},{"snare",2},{"metallic",3},{"natural",5}};
    for(const auto& entry:models){
        auto reply=param(0,"model",juce::String(entry.name));
        check(static_cast<bool>(reply["ok"])&&int(droneState(0)["params"]["model"])==entry.id,
              "Drone percussion model selected through shared drone param request");
        check(static_cast<bool>(command(R"({"operation":"drone","action":"play","id":0})")["ok"]),
              "Percussion drone play accepted");
        const auto beforeOps=operations;
        double energy=0;float peak=0;bool finite=true;
        watching=true;
        for(int n=0;n<64;++n){
            pump();energy+=blockEnergy();
            for(int c=0;c<2;++c)for(int i=0;i<block;++i){
                const float sample=audio.getSample(c,i);
                finite=finite&&std::isfinite(sample);peak=std::max(peak,std::abs(sample));
            }
        }
        watching=false;
        check(operations==beforeOps,"Percussion production callback has zero allocation/free");
        check(finite&&energy>1e-4&&peak>1e-5f&&peak<1.5f,"Percussion DroneId 0 renders bounded audible PCM");
        check(static_cast<bool>(command(R"({"operation":"drone","action":"stop","id":0})")["ok"]),
              "Percussion drone stop accepted");
        bool released=false;
        for(int n=0;n<512;++n){
            pump();
            if(AionDroneProcessorTestAccess::droneBank(*p).activeVoices(0)==0){released=true;break;}
        }
        check(released,"Percussion percussion voices release after stop without stuck notes");
        for(int n=0;n<4;++n)pump();
        check(blockEnergy()==0.0,"Stopped percussion drone reaches exact silence");
    }
    // Complete copy transfers every percussion parameter without aliasing.
    check(static_cast<bool>(param(0,"model","snare")["ok"]),"Percussion copy source model");
    const struct { const char* key; double value; } settings[]={
        {"strike",0.83},{"pitchAmount",7.0},{"pitchDecay",0.021},{"ampDecay",0.17},
        {"tone",0.42},{"brightness",0.63},{"variation",0.37},{"modal",0.71}};
    for(const auto& entry:settings)
        check(static_cast<bool>(param(0,entry.key,entry.value)["ok"]),"Percussion parameter accepted");
    const auto beforeInvalid=droneState(0);
    for(const auto& entry:std::initializer_list<std::pair<const char*,juce::var>>{
        {"model",juce::String("bogus")},{"model",9},{"strike",2.0},{"pitchAmount",-1.0},
        {"pitchDecay",0.0},{"ampDecay",9.0},{"tone",1.5},{"brightness",-0.1},
        {"variation",2.0},{"modal",juce::String("NaN")}}){
        check(!static_cast<bool>(param(0,entry.first,entry.second)["ok"]),
              "Malformed percussion parameter rejected");
    }
    check(juce::JSON::toString(beforeInvalid,false)==juce::JSON::toString(droneState(0),false),
          "Rejected percussion edits preserve previous drone state");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"copy","id":0,"target":1})")["ok"]),
          "Percussion complete copy accepted");
    const auto sourceParams=droneState(0)["params"],copiedParams=droneState(1)["params"];
    for(const auto& entry:settings)
        check(std::abs(double(sourceParams[entry.key])-double(copiedParams[entry.key]))<1e-9,
              "Complete copy transfers percussion parameters");
    check(int(copiedParams["model"])==int(sourceParams["model"]),"Complete copy keeps percussion model");
    check(static_cast<bool>(param(1,"model","kick")["ok"]),"Copied percussion drone remains editable");
    check(int(droneState(0)["params"]["model"])==2,"Percussion copy does not alias source model");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"clear","id":0})")["ok"]),
          "Percussion clear accepted");
    check(int(droneState(0)["params"]["model"])==2
          &&std::abs(double(droneState(0)["params"]["strike"])-0.83)<1e-5,
          "Non-destructive clear retains percussion model and parameters");
    // Versioned state roundtrip, older v4 compatibility and malformed rejection.
    const auto savedSnapshot=snap();
    juce::MemoryBlock saved;p->getStateInformation(saved);
    auto xml=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    check(xml!=nullptr,"Percussion drone state is XML");
    auto tree=juce::ValueTree::fromXml(*xml);
    check(tree.getChildWithName("DroneState").getProperty("version").toString()=="7"
          &&std::abs(double(tree.getChildWithName("DroneState").getChild(0).getProperty("strike"))-0.83)<1e-5
          &&tree.getChildWithName("DroneState").getChild(0).hasProperty("model"),
          "DroneState v7 persists percussion model and parameters");
    auto restored=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    restored->setPlayConfigDetails(2,2,static_cast<int>(rate),block);
    restored->prepareToPlay(static_cast<int>(rate),block);
    juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;
    auto pumpRestored=[&]{restoredAudio.clear();restored->processBlock(restoredAudio,restoredMidi);restoredMidi.clear();};
    pumpRestored();
    restored->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    pumpRestored();
    const auto restoredSnapshot=restored->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
    check(juce::JSON::toString(savedSnapshot["drones"],false)
          ==juce::JSON::toString(restoredSnapshot["drones"],false),
          "Percussion state roundtrips exactly");
    auto v4=tree.createCopy();
    v4.getChildWithName("DroneState").setProperty("version",4,nullptr);
    for(int i=0;i<v4.getChildWithName("DroneState").getNumChildren();++i){
        auto droneNode=v4.getChildWithName("DroneState").getChild(i);
        if(!droneNode.hasType("Drone"))continue;
        for(const char* key:{"model","strike","pitchAmount","pitchDecay","ampDecay","tone","brightness","variation","modal","textureMorph","textureMotion","textureGrain"})
            droneNode.removeProperty(key,nullptr);
    }
    juce::MemoryBlock v4Block;restored->copyXmlToBinary(*v4.createXml(),v4Block);
    auto legacy=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    legacy->setPlayConfigDetails(2,2,static_cast<int>(rate),block);
    legacy->prepareToPlay(static_cast<int>(rate),block);
    juce::AudioBuffer<float> legacyAudio(2,block);juce::MidiBuffer legacyMidi;
    auto pumpLegacy=[&]{legacyAudio.clear();legacy->processBlock(legacyAudio,legacyMidi);legacyMidi.clear();};
    pumpLegacy();
    legacy->setStateInformation(v4Block.getData(),static_cast<int>(v4Block.getSize()));
    pumpLegacy();
    const auto legacySnapshot=legacy->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
    check(int(legacySnapshot["drones"][0]["params"]["model"])==0
          &&std::abs(double(legacySnapshot["drones"][0]["params"]["strike"])-0.55)<1e-5
          &&std::abs(double(legacySnapshot["drones"][0]["params"]["ampDecay"])-0.4)<1e-5,
          "Older DroneState v4 loads neutral analog percussion defaults");
    auto bad=tree.createCopy();
    bad.getChildWithName("DroneState").getChild(0).setProperty("model","bogus",nullptr);
    juce::MemoryBlock badBlock;p->copyXmlToBinary(*bad.createXml(),badBlock);
    const auto beforeBad=snap();
    p->setStateInformation(badBlock.getData(),static_cast<int>(badBlock.getSize()));
    pump();
    check(juce::JSON::toString(beforeBad["drones"],false)
          ==juce::JSON::toString(snap()["drones"],false),
          "Malformed percussion state rejects and preserves the previous bank");
    auto badRange=tree.createCopy();
    badRange.getChildWithName("DroneState").getChild(0).setProperty("modal",2.0,nullptr);
    juce::MemoryBlock badRangeBlock;p->copyXmlToBinary(*badRange.createXml(),badRangeBlock);
    p->setStateInformation(badRangeBlock.getData(),static_cast<int>(badRangeBlock.getSize()));
    pump();
    check(juce::JSON::toString(beforeBad["drones"],false)
          ==juce::JSON::toString(snap()["drones"],false),
          "Out-of-range percussion state rejects and preserves the previous bank");
    std::cout<<"PASS: dedicated drone percussion models, CLI params, copy, state v5 and realtime ownership at "
             <<block<<"\n";
}

static void droneTextureProcessorTests(int block) {
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-drone-texture-"+juce::Uuid().toString());
    auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    constexpr double rate=48000.0;
    p->setPlayConfigDetails(2,2,static_cast<int>(rate),block);
    p->prepareToPlay(static_cast<int>(rate),block);
    juce::AudioBuffer<float> audio(2,block);
    juce::MidiBuffer midi;
    auto pump=[&]{audio.clear();p->processBlock(audio,midi);midi.clear();};
    auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    pump();
    auto state=snap();
    auto req=[&](juce::var r){
        r.getDynamicObject()->setProperty("generation",state["generation"]);
        r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({r});
    };
    auto command=[&](const char* json){return req(juce::JSON::parse(json));};
    auto droneState=[&](int id){return snap()["drones"][id];};
    auto param=[&](int id,const char* key,const juce::var& value){
        auto* edit=new juce::DynamicObject;
        edit->setProperty("operation","drone");edit->setProperty("action","param");
        edit->setProperty("id",id);edit->setProperty("key",key);edit->setProperty("value",value);
        return req(juce::var(edit));
    };
    auto blockEnergy=[&]{
        double energy=0;
        for(int c=0;c<2;++c)for(int i=0;i<block;++i)
            energy+=std::abs(static_cast<double>(audio.getSample(c,i)));
        return energy;
    };
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"]),
          "Texture test sync off");
    check(static_cast<bool>(param(0,"stepsCount",1)["ok"]),"Texture single-step length");
    check(static_cast<bool>(param(0,"rate",32)["ok"]),"Texture step rate");
    check(static_cast<bool>(param(0,"volume",1)["ok"]),"Texture volume");
    check(static_cast<bool>(param(0,"pan",0)["ok"]),"Texture centre pan");
    check(static_cast<bool>(param(0,"variation",0)["ok"]),"Texture zero variation");
    check(static_cast<bool>(param(0,"attack",0.01)["ok"]),"Texture short attack");
    check(static_cast<bool>(param(0,"release",0.05)["ok"]),"Texture release");
    check(static_cast<bool>(param(0,"textureMorph",0.42)["ok"]),"Texture morph parameter");
    check(static_cast<bool>(param(0,"textureMotion",0.73)["ok"]),"Texture motion parameter");
    check(static_cast<bool>(param(0,"textureGrain",0.31)["ok"]),"Texture grain parameter");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"pitch","value":0.5})")["ok"]),
          "Texture step pitch");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"gate","value":1})")["ok"]),
          "Texture step gate");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"velocity","value":1})")["ok"]),
          "Texture step velocity");
    check(static_cast<bool>(param(0,"model","texture")["ok"])&&int(droneState(0)["params"]["model"])==4,
          "Texture model selected through shared drone param request");
    const auto beforeOps=operations;
    check(static_cast<bool>(command(R"({"operation":"drone","action":"play","id":0})")["ok"]),
          "Texture drone play accepted");
    double energy=0;float peak=0;bool finite=true;
    watching=true;
    for(int n=0;n<64;++n){
        pump();energy+=blockEnergy();
        for(int c=0;c<2;++c)for(int i=0;i<block;++i){
            const float sample=audio.getSample(c,i);
            finite=finite&&std::isfinite(sample);peak=std::max(peak,std::abs(sample));
        }
    }
    watching=false;
    check(operations==beforeOps,"Texture production callback has zero allocation/free");
    check(finite&&energy>1e-4&&peak>1e-5f&&peak<1.5f,"Texture DroneId 0 renders bounded audible PCM");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"stop","id":0})")["ok"]),
          "Texture drone stop accepted");
    bool released=false;
    for(int n=0;n<512;++n){
        pump();
        if(AionDroneProcessorTestAccess::droneBank(*p).activeVoices(0)==0){released=true;break;}
    }
    check(released,"Texture voices release after stop without stuck notes");
    for(int n=0;n<4;++n)pump();
    check(blockEnergy()==0.0,"Stopped texture drone reaches exact silence");
    // Complete copy transfers the texture model and all appended parameters.
    check(static_cast<bool>(command(R"({"operation":"drone","action":"copy","id":0,"target":1})")["ok"]),
          "Texture complete copy accepted");
    const auto sourceParams=droneState(0)["params"],copiedParams=droneState(1)["params"];
    for(const char* key:{"textureMorph","textureMotion","textureGrain"})
        check(std::abs(double(sourceParams[key])-double(copiedParams[key]))<1e-9,
              "Complete copy transfers texture parameters");
    check(int(copiedParams["model"])==4,"Complete copy keeps texture model");
    check(static_cast<bool>(param(1,"textureMorph",0.20)["ok"]),"Copied texture drone remains editable");
    check(std::abs(double(droneState(0)["params"]["textureMorph"])-0.42)<1e-6,
          "Texture copy does not alias source parameters");
    const auto beforeInvalid=droneState(0);
    for(const auto& entry:std::initializer_list<std::pair<const char*,juce::var>>{
        {"model",juce::String("bogus")},{"model",6},
        {"textureMorph",-0.1},{"textureMorph",2.0},{"textureMotion",1.5},
        {"textureGrain",juce::String("NaN")}}){
        check(!static_cast<bool>(param(0,entry.first,entry.second)["ok"]),
              "Malformed texture parameter rejected");
    }
    check(juce::JSON::toString(beforeInvalid,false)==juce::JSON::toString(droneState(0),false),
          "Rejected texture edits preserve previous drone state");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"clear","id":0})")["ok"]),
          "Texture clear accepted");
    check(int(droneState(0)["params"]["model"])==4
          &&std::abs(double(droneState(0)["params"]["textureMorph"])-0.42)<1e-5
          &&std::abs(double(droneState(0)["params"]["textureGrain"])-0.31)<1e-5,
          "Non-destructive clear retains texture model and parameters");
    // Versioned state roundtrip, older v5 compatibility and malformed rejection.
    const auto savedSnapshot=snap();
    juce::MemoryBlock saved;p->getStateInformation(saved);
    auto xml=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    check(xml!=nullptr,"Texture drone state is XML");
    auto tree=juce::ValueTree::fromXml(*xml);
    const auto rootNode=tree.getChildWithName("DroneState");
    check(rootNode.getProperty("version").toString()=="7"
          &&std::abs(double(rootNode.getChild(0).getProperty("textureMorph"))-0.42)<1e-5
          &&std::abs(double(rootNode.getChild(0).getProperty("textureMotion"))-0.73)<1e-5
          &&rootNode.getChild(0).hasProperty("textureGrain"),
          "DroneState v7 persists texture model and parameters");
    auto restored=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    restored->setPlayConfigDetails(2,2,static_cast<int>(rate),block);
    restored->prepareToPlay(static_cast<int>(rate),block);
    juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;
    auto pumpRestored=[&]{restoredAudio.clear();restored->processBlock(restoredAudio,restoredMidi);restoredMidi.clear();};
    pumpRestored();
    restored->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    pumpRestored();
    const auto restoredSnapshot=restored->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
    check(juce::JSON::toString(savedSnapshot["drones"],false)
          ==juce::JSON::toString(restoredSnapshot["drones"],false),
          "Texture state roundtrips exactly");
    auto v5=tree.createCopy();
    v5.getChildWithName("DroneState").setProperty("version",5,nullptr);
    for(int i=0;i<v5.getChildWithName("DroneState").getNumChildren();++i){
        auto droneNode=v5.getChildWithName("DroneState").getChild(i);
        if(!droneNode.hasType("Drone"))continue;
        droneNode.setProperty("model",0,nullptr);
        for(const char* key:{"textureMorph","textureMotion","textureGrain"})
            droneNode.removeProperty(key,nullptr);
    }
    juce::MemoryBlock v5Block;restored->copyXmlToBinary(*v5.createXml(),v5Block);
    auto legacy=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    legacy->setPlayConfigDetails(2,2,static_cast<int>(rate),block);
    legacy->prepareToPlay(static_cast<int>(rate),block);
    juce::AudioBuffer<float> legacyAudio(2,block);juce::MidiBuffer legacyMidi;
    auto pumpLegacy=[&]{legacyAudio.clear();legacy->processBlock(legacyAudio,legacyMidi);legacyMidi.clear();};
    pumpLegacy();
    legacy->setStateInformation(v5Block.getData(),static_cast<int>(v5Block.getSize()));
    pumpLegacy();
    const auto legacySnapshot=legacy->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
    const auto legacyParams=legacySnapshot["drones"][0]["params"];
    check(int(legacyParams["model"])==0
          &&std::abs(double(legacyParams["textureMorph"])-0.35)<1e-5
          &&std::abs(double(legacyParams["textureMotion"])-0.30)<1e-5
          &&std::abs(double(legacyParams["textureGrain"])-0.45)<1e-5,
          "Older DroneState v5 loads neutral analog and texture defaults");
    auto bad=tree.createCopy();
    bad.getChildWithName("DroneState").getChild(0).setProperty("model","bogus",nullptr);
    juce::MemoryBlock badBlock;p->copyXmlToBinary(*bad.createXml(),badBlock);
    const auto beforeBad=snap();
    p->setStateInformation(badBlock.getData(),static_cast<int>(badBlock.getSize()));
    pump();
    check(juce::JSON::toString(beforeBad["drones"],false)
          ==juce::JSON::toString(snap()["drones"],false),
          "Malformed texture model state rejects and preserves the previous bank");
    auto badRange=tree.createCopy();
    badRange.getChildWithName("DroneState").getChild(0).setProperty("textureMotion",2.0,nullptr);
    juce::MemoryBlock badRangeBlock;p->copyXmlToBinary(*badRange.createXml(),badRangeBlock);
    p->setStateInformation(badRangeBlock.getData(),static_cast<int>(badRangeBlock.getSize()));
    pump();
    check(juce::JSON::toString(beforeBad["drones"],false)
          ==juce::JSON::toString(snap()["drones"],false),
          "Out-of-range texture state rejects and preserves the previous bank");
    std::cout<<"PASS: evolving drone texture model, CLI params, copy, state v7 and realtime ownership at "
             <<block<<"\n";
}

static void droneNaturalProcessorTests(int block) {
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-drone-natural-"+juce::Uuid().toString());
    auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    constexpr double rate=48000.0;
    p->setPlayConfigDetails(2,2,static_cast<int>(rate),block);
    p->prepareToPlay(static_cast<int>(rate),block);
    juce::AudioBuffer<float> audio(2,block);
    juce::MidiBuffer midi;
    auto pump=[&]{audio.clear();p->processBlock(audio,midi);midi.clear();};
    auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    pump();
    auto state=snap();
    auto req=[&](juce::var r){
        r.getDynamicObject()->setProperty("generation",state["generation"]);
        r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({r});
    };
    auto command=[&](const char* json){return req(juce::JSON::parse(json));};
    auto droneState=[&](int id){return snap()["drones"][id];};
    auto param=[&](int id,const char* key,const juce::var& value){
        auto* edit=new juce::DynamicObject;
        edit->setProperty("operation","drone");edit->setProperty("action","param");
        edit->setProperty("id",id);edit->setProperty("key",key);edit->setProperty("value",value);
        return req(juce::var(edit));
    };
    auto blockEnergy=[&]{
        double energy=0;
        for(int c=0;c<2;++c)for(int i=0;i<block;++i)
            energy+=std::abs(static_cast<double>(audio.getSample(c,i)));
        return energy;
    };
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"]),
          "Natural test sync off");
    check(static_cast<bool>(param(0,"stepsCount",1)["ok"]),"Natural single-step length");
    check(static_cast<bool>(param(0,"rate",32)["ok"]),"Natural step rate");
    check(static_cast<bool>(param(0,"volume",0.9)["ok"]),"Natural volume");
    check(static_cast<bool>(param(0,"pan",0)["ok"]),"Natural centre pan");
    check(static_cast<bool>(param(0,"variation",0)["ok"]),"Natural zero variation");
    check(static_cast<bool>(param(0,"noiseType",1)["ok"]),"Natural noise type existing control");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"pitch","value":0.5})")["ok"]),
          "Natural step pitch");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"gate","value":1})")["ok"]),
          "Natural step gate");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"velocity","value":1})")["ok"]),
          "Natural step velocity");
    // Append-only model value/alias selection through the shared drone request.
    for(const auto& alias:std::initializer_list<std::pair<const char*,int>>{
            {"natural",5},{"skin",5},{"wood",5},{"5",5}}){
        const auto reply=param(0,"model",juce::String(alias.first));
        check(static_cast<bool>(reply["ok"])&&int(droneState(0)["params"]["model"])==alias.second,
              "Natural model selected through shared drone param request and alias");
    }
    const struct { const char* key; juce::var value; double expected; } settings[]={
        {"strike",0.72,0.72},{"pitchAmount",14.0,14.0},{"pitchDecay",0.028,0.028},
        {"ampDecay",0.32,0.32},{"tone",0.58,0.58},{"brightness",0.64,0.64},
        {"variation",0.27,0.27},{"modal",0.61,0.61},{"noiseMix",0.48,0.48},{"drive",9.0,9.0}};
    for(const auto& entry:settings)
        check(static_cast<bool>(param(0,entry.key,entry.value)["ok"]),"Natural existing percussion parameter accepted");
    const auto beforeInvalid=droneState(0);
    for(const auto& entry:std::initializer_list<std::pair<const char*,juce::var>>{
        {"model",juce::String("bogus")},{"model",6},{"model",-1},
        {"strike",2.0},{"pitchAmount",-1.0},{"modal",juce::String("NaN")},
        {"noiseMix",2.0},{"tone",-0.1}}){
        check(!static_cast<bool>(param(0,entry.first,entry.second)["ok"]),
              "Malformed natural parameter rejected");
    }
    check(juce::JSON::toString(beforeInvalid,false)==juce::JSON::toString(droneState(0),false),
          "Rejected natural edits preserve previous drone state");
    // Real callbacks: bounded audible voice, zero allocation, release to exact silence.
    const auto beforeOps=operations;
    check(static_cast<bool>(command(R"({"operation":"drone","action":"play","id":0})")["ok"]),
          "Natural drone play accepted");
    double energy=0;float peak=0;bool finite=true;
    watching=true;
    for(int n=0;n<64;++n){
        pump();energy+=blockEnergy();
        for(int c=0;c<2;++c)for(int i=0;i<block;++i){
            const float sample=audio.getSample(c,i);
            finite=finite&&std::isfinite(sample);peak=std::max(peak,std::abs(sample));
        }
    }
    watching=false;
    check(operations==beforeOps,"Natural production callback has zero allocation/free");
    check(finite&&energy>1e-4&&peak>1e-5f&&peak<1.5f,"Natural DroneId 0 renders bounded audible PCM");
    // Live model switching keeps the shared voice path bounded and finite.
    check(static_cast<bool>(param(0,"model","kick")["ok"])&&int(droneState(0)["params"]["model"])==1,
          "Natural live model switch to Kick accepted");
    for(int n=0;n<16;++n){pump();finite=finite&&std::isfinite(blockEnergy());}
    check(static_cast<bool>(param(0,"model","natural")["ok"])&&int(droneState(0)["params"]["model"])==5,
          "Natural live model switch back accepted");
    for(int n=0;n<16;++n){pump();finite=finite&&std::isfinite(blockEnergy());}
    check(finite,"Natural model switching stays finite");
    // Mute/solo and an enabled shared FX chain keep the natural voice bounded.
    check(static_cast<bool>(command(R"({"operation":"drone","action":"mute","id":0,"value":true})")["ok"]),
          "Natural mute accepted");
    for(int n=0;n<8;++n)pump();
    check(blockEnergy()==0.0,"Muted natural drone is silent");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"mute","id":0,"value":false})")["ok"]),
          "Natural unmute accepted");
    double resumeEnergy=0;
    for(int n=0;n<24;++n){pump();resumeEnergy+=blockEnergy();}
    check(resumeEnergy>0.0,"Unmuted natural drone resumes audio");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"solo","id":0,"value":true})")["ok"]),
          "Natural solo accepted");
    double soloEnergy=0;
    for(int n=0;n<24;++n){pump();soloEnergy+=blockEnergy();}
    check(soloEnergy>0.0,"Soloed natural drone remains audible");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"solo","id":0,"value":false})")["ok"]),
          "Natural solo release accepted");
    juce::Array<juce::var> eqValues;
    for(const float value:aion::eqDefaults())eqValues.add(value);
    eqValues.set(2,juce::var(18.0));
    auto* eqEdit=new juce::DynamicObject();
    eqEdit->setProperty("operation","drone");eqEdit->setProperty("action","chainSet");eqEdit->setProperty("id",0);
    eqEdit->setProperty("order","Q");eqEdit->setProperty("effect","equalizer");
    eqEdit->setProperty("enabled",true);eqEdit->setProperty("values",juce::var(eqValues));
    check(static_cast<bool>(req(juce::var(eqEdit))["ok"]),"Natural shared EQ FX chain accepted");
    pump();
    const auto preFxEnergy=blockEnergy();
    pump();
    check(std::isfinite(preFxEnergy)&&blockEnergy()>=0.0,"Natural shared FX chain renders bounded audio");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"chainReset","id":0})")["ok"]),
          "Natural shared FX chain reset accepted");
    pump();pump();
    check(static_cast<bool>(command(R"({"operation":"drone","action":"stop","id":0})")["ok"]),
          "Natural drone stop accepted");
    bool released=false;
    for(int n=0;n<512;++n){
        pump();
        if(AionDroneProcessorTestAccess::droneBank(*p).activeVoices(0)==0){released=true;break;}
    }
    check(released,"Natural voices release after stop without stuck notes");
    for(int n=0;n<4;++n)pump();
    check(blockEnergy()==0.0,"Stopped natural drone reaches exact silence");
    // Non-destructive clear, complete copy and editable note grid.
    check(static_cast<bool>(command(R"({"operation":"drone","action":"generate","id":0,"rhythm":"Fill","seed":17})")["ok"]),
          "Natural note generation accepted");
    const auto generatedSteps=droneState(0)["steps"];
    check(static_cast<bool>(command(R"({"operation":"drone","action":"clear","id":0})")["ok"]),
          "Natural clear accepted");
    const auto cleared=droneState(0);
    check(int(cleared["params"]["model"])==5
          &&std::abs(double(cleared["params"]["strike"])-0.72)<1e-5
          &&std::abs(double(cleared["params"]["modal"])-0.61)<1e-5
          &&juce::JSON::toString(cleared["steps"],false)==juce::JSON::toString(generatedSteps,false),
          "Non-destructive clear retains natural model, parameters and notes");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"copy","id":0,"target":1})")["ok"]),
          "Natural complete copy accepted");
    const auto sourceParams=droneState(0)["params"],copiedParams=droneState(1)["params"];
    for(const auto& entry:settings)
        check(std::abs(double(sourceParams[entry.key])-double(copiedParams[entry.key]))<1e-9,
              "Complete copy transfers natural parameters");
    check(int(copiedParams["model"])==5,"Complete copy keeps natural model");
    check(static_cast<bool>(param(1,"model","wood")["ok"])&&int(droneState(1)["params"]["model"])==5,
          "Copied natural drone remains editable");
    check(static_cast<bool>(param(1,"modal",0.2)["ok"]),"Copied natural drone parameter edit accepted");
    check(int(droneState(0)["params"]["model"])==5
          &&std::abs(double(droneState(0)["params"]["modal"])-0.61)<1e-5
          &&std::abs(double(droneState(1)["params"]["modal"])-0.2)<1e-5,
          "Natural copy does not alias source parameters");
    // Versioned state roundtrip, older v6 compatibility and malformed rejection.
    const auto savedSnapshot=snap();
    juce::MemoryBlock saved;p->getStateInformation(saved);
    auto xml=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    check(xml!=nullptr,"Natural drone state is XML");
    auto tree=juce::ValueTree::fromXml(*xml);
    const auto rootNode=tree.getChildWithName("DroneState");
    check(rootNode.getProperty("version").toString()=="7"
          &&rootNode.getChild(0).getProperty("model").toString()=="5"
          &&std::abs(double(rootNode.getChild(0).getProperty("strike"))-0.72)<1e-5
          &&std::abs(double(rootNode.getChild(0).getProperty("modal"))-0.61)<1e-5,
          "DroneState v7 persists natural model and existing percussion parameters");
    auto restored=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    restored->setPlayConfigDetails(2,2,static_cast<int>(rate),block);
    restored->prepareToPlay(static_cast<int>(rate),block);
    juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;
    auto pumpRestored=[&]{restoredAudio.clear();restored->processBlock(restoredAudio,restoredMidi);restoredMidi.clear();};
    pumpRestored();
    restored->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    pumpRestored();
    const auto restoredSnapshot=restored->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
    check(juce::JSON::toString(savedSnapshot["drones"],false)
          ==juce::JSON::toString(restoredSnapshot["drones"],false),
          "Natural state roundtrips exactly");
    auto v6=tree.createCopy();
    v6.getChildWithName("DroneState").setProperty("version",6,nullptr);
    auto v6Drone=v6.getChildWithName("DroneState").getChild(0);
    v6Drone.setProperty("model",4,nullptr);
    v6Drone.setProperty("textureMorph",0.42,nullptr);
    v6Drone.setProperty("textureMotion",0.73,nullptr);
    v6Drone.setProperty("textureGrain",0.31,nullptr);
    juce::MemoryBlock v6Block;restored->copyXmlToBinary(*v6.createXml(),v6Block);
    auto legacy=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    legacy->setPlayConfigDetails(2,2,static_cast<int>(rate),block);
    legacy->prepareToPlay(static_cast<int>(rate),block);
    juce::AudioBuffer<float> legacyAudio(2,block);juce::MidiBuffer legacyMidi;
    auto pumpLegacy=[&]{legacyAudio.clear();legacy->processBlock(legacyAudio,legacyMidi);legacyMidi.clear();};
    pumpLegacy();
    legacy->setStateInformation(v6Block.getData(),static_cast<int>(v6Block.getSize()));
    pumpLegacy();
    const auto legacySnapshot=legacy->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
    const auto legacyParams=legacySnapshot["drones"][0]["params"];
    check(int(legacyParams["model"])==4
          &&std::abs(double(legacyParams["textureMorph"])-0.42)<1e-5
          &&std::abs(double(legacyParams["textureMotion"])-0.73)<1e-5
          &&std::abs(double(legacyParams["ampDecay"])-0.32)<1e-5,
          "Older DroneState v6 loads unchanged texture/percussion defaults");
    auto bad=tree.createCopy();
    bad.getChildWithName("DroneState").getChild(0).setProperty("model","bogus",nullptr);
    juce::MemoryBlock badBlock;p->copyXmlToBinary(*bad.createXml(),badBlock);
    const auto beforeBad=snap();
    p->setStateInformation(badBlock.getData(),static_cast<int>(badBlock.getSize()));
    pump();
    check(juce::JSON::toString(beforeBad["drones"],false)
          ==juce::JSON::toString(snap()["drones"],false),
          "Malformed natural model state rejects and preserves the previous bank");
    auto badRange=tree.createCopy();
    badRange.getChildWithName("DroneState").getChild(0).setProperty("model",6,nullptr);
    juce::MemoryBlock badRangeBlock;p->copyXmlToBinary(*badRange.createXml(),badRangeBlock);
    p->setStateInformation(badRangeBlock.getData(),static_cast<int>(badRangeBlock.getSize()));
    pump();
    check(juce::JSON::toString(beforeBad["drones"],false)
          ==juce::JSON::toString(snap()["drones"],false),
          "Out-of-range natural model state rejects and preserves the previous bank");
    std::cout<<"PASS: natural drone skin/wood model, CLI params, copy, clear, mute/solo/FX, state v7 and realtime ownership at "
             <<block<<"\n";
}

// Native drone A Arp through the production drone request, chainSet/preset
// paths, DroneState persistence and callback ownership. No visible UI changes.
static void droneArpProcessorTests(int block) {
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-drone-arp-"+juce::Uuid().toString());
    juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
    auto makeProcessor=[&](const char* tag){
        auto q=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},
            recoveryDirectory.getChildFile(tag));
        q->setPlayConfigDetails(2,2,8000,block);
        q->prepareToPlay(8000,block);
        return q;
    };
    auto pump=[&](AionProcessor& q){audio.clear();q.processBlock(audio,midi);midi.clear();};
    auto snapshot=[&](AionProcessor& q){return q.request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto send=[&](AionProcessor& q,juce::var r){
        const auto state=snapshot(q);
        r.getDynamicObject()->setProperty("generation",state["generation"]);
        r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return q.request({r});
    };
    auto command=[&](AionProcessor& q,const char* json){return send(q,juce::JSON::parse(json));};
    auto droneState=[&](AionProcessor& q,int id){return snapshot(q)["drones"][id];};
    auto blockEnergy=[&](const juce::AudioBuffer<float>& buffer){
        double energy=0;
        for(int c=0;c<2;++c)for(int i=0;i<block;++i)
            energy+=std::abs(static_cast<double>(buffer.getSample(c,i)));
        return energy;
    };
    auto valuesCommand=[&](AionProcessor& q,const std::vector<double>& values,bool enabled=true){
        auto* edit=new juce::DynamicObject;
        edit->setProperty("operation","drone");edit->setProperty("action","chainSet");
        edit->setProperty("id",0);edit->setProperty("effect","arp");
        edit->setProperty("enabled",enabled);
        juce::Array<juce::var> list;for(const double value:values)list.add(value);
        edit->setProperty("values",juce::var(list));
        return send(q,juce::var(edit));
    };
    auto p=makeProcessor("main");
    pump(*p);
    const auto fresh=droneState(*p,0);
    const auto freshArp=fresh["chain"]["arp"];
    const aion::ArpControlValues defaultArp=aion::arpControlDefaults();
    bool defaultValues=true;
    for(unsigned i=0;i<defaultArp.size();++i)
        defaultValues=defaultValues&&std::abs(double(freshArp["values"][static_cast<int>(i)])-defaultArp[i])<1e-9;
    check(!static_cast<bool>(freshArp["enabled"])&&static_cast<int>(freshArp["preset"])==0
          &&freshArp["voicing"].toString()=="original"&&defaultValues
          &&juce::String::fromUTF8(aion::defaultDroneChain.text().data(),
                static_cast<int>(aion::defaultDroneChain.text().size()))=="QCATFODBVKZG"
          &&static_cast<int>(fresh["fxMask"])==0,
          "Fresh drone chain exposes disabled neutral A Arp metadata without changing default order");
    auto reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"order":"QA","effect":"arp","enabled":true,"preset":"maj-chord"})");
    check(static_cast<bool>(reply["ok"])&&!static_cast<bool>(reply["queued"]),"Drone A chainSet preset accepted live");
    auto state=droneState(*p,0);
    auto presetA=aion::ArpSettings{};aion::applyArpPreset(presetA,1);
    bool presetValues=true;
    for(unsigned i=0;i<presetA.values.size();++i)
        presetValues=presetValues&&std::abs(double(state["chain"]["arp"]["values"][static_cast<int>(i)])-presetA.values[i])<1e-9;
    check(state["signalChain"].toString()=="QA"&&state["chain"]["order"].toString()=="QA"
          &&static_cast<bool>(state["chain"]["arp"]["enabled"])&&static_cast<int>(state["chain"]["arp"]["preset"])==1
          &&state["chain"]["arp"]["voicing"].toString()=="original"&&presetValues
          &&(static_cast<int>(state["fxMask"])&(1<<('A'-'A')))!=0,
          "Drone A enable/preset matches shared ArpSettings and published chain metadata");
    const std::vector<double> manual{0.25,5.0,0.7,0.0,2.0,0.0,1.1,1.2,0.2,0.0,0.5};
    reply=valuesCommand(*p,manual,true);
    check(static_cast<bool>(reply["ok"]),"Drone A manual parameter edit accepted");
    state=droneState(*p,0);
    bool manualValues=true;
    for(unsigned i=0;i<manual.size();++i)
        manualValues=manualValues&&std::abs(double(state["chain"]["arp"]["values"][static_cast<int>(i)])-manual[i])<1e-9;
    check(static_cast<int>(state["chain"]["arp"]["preset"])==0&&manualValues,
          "Drone A manual values clear preset identity and preserve exact controls");
    reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","voicing":"loose"})");
    check(static_cast<bool>(reply["ok"])&&droneState(*p,0)["chain"]["arp"]["voicing"].toString()=="loose",
          "Drone A loose voicing accepted for custom controls");
    const auto beforeReject=droneState(*p,0);
    reply=valuesCommand(*p,std::vector<double>{0.4,2,0.5},true);
    check(!static_cast<bool>(reply["ok"]),"Drone A short value array rejected");
    reply=valuesCommand(*p,std::vector<double>{9.0,2,0.5,0,2,0,1,1,.35,0,.8},true);
    check(!static_cast<bool>(reply["ok"]),"Drone A out-of-range control rejected");
    reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","preset":9})");
    check(!static_cast<bool>(reply["ok"]),"Drone A numeric preset outside shared catalog rejected");
    reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","preset":"No Such Arp"})");
    check(!static_cast<bool>(reply["ok"]),"Drone A unknown preset name rejected");
    reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","preset":""})");
    check(!static_cast<bool>(reply["ok"]),"Drone A empty arp preset string rejected");
    reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","preset":"   "})");
    check(!static_cast<bool>(reply["ok"]),"Drone A blank arp preset string rejected");
    reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","preset":true})");
    check(!static_cast<bool>(reply["ok"]),"Drone A boolean arp preset rejected");
    reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","preset":[]})");
    check(!static_cast<bool>(reply["ok"]),"Drone A array arp preset rejected");
    reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","voicing":"glide"})");
    check(!static_cast<bool>(reply["ok"]),"Drone A unknown voicing rejected");
    reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","preset":"maj-chord","voicing":"loose"})");
    check(!static_cast<bool>(reply["ok"]),"Drone A preset with loose voicing rejected");
    reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","enabled":"yes"})");
    check(!static_cast<bool>(reply["ok"]),"Drone A malformed enabled flag rejected");
    check(juce::JSON::toString(beforeReject,false)==juce::JSON::toString(droneState(*p,0),false),
          "Malformed drone Arp edits reject atomically without state mutation");
    reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","reset":true})");
    state=droneState(*p,0);
    bool resetValues=true;
    for(unsigned i=0;i<defaultArp.size();++i)
        resetValues=resetValues&&std::abs(double(state["chain"]["arp"]["values"][static_cast<int>(i)])-defaultArp[i])<1e-9;
    check(static_cast<bool>(reply["ok"])&&static_cast<bool>(state["chain"]["arp"]["enabled"])
          &&static_cast<int>(state["chain"]["arp"]["preset"])==0
          &&state["chain"]["arp"]["voicing"].toString()=="original"&&resetValues,
          "Drone A reset restores shared defaults while preserving enabled");
    reply=command(*p,R"({"operation":"drone","action":"chainSet","id":0,"order":"AV","effect":"arp","enabled":true,"preset":"min-chord"})");
    state=droneState(*p,0);
    check(static_cast<bool>(reply["ok"])&&state["signalChain"].toString()=="AV"
          &&state["chain"]["order"].toString()=="AV"&&static_cast<int>(state["chain"]["arp"]["preset"])==2
          &&(static_cast<int>(state["fxMask"])&(1<<('A'-'A')))!=0,
          "Drone A renders beside unsupported V metadata in exact chain order");
    const auto beforeChainPreset=juce::JSON::toString(state["chain"]["arp"],false);
    reply=command(*p,R"({"operation":"drone","action":"chainPreset","id":0,"preset":"Vocal Air"})");
    state=droneState(*p,0);
    check(static_cast<bool>(reply["ok"])&&state["signalChain"].toString()=="CQATFODBVKZG"
          &&state["chain"]["order"].toString()=="CQATFODBVKZG"
          &&juce::JSON::toString(state["chain"]["arp"],false)==beforeChainPreset,
          "Factory chain preset preserves drone A Arp settings and exact order");
    check(static_cast<bool>(command(*p,R"({"operation":"drone","action":"chainSet","id":0,"order":"AV"})")["ok"])
          &&droneState(*p,0)["signalChain"].toString()=="AV",
          "Drone chain order restored around enabled Arp");
    pump(*p);
    const auto beforeReload=juce::JSON::toString(droneState(*p,0),false);
    juce::MemoryBlock saved;
    p->getStateInformation(saved);
    auto xml=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    check(xml!=nullptr,"Drone Arp state is XML");
    auto tree=juce::ValueTree::fromXml(*xml);
    const auto root=tree.getChildWithName("DroneState");
    const auto savedChain=root.getChild(0).getChildWithName("Chain");
    check(root.getProperty("version").toString()=="7"&&savedChain.hasProperty("arp")
          &&savedChain.hasProperty("arpEnabled")&&savedChain.getProperty("arpPreset").toString()=="2"
          &&savedChain.getProperty("arpVoicing").toString()=="original",
          "DroneState v7 Chain persists Arp settings with backward-compatible optional fields");
    auto restored=makeProcessor("restore");
    pump(*restored);
    restored->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    pump(*restored);
    check(juce::JSON::toString(droneState(*restored,0),false)==beforeReload,
          "Drone A Arp settings/state roundtrip through host state exactly");
    auto legacy=tree.createCopy();
    auto legacyRoot=legacy.getChildWithName("DroneState");
    for(int i=0;i<legacyRoot.getNumChildren();++i){
        auto node=legacyRoot.getChild(i);
        if(!node.hasType("Drone"))continue;
        auto chain=node.getChildWithName("Chain");
        if(!chain.isValid())continue;
        for(const char* key:{"arp","arpEnabled","arpPreset","arpVoicing"})
            chain.removeProperty(key,nullptr);
        node.setProperty("fxStateMask",0,nullptr);
    }
    juce::MemoryBlock legacyBlock;p->copyXmlToBinary(*legacy.createXml(),legacyBlock);
    auto legacyProcessor=makeProcessor("legacy");
    pump(*legacyProcessor);
    legacyProcessor->setStateInformation(legacyBlock.getData(),static_cast<int>(legacyBlock.getSize()));
    pump(*legacyProcessor);
    const auto legacyDrone=droneState(*legacyProcessor,0);
    const auto legacyArp=legacyDrone["chain"]["arp"];
    bool legacyValues=true;
    for(unsigned i=0;i<defaultArp.size();++i)
        legacyValues=legacyValues&&std::abs(double(legacyArp["values"][static_cast<int>(i)])-defaultArp[i])<1e-9;
    check(legacyDrone["signalChain"].toString()=="AV"&&!static_cast<bool>(legacyArp["enabled"])
          &&static_cast<int>(legacyArp["preset"])==0&&legacyArp["voicing"].toString()=="original"
          &&legacyValues&&static_cast<int>(legacyDrone["fxMask"])==0,
          "Older DroneState without Arp fields loads disabled neutral Arp defaults");
    auto victim=makeProcessor("victim");
    pump(*victim);
    check(static_cast<bool>(command(*victim,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","enabled":true,"preset":"maj-chord"})")["ok"]),
          "Drone Arp victim fixture");
    const auto victimBefore=juce::JSON::toString(snapshot(*victim)["drones"],false);
    auto corrupt=tree.createCopy();
    corrupt.getChildWithName("DroneState").getChild(0).getChildWithName("Chain")
        .setProperty("arpEnabled","maybe",nullptr);
    juce::MemoryBlock corruptBlock;p->copyXmlToBinary(*corrupt.createXml(),corruptBlock);
    victim->setStateInformation(corruptBlock.getData(),static_cast<int>(corruptBlock.getSize()));
    pump(*victim);
    check(juce::JSON::toString(snapshot(*victim)["drones"],false)==victimBefore,
          "Malformed Arp enabled field rejects the state atomically");
    corrupt=tree.createCopy();
    corrupt.getChildWithName("DroneState").getChild(0).getChildWithName("Chain")
        .setProperty("arp","0.4 2",nullptr);
    juce::MemoryBlock corruptValues;p->copyXmlToBinary(*corrupt.createXml(),corruptValues);
    victim->setStateInformation(corruptValues.getData(),static_cast<int>(corruptValues.getSize()));
    pump(*victim);
    check(juce::JSON::toString(snapshot(*victim)["drones"],false)==victimBefore,
          "Malformed Arp values reject the state atomically");
    corrupt=tree.createCopy();
    corrupt.getChildWithName("DroneState").getChild(0).getChildWithName("Chain")
        .setProperty("arpVoicing","glide",nullptr);
    juce::MemoryBlock corruptVoice;p->copyXmlToBinary(*corrupt.createXml(),corruptVoice);
    victim->setStateInformation(corruptVoice.getData(),static_cast<int>(corruptVoice.getSize()));
    pump(*victim);
    check(juce::JSON::toString(snapshot(*victim)["drones"],false)==victimBefore,
          "Malformed Arp voicing rejects the state atomically");
    // Audible production Arp through the drone bus plus zero callback allocation.
    check(static_cast<bool>(command(*p,R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"]),
          "Drone Arp sync off");
    check(static_cast<bool>(command(*p,R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),
          "Drone Arp master gain");
    check(static_cast<bool>(command(*p,R"({"operation":"drone","action":"param","id":0,"key":"volume","value":1})")["ok"]),
          "Drone Arp volume");
    check(static_cast<bool>(command(*p,R"({"operation":"drone","action":"param","id":0,"key":"stepsCount","value":1})")["ok"]),
          "Drone Arp single step");
    check(static_cast<bool>(command(*p,R"({"operation":"drone","action":"step","id":0,"index":0,"field":"gate","value":1})")["ok"]),
          "Drone Arp gate");
    check(static_cast<bool>(command(*p,R"({"operation":"drone","action":"play","id":0})")["ok"]),
          "Drone Arp play");
    for(int n=0;n<4;++n)pump(*p);
    const auto beforeOps=operations;
    double arpEnergy=0;bool finite=true;
    watching=true;
    for(int n=0;n<64;++n){
        pump(*p);
        arpEnergy+=blockEnergy(audio);
        for(int c=0;c<2;++c)for(int i=0;i<block;++i)
            finite=finite&&std::isfinite(audio.getSample(c,i));
    }
    watching=false;
    check(operations==beforeOps,"Active drone Arp production callback has zero allocation/free");
    check(finite&&arpEnergy>1e-4,"Drone Arp renders bounded audible production PCM");
    check(static_cast<bool>(command(*p,R"({"operation":"drone","action":"stop","id":0})")["ok"]),
          "Drone Arp stop");
    // Deterministic Arp prepare failure: chainSet and copy reject an
    // unrenderable enabled A atomically; saved-state restore keeps honest
    // disabled metadata with arpRestoreRefused; accepted edit/copy and reload,
    // recover cleanly.
    {
        auto makeRaw=[&](const char* tag){
            return std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},
                recoveryDirectory.getChildFile(tag));
        };
        auto prepareWithArpFailure=[&](const char* tag,unsigned failedDrone){
            auto q=makeRaw(tag);
            AionDroneProcessorTestAccess::droneBank(*q).injectNextArpPrepareFailureForTest(failedDrone);
            q->setPlayConfigDetails(2,2,8000,block);
            q->prepareToPlay(8000,block);
            return q;
        };
        auto author=makeProcessor("arp-failure-author");
        pump(*author);
        auto reply=command(*author,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","enabled":true,"preset":"maj-chord"})");
        check(static_cast<bool>(reply["ok"]),"Arp failure author enables A with prepared storage");
        pump(*author);
        juce::MemoryBlock savedEnabled;
        author->getStateInformation(savedEnabled);
        auto savedDrone0=droneState(*author,0);
        check(static_cast<bool>(savedDrone0["chain"]["arp"]["enabled"])
              &&savedDrone0["signalChain"].toString().contains("A")
              &&!static_cast<bool>(savedDrone0["arpRestoreRefused"]),
              "Arp failure author state has enabled A without refusal");

        auto unavailable=prepareWithArpFailure("arp-failure-unavailable",0);
        pump(*unavailable);
        check(!AionDroneProcessorTestAccess::droneBank(*unavailable).canRenderArp(0)
              &&AionDroneProcessorTestAccess::droneBank(*unavailable).canRenderArp(1),
              "Injected Arp prepare failure affects only its target drone");
        const auto beforeRejected=juce::JSON::toString(snapshot(*unavailable)["drones"],false);
        reply=command(*unavailable,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","enabled":true,"preset":"maj-chord"})");
        check(!static_cast<bool>(reply["ok"])
              &&reply["error"].toString().containsIgnoreCase("arp")
              &&reply["error"].toString().containsIgnoreCase("fresh audio prepare"),
              "chainSet enabling A on unavailable drone Arp storage rejects explicitly");
        reply=command(*unavailable,R"({"operation":"drone","action":"chainSet","id":0,"order":"QA","effect":"arp","enabled":true,"preset":"maj-chord"})");
        check(!static_cast<bool>(reply["ok"]),
              "chainSet order+enable A rejects atomically when storage is unavailable");
        check(juce::JSON::toString(snapshot(*unavailable)["drones"],false)==beforeRejected,
              "Rejected unavailable A edits leave the drone bank unchanged");
        reply=command(*unavailable,R"({"operation":"drone","action":"chainPreset","id":0,"preset":"Vocal Air"})");
        check(static_cast<bool>(reply["ok"])
              &&!static_cast<bool>(droneState(*unavailable,0)["chain"]["arp"]["enabled"]),
              "Chain preset order-only recall keeps unavailable Arp disabled");

        reply=command(*unavailable,R"({"operation":"drone","action":"chainSet","id":1,"effect":"arp","enabled":true,"preset":"min-chord"})");
        check(static_cast<bool>(reply["ok"]),"Available drone 1 enables Arp storage for copy rejection");
        pump(*unavailable);
        const auto targetBefore=juce::JSON::toString(droneState(*unavailable,0),false);
        reply=command(*unavailable,R"({"operation":"drone","action":"copy","id":1,"target":0})");
        check(!static_cast<bool>(reply["ok"])
              &&reply["error"].toString().containsIgnoreCase("target arp"),
              "Copy to a target with unavailable Arp storage rejects");
        check(juce::JSON::toString(droneState(*unavailable,0),false)==targetBefore,
              "Rejected Arp copy leaves target unchanged");

        // Saved enabled A restored before first prepare keeps its intent, then
        // the failed prepare disables it honestly with arpRestoreRefused.
        auto preRestore=makeRaw("arp-failure-restore");
        AionDroneProcessorTestAccess::droneBank(*preRestore).injectNextArpPrepareFailureForTest(0);
        preRestore->setStateInformation(savedEnabled.getData(),static_cast<int>(savedEnabled.getSize()));
        auto stagedRestore=droneState(*preRestore,0);
        check(static_cast<bool>(stagedRestore["chain"]["arp"]["enabled"])
              &&!static_cast<bool>(stagedRestore["arpRestoreRefused"])
              &&static_cast<int>(stagedRestore["fxMask"])==(1<<('A'-'A')),
              "State restore before prepare keeps saved enabled A for prepare");
        preRestore->setPlayConfigDetails(2,2,8000,block);
        preRestore->prepareToPlay(8000,block);
        pump(*preRestore);
        auto restoredState=droneState(*preRestore,0);
        check(restoredState["signalChain"].toString().contains("A")
              &&!static_cast<bool>(restoredState["chain"]["arp"]["enabled"])
              &&static_cast<bool>(restoredState["arpRestoreRefused"])
              &&static_cast<int>(restoredState["chain"]["arp"]["preset"])==1
              &&static_cast<int>(restoredState["fxMask"])==0
              &&!AionDroneProcessorTestAccess::droneBank(*preRestore).canRenderArp(0),
              "Failed prepare disables restored A with arpRestoreRefused and preserves metadata");
        reply=command(*preRestore,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","enabled":true,"preset":"maj-chord"})");
        check(!static_cast<bool>(reply["ok"])
              &&static_cast<bool>(droneState(*preRestore,0)["arpRestoreRefused"]),
              "Re-enabling A before recovery still rejects and retains refusal");
        reply=command(*preRestore,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","enabled":false})");
        check(static_cast<bool>(reply["ok"])
              &&!static_cast<bool>(droneState(*preRestore,0)["arpRestoreRefused"]),
              "Accepted A edit clears arpRestoreRefused");
        preRestore->prepareToPlay(8000,block);
        reply=command(*preRestore,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","enabled":true,"preset":"maj-chord"})");
        check(static_cast<bool>(reply["ok"])
              &&static_cast<bool>(droneState(*preRestore,0)["chain"]["arp"]["enabled"])
              &&!static_cast<bool>(droneState(*preRestore,0)["arpRestoreRefused"])
              &&AionDroneProcessorTestAccess::droneBank(*preRestore).canRenderArp(0),
              "Fresh prepare recovers Arp storage and allows re-enabling A");
        pump(*preRestore);

        // Host-state/project restore after prepare uses reconcileRestoredDroneEffects:
        // unavailable prepared A disables the restored effect, records refusal and
        // synchronizes fxMask to the published chain instead of persisting the
        // saved enabled-A bit next to arpEnabled=false.
        {
            auto postRestore=prepareWithArpFailure("arp-failure-post-prepare",0);
            pump(*postRestore);
            check(!AionDroneProcessorTestAccess::droneBank(*postRestore).canRenderArp(0),
                  "Post-prepare restore fixture has unavailable Arp storage");
            postRestore->setStateInformation(savedEnabled.getData(),static_cast<int>(savedEnabled.getSize()));
            pump(*postRestore);
            const auto postState=droneState(*postRestore,0);
            bool postPresetValues=true;
            for(unsigned i=0;i<presetA.values.size();++i)
                postPresetValues=postPresetValues
                    &&std::abs(double(postState["chain"]["arp"]["values"][static_cast<int>(i)])-presetA.values[i])<1e-9;
            check(postState["signalChain"].toString()==savedDrone0["signalChain"].toString()
                  &&postState["chain"]["order"].toString()==savedDrone0["chain"]["order"].toString()
                  &&!static_cast<bool>(postState["chain"]["arp"]["enabled"])
                  &&static_cast<bool>(postState["arpRestoreRefused"])
                  &&static_cast<int>(postState["chain"]["arp"]["preset"])==1
                  &&postState["chain"]["arp"]["voicing"].toString()=="original"
                  &&postPresetValues&&static_cast<int>(postState["fxMask"])==0,
                  "Post-prepare restore disables unavailable A, records refusal, preserves metadata and clears the A mask bit");
            juce::MemoryBlock postSaved;
            postRestore->getStateInformation(postSaved);
            auto postXml=postRestore->getXmlFromBinary(postSaved.getData(),static_cast<int>(postSaved.getSize()));
            check(postXml!=nullptr,"Post-prepare refused Arp state is XML");
            auto postTree=juce::ValueTree::fromXml(*postXml);
            const auto postRoot=postTree.getChildWithName("DroneState");
            const auto postDrone=postRoot.getChild(0);
            const auto postChain=postDrone.getChildWithName("Chain");
            check(postChain.getProperty("arpEnabled").toString()=="0"
                  &&postDrone.getProperty("fxStateMask").toString()=="0",
                  "Post-prepare refused Arp saves disabled A and consistent zero fxMask");
            auto consistentReload=makeProcessor("arp-failure-consistent-reload");
            pump(*consistentReload);
            consistentReload->setStateInformation(postSaved.getData(),static_cast<int>(postSaved.getSize()));
            pump(*consistentReload);
            const auto reloadedState=droneState(*consistentReload,0);
            bool reloadedPresetValues=true;
            for(unsigned i=0;i<presetA.values.size();++i)
                reloadedPresetValues=reloadedPresetValues
                    &&std::abs(double(reloadedState["chain"]["arp"]["values"][static_cast<int>(i)])-presetA.values[i])<1e-9;
            check(reloadedState["signalChain"].toString().contains("A")
                  &&!static_cast<bool>(reloadedState["chain"]["arp"]["enabled"])
                  &&!static_cast<bool>(reloadedState["arpRestoreRefused"])
                  &&static_cast<int>(reloadedState["chain"]["arp"]["preset"])==1
                  &&reloadedPresetValues&&static_cast<int>(reloadedState["fxMask"])==0,
                  "Saving refused A then reloading persists disabled A with consistent metadata and no stale mask");
            reply=command(*postRestore,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","enabled":false})");
            check(static_cast<bool>(reply["ok"])
                  &&!static_cast<bool>(droneState(*postRestore,0)["arpRestoreRefused"]),
                  "Accepted post-prepare restore A edit clears arpRestoreRefused");
            postRestore->prepareToPlay(8000,block);
            reply=command(*postRestore,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","enabled":true,"preset":"maj-chord"})");
            check(static_cast<bool>(reply["ok"])
                  &&static_cast<bool>(droneState(*postRestore,0)["chain"]["arp"]["enabled"])
                  &&!static_cast<bool>(droneState(*postRestore,0)["arpRestoreRefused"])
                  &&static_cast<int>(droneState(*postRestore,0)["fxMask"])==(1<<('A'-'A'))
                  &&AionDroneProcessorTestAccess::droneBank(*postRestore).canRenderArp(0),
                  "Fresh prepare after post-prepare refusal recovers Arp storage and re-enables A with the mask bit");
            pump(*postRestore);
        }

        // Copy clears a refused target status as well.
        auto copyClear=makeRaw("arp-failure-copy-clear");
        AionDroneProcessorTestAccess::droneBank(*copyClear).injectNextArpPrepareFailureForTest(0);
        copyClear->setStateInformation(savedEnabled.getData(),static_cast<int>(savedEnabled.getSize()));
        copyClear->setPlayConfigDetails(2,2,8000,block);
        copyClear->prepareToPlay(8000,block);
        pump(*copyClear);
        check(static_cast<bool>(droneState(*copyClear,0)["arpRestoreRefused"]),
              "Copy-clear fixture restores refused Arp");
        reply=command(*copyClear,R"({"operation":"drone","action":"copy","id":2,"target":0})");
        check(static_cast<bool>(reply["ok"])
              &&!static_cast<bool>(droneState(*copyClear,0)["arpRestoreRefused"])
              &&!static_cast<bool>(droneState(*copyClear,0)["chain"]["arp"]["enabled"]),
              "Accepted copy clears target arpRestoreRefused");

        // Reload into a fresh normal processor re-adopts the saved enabled A
        // and clears refusal (reload recovery).
        auto reloaded=makeProcessor("arp-failure-reloaded");
        pump(*reloaded);
        reloaded->setStateInformation(savedEnabled.getData(),static_cast<int>(savedEnabled.getSize()));
        pump(*reloaded);
        check(static_cast<bool>(droneState(*reloaded,0)["chain"]["arp"]["enabled"])
              &&!static_cast<bool>(droneState(*reloaded,0)["arpRestoreRefused"])
              &&static_cast<int>(droneState(*reloaded,0)["fxMask"])==(1<<('A'-'A'))
              &&AionDroneProcessorTestAccess::droneBank(*reloaded).canRenderArp(0),
              "Reload with available Arp storage adopts enabled A and clears refusal");
    }
    // Production audible live tempo and original/loose voicing edits through
    // the shared drone request and real Engine callback in lockstep pairs.
    {
        auto configureAudible=[&](AionProcessor& q){
            check(static_cast<bool>(command(q,R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"]),
                  "Production Arp audible sync off");
            check(static_cast<bool>(command(q,R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),
                  "Production Arp audible master gain");
            check(static_cast<bool>(command(q,R"({"operation":"setParameter","id":"syncBpm","value":120})")["ok"]),
                  "Production Arp audible base tempo");
            check(static_cast<bool>(command(q,R"({"operation":"drone","action":"param","id":0,"key":"volume","value":1})")["ok"]),
                  "Production Arp audible volume");
            check(static_cast<bool>(command(q,R"({"operation":"drone","action":"param","id":0,"key":"stepsCount","value":1})")["ok"]),
                  "Production Arp audible single step");
            check(static_cast<bool>(command(q,R"({"operation":"drone","action":"param","id":0,"key":"rate","value":0.25})")["ok"]),
                  "Production Arp audible slow rate");
            check(static_cast<bool>(command(q,R"({"operation":"drone","action":"step","id":0,"index":0,"field":"gate","value":1})")["ok"]),
                  "Production Arp audible gate");
            check(static_cast<bool>(command(q,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","enabled":true,"values":[0.166,6,0.5,0,1,1,1,1,0.35,0,0.8]})")["ok"]),
                  "Production Arp audible controls");
            check(static_cast<bool>(command(q,R"({"operation":"drone","action":"play","id":0})")["ok"]),
                  "Production Arp audible play");
        };
        auto pumpPair=[&](AionProcessor& a,AionProcessor& b,int blocks,
                          double& difference,double& energyA,double& energyB,bool& finite){
            difference=energyA=energyB=0;finite=true;
            for(int n=0;n<blocks;++n){
                std::array<float,256> first{};
                audio.clear();a.processBlock(audio,midi);midi.clear();
                for(int c=0;c<2;++c)for(int i=0;i<block;++i)
                    first[static_cast<std::size_t>(c*block+i)]=audio.getSample(c,i);
                audio.clear();b.processBlock(audio,midi);midi.clear();
                for(int c=0;c<2;++c)for(int i=0;i<block;++i){
                    const float av=first[static_cast<std::size_t>(c*block+i)];
                    const float bv=audio.getSample(c,i);
                    difference+=std::abs(static_cast<double>(av)-bv);
                    energyA+=std::abs(static_cast<double>(av));
                    energyB+=std::abs(static_cast<double>(bv));
                    finite=finite&&std::isfinite(av)&&std::isfinite(bv);
                }
            }
        };
        auto advanceBoth=[&](AionProcessor& a,AionProcessor& b,int blocks){
            for(int n=0;n<blocks;++n){pump(a);pump(b);}
        };
        {
            auto tempoA=makeProcessor("arp-audible-tempo-a");
            auto tempoB=makeProcessor("arp-audible-tempo-b");
            pump(*tempoA);pump(*tempoB);
            configureAudible(*tempoA);configureAudible(*tempoB);
            advanceBoth(*tempoA,*tempoB,4);
            double difference=0,energyA=0,energyB=0;bool finite=true;
            pumpPair(*tempoA,*tempoB,8,difference,energyA,energyB,finite);
            check(energyA>1e-6&&energyB>1e-6&&difference==0.0&&finite,
                  "Production drone Arp tempo pair starts in audible lockstep");
            auto reply=command(*tempoA,R"({"operation":"setParameter","id":"syncBpm","value":200})");
            check(static_cast<bool>(reply["ok"]),"Production live drone tempo edit accepted");
            pumpPair(*tempoA,*tempoB,24,difference,energyA,energyB,finite);
            check(energyA>1e-6&&energyB>1e-6&&difference>1e-5&&finite,
                  "Production live drone tempo edit audibly updates Arp");
            command(*tempoA,R"({"operation":"drone","action":"stop","id":0})");
            command(*tempoB,R"({"operation":"drone","action":"stop","id":0})");
        }
        {
            auto voicingA=makeProcessor("arp-audible-voicing-a");
            auto voicingB=makeProcessor("arp-audible-voicing-b");
            pump(*voicingA);pump(*voicingB);
            configureAudible(*voicingA);configureAudible(*voicingB);
            advanceBoth(*voicingA,*voicingB,4);
            double difference=0,energyA=0,energyB=0;bool finite=true;
            pumpPair(*voicingA,*voicingB,8,difference,energyA,energyB,finite);
            check(energyA>1e-6&&energyB>1e-6&&difference==0.0&&finite,
                  "Production drone Arp voicing pair starts in audible lockstep");
            auto reply=command(*voicingB,R"({"operation":"drone","action":"chainSet","id":0,"effect":"arp","voicing":"loose"})");
            check(static_cast<bool>(reply["ok"])
                  &&droneState(*voicingB,0)["chain"]["arp"]["voicing"].toString()=="loose",
                  "Production original-to-loose voicing edit accepted");
            pumpPair(*voicingA,*voicingB,32,difference,energyA,energyB,finite);
            check(energyA>1e-6&&energyB>1e-6&&difference>1e-5&&finite,
                  "Production original-to-loose voicing edit audibly changes Arp");
            command(*voicingA,R"({"operation":"drone","action":"stop","id":0})");
            command(*voicingB,R"({"operation":"drone","action":"stop","id":0})");
        }
    }
    recoveryDirectory.deleteRecursively();
}

static int droneProcessorTests(int block) {
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-drone-recovery-"+juce::Uuid().toString());
    auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    p->setPlayConfigDetails(2,2,8000,block);
    p->prepareToPlay(8000,block);
    juce::AudioBuffer<float> audio(2,block);
    juce::MidiBuffer midi;
    auto pump=[&]{audio.clear();p->processBlock(audio,midi);midi.clear();};
    auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    pump();
    auto s=snap();
    // A fresh session must be audible without any test first forcing gain.
    check(std::abs(double(s["masterGain"])-0.5)<1e-9,"Fresh session starts with MASTER 0.5");
    auto req=[&](juce::var r){
        r.getDynamicObject()->setProperty("generation",s["generation"]);
        r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({r});
    };
    auto command=[&](const char *json){return req(juce::JSON::parse(json));};
    auto droneState=[&](int id){return snap()["drones"][id];};
    auto declared=[&](int id,const char* key){const auto params=droneState(id)["params"];return params[key];};

    auto reply=command(R"({"operation":"drone","action":"get","id":0})");
    check(static_cast<bool>(reply["ok"]),"Drone get accepted");
    check(static_cast<int>(reply["droneCount"])==10,"Existing ten-drone inventory");
    check(reply["drones"].size()==10,"Every drone is reported");
    const auto initialSteps=droneState(0)["steps"];
    reply=command(R"({"operation":"drone","action":"param","id":0,"key":"cutoff","value":1234})");
    check(static_cast<bool>(reply["ok"])&&std::abs(double(declared(0,"cutoff"))-1234.0)<1e-9,"Drone parameter edit");
    reply=command(R"({"operation":"drone","action":"param","id":0,"key":"cutoff","value":1e9})");
    check(!static_cast<bool>(reply["ok"])&&std::abs(double(declared(0,"cutoff"))-1234.0)<1e-9,"Out-of-range parameter rejected without mutation");
    // Noise and LFO use the same shared native settings path as every other knob.
    reply=command(R"({"operation":"drone","action":"param","id":0,"key":"noiseMix","value":0.8})");
    check(static_cast<bool>(reply["ok"])&&std::abs(double(declared(0,"noiseMix"))-0.8)<1e-6,"Noise mix reaches shared native settings");
    reply=command(R"({"operation":"drone","action":"param","id":0,"key":"noiseType","value":2})");
    check(static_cast<bool>(reply["ok"])&&static_cast<int>(declared(0,"noiseType"))==2,"Noise type reaches shared native settings");
    reply=command(R"({"operation":"drone","action":"param","id":0,"key":"lfoRate","value":7})");
    check(static_cast<bool>(reply["ok"])&&std::abs(double(declared(0,"lfoRate"))-7.0)<1e-6,"LFO rate reaches shared native settings");
    reply=command(R"({"operation":"drone","action":"param","id":0,"key":"lfoDepth","value":400})");
    check(static_cast<bool>(reply["ok"])&&std::abs(double(declared(0,"lfoDepth"))-400.0)<1e-6,"LFO depth reaches shared native settings");
    command(R"({"operation":"drone","action":"param","id":0,"key":"noiseMix","value":0})");
    command(R"({"operation":"drone","action":"param","id":0,"key":"noiseType","value":1})");
    command(R"({"operation":"drone","action":"param","id":0,"key":"lfoRate","value":2})");
    command(R"({"operation":"drone","action":"param","id":0,"key":"lfoDepth","value":0})");
    reply=command(R"({"operation":"drone","action":"step","id":0,"index":3,"field":"pitch","value":0.8})");
    check(static_cast<bool>(reply["ok"])&&std::abs(double(droneState(0)["steps"][3])-0.8)<1e-6,"Drone step edit");
    reply=command(R"({"operation":"drone","action":"param","id":0,"key":"stepsCount","value":64})");
    check(static_cast<bool>(reply["ok"]),"Full 64-step length accepted");
    reply=command(R"({"operation":"drone","action":"step","id":0,"index":63,"field":"gate","value":1})");
    check(static_cast<bool>(reply["ok"]),"Last stored step remains editable");
    // Seeded generation is reproducible and remains ordinary editable note data.
    command(R"({"operation":"drone","action":"generate","id":0,"rhythm":"Harmonic","seed":7})");
    const auto generatedSteps=droneState(0)["steps"],generatedGates=droneState(0)["gates"];
    command(R"({"operation":"drone","action":"generate","id":0,"rhythm":"Harmonic","seed":7})");
    check(juce::JSON::toString(generatedSteps,false)==juce::JSON::toString(droneState(0)["steps"],false),"Seeded generation is reproducible");
    check(juce::JSON::toString(generatedGates,false)==juce::JSON::toString(droneState(0)["gates"],false),"Seeded gates are reproducible");
    reply=command(R"({"operation":"drone","action":"step","id":0,"index":3,"field":"pitch","value":0.2})");
    check(static_cast<bool>(reply["ok"]),"Generated notes stay editable");
    // CLR mutes gates but retains pitches/velocities.
    const auto beforeClearSteps=droneState(0)["steps"],beforeClearVels=droneState(0)["vels"];
    reply=command(R"({"operation":"drone","action":"clear","id":0})");
    check(static_cast<bool>(reply["ok"]),"Drone clear accepted");
    check(juce::JSON::toString(beforeClearSteps,false)==juce::JSON::toString(droneState(0)["steps"],false),"Clear retains pitches");
    check(juce::JSON::toString(beforeClearVels,false)==juce::JSON::toString(droneState(0)["vels"],false),"Clear retains velocities");
    {const auto gates=droneState(0)["gates"];for(int i=0;i<64;++i)check(std::abs(double(gates[i]))<1e-9,"Clear mutes the active step gates");}
    // Native drone FX chain: shared command, preset library and retained mask.
    auto chainOrder=[&](int id){return droneState(id)["chain"]["order"].toString();};
    reply=command(R"({"operation":"drone","action":"chainGet","id":0})");
    {
        const auto expected=juce::String::fromUTF8(aion::defaultSignalChain.data(),static_cast<int>(aion::defaultSignalChain.size()));
        const auto initial=droneState(0);
        check(static_cast<bool>(reply["ok"]) && chainOrder(0)==expected
              && initial["signalChain"].toString()==expected
              && !static_cast<bool>(initial["chain"]["equalizer"]["enabled"])
              && !static_cast<bool>(initial["chain"]["compressor"]["enabled"])
              && !static_cast<bool>(initial["chain"]["delay"]["enabled"])
              && !static_cast<bool>(initial["chain"]["reverb"]["enabled"])
              && !static_cast<bool>(initial["chain"]["dusk"]["enabled"])
              && !static_cast<bool>(initial["chain"]["zigZ"]["enabled"])
              && !static_cast<bool>(initial["chain"]["griz"]["enabled"])
              && static_cast<int>(initial["fxMask"])==0,
              "Fresh drone chain starts with the displayed neutral QCATFODBVKZG order and every effect bypassed");
    }
    auto strongEqEdit=[&](int id){
        juce::Array<juce::var> values;
        for(const float value:aion::eqDefaults())values.add(value);
        values.set(2,juce::var(24.0)); // Low-shelf gain.
        auto* edit=new juce::DynamicObject;
        edit->setProperty("operation","drone");edit->setProperty("action","chainSet");
        edit->setProperty("id",id);edit->setProperty("order","Q");
        edit->setProperty("effect","eq");edit->setProperty("enabled",true);
        edit->setProperty("values",juce::var(values));
        return req(juce::var(edit));
    };
    reply=strongEqEdit(0);
    check(static_cast<bool>(reply["ok"])&&chainOrder(0)=="Q","Drone chain order edit accepted");
    check(static_cast<bool>(droneState(0)["chain"]["equalizer"]["enabled"]),"Drone EQ enabled");
    check(std::abs(double(droneState(0)["chain"]["equalizer"]["values"][2])-24.0)<1e-6,"Drone EQ values stored");
    check((static_cast<int>(droneState(0)["fxMask"])&(1<<('Q'-'A')))!=0,"Drone FX mask reflects the enabled effect");
    reply=command(R"({"operation":"drone","action":"chainPreset","id":0,"preset":"Master Glue"})");
    check(static_cast<bool>(reply["ok"])&&chainOrder(0)=="QCG","Factory chain preset recalled");
    reply=command(R"({"operation":"drone","action":"chainPreset","id":0,"preset":"Not A Preset"})");
    check(!static_cast<bool>(reply["ok"])&&chainOrder(0)=="QCG","Unknown chain preset rejected without mutation");
    reply=command(R"({"operation":"drone","action":"chainReset","id":0})");
    check(static_cast<bool>(reply["ok"])&&chainOrder(0).isEmpty(),"Drone chain reset clears to bypass");
    reply=strongEqEdit(0);
    check(static_cast<bool>(reply["ok"]),"Drone chain re-applied");
    // Regular effect panels use read-only native drone curves and revision-fenced edits.
    const auto curve=command(R"({"operation":"equalizer","action":"curve","droneId":0,"band":1,"edge":500})");
    check(static_cast<bool>(curve["ok"])&&curve["points"].size()==256&&double(curve["bandwidthQ"])>0,"Drone EQ uses the native curve/bandwidth helper");
    check(std::abs(double(curve["equalizer"]["values"]["lsGain"])-24.0)<1e-6,"Drone curve reads drone settings rather than Loop 1");
    check(static_cast<bool>(command(R"({"operation":"compressor","action":"curve","droneId":0})")["ok"]),"Drone compressor uses the native curve");
    check(!static_cast<bool>(command(R"({"operation":"equalizer","action":"set","droneId":0,"values":{"lsGain":1}})")["ok"]),"Curve targeting cannot mutate a loop or drone");
    check(!static_cast<bool>(command(R"({"operation":"equalizer","action":"curve","droneId":100})")["ok"]),"Out-of-inventory drone curve rejected");
    const auto revision=command(R"({"operation":"drone","action":"chainGet","id":0})")["chainRevision"];
    check(static_cast<bool>(command(R"({"operation":"drone","action":"chainSet","id":0,"effect":"compressor","enabled":true})")["ok"]),"Independent edit advances drone revision");
    auto stale=juce::JSON::parse(R"({"operation":"drone","action":"chainSet","id":0,"effect":"equalizer","reset":true})");
    stale.getDynamicObject()->setProperty("expectedRevision",revision);
    check(!static_cast<bool>(req(stale)["ok"])&&std::abs(double(droneState(0)["chain"]["equalizer"]["values"][2])-24.0)<1e-6,"Stale panel edit cannot overwrite newer drone FX");
    stale.getDynamicObject()->setProperty("expectedRevision",command(R"({"operation":"drone","action":"chainGet","id":0})")["chainRevision"]);
    check(static_cast<bool>(req(stale)["ok"]),"Current-owner individual reset accepted");
    check(std::abs(double(droneState(0)["chain"]["equalizer"]["values"][2]))<1e-6&&static_cast<bool>(droneState(0)["chain"]["equalizer"]["enabled"])
        &&static_cast<bool>(droneState(0)["chain"]["compressor"]["enabled"]),"Individual reset preserves bypass and the other effect");
    reply=strongEqEdit(0);check(static_cast<bool>(reply["ok"]),"Restore edited EQ for retained copy regression");
    // Complete copy: destination receives notes/params/FX metadata, source unchanged.
    command(R"({"operation":"drone","action":"param","id":1,"key":"cutoff","value":4321})");
    reply=command(R"({"operation":"drone","action":"copy","id":0,"target":1})");
    check(static_cast<bool>(reply["ok"]),"Drone copy accepted");
    check(std::abs(double(declared(1,"cutoff"))-1234.0)<1e-9,"Copy transfers synth parameters");
    check(juce::JSON::toString(droneState(0)["steps"],false)==juce::JSON::toString(droneState(1)["steps"],false),"Copy transfers notes");
    check(chainOrder(1)=="Q"&&juce::JSON::toString(droneState(0)["chain"],false)==juce::JSON::toString(droneState(1)["chain"],false),"Copy transfers the complete chain");
    command(R"({"operation":"drone","action":"step","id":1,"index":0,"field":"pitch","value":0.9})");
    check(std::abs(double(droneState(0)["steps"][0])-double(droneState(1)["steps"][0]))>1e-9,"Copied tracks do not alias");
    command(R"({"operation":"drone","action":"chainSet","id":1,"order":"G","effect":"griz","enabled":true})");
    check(chainOrder(0)=="Q"&&chainOrder(1)=="G","Copied chains do not alias");
    // Native D Delay on the same CLI/state path: chain position, preset, repeats
    // and the retained FX mask, all through the drone command.
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"order":"GD","effect":"delay","enabled":true})");
    check(static_cast<bool>(reply["ok"])&&chainOrder(1)=="GD","Drone D enters its existing chain position");
    check(static_cast<bool>(droneState(1)["chain"]["delay"]["enabled"]),"Drone D enabled");
    check((static_cast<int>(droneState(1)["fxMask"])&(1<<('D'-'A')))!=0,"Drone FX mask reflects D");
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"delay","preset":2})");
    check(static_cast<bool>(reply["ok"]),"Drone D preset accepted");
    const auto delayPreset=droneState(1)["chain"]["delay"];
    check(juce::String(delayPreset["repeatMode"].toString())=="feedback","Legacy D preset keeps feedback semantics");
    for(unsigned i=0;i<aion::delayPresetValues(2).size();++i)
        check(std::abs(double(delayPreset["values"][i])-aion::delayPresetValues(2)[i])<1e-9,"Drone D preset values exact");
    // Exact mode after prepare: the installed D ring was built for feedback. A
    // complete candidate is prepared off audio and swapped in at the next block
    // boundary; the published state keeps the old honest D until then.
    const auto beforeExact=droneState(1)["chain"]["delay"];
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"delay","repeatMode":"exact","repeatCount":3})");
    check(static_cast<bool>(reply["ok"])&&static_cast<bool>(reply["queued"]),"Drone D exact mode is queued for a prepared replacement");
    check(juce::JSON::toString(beforeExact,false)==juce::JSON::toString(droneState(1)["chain"]["delay"],false),"Published D stays on the old ring before the swap");
    check(static_cast<bool>(droneState(1)["delayPending"]),"Pending D replacement is reported");
    const auto beforeOperations=operations;
    watching=true;pump();watching=false;
    check(operations==beforeOperations,"Zero callback allocation/free during D ring replacement");
    command(R"({"operation":"drone","action":"chainGet","id":1})");
    check(juce::String(droneState(1)["chain"]["delay"]["repeatMode"].toString())=="exact"&&int(droneState(1)["chain"]["delay"]["repeatCount"])==3,"Prepared exact/3 replacement is adopted");
    check(!static_cast<bool>(droneState(1)["delayPending"]),"Adopted D replacement retires the pending flag");
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"delay","repeatMode":"feedback","repeatCount":1})");
    check(static_cast<bool>(reply["ok"]),"Feedback mode is queued after an exact ring");
    pump();
    command(R"({"operation":"drone","action":"chainGet","id":1})");
    check(juce::String(droneState(1)["chain"]["delay"]["repeatMode"].toString())=="feedback","Prepared feedback replacement is adopted");
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"delay","repeatMode":"exact","repeatCount":10})");
    check(static_cast<bool>(reply["ok"]),"Maximum exact count is queued");
    pump();
    command(R"({"operation":"drone","action":"chainGet","id":1})");
    check(juce::String(droneState(1)["chain"]["delay"]["repeatMode"].toString())=="exact"&&int(droneState(1)["chain"]["delay"]["repeatCount"])==10,"Maximum exact replacement is adopted");
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"delay","repeatCount":11})");
    check(!static_cast<bool>(reply["ok"])&&int(droneState(1)["chain"]["delay"]["repeatCount"])==10,"Out-of-range D repeat count rejected without mutation");
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"delay","repeatMode":"feedback","repeatCount":1})");
    check(static_cast<bool>(reply["ok"]),"Feedback ring restored for later checks");
    pump();
    // Native B Reverb on the same CLI/state path: prepare-time convolution
    // storage adoption, named/manual/reset state, mask, bypass and rejection.
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"order":"GDB","effect":"reverb","enabled":true,"preset":"hall"})");
    check(static_cast<bool>(reply["ok"])&&static_cast<bool>(reply["queued"])&&chainOrder(1)=="GD",
          "Drone B prepares convolution storage before publishing enabled Hall");
    check(static_cast<bool>(droneState(1)["reverbPending"])&&!static_cast<bool>(droneState(1)["delayPending"]),
          "Pending B replacement is reported without a false Delay pending");
    const auto beforeReverbOperations=operations;
    watching=true;pump();watching=false;
    check(operations==beforeReverbOperations,"Zero callback allocation/free during B reverb replacement");
    command(R"({"operation":"drone","action":"chainGet","id":1})");
    check(chainOrder(1)=="GDB","Drone B enters its existing chain position after adoption");
    const auto reverbState=droneState(1)["chain"]["reverb"];
    aion::ReverbSettings expectedHall{};
    aion::applyReverbPreset(expectedHall,5);
    check(static_cast<bool>(reverbState["enabled"])&&static_cast<int>(reverbState["preset"])==5
          &&reverbState["room"].toString()=="hall"&&reverbState["engine"].toString()=="convolution",
          "Drone B Hall keeps preset identity, room and convolution engine");
    for(unsigned i=0;i<aion::reverbDefaults().size();++i)
        check(std::abs(double(reverbState["values"][i])-expectedHall.values[i])<1e-9,
              "Drone B Hall values match shared ReverbSettings preset");
    check((static_cast<int>(droneState(1)["fxMask"])&(1<<('B'-'A')))!=0,"Drone FX mask reflects B");
    check(!static_cast<bool>(droneState(1)["reverbPending"]),"Adopted B replacement retires pending flag");
    // Live control edits keep the prepared shape: no replacement is queued and
    // the named identity clears while the Hall room is preserved.
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"reverb","values":[1,0.4,2.5,1.8,5300,0.02]})");
    check(static_cast<bool>(reply["ok"])&&!static_cast<bool>(reply["queued"]),
          "Drone B live control edit applies on prepared convolution shape");
    const auto manualReverb=droneState(1)["chain"]["reverb"];
    check(static_cast<int>(manualReverb["preset"])==0&&manualReverb["room"].toString()=="hall"
          &&std::abs(double(manualReverb["values"][4])-5300.0)<1e-9,
          "Manual B edit clears preset identity and keeps Hall room");
    // Explicit engine restriction and malformed preset reject atomically.
    const auto beforeBReject=droneState(1);
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"reverb","engine":"machine"})");
    check(!static_cast<bool>(reply["ok"])&&juce::JSON::toString(beforeBReject,false)==juce::JSON::toString(droneState(1),false),
          "Machine Reverb engine rejects for drones without mutation");
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"reverb","preset":"No Such Room"})");
    check(!static_cast<bool>(reply["ok"])&&juce::JSON::toString(beforeBReject,false)==juce::JSON::toString(droneState(1),false),
          "Unknown drone Reverb preset rejects atomically");
    // Injected staging failure rejects an otherwise valid shape edit without
    // touching the accepted chain, pending flags or installed convolution graph.
    const auto beforeBFailure=droneState(1);
    AionDroneProcessorTestAccess::droneBank(*p).injectNextReverbReplacementFailureForTest();
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"reverb","preset":"small"})");
    check(!static_cast<bool>(reply["ok"])&&juce::JSON::toString(beforeBFailure,false)==juce::JSON::toString(droneState(1),false)
          &&!static_cast<bool>(droneState(1)["reverbPending"])
          &&AionDroneProcessorTestAccess::droneBank(*p).reverbReplacementState(1)==0,
          "Failed B replacement staging rejects atomically");
    // Reset restores studio defaults and, because the prepared Hall shape no
    // longer matches, prepares/adopts a fresh small graph while staying enabled.
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"reverb","reset":true})");
    check(static_cast<bool>(reply["ok"])&&static_cast<bool>(reply["queued"]),"Drone B reset prepares studio shape");
    pump();
    command(R"({"operation":"drone","action":"chainGet","id":1})");
    const auto resetReverb=droneState(1)["chain"]["reverb"];
    check(static_cast<bool>(resetReverb["enabled"])&&static_cast<int>(resetReverb["preset"])==0
          &&resetReverb["room"].toString()=="studio"
          &&std::abs(double(resetReverb["values"][2])-1.2)<1e-9
          &&std::abs(double(resetReverb["values"][3])-1.8)<1e-9,
          "Drone B reset adopts studio defaults while preserving enabled");
    // Bypass is exact and immediate on the prepared shape; re-enable uses it.
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"reverb","enabled":false})");
    check(static_cast<bool>(reply["ok"])&&!static_cast<bool>(reply["queued"])
          &&!static_cast<bool>(droneState(1)["chain"]["reverb"]["enabled"]),
          "Drone B live disable applies immediately on prepared storage");
    reply=command(R"({"operation":"drone","action":"chainSet","id":1,"effect":"reverb","enabled":true})");
    check(static_cast<bool>(reply["ok"])&&!static_cast<bool>(reply["queued"])
          &&static_cast<bool>(droneState(1)["chain"]["reverb"]["enabled"]),
          "Drone B live enable applies immediately on prepared storage");
    // Further audio rendering with B active stays allocation-free on the callback.
    {
        const auto beforeActiveCallback=operations;
        watching=true;pump();watching=false;
        check(operations==beforeActiveCallback,"Drone B active render has zero callback allocation/free");
    }
    // Audible native playback through the production Engine. The reference
    // transport arms a dynamically synced drone until the next master-grid
    // boundary, so prove armed silence first and audible playing after it.
    // No forced gain here: audible drone playback must hold at the fresh default.
    check(std::abs(double(snap()["masterGain"])-0.5)<1e-9,"Audible drone check still runs at the fresh MASTER default");
    command(R"({"operation":"drone","action":"generate","id":0,"rhythm":"Fill","seed":11})");
    reply=command(R"({"operation":"drone","action":"play","id":0})");
    check(static_cast<bool>(reply["ok"]),"Drone play accepted");
    auto blockEnergy=[&]{double e=0;for(int c=0;c<2;++c)for(int i=0;i<block;++i)e+=std::abs(audio.getSample(c,i));return e;};
    auto droneStage=[&]{return droneState(0)["state"].toString();};
    pump();
    check(droneStage()=="armed","Dynamic-sync drone play arms at the next grid boundary");
    // The 2-bar grid spans many blocks: stay armed and exactly silent until the
    // audio-owned stage publishes playing. Bounded so a stuck stage fails fast.
    constexpr unsigned stageBound=8192;
    unsigned armedBlocks=0;
    double armedEnergy=0;
    for(;armedBlocks<stageBound;++armedBlocks){
        pump();
        if(droneStage()!="armed") break;
        armedEnergy+=blockEnergy();
    }
    check(armedBlocks>0&&armedBlocks<stageBound,"Drone leaves the armed stage within one grid");
    check(armedEnergy==0,"Armed drone stays silent before the grid boundary");
    check(droneStage()=="playing","Drone plays after the grid boundary");
    double energy=0;
    for(unsigned n=0;n<16;++n){pump();energy+=blockEnergy();}
    check(energy>1e-6,"Drone produces nonzero stereo audio");
    // Mute must silence the sounding drone and unmute must recover it, so the
    // later stop checks cannot pass on an already-silent track.
    command(R"({"operation":"drone","action":"mute","id":0,"value":true})");
    double muted=0;for(unsigned n=0;n<8;++n){pump();muted+=blockEnergy();}
    check(muted==0,"Muted drone is silent");
    command(R"({"operation":"drone","action":"mute","id":0,"value":false})");
    double unmuted=0;for(unsigned n=0;n<8;++n){pump();unmuted+=blockEnergy();}
    check(unmuted>1e-6,"Unmuted drone resumes audible output");
    // The stop is synchronized too; wait for the reference stop boundary.
    command(R"({"operation":"drone","action":"stop","id":0})");
    for(unsigned n=0;n<stageBound&&droneStage()!="stopped";++n)pump();
    check(droneStage()=="stopped","Drone reaches the stopped stage");
    unsigned silentBlocks=0;
    bool stayedStopped=true;
    // The reference voice release is exponential; require a bounded, complete
    // decay (well under the 10 s idle window) with no re-trigger.
    for(unsigned n=0;n<1024&&silentBlocks<4;++n){
        pump();
        if(droneStage()!="stopped"){stayedStopped=false;break;}
        silentBlocks=blockEnergy()==0?silentBlocks+1:0;
    }
    check(stayedStopped&&silentBlocks==4,"Stopped drone release decays to silence");
    // Saved-state roundtrip and older-state handling.
    command(R"({"operation":"drone","action":"stopAll","id":0})");
    const auto beforeSave=snap();
    juce::MemoryBlock saved;p->getStateInformation(saved);
    p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    pump();
    const auto afterLoad=snap();
    check(juce::JSON::toString(beforeSave["drones"],false)==juce::JSON::toString(afterLoad["drones"],false),"Exact drone state roundtrip");
    auto xml=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    check(xml!=nullptr,"Drone state is XML");
    auto tree=juce::ValueTree::fromXml(*xml);
    check(tree.isValid(),"Drone state tree");
    auto older=tree.createCopy();
    older.removeChild(older.getChildWithName("DroneState"),nullptr);
    juce::MemoryBlock olderState;p->copyXmlToBinary(*older.createXml(),olderState);
    p->setStateInformation(olderState.getData(),static_cast<int>(olderState.getSize()));
    pump();
    check(static_cast<int>(snap()["droneCount"])==10,"Older state without drone bank loads the default inventory");
    check(chainOrder(0)==juce::String::fromUTF8(aion::defaultSignalChain.data(),static_cast<int>(aion::defaultSignalChain.size()))
          &&droneState(0)["signalChain"].toString()==chainOrder(0)
          &&static_cast<int>(droneState(0)["fxMask"])==0,
          "Older state without a drone bank loads the neutral default chain with every effect bypassed");
    auto malformed=tree.createCopy();
    malformed.getChildWithName("DroneState").setProperty("version",8,nullptr);
    juce::MemoryBlock malformedState;p->copyXmlToBinary(*malformed.createXml(),malformedState);
    const auto beforeReject=snap();
    p->setStateInformation(malformedState.getData(),static_cast<int>(malformedState.getSize()));
    pump();
    check(juce::JSON::toString(beforeReject["drones"],false)==juce::JSON::toString(snap()["drones"],false),"Malformed drone state preserves the previous bank");
    auto malformedChain=tree.createCopy();
    malformedChain.getChildWithName("DroneState").getChild(0).getChildWithName("Chain").setProperty("eq","1 2 3",nullptr);
    juce::MemoryBlock malformedChainState;p->copyXmlToBinary(*malformedChain.createXml(),malformedChainState);
    const auto beforeChainReject=snap();
    p->setStateInformation(malformedChainState.getData(),static_cast<int>(malformedChainState.getSize()));
    pump();
    check(juce::JSON::toString(beforeChainReject["drones"],false)==juce::JSON::toString(snap()["drones"],false),"Malformed drone chain preserves the previous bank");
    // Restore policy: a saved D repeat mode/count this session's prepared ring
    // cannot render is prepared off audio and adopted after the swap. Only one
    // bounded candidate exists at a time; the remaining restored drones are
    // queued from the commit completion, so every saved exact D adopts in turn
    // without a user chainSet.
    auto exactTree=tree.createCopy();
    {
        auto drone0=exactTree.getChildWithName("DroneState").getChild(0);
        auto chain=drone0.getChildWithName("Chain");
        chain.setProperty("order","QD",nullptr);
        chain.setProperty("delayEnabled",true,nullptr);
        chain.setProperty("delayPreset",0,nullptr);
        chain.setProperty("delayRepeatMode","exact",nullptr);
        chain.setProperty("delayRepeatCount",3,nullptr);
        auto drone1=exactTree.getChildWithName("DroneState").getChild(1);
        auto chain1=drone1.getChildWithName("Chain");
        chain1.setProperty("order","D",nullptr);
        chain1.setProperty("delayEnabled",true,nullptr);
        chain1.setProperty("delayPreset",0,nullptr);
        chain1.setProperty("delayRepeatMode","exact",nullptr);
        chain1.setProperty("delayRepeatCount",4,nullptr);
    }
    juce::MemoryBlock exactState;p->copyXmlToBinary(*exactTree.createXml(),exactState);
    p->setStateInformation(exactState.getData(),static_cast<int>(exactState.getSize()));
    pump();
    const auto adoptedChain=droneState(0)["chain"];
    check(adoptedChain["order"].toString()=="QD","Restored chain order still adopts the D position");
    check(static_cast<bool>(adoptedChain["delay"]["enabled"]),"Restored exact/3 D is published enabled after replacement");
    check(juce::String(adoptedChain["delay"]["repeatMode"].toString())=="exact"
        &&static_cast<int>(adoptedChain["delay"]["repeatCount"])==3,
        "Restored exact/3 adopts the saved D after replacement");
    check(!static_cast<bool>(droneState(0)["delayRestoreRefused"]),"Adopted D restore clears the refused status");
    check(juce::JSON::toString(droneState(0)["steps"],false)==juce::JSON::toString(afterLoad["drones"][0]["steps"],false),"D restore still adopts notes");
    check(juce::JSON::toString(adoptedChain["equalizer"],false)==juce::JSON::toString(afterLoad["drones"][0]["chain"]["equalizer"],false),"D restore keeps unrelated chain FX");
    // The second restored exact D waits behind the single candidate: it keeps the
    // ring it renders and reports the honest refusal meanwhile.
    const auto waitingChain=droneState(1)["chain"];
    check(waitingChain["order"].toString()=="D","Second restored chain order still adopts the D position");
    check(juce::String(waitingChain["delay"]["repeatMode"].toString())=="feedback"
        &&static_cast<int>(waitingChain["delay"]["repeatCount"])==1,
        "Waiting replacement keeps the repeat mode the prepared ring renders");
    check(static_cast<bool>(droneState(1)["delayRestoreRefused"]),"Waiting D restore is reported in the drone status");
    check(static_cast<bool>(droneState(1)["delayPending"]),"Waiting D restore is reported as pending");
    check(juce::JSON::toString(droneState(1)["steps"],false)==juce::JSON::toString(afterLoad["drones"][1]["steps"],false),"Waiting D restore still adopts notes");
    // One audio block adopts the next candidate; the following status read
    // commits it and publishes the saved exact D with no user chainSet.
    pump();
    const auto secondChain=droneState(1)["chain"];
    check(juce::String(secondChain["delay"]["repeatMode"].toString())=="exact"
        &&static_cast<int>(secondChain["delay"]["repeatCount"])==4,"Second drone adopts exact/4 automatically");
    check(!static_cast<bool>(droneState(1)["delayRestoreRefused"]),"Second adoption clears its refused status");
    check(!static_cast<bool>(droneState(1)["delayPending"]),"Second adoption retires the pending status");
    for(int id=2;id<10;++id)
        check(juce::JSON::toString(droneState(id),false)==juce::JSON::toString(afterLoad["drones"][id],false),"Unaffected drones roundtrip exactly");
    // The replaced rings must actually render audio, not only report adopted
    // metadata. Play each restored drone through the production Engine.
    command(R"({"operation":"setParameter","id":"syncMode","value":0})");
    command(R"({"operation":"setParameter","id":"masterGain","value":1})");
    auto restoredEnergy=[&](int id){
        const auto number=juce::String(id);
        command(("{\"operation\":\"drone\",\"action\":\"param\",\"id\":"+number+",\"key\":\"stepsCount\",\"value\":1}").toRawUTF8());
        command(("{\"operation\":\"drone\",\"action\":\"param\",\"id\":"+number+",\"key\":\"rate\",\"value\":0.25}").toRawUTF8());
        command(("{\"operation\":\"drone\",\"action\":\"param\",\"id\":"+number+",\"key\":\"release\",\"value\":0.01}").toRawUTF8());
        command(("{\"operation\":\"drone\",\"action\":\"step\",\"id\":"+number+",\"index\":0,\"field\":\"pitch\",\"value\":0.5}").toRawUTF8());
        command(("{\"operation\":\"drone\",\"action\":\"step\",\"id\":"+number+",\"index\":0,\"field\":\"gate\",\"value\":1}").toRawUTF8());
        command(("{\"operation\":\"drone\",\"action\":\"play\",\"id\":"+number+"}").toRawUTF8());
        double energy=0;
        for(unsigned n=0;n<16;++n){pump();energy+=blockEnergy();}
        command(("{\"operation\":\"drone\",\"action\":\"stop\",\"id\":"+number+"}").toRawUTF8());
        for(unsigned n=0;n<8;++n)pump();
        return energy;
    };
    check(restoredEnergy(0)>1e-6,"First restored exact D renders nonzero PCM");
    check(restoredEnergy(1)>1e-6,"Second restored exact D renders nonzero PCM");
    reply=command(R"({"operation":"drone","action":"chainSet","id":0,"effect":"delay","enabled":true})");
    check(static_cast<bool>(reply["ok"]),"The adopted D stays editable after restore");
    check(!static_cast<bool>(droneState(0)["delayRestoreRefused"]),"An accepted D edit retires the refused status");
    const auto beforeCopy=droneState(2);
    reply=command(R"({"operation":"drone","action":"copy","id":1,"target":2})");
    check(!static_cast<bool>(reply["ok"]),"Copy from an exact source into a feedback target is refused");
    check(juce::JSON::toString(beforeCopy,false)==juce::JSON::toString(droneState(2),false),"Refused D copy leaves the destination unchanged");
    droneFxBusTests(block);
    droneDelayBypassTest(block);
    droneRestoreRevisionTest(block);
    droneDefaultChainRepairTests(block);
    droneArpProcessorTests(block);
    droneReverbRestoreTests(block);
    droneFreezeDirectTests(block);
    droneFreezeProcessorTests(block);
    dronePercussionProcessorTests(block);
    droneTextureProcessorTests(block);
    droneNaturalProcessorTests(block);
    // Shared chain-preset recall through the production drone command path:
    // factory names, stable user IDs, revision fences, unsupported positions,
    // saved-state persistence and unchanged order-only audio.
    {
        auto setLoopChain=[&](int track,const char* order){
            auto* edit=new juce::DynamicObject;
            edit->setProperty("operation","signalChain");edit->setProperty("action","set");
            edit->setProperty("track",track);edit->setProperty("order",juce::String(order));
            return req(juce::var(edit));
        };
        auto mixerChainPreset=[&](const char* action,const std::function<void(juce::DynamicObject&)>& build){
            auto* edit=new juce::DynamicObject;
            edit->setProperty("operation","mixer");edit->setProperty("action",juce::String(action));
            build(*edit);
            return req(juce::var(edit));
        };
        auto dronePreset=[&](const char* action,const std::function<void(juce::DynamicObject&)>& build){
            auto* edit=new juce::DynamicObject;
            edit->setProperty("operation","drone");edit->setProperty("action",juce::String(action));edit->setProperty("id",0);
            build(*edit);
            return req(juce::var(edit));
        };
        auto orderOf=[&](int id){return droneState(id)["chain"]["order"].toString();};
        auto effectSettings=[&](int id){
            const auto chain=droneState(id)["chain"];
            const char* keys[]={"equalizer","compressor","delay","drives","dusk","zigZ","griz"};
            juce::Array<juce::var> values;
            for(const char* key:keys)values.add(chain[key]);
            return juce::JSON::toString(juce::var(values),false);
        };
        auto revisionOf=[&](){
            return static_cast<juce::int64>(dronePreset("chainGet",[](juce::DynamicObject&) {})["chainRevision"]);
        };
        check(static_cast<bool>(setLoopChain(0,"QCG")["ok"]),"User chain preset fixture loop 0");
        check(static_cast<bool>(setLoopChain(1,"BQ")["ok"]),"User chain preset fixture loop 1");
        const auto savedSame=mixerChainPreset("saveChainPreset",[](juce::DynamicObject& o){
            o.setProperty("target","loop");o.setProperty("track",0);o.setProperty("name","Drone Preset QCG");
        });
        check(static_cast<bool>(savedSame["ok"])&&savedSame["chainPreset"]["order"].toString()=="QCG",
              "Saved user chain preset QCG with stable ID");
        const auto samePresetId=static_cast<int>(savedSame["chainPreset"]["id"]);
        const auto savedUnsupported=mixerChainPreset("saveChainPreset",[](juce::DynamicObject& o){
            o.setProperty("target","loop");o.setProperty("track",1);o.setProperty("name","Drone Preset BQ");
        });
        check(static_cast<bool>(savedUnsupported["ok"])&&savedUnsupported["chainPreset"]["order"].toString()=="BQ",
              "Saved user chain preset BQ with stable ID");
        const auto unsupportedPresetId=static_cast<int>(savedUnsupported["chainPreset"]["id"]);
        check(static_cast<bool>(strongEqEdit(0)),"Drone EQ fixture for chain preset recall");
        const auto baselineSettings=effectSettings(0);
        auto presetReply=dronePreset("chainPreset",[](juce::DynamicObject& o){o.setProperty("preset","Master Glue");});
        check(static_cast<bool>(presetReply["ok"])&&orderOf(0)=="QCG","Factory drone chain preset maps name to exact order");
        check(effectSettings(0)==baselineSettings,"Factory drone chain preset preserves all effect settings");
        presetReply=dronePreset("chainPreset",[](juce::DynamicObject& o){o.setProperty("preset","Vocal Air");});
        check(static_cast<bool>(presetReply["ok"])&&orderOf(0)=="CQATFODBVKZG",
              "Factory drone chain preset preserves supported B and unsupported A/V positions");
        check(effectSettings(0)==baselineSettings,"Factory preset with unsupported letters keeps effect settings");
        presetReply=dronePreset("chainPresetById",[&](juce::DynamicObject& o){o.setProperty("presetId",samePresetId);});
        check(static_cast<bool>(presetReply["ok"])&&orderOf(0)=="QCG","User chain preset recalls by stable ID");
        check(effectSettings(0)==baselineSettings,"User stable-ID recall preserves all effect settings");
        presetReply=dronePreset("chainPresetById",[&](juce::DynamicObject& o){o.setProperty("presetId",unsupportedPresetId);});
        check(static_cast<bool>(presetReply["ok"])&&orderOf(0)=="BQ",
              "User chain preset preserves supported B position");
        check(effectSettings(0)==baselineSettings,"User preset with unsupported position keeps effect settings");
        const auto beforePresetReject=droneState(0);
        const auto currentRevision=revisionOf();
        auto rejected=dronePreset("chainPreset",[](juce::DynamicObject& o){o.setProperty("preset","Unknown Preset");});
        check(!static_cast<bool>(rejected["ok"])
              &&juce::JSON::toString(beforePresetReject,false)==juce::JSON::toString(droneState(0),false),
              "Unknown factory drone chain preset is rejected atomically");
        rejected=dronePreset("chainPresetById",[&](juce::DynamicObject& o){o.setProperty("presetId",999999);});
        check(!static_cast<bool>(rejected["ok"])
              &&juce::JSON::toString(beforePresetReject,false)==juce::JSON::toString(droneState(0),false),
              "Unknown user drone chain preset ID is rejected atomically");
        rejected=dronePreset("chainPresetById",[&](juce::DynamicObject& o){o.setProperty("presetId","bad");});
        check(!static_cast<bool>(rejected["ok"])
              &&juce::JSON::toString(beforePresetReject,false)==juce::JSON::toString(droneState(0),false),
              "Non-numeric user drone chain preset ID is rejected atomically");
        rejected=dronePreset("chainPreset",[&](juce::DynamicObject& o){
            o.setProperty("preset","Master Glue");o.setProperty("expectedRevision",currentRevision-1);
        });
        check(!static_cast<bool>(rejected["ok"])
              &&juce::JSON::toString(beforePresetReject,false)==juce::JSON::toString(droneState(0),false),
              "Stale factory drone chain preset revision is rejected atomically");
        rejected=dronePreset("chainPresetById",[&](juce::DynamicObject& o){
            o.setProperty("presetId",samePresetId);o.setProperty("expectedRevision",currentRevision-1);
        });
        check(!static_cast<bool>(rejected["ok"])
              &&juce::JSON::toString(beforePresetReject,false)==juce::JSON::toString(droneState(0),false),
              "Stale user drone chain preset revision is rejected atomically");
        const auto revisionBeforeOrder=revisionOf();
        check(static_cast<bool>(dronePreset("chainPreset",[](juce::DynamicObject& o){o.setProperty("preset","Master Glue");})["ok"])
              &&orderOf(0)=="QCG","First rapid drone chain preset accepted");
        const auto revisionAfterFirst=revisionOf();
        check(revisionAfterFirst>revisionBeforeOrder,"Rapid drone chain preset advances revision in order");
        check(static_cast<bool>(dronePreset("chainPresetById",[&](juce::DynamicObject& o){o.setProperty("presetId",unsupportedPresetId);})["ok"])
              &&orderOf(0)=="BQ"&&revisionOf()>revisionAfterFirst,
              "Second rapid drone chain preset wins in request order");
        const auto presetsBeforeSave=snap()["mixer"]["chainPresets"];
        const auto droneBeforeReload=droneState(0);
        juce::MemoryBlock presetState;p->getStateInformation(presetState);
        p->setStateInformation(presetState.getData(),static_cast<int>(presetState.getSize()));
        pump();
        check(juce::JSON::toString(droneBeforeReload,false)==juce::JSON::toString(droneState(0),false),
              "Recalled drone preset state survives host reload exactly");
        check(juce::JSON::toString(presetsBeforeSave,false)==juce::JSON::toString(snap()["mixer"]["chainPresets"],false),
              "User chain preset catalog survives host reload exactly");
        check(orderOf(0)=="BQ"&&effectSettings(0)==baselineSettings,
              "Reload keeps B chain position and unchanged effect settings");
        presetReply=dronePreset("chainPresetById",[&](juce::DynamicObject& o){o.setProperty("presetId",unsupportedPresetId);});
        check(static_cast<bool>(presetReply["ok"])&&orderOf(0)=="BQ",
              "Reloaded user chain preset still recalls by stable ID");
        // Compare real 64/128-sample production output across a baseline chain,
        // factory recall, and user ID recall that adds a bypassed B position
        // while keeping the same EQ route. All three must be exact.
        command(R"({"operation":"drone","action":"chainReset","id":0})");
        check(static_cast<bool>(strongEqEdit(0)),"Drone audio baseline EQ after chain preset reset");
        command(R"({"operation":"drone","action":"param","id":0,"key":"stepsCount","value":1})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"rate","value":0.25})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"release","value":0.01})");
        command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"pitch","value":0.5})");
        command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"gate","value":1})");
        command(R"({"operation":"setParameter","id":"syncMode","value":0})");
        command(R"({"operation":"setParameter","id":"masterGain","value":1})");
        command(R"({"operation":"drone","action":"stop","id":0})");
        juce::MemoryBlock pcmState;p->getStateInformation(pcmState);
        auto renderPresetCase=[&](const char* action,const char* name,int presetId){
            const auto dir=recoveryDirectory.getChildFile("drone-preset-pcm-"+juce::Uuid().toString());
            auto q=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},dir);
            q->setPlayConfigDetails(2,2,8000,block);
            q->prepareToPlay(8000,block);
            q->setStateInformation(pcmState.getData(),static_cast<int>(pcmState.getSize()));
            juce::AudioBuffer<float> qAudio(2,block);juce::MidiBuffer qMidi;
            auto qPump=[&]{qAudio.clear();q->processBlock(qAudio,qMidi);qMidi.clear();};
            qPump();
            auto sQ=q->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
            auto qRequest=[&](juce::var r){
                r.getDynamicObject()->setProperty("generation",sQ["generation"]);
                r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
                return q->request({r});
            };
            auto* edit=new juce::DynamicObject;
            edit->setProperty("operation","drone");edit->setProperty("action",juce::String(action));edit->setProperty("id",0);
            if(juce::String(action)=="chainSet")edit->setProperty("order","Q");
            else if(juce::String(action)=="chainPreset")edit->setProperty("preset",juce::String(name));
            else if(juce::String(action)=="chainPresetById")edit->setProperty("presetId",presetId);
            check(static_cast<bool>(qRequest(juce::var(edit))["ok"]),"Fresh drone preset PCM setup accepted");
            auto* play=new juce::DynamicObject;
            play->setProperty("operation","drone");play->setProperty("action","play");play->setProperty("id",0);
            check(static_cast<bool>(qRequest(juce::var(play))["ok"]),"Fresh drone preset PCM play accepted");
            for(int n=0;n<8;++n)qPump();
            std::vector<float> samples;
            samples.reserve(static_cast<std::size_t>(block)*2*12);
            for(int n=0;n<12;++n){
                qPump();
                for(int channel=0;channel<2;++channel)
                    for(int i=0;i<block;++i)samples.push_back(qAudio.getSample(channel,i));
            }
            q.reset();dir.deleteRecursively();
            return samples;
        };
        const auto basePcm=renderPresetCase("chainSet","",0);
        const auto factoryPcm=renderPresetCase("chainPreset","Master Glue",0);
        const auto userPcm=renderPresetCase("chainPresetById","",unsupportedPresetId);
        auto samePcm=[&](const std::vector<float>& left,const std::vector<float>& right){
            if(left.empty()||left.size()!=right.size())return false;
            double difference=0;
            for(std::size_t i=0;i<left.size();++i)
                difference=std::max(difference,std::abs(static_cast<double>(left[i])-right[i]));
            return difference<=1e-9;
        };
        double pcmEnergy=0;for(const float value:basePcm)pcmEnergy+=std::abs(static_cast<double>(value));
        check(pcmEnergy>1e-6,"Drone chain preset PCM fixture is audible");
        check(samePcm(basePcm,factoryPcm),"Factory drone chain preset keeps order-only PCM unchanged");
        check(samePcm(basePcm,userPcm),"User drone chain preset preserves bypassed B position with unchanged PCM");
    }
    // Explicit saved master values survive a reload; only the fresh default moved.
    {
        auto setMaster=[&](double value){
            auto r=juce::JSON::parse(juce::String(R"({"operation":"setParameter","id":"masterGain","value":)")+juce::String(value)+"}");
            return p->request({r});
        };
        check(static_cast<bool>(setMaster(0.0)["ok"]),"Muted MASTER accepted");
        juce::MemoryBlock zeroState;p->getStateInformation(zeroState);
        check(static_cast<bool>(setMaster(0.37)["ok"]),"Temporary MASTER edit accepted");
        p->setStateInformation(zeroState.getData(),static_cast<int>(zeroState.getSize()));pump();
        check(std::abs(double(snap()["masterGain"]))<1e-9,"Saved muted zero restores unchanged");
        check(static_cast<bool>(setMaster(0.37)["ok"]),"Non-default MASTER accepted");
        juce::MemoryBlock customState;p->getStateInformation(customState);
        check(static_cast<bool>(setMaster(0.5)["ok"]),"MASTER reset accepted");
        p->setStateInformation(customState.getData(),static_cast<int>(customState.getSize()));pump();
        const auto savedMaster=p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
        check(std::abs(double(savedMaster["masterGain"])-0.37)<1e-6,"Saved non-default MASTER restores unchanged");
    }
    // Factory drone synth presets: one shared native catalog, atomic
    // revision/expiry-fenced recall, preserved notes/CLR/FX/transport, honest
    // older/unknown state retention, copy and audible native PCM effect.
    {
        auto synthCatalog=[&](){return snap()["dronePresets"];};
        auto catalogEntry=[&](const juce::String& name)->juce::var {
            const auto catalog=synthCatalog();
            for(int i=0;i<catalog.size();++i)
                if(catalog[i]["name"].toString()==name)return catalog[i];
            return {};
        };
        const auto catalog=synthCatalog();
        const char* const analogOrder[]={
            "Init","Goth Pad","Witch Lead","Summit Drone","Cinematic","Deep Space","Anxiety",
            "Dark Kick","Syn Tom","Indus Cymbal","Metal Crash","Noise Hat","Industrial Snare",
            "Data Stream","Happy Kick","Happy Snare","Happy Hihat","Happy Tom",
            "Cold Bass","Doppelganger","Acid Rain","Happy Pluck","Broken Circuit"};
        const char* const analogGroups[]={
            "Ambient/Drone","Ambient/Drone","Ambient/Drone","Ambient/Drone","Ambient/Drone","Ambient/Drone","Ambient/Drone",
            "Rhythm/Perc","Rhythm/Perc","Rhythm/Perc","Rhythm/Perc","Rhythm/Perc","Rhythm/Perc","Rhythm/Perc",
            "Rhythm/Perc","Rhythm/Perc","Rhythm/Perc","Rhythm/Perc",
            "Bass/Lead","Bass/Lead","Bass/Lead","Bass/Lead","FX/Other"};
        check(catalog.size()==48,"Factory drone synth catalog keeps 23 analog plus 25 model-specific presets");
        for(int i=0;i<catalog.size();++i){
            check(static_cast<bool>(catalog[i]["available"]),"Every factory drone preset is applicable");
            check(catalog[i]["name"].isString()&&catalog[i]["group"].isString()&&catalog[i]["params"].isObject(),
                  "Catalog entry exposes name, group and exact reference params");
            check(catalog[i]["model"].isInt()&&int(catalog[i]["model"])>=0&&int(catalog[i]["model"])<=5
                  &&catalog[i]["modelName"].isString(),"Catalog entry exposes native model metadata");
        }
        for(int i=0;i<23;++i){
            check(catalog[i]["name"].toString()==analogOrder[i]
                  &&catalog[i]["group"].toString()==analogGroups[i]
                  &&int(catalog[i]["model"])==0
                  &&catalog[i]["modelName"].toString()=="Analog",
                  "All 23 analog presets keep exact reference order, group, name and Analog identity");
        }
        int groupCounts[4]={0,0,0,0};
        const char* const analogGroupNames[]={"Ambient/Drone","Rhythm/Perc","Bass/Lead","FX/Other"};
        for(int i=0;i<23;++i)
            for(int g=0;g<4;++g)if(catalog[i]["group"].toString()==analogGroupNames[g])++groupCounts[g];
        check(groupCounts[0]==7&&groupCounts[1]==11&&groupCounts[2]==4&&groupCounts[3]==1,
              "Analog catalog group membership is exactly Ambient/Drone 7, Rhythm/Perc 11, Bass/Lead 4, FX/Other 1");
        int modelCounts[5]={0,0,0,0,0};
        for(int i=23;i<catalog.size();++i){
            const int model=int(catalog[i]["model"]);
            if(model>=1&&model<=5)++modelCounts[model-1];
        }
        check(modelCounts[0]>=1&&modelCounts[1]>=1&&modelCounts[2]>=1&&modelCounts[3]>=1
              &&modelCounts[4]>=1,
              "Every non-analog model exposes musical factory presets");
        const auto subKickEntry=catalogEntry("Sub Kick");
        const auto frozenEntry=catalogEntry("Frozen Cloud");
        const auto handDrumEntry=catalogEntry("Hand Drum");
        check(int(subKickEntry["model"])==1&&subKickEntry["group"].toString()=="Kick"
              &&subKickEntry["params"]["model"].toString()=="kick"
              &&std::abs(double(subKickEntry["params"]["pitchAmount"])-40.0)<1e-9,
              "Kick factory presets use native Kick model metadata and parameters");
        check(int(frozenEntry["model"])==4&&frozenEntry["group"].toString()=="Texture"
              &&frozenEntry["params"]["model"].toString()=="texture"
              &&std::abs(double(frozenEntry["params"]["textureMorph"])-0.25)<1e-9,
              "Texture factory presets use native Texture model metadata and parameters");
        check(int(handDrumEntry["model"])==5&&handDrumEntry["group"].toString()=="Natural"
              &&handDrumEntry["params"]["model"].toString()=="natural"
              &&std::abs(double(handDrumEntry["params"]["modal"])-0.5)<1e-9
              &&std::abs(double(handDrumEntry["params"]["strike"])-0.65)<1e-9,
              "Natural factory presets use native Natural model metadata and existing percussion parameters");
        const auto initEntry=catalogEntry("Init");
        const auto brokenEntry=catalogEntry("Broken Circuit");
        const auto indusEntry=catalogEntry("Indus Cymbal");
        check(initEntry["group"].toString()=="Ambient/Drone"
              &&std::abs(double(initEntry["params"]["cutoff"])-1200.0)<1e-9
              &&initEntry["params"]["filterType"].toString()=="lowpass"
              &&initEntry["params"]["osc1Type"].toString()=="triangle"
              &&initEntry["params"]["osc2Type"].toString()=="sawtooth",
              "Catalog retains reference values and enum text");
        check(std::abs(double(brokenEntry["params"]["envMod"])+1000.0)<1e-9
              &&std::abs(double(brokenEntry["params"]["lfoRate"])-45.0)<1e-9
              &&std::abs(double(indusEntry["params"]["fmAmt"])-4500.0)<1e-9,
              "Catalog edge values (negative envMod, LFO 45, FM 4500) stay exact");
        // Deterministic notes cleared to silent gates, unrelated parameters and
        // an active EQ chain must survive synth preset recall untouched.
        command(R"({"operation":"drone","action":"generate","id":0,"rhythm":"Fill","seed":21})");
        command(R"({"operation":"drone","action":"clear","id":0})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"stepsCount","value":8})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"rate","value":16})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"pan","value":0.4})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"vibratoRate","value":7})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"scale","value":3})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"drive","value":42})");
        const auto beforeRecall=droneState(0);
        const auto revisionBefore=static_cast<juce::int64>(snap()["droneParamRevisions"][0]);
        auto recallSynth=[&](const juce::String& name){
            auto* edit=new juce::DynamicObject;
            edit->setProperty("operation","drone");edit->setProperty("action","synthPreset");edit->setProperty("id",0);
            edit->setProperty("preset",name);
            edit->setProperty("expectedRevision",static_cast<juce::int64>(snap()["droneParamRevisions"][0]));
            edit->setProperty("generation",snap()["generation"]);
            edit->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return p->request({juce::var(edit)});
        };
        auto reply=recallSynth("Broken Circuit");
        check(static_cast<bool>(reply["ok"]),"Factory drone synth preset recall accepted");
        const auto afterRecall=droneState(0);
        check(afterRecall["synthPreset"].toString()=="Broken Circuit","Recall records the exact factory preset name");
        const auto revisionAfter=static_cast<juce::int64>(reply["paramRevision"]);
        check(revisionAfter>revisionBefore
              &&static_cast<juce::int64>(snap()["droneParamRevisions"][0])==revisionAfter,
              "Recall advances the drone parameter revision");
        auto checkParam=[&](const char* key,double expected){
            const double actual=double(declared(0,key));
            check(std::abs(actual-expected)<1e-6,(juce::String("Preset parameter ")+key+" matches reference").toRawUTF8());
        };
        checkParam("volume",0.4);checkParam("detune",50);checkParam("unison",0.25);checkParam("subMix",0);
        checkParam("noiseMix",0.25);checkParam("cutoff",1400);checkParam("res",22);checkParam("envMod",-1000);
        checkParam("attack",0.01);checkParam("decay",0.15);checkParam("sustain",0.4);checkParam("release",0.15);
        checkParam("punch",0);checkParam("fmAmt",1000);checkParam("lfoRate",45);checkParam("lfoDepth",1800);
        checkParam("glide",0);checkParam("filterType",2);checkParam("osc1Type",3);checkParam("osc2Type",1);
        // Params absent from this reference preset (drive/pan/vibrato/scale/
        // stepsCount/rate) and the note grid/CLR gates stay exactly unchanged.
        checkParam("drive",42);checkParam("pan",0.4);checkParam("vibratoRate",7);checkParam("scale",3);
        checkParam("stepsCount",8);checkParam("rate",16);
        for(const auto* key:{"steps","gates","vels","chain","signalChain","fxMask","name","muted","playing"})
            check(juce::JSON::toString(beforeRecall[key],false)==juce::JSON::toString(afterRecall[key],false),
                  (juce::String("Synth preset recall preserves drone ")+key).toRawUTF8());
        const auto beforeAlloc=operations;
        watching=true;pump();watching=false;
        check(operations==beforeAlloc,"Zero callback allocation/free during drone synth preset recall");
        // Unknown, malformed, expired, generation-mismatched and stale requests
        // all reject without touching parameters, preset metadata or revision.
        const auto rejectedBase=droneState(0);
        const auto rejectedRevision=static_cast<juce::int64>(snap()["droneParamRevisions"][0]);
        auto expectSynthReject=[&](const std::function<void(juce::DynamicObject&)>& mutate,const char* why){
            auto* edit=new juce::DynamicObject;
            edit->setProperty("operation","drone");edit->setProperty("action","synthPreset");edit->setProperty("id",0);
            edit->setProperty("preset","Init");
            edit->setProperty("expectedRevision",static_cast<juce::int64>(snap()["droneParamRevisions"][0]));
            edit->setProperty("generation",snap()["generation"]);
            edit->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            mutate(*edit);
            const auto rejected=p->request({juce::var(edit)});
            check(!static_cast<bool>(rejected["ok"])
                  &&juce::JSON::toString(rejectedBase,false)==juce::JSON::toString(droneState(0),false)
                  &&static_cast<juce::int64>(snap()["droneParamRevisions"][0])==rejectedRevision,why);
        };
        expectSynthReject([](juce::DynamicObject& o){o.setProperty("preset","Not A Factory Preset");},"Unknown factory drone preset rejected atomically");
        expectSynthReject([](juce::DynamicObject& o){o.setProperty("preset",123);},"Malformed factory preset name rejected atomically");
        expectSynthReject([](juce::DynamicObject& o){o.setProperty("preset","");},"Empty factory preset name rejected atomically");
        expectSynthReject([](juce::DynamicObject& o){o.setProperty("expectedRevision","bad");},"Malformed expected revision rejected atomically");
        expectSynthReject([](juce::DynamicObject& o){o.setProperty("expectedRevision",-1);},"Negative expected revision rejected atomically");
        expectSynthReject([rejectedRevision](juce::DynamicObject& o){o.setProperty("expectedRevision",rejectedRevision-1);},"Stale parameter revision rejected atomically");
        expectSynthReject([](juce::DynamicObject& o){o.setProperty("generation",0);},"Invalid audio generation rejected atomically");
        expectSynthReject([&](juce::DynamicObject& o){o.setProperty("generation",static_cast<int>(snap()["generation"])+1);},"Wrong audio generation rejected atomically");
        expectSynthReject([](juce::DynamicObject& o){o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()-1000));},"Expired preset command rejected atomically");
        expectSynthReject([&](juce::DynamicObject& o){o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+6001));},"Overlong preset command expiry rejected atomically");
        {
            auto* missing=new juce::DynamicObject;
            missing->setProperty("operation","drone");missing->setProperty("action","synthPreset");missing->setProperty("id",0);
            missing->setProperty("preset","Init");
            missing->setProperty("generation",snap()["generation"]);
            missing->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            check(!static_cast<bool>(p->request({juce::var(missing)})["ok"])
                  &&juce::JSON::toString(rejectedBase,false)==juce::JSON::toString(droneState(0),false),
                  "Missing parameter revision rejected atomically");
        }
        // A parameter edit advances the revision; an old revision cannot then
        // overwrite the edit. Current-revision recall still uses the full range.
        check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"cutoff","value":4321})")["ok"]),
              "Drone parameter edit before stale preset test accepted");
        const auto editedRevision=static_cast<juce::int64>(snap()["droneParamRevisions"][0]);
        check(editedRevision>rejectedRevision,"Parameter edit advances drone parameter revision");
        auto* staleEdit=new juce::DynamicObject;
        staleEdit->setProperty("operation","drone");staleEdit->setProperty("action","synthPreset");staleEdit->setProperty("id",0);
        staleEdit->setProperty("preset","Init");staleEdit->setProperty("expectedRevision",rejectedRevision);
        staleEdit->setProperty("generation",snap()["generation"]);
        staleEdit->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        check(!static_cast<bool>(p->request({juce::var(staleEdit)})["ok"]),"Stale preset after parameter edit rejected");
        check(std::abs(double(declared(0,"cutoff"))-4321.0)<1e-9,"Rejected stale preset preserves newer parameter edit");
        reply=recallSynth("Indus Cymbal");
        check(static_cast<bool>(reply["ok"]),"Wide-range factory preset accepted");
        checkParam("fmAmt",4500);checkParam("noiseMix",0.6);checkParam("cutoff",4000);checkParam("lfoRate",12);
        checkParam("lfoDepth",500);checkParam("filterType",1);checkParam("osc1Type",3);checkParam("osc2Type",2);
        checkParam("noiseType",0);checkParam("drive",42);
        // Rapid ordering: each accepted recall's revision fences the next one.
        reply=recallSynth("Cold Bass");
        check(static_cast<bool>(reply["ok"]),"First rapid synth preset accepted");
        const auto rapidRevision=static_cast<juce::int64>(reply["paramRevision"]);
        auto* second=new juce::DynamicObject;
        second->setProperty("operation","drone");second->setProperty("action","synthPreset");second->setProperty("id",0);
        second->setProperty("preset","Goth Pad");second->setProperty("expectedRevision",rapidRevision);
        second->setProperty("generation",snap()["generation"]);
        second->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        reply=p->request({juce::var(second)});
        check(static_cast<bool>(reply["ok"])&&static_cast<juce::int64>(reply["paramRevision"])>rapidRevision,
              "Second ordered synth preset accepted with fresh revision");
        checkParam("cutoff",700);checkParam("attack",1.5);checkParam("subMix",0.35);
        check(droneState(0)["synthPreset"].toString()=="Goth Pad","Rapid ordering ends on the last accepted preset");
        // Complete copy carries the recalled preset name and parameters.
        reply=command(R"({"operation":"drone","action":"copy","id":0,"target":1})");
        check(static_cast<bool>(reply["ok"]),"Complete copy of a recalled preset drone accepted");
        check(droneState(1)["synthPreset"].toString()=="Goth Pad"
              &&std::abs(double(declared(1,"cutoff"))-700.0)<1e-6
              &&juce::JSON::toString(droneState(0)["steps"],false)==juce::JSON::toString(droneState(1)["steps"],false)
              &&juce::JSON::toString(droneState(0)["chain"],false)==juce::JSON::toString(droneState(1)["chain"],false),
              "Copy transfers recalled synth params, preset metadata, notes and chain");
        // Saved-state roundtrip retains the exact model and factory catalog;
        // restore allocates fresh revisions so pre-restore requests cannot apply.
        const auto beforeSynthSave=droneState(0);
        const auto revisionsBeforeSave=snap()["droneParamRevisions"];
        juce::MemoryBlock synthSaved;p->getStateInformation(synthSaved);
        p->setStateInformation(synthSaved.getData(),static_cast<int>(synthSaved.getSize()));pump();
        check(juce::JSON::toString(beforeSynthSave,false)==juce::JSON::toString(droneState(0),false),
              "Recalled synth preset and chain/notes survive host reload exactly");
        check(juce::JSON::toString(catalog,false)==juce::JSON::toString(synthCatalog(),false),
              "Factory drone preset catalog is identical after reload");
        check(static_cast<juce::int64>(snap()["droneParamRevisions"][0])>static_cast<juce::int64>(revisionsBeforeSave[0]),
              "Reload allocates fresh drone parameter revisions");
        auto* preReload=new juce::DynamicObject;
        preReload->setProperty("operation","drone");preReload->setProperty("action","synthPreset");preReload->setProperty("id",0);
        preReload->setProperty("preset","Init");preReload->setProperty("expectedRevision",static_cast<juce::int64>(revisionsBeforeSave[0]));
        preReload->setProperty("generation",snap()["generation"]);
        preReload->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        check(!static_cast<bool>(p->request({juce::var(preReload)})["ok"])
              &&juce::JSON::toString(beforeSynthSave,false)==juce::JSON::toString(droneState(0),false),
              "Pre-reload preset revision cannot apply after restore");
        auto xml=p->getXmlFromBinary(synthSaved.getData(),static_cast<int>(synthSaved.getSize()));
        check(xml!=nullptr,"Synth preset state is XML");
        auto tree=juce::ValueTree::fromXml(*xml);
        check(tree.isValid(),"Synth preset state tree");
        auto olderTree=tree.createCopy();
        olderTree.getChildWithName("DroneState").getChild(0).removeProperty("synthPreset",nullptr);
        juce::MemoryBlock olderState;p->copyXmlToBinary(*olderTree.createXml(),olderState);
        p->setStateInformation(olderState.getData(),static_cast<int>(olderState.getSize()));pump();
        check(droneState(0)["synthPreset"].toString().isEmpty()
              &&std::abs(double(declared(0,"cutoff"))-700.0)<1e-6
              &&juce::JSON::toString(droneState(0)["chain"],false)==juce::JSON::toString(beforeSynthSave["chain"],false),
              "Older saved state without synthPreset defaults empty and keeps its parameters/FX");
        auto unknownTree=tree.createCopy();
        unknownTree.getChildWithName("DroneState").getChild(0).setProperty("synthPreset","Future User Preset",nullptr);
        juce::MemoryBlock unknownState;p->copyXmlToBinary(*unknownTree.createXml(),unknownState);
        p->setStateInformation(unknownState.getData(),static_cast<int>(unknownState.getSize()));pump();
        check(droneState(0)["synthPreset"].toString()=="Future User Preset"
              &&std::abs(double(declared(0,"cutoff"))-700.0)<1e-6,
              "Unknown saved preset name is retained honestly with its parameters");
        reply=recallSynth("Init");
        check(static_cast<bool>(reply["ok"])&&droneState(0)["synthPreset"].toString()=="Init",
              "Unknown saved preset name can be replaced by a factory recall");
        auto clearSynth=[&](const juce::String& action,juce::int64 expected){
            auto* edit=new juce::DynamicObject;
            edit->setProperty("operation","drone");edit->setProperty("action",action);edit->setProperty("id",0);
            edit->setProperty("expectedRevision",expected);
            edit->setProperty("generation",snap()["generation"]);
            edit->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return p->request({juce::var(edit)});
        };
        const auto beforeClearPreset=droneState(0);
        const auto clearRevision=static_cast<juce::int64>(snap()["droneParamRevisions"][0]);
        check(!static_cast<bool>(clearSynth("synthPresetClear",clearRevision-1)["ok"])
              &&juce::JSON::toString(beforeClearPreset,false)==juce::JSON::toString(droneState(0),false),
              "Stale preset-label clear rejected without mutation");
        reply=clearSynth("synthPresetClear",clearRevision);
        check(static_cast<bool>(reply["ok"])&&droneState(0)["synthPreset"].toString().isEmpty()
              &&std::abs(double(declared(0,"cutoff"))-1200.0)<1e-6
              &&juce::JSON::toString(droneState(0)["steps"],false)==juce::JSON::toString(beforeClearPreset["steps"],false),
              "Placeholder/clear action clears only the remembered preset label");
        // Deterministic production PCM: identical saved starting state, fresh
        // processor/restore per factory preset; the recalled synth parameters
        // must produce audible, distinct stereo output through the real Engine.
        command(R"({"operation":"drone","action":"stop","id":0})");
        command(R"({"operation":"drone","action":"mute","id":0,"value":false})");
        command(R"({"operation":"drone","action":"chainReset","id":0})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"stepsCount","value":1})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"rate","value":0.25})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"release","value":0.01})");
        command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"pitch","value":0.5})");
        command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"gate","value":1})");
        command(R"({"operation":"setParameter","id":"syncMode","value":0})");
        command(R"({"operation":"setParameter","id":"masterGain","value":1})");
        juce::MemoryBlock pcmState;p->getStateInformation(pcmState);
        auto renderSynthPcm=[&](const char* presetName,int startModel=-1){
            const auto dir=recoveryDirectory.getChildFile("drone-synth-preset-pcm-"+juce::Uuid().toString());
            auto q=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},dir);
            q->setPlayConfigDetails(2,2,8000,block);
            q->prepareToPlay(8000,block);
            q->setStateInformation(pcmState.getData(),static_cast<int>(pcmState.getSize()));
            juce::AudioBuffer<float> qAudio(2,block);juce::MidiBuffer qMidi;
            auto qPump=[&]{qAudio.clear();q->processBlock(qAudio,qMidi);qMidi.clear();};
            qPump();
            auto qSnap=q->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
            auto qRequest=[&](juce::var r){
                r.getDynamicObject()->setProperty("generation",qSnap["generation"]);
                r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
                return q->request({r});
            };
            if(startModel>=0){
                auto* modelEdit=new juce::DynamicObject;
                modelEdit->setProperty("operation","drone");modelEdit->setProperty("action","param");modelEdit->setProperty("id",0);
                modelEdit->setProperty("key","model");modelEdit->setProperty("value",startModel);
                check(static_cast<bool>(qRequest(juce::var(modelEdit))["ok"]),"Fresh processor selects non-Analog start model for PCM");
                qSnap=q->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
            }
            auto* edit=new juce::DynamicObject;
            edit->setProperty("operation","drone");edit->setProperty("action","synthPreset");edit->setProperty("id",0);
            edit->setProperty("preset",juce::String(presetName));
            edit->setProperty("expectedRevision",static_cast<juce::int64>(qSnap["droneParamRevisions"][0]));
            check(static_cast<bool>(qRequest(juce::var(edit))["ok"]),"Fresh processor accepts factory synth preset for PCM");
            auto* play=new juce::DynamicObject;
            play->setProperty("operation","drone");play->setProperty("action","play");play->setProperty("id",0);
            check(static_cast<bool>(qRequest(juce::var(play))["ok"]),"Fresh processor plays factory synth preset");
            for(int n=0;n<8;++n)qPump();
            std::vector<float> samples;samples.reserve(static_cast<std::size_t>(block)*2*12);
            for(int n=0;n<12;++n){
                qPump();
                for(int channel=0;channel<2;++channel)
                    for(int i=0;i<block;++i)samples.push_back(qAudio.getSample(channel,i));
            }
            q.reset();dir.deleteRecursively();
            return samples;
        };
        const auto initPcm=renderSynthPcm("Init");
        const auto brokenPcm=renderSynthPcm("Broken Circuit");
        double initEnergy=0,brokenEnergy=0,maxPresetDifference=0;
        for(const float value:initPcm)initEnergy+=std::abs(static_cast<double>(value));
        for(const float value:brokenPcm)brokenEnergy+=std::abs(static_cast<double>(value));
        if(initPcm.size()==brokenPcm.size())
            for(std::size_t i=0;i<initPcm.size();++i)
                maxPresetDifference=std::max(maxPresetDifference,std::abs(static_cast<double>(initPcm[i])-brokenPcm[i]));
        check(initEnergy>1e-6&&brokenEnergy>1e-6,"Factory synth presets produce audible native stereo PCM");
        check(maxPresetDifference>1e-4,"Recalled factory synth parameters distinctly change audible PCM");
        for(int startModel=1;startModel<=5;++startModel){
            const auto analogFromModelPcm=renderSynthPcm("Broken Circuit",startModel);
            double analogEnergy=0,modelDifference=0;
            for(const float value:analogFromModelPcm)analogEnergy+=std::abs(static_cast<double>(value));
            if(analogFromModelPcm.size()==brokenPcm.size())
                for(std::size_t i=0;i<analogFromModelPcm.size();++i)
                    modelDifference=std::max(modelDifference,std::abs(static_cast<double>(analogFromModelPcm[i])-static_cast<double>(brokenPcm[i])));
            check(analogEnergy>1e-6&&modelDifference<1e-6,
                  (juce::String("Analog factory recall from non-Analog model ")+juce::String(startModel)+" produces reference Analog PCM").toRawUTF8());
        }
        std::cerr<<"AUDIT drone synth presets init="<<initEnergy<<" broken="<<brokenEnergy
                 <<" maxDifference="<<maxPresetDifference<<'\n';
        // Model-aware factory recall switches native model and appended controls
        // while retaining notes, sequence, chain and remembered preset name.
        struct ModelFactoryCase { const char* preset; int model; const char* key; double value; };
        const ModelFactoryCase modelFactories[]={
            {"Sub Kick",1,"pitchAmount",40.0},
            {"Noise Snare",2,"noiseMix",0.85},
            {"Anvil Strike",3,"ampDecay",0.42},
            {"Granular Storm",4,"attack",0.05},
            {"Hand Drum",5,"modal",0.5}};
        const auto beforeModelRecall=droneState(0);
        for(const auto& item:modelFactories){
            const auto r=recallSynth(item.preset);
            check(static_cast<bool>(r["ok"]),(juce::String("Model factory preset recall accepted: ")+item.preset).toRawUTF8());
            const auto state=droneState(0);
            check(state["synthPreset"].toString()==item.preset
                  &&static_cast<int>(state["params"]["model"])==item.model
                  &&std::abs(double(state["params"][item.key])-item.value)<1e-5,
                  (juce::String("Model factory preset applies model and parameters: ")+item.preset).toRawUTF8());
            for(const auto* key:{"steps","gates","vels","chain","signalChain","fxMask","name","muted","playing"})
                check(juce::JSON::toString(beforeModelRecall[key],false)==juce::JSON::toString(state[key],false),
                      (juce::String("Model factory preset preserves drone ")+key).toRawUTF8());
        }
        const auto modelPcm=[&](const char* name){return renderSynthPcm(name);};
        const auto kickPcm=modelPcm("Sub Kick");
        const auto snarePcm=modelPcm("Noise Snare");
        const auto metalPcm=modelPcm("Anvil Strike");
        const auto texturePcm=modelPcm("Granular Storm");
        const auto naturalPcm=modelPcm("Hand Drum");
        const auto pcmEnergy=[](const std::vector<float>& samples){
            double energy=0;for(const float v:samples)energy+=std::abs(double(v));return energy;};
        const auto pcmDifference=[](const std::vector<float>& a,const std::vector<float>& b){
            double difference=0;
            if(a.size()==b.size())for(std::size_t i=0;i<a.size();++i)
                difference=std::max(difference,std::abs(double(a[i])-double(b[i])));
            return difference;};
        check(pcmEnergy(kickPcm)>1e-6&&pcmEnergy(snarePcm)>1e-6
              &&pcmEnergy(metalPcm)>1e-6&&pcmEnergy(texturePcm)>1e-6
              &&pcmEnergy(naturalPcm)>1e-6,
              "Every model-specific factory preset produces audible native stereo PCM");
        check(pcmDifference(kickPcm,snarePcm)>1e-4&&pcmDifference(kickPcm,metalPcm)>1e-4
              &&pcmDifference(kickPcm,texturePcm)>1e-4&&pcmDifference(kickPcm,naturalPcm)>1e-4
              &&pcmDifference(initPcm,kickPcm)>1e-4,
              "Kick, Snare, Metal, Texture and Natural factory presets produce distinct audible output");
        // Analog factory presets recalled from any non-Analog model must
        // return the model to Analog, apply the exact reference parameters,
        // preserve notes/velocities/chain/name/transport and produce audible
        // PCM identical to the same preset recalled from Analog.
        auto expectedCatalogValue=[&](const juce::String& key,const juce::var& value)->double {
            if(!value.isString())return static_cast<double>(value);
            const auto text=value.toString();
            if(key=="filterType")
                return text=="lowpass"?0.0:(text=="highpass"?1.0:(text=="bandpass"?2.0:3.0));
            if(key=="noiseType")
                return text=="white"?0.0:(text=="pink"?1.0:2.0);
            return text=="sine"?0.0:(text=="triangle"?1.0:(text=="sawtooth"?2.0:(text=="square"?3.0:4.0)));
        };
        const auto beforeAnalogRecall=droneState(0);
        const char* const preservedKeys[]={"steps","gates","vels","chain","signalChain","fxMask","name","muted","playing"};
        for(int modelId=1;modelId<=5;++modelId){
            for(int i=0;i<23;++i){
                auto* modelEdit=new juce::DynamicObject;
                modelEdit->setProperty("operation","drone");modelEdit->setProperty("action","param");modelEdit->setProperty("id",0);
                modelEdit->setProperty("key","model");modelEdit->setProperty("value",modelId);
                modelEdit->setProperty("generation",snap()["generation"]);
                modelEdit->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
                check(static_cast<bool>(p->request({juce::var(modelEdit)})["ok"])
                      &&static_cast<int>(droneState(0)["params"]["model"])==modelId,
                      "Native drone selects non-Analog model before analog factory recall");
                const auto presetName=catalog[i]["name"].toString();
                const auto r=recallSynth(presetName);
                const auto state=droneState(0);
                check(static_cast<bool>(r["ok"])&&static_cast<int>(state["params"]["model"])==0
                      &&state["synthPreset"].toString()==presetName,
                      (juce::String("Analog factory preset resets non-Analog model to Analog: ")+presetName).toRawUTF8());
                const auto* presetParams=catalog[i]["params"].getDynamicObject();
                check(presetParams!=nullptr,"Analog catalog entry exposes reference params");
                if(presetParams!=nullptr)
                    for(const auto& property:presetParams->getProperties()){
                        const auto key=property.name.toString();
                        const auto actual=double(state["params"][key.toRawUTF8()]);
                        const auto expected=expectedCatalogValue(key,property.value);
                        check(std::abs(actual-expected)<1e-5,
                              (juce::String("Analog factory preset applies expected ")+key+" from model "+juce::String(modelId)+": "+presetName).toRawUTF8());
                    }
                for(const auto* key:preservedKeys)
                    check(juce::JSON::toString(beforeAnalogRecall[key],false)==juce::JSON::toString(state[key],false),
                          (juce::String("Analog factory preset from non-Analog model preserves drone ")+key).toRawUTF8());
            }
        }
    }
    // User synth preset library: bounded stable-ID persistence, shared
    // save/apply/delete commands, atomic stale/expiry/malformed/capacity
    // rejection, parameter-only recall isolation, state migration and audible PCM.
    {
        const char* const synthKeys[]={
            "volume","detune","unison","subMix","noiseMix","osc1Type","osc2Type","subType","noiseType",
            "cutoff","res","envMod","drive","attack","decay","sustain","release","punch","fmAmt",
            "lfoRate","lfoDepth","vibratoRate","vibratoDepth","pan","glide","filterType",
            "model","strike","pitchAmount","pitchDecay","ampDecay","tone","brightness","variation","modal",
            "textureMorph","textureMotion","textureGrain"
        };
        auto userPresetList=[&](){return p->request({juce::JSON::parse(R"({"operation":"drone","action":"userPresetList"})")});};
        auto droneRevision=[&](int id){return static_cast<juce::int64>(snap()["droneParamRevisions"][id]);};
        auto libraryRevision=[&]{return static_cast<juce::int64>(snap()["droneUserPresetRevision"]);};
        auto droneEditRequest=[&](const juce::String& action,const std::function<void(juce::DynamicObject&)>& fill){
            auto* edit=new juce::DynamicObject;
            edit->setProperty("operation","drone");
            edit->setProperty("action",action);
            if(fill)fill(*edit);
            if(!edit->hasProperty("generation"))edit->setProperty("generation",snap()["generation"]);
            if(!edit->hasProperty("expiresAt"))edit->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return p->request({juce::var(edit)});
        };
        auto stateSignature=[&](){
            const auto s=snap();
            auto* root=new juce::DynamicObject;
            root->setProperty("drones",s["drones"]);
            root->setProperty("revisions",s["droneParamRevisions"]);
            root->setProperty("libraryRevision",s["droneUserPresetRevision"]);
            root->setProperty("library",userPresetList()["presets"]);
            return juce::JSON::toString(juce::var(root),false);
        };
        auto expectUserReject=[&](const juce::String& action,const std::function<void(juce::DynamicObject&)>& fill,const char* why){
            const auto before=stateSignature();
            const auto r=droneEditRequest(action,fill);
            check(!static_cast<bool>(r["ok"]),why);
            check(before==stateSignature(),why);
            return r;
        };
        auto setDroneParam=[&](int id,const char* key,double value){
            const auto r=droneEditRequest("param",[&](juce::DynamicObject& o){
                o.setProperty("id",id);o.setProperty("key",juce::String(key));o.setProperty("value",value);
            });
            check(static_cast<bool>(r["ok"]),(juce::String("User preset fixture param ")+key).toRawUTF8());
        };
        check(static_cast<int>(snap()["droneUserPresets"].size())==0,"Fresh user synth preset library is empty");
        check(userPresetList()["presets"].size()==0,"Fresh user synth preset list is empty");
        command(R"({"operation":"drone","action":"stopAll"})");
        command(R"({"operation":"drone","action":"mute","id":0,"value":false})");
        command(R"({"operation":"drone","action":"chainReset","id":0})");
        setDroneParam(0,"volume",0.4);
        setDroneParam(0,"detune",21);
        setDroneParam(0,"unison",0.2);
        setDroneParam(0,"subMix",0.2);
        setDroneParam(0,"noiseMix",0.15);
        setDroneParam(0,"osc1Type",3);
        setDroneParam(0,"osc2Type",1);
        setDroneParam(0,"subType",3);
        setDroneParam(0,"noiseType",2);
        setDroneParam(0,"cutoff",333);
        setDroneParam(0,"res",7);
        setDroneParam(0,"envMod",-250);
        setDroneParam(0,"drive",13);
        setDroneParam(0,"attack",0.03);
        setDroneParam(0,"decay",0.4);
        setDroneParam(0,"sustain",0.55);
        setDroneParam(0,"release",0.25);
        setDroneParam(0,"punch",120);
        setDroneParam(0,"fmAmt",300);
        setDroneParam(0,"lfoRate",11);
        setDroneParam(0,"lfoDepth",130);
        setDroneParam(0,"vibratoRate",7);
        setDroneParam(0,"vibratoDepth",12);
        setDroneParam(0,"pan",0.4);
        setDroneParam(0,"glide",0.15);
        setDroneParam(0,"filterType",2);
        setDroneParam(0,"stepsCount",8);
        setDroneParam(0,"rate",16);
        setDroneParam(0,"scale",3);
        command(R"({"operation":"drone","action":"generate","id":0,"rhythm":"Fill","seed":19})");
        command(R"({"operation":"drone","action":"step","id":0,"index":2,"field":"pitch","value":0.75})");
        command(R"({"operation":"drone","action":"step","id":0,"index":2,"field":"velocity","value":0.6})");
        command(R"({"operation":"drone","action":"step","id":0,"index":3,"field":"gate","value":0})");
        command(R"({"operation":"drone","action":"name","id":0,"value":"Source Synth"})");
        command(R"({"operation":"drone","action":"chainSet","id":0,"order":"Q","effect":"equalizer","enabled":true})");
        const auto firstSave=droneEditRequest("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","My Lead Patch");
            o.setProperty("expectedRevision",droneRevision(0));
            o.setProperty("expectedLibraryRevision",libraryRevision());
        });
        check(static_cast<bool>(firstSave["ok"]),"First user synth preset save accepted");
        check(static_cast<juce::int64>(firstSave["preset"]["id"])==1
              &&firstSave["preset"]["name"].toString()=="My Lead Patch",
              "First user synth preset receives stable ID and exact name");
        check(static_cast<juce::int64>(firstSave["libraryRevision"])>0
              &&static_cast<juce::int64>(firstSave["paramRevision"])>0,
              "User synth preset save advances library and parameter revisions");
        check(droneState(0)["synthPreset"].toString()=="My Lead Patch","Save records the exact user preset label");
        check(snap()["droneUserPresets"].size()==1
              &&snap()["droneUserPresets"][0]["id"].toString()=="1"
              &&snap()["droneUserPresets"][0]["name"].toString()=="My Lead Patch",
              "Snapshot lists saved user synth preset ID/name");
        const auto savedParams1=firstSave["preset"]["params"];
        check(savedParams1.isObject()&&savedParams1.getDynamicObject()->getProperties().size()==38,
              "Saved user synth preset captures model and all bounded synth parameters");
        for(const auto* key:synthKeys){
            check(savedParams1.getProperty(key,{}).isVoid()==false,
                  (juce::String("Saved user preset contains synth param ")+key).toRawUTF8());
            const auto live=droneState(0)["params"][key];
            check(std::abs(double(savedParams1[key])-double(live))<1e-6,
                  (juce::String("Saved user preset matches current param ")+key).toRawUTF8());
        }
        for(const auto* key:{"rate","stepsCount","scale","muted"})
            check(!savedParams1.getDynamicObject()->hasProperty(key),
                  (juce::String("Saved user preset excludes sequence/transport param ")+key).toRawUTF8());
        // Second distinct saved sound for audible PCM comparison.
        setDroneParam(0,"cutoff",5200);
        setDroneParam(0,"volume",0.9);
        setDroneParam(0,"drive",60);
        setDroneParam(0,"res",18);
        setDroneParam(0,"fmAmt",100);
        const auto secondSave=droneEditRequest("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","Bright Lead");
            o.setProperty("expectedRevision",droneRevision(0));
            o.setProperty("expectedLibraryRevision",libraryRevision());
        });
        check(static_cast<bool>(secondSave["ok"])
              &&static_cast<juce::int64>(secondSave["preset"]["id"])==2,
              "Second user synth preset receives next monotonic ID");
        // Destination state with distinct synth, notes, sequence, chain and transport/name.
        setDroneParam(0,"cutoff",999);
        setDroneParam(0,"pan",-0.5);
        setDroneParam(0,"vibratoRate",3);
        setDroneParam(0,"drive",5);
        setDroneParam(0,"filterType",0);
        setDroneParam(0,"res",1);
        setDroneParam(0,"stepsCount",4);
        setDroneParam(0,"rate",1);
        setDroneParam(0,"scale",0);
        command(R"({"operation":"drone","action":"generate","id":0,"rhythm":"Random","seed":7})");
        command(R"({"operation":"drone","action":"step","id":0,"index":1,"field":"pitch","value":0.15})");
        command(R"({"operation":"drone","action":"name","id":0,"value":"Destination Synth"})");
        command(R"({"operation":"drone","action":"chainReset","id":0})");
        command(R"({"operation":"drone","action":"chainSet","id":0,"order":"G","effect":"griz","enabled":true})");
        command(R"({"operation":"drone","action":"mute","id":0,"value":true})");
        const auto beforeUserApply=droneState(0);
        const auto applyRevisionBefore=droneRevision(0);
        const auto applyLibraryBefore=libraryRevision();
        const auto applyReply=droneEditRequest("userPresetApply",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("presetId",1);
            o.setProperty("expectedRevision",applyRevisionBefore);
            o.setProperty("expectedLibraryRevision",applyLibraryBefore);
        });
        check(static_cast<bool>(applyReply["ok"]),"User synth preset apply accepted");
        check(static_cast<juce::int64>(applyReply["paramRevision"])>applyRevisionBefore
              &&static_cast<juce::int64>(applyReply["libraryRevision"])==applyLibraryBefore,
              "User synth preset apply advances drone revision only");
        const auto afterUserApply=droneState(0);
        check(afterUserApply["synthPreset"].toString()=="My Lead Patch",
              "User synth preset apply records the exact remembered name");
        for(const auto* key:synthKeys){
            check(std::abs(double(afterUserApply["params"][key])-double(savedParams1[key]))<1e-6,
                  (juce::String("User synth preset restores synth param ")+key).toRawUTF8());
        }
        check(std::abs(double(afterUserApply["params"]["rate"])-1)<1e-6
              &&static_cast<int>(afterUserApply["params"]["stepsCount"])==4
              &&static_cast<int>(afterUserApply["params"]["scale"])==0,
              "User synth preset preserves sequence timing and scale");
        for(const auto* key:{"steps","gates","vels","chain"})
            check(juce::JSON::toString(beforeUserApply[key],false)==juce::JSON::toString(afterUserApply[key],false),
                  (juce::String("User synth preset preserves drone ")+key).toRawUTF8());
        check(afterUserApply["name"].toString()=="Destination Synth"
              &&static_cast<bool>(afterUserApply["muted"])
              &&!static_cast<bool>(afterUserApply["playing"])
              &&afterUserApply["state"].toString()=="stopped"
              &&static_cast<int>(afterUserApply["fxMask"])==static_cast<int>(beforeUserApply["fxMask"]),
              "User synth preset preserves name, transport, mute and FX chain state");
        const auto beforeUserCallbackOps=operations;
        watching=true;pump();watching=false;
        check(operations==beforeUserCallbackOps,"Zero callback allocation/free around user synth preset state");
        // Atomic fail-closed rejection matrix.
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","My Lead Patch");
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Duplicate user synth preset name rejected atomically");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","Init");
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
        },"User synth preset factory-name collision rejected atomically");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","   ");
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Blank user synth preset name rejected atomically");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name",juce::String("Bad\nName"));
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Control character user synth preset name rejected atomically");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name",juce::String(std::string(65,'x')));
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Overlong user synth preset name rejected atomically");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name",123);
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Malformed user synth preset name type rejected atomically");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","Stale Library");
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision()-1);
        },"Stale library revision save rejected atomically");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","Stale Drone");
            o.setProperty("expectedRevision",droneRevision(0)-1);o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Stale drone revision save rejected atomically");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","Bad Revision");
            o.setProperty("expectedRevision","bad");o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Malformed drone revision save rejected atomically");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","Bad Library Revision");
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision","bad");
        },"Malformed library revision save rejected atomically");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","Bad Generation");
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
            o.setProperty("generation",static_cast<int>(snap()["generation"])+1);
        },"Wrong generation user preset save rejected atomically");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","Expired Save");
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
            o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()-1000));
        },"Expired user preset save rejected atomically");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","Far Save");
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
            o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+6001));
        },"Overlong user preset save expiry rejected atomically");
        expectUserReject("userPresetApply",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("presetId",999);
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Unknown user synth preset ID rejected atomically");
        expectUserReject("userPresetApply",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("presetId","bad");
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Malformed user synth preset ID rejected atomically");
        expectUserReject("userPresetApply",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("presetId",0);
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Zero user synth preset ID rejected atomically");
        expectUserReject("userPresetApply",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("presetId",1);
            o.setProperty("expectedRevision",droneRevision(0)-1);o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Stale drone revision apply rejected atomically");
        expectUserReject("userPresetApply",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("presetId",1);
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision()-1);
        },"Stale library revision apply rejected atomically");
        expectUserReject("userPresetApply",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("presetId",1);
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
            o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()-1000));
        },"Expired user preset apply rejected atomically");
        expectUserReject("userPresetApply",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("presetId",1);
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
            o.setProperty("generation",0);
        },"Invalid generation user preset apply rejected atomically");
        const auto missingGenerationBefore=stateSignature();
        {
            auto* raw=new juce::DynamicObject;
            raw->setProperty("operation","drone");raw->setProperty("action","userPresetSave");
            raw->setProperty("id",0);raw->setProperty("name","Missing Generation");
            raw->setProperty("expectedRevision",droneRevision(0));
            raw->setProperty("expectedLibraryRevision",libraryRevision());
            raw->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            check(!static_cast<bool>(p->request({juce::var(raw)})["ok"])
                  &&missingGenerationBefore==stateSignature(),
                  "Missing generation user preset save rejected atomically");
            auto* rawExpiry=new juce::DynamicObject;
            rawExpiry->setProperty("operation","drone");rawExpiry->setProperty("action","userPresetApply");
            rawExpiry->setProperty("id",0);rawExpiry->setProperty("presetId",1);
            rawExpiry->setProperty("expectedRevision",droneRevision(0));
            rawExpiry->setProperty("expectedLibraryRevision",libraryRevision());
            rawExpiry->setProperty("generation",snap()["generation"]);
            check(!static_cast<bool>(p->request({juce::var(rawExpiry)})["ok"])
                  &&missingGenerationBefore==stateSignature(),
                  "Missing expiry user preset apply rejected atomically");
        }
        for(const auto* action:{"userPresetDelete"}){
            expectUserReject(action,[&](juce::DynamicObject& o){
                o.setProperty("presetId",999);o.setProperty("expectedLibraryRevision",libraryRevision());
            },"Unknown user preset delete rejected atomically");
            expectUserReject(action,[&](juce::DynamicObject& o){
                o.setProperty("presetId","bad");o.setProperty("expectedLibraryRevision",libraryRevision());
            },"Malformed user preset delete ID rejected atomically");
            expectUserReject(action,[&](juce::DynamicObject& o){
                o.setProperty("presetId",2);o.setProperty("expectedLibraryRevision",libraryRevision()-1);
            },"Stale library revision delete rejected atomically");
            expectUserReject(action,[&](juce::DynamicObject& o){
                o.setProperty("presetId",2);
            },"Missing library revision delete rejected atomically");
            expectUserReject(action,[&](juce::DynamicObject& o){
                o.setProperty("presetId",2);o.setProperty("expectedLibraryRevision",libraryRevision());
                o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()-1000));
            },"Expired user preset delete rejected atomically");
        }
        // Capacity bound, max-length name and stable ID anchor across deletion.
        for(int id=3;id<=32;++id){
            const juce::String name=id==3?juce::String(std::string(64,'P')):juce::String("User Fill ")+juce::String(id);
            const auto fill=droneEditRequest("userPresetSave",[&](juce::DynamicObject& o){
                o.setProperty("id",0);o.setProperty("name",name);
                o.setProperty("expectedRevision",droneRevision(0));
                o.setProperty("expectedLibraryRevision",libraryRevision());
            });
            check(static_cast<bool>(fill["ok"])
                  &&static_cast<juce::int64>(fill["preset"]["id"])==id,
                  (juce::String("User preset fill accepted for ID ")+juce::String(id)).toRawUTF8());
        }
        check(snap()["droneUserPresets"].size()==32,"User synth preset capacity reaches exactly 32");
        const auto overflow=droneEditRequest("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","Capacity Overflow");
            o.setProperty("expectedRevision",droneRevision(0));
            o.setProperty("expectedLibraryRevision",libraryRevision());
        });
        check(!static_cast<bool>(overflow["ok"])&&overflow["error"].toString().contains("full"),
              "User synth preset capacity rejects a 33rd preset atomically");
        const auto beforeDeleteDrone=droneState(0);
        const auto beforeDeleteDroneRevision=droneRevision(0);
        const auto beforeDeleteLibraryRevision=libraryRevision();
        const auto deleteId4=droneEditRequest("userPresetDelete",[&](juce::DynamicObject& o){
            o.setProperty("presetId",4);
            o.setProperty("expectedLibraryRevision",beforeDeleteLibraryRevision);
        });
        check(static_cast<bool>(deleteId4["ok"])
              &&static_cast<juce::int64>(deleteId4["libraryRevision"])>beforeDeleteLibraryRevision,
              "User synth preset delete accepted with fresh library revision");
        const auto listedAfterDelete=userPresetList();
        check(listedAfterDelete["presets"].size()==31
              &&juce::JSON::toString(beforeDeleteDrone,false)==juce::JSON::toString(droneState(0),false)
              &&droneRevision(0)==beforeDeleteDroneRevision,
              "User synth preset delete removes only its library entry");
        for(int i=0;i<listedAfterDelete["presets"].size();++i)
            check(static_cast<juce::int64>(listedAfterDelete["presets"][i]["id"])!=4,
                  "Deleted user synth preset ID is absent from the list");
        expectUserReject("userPresetApply",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("presetId",4);
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Deleted user synth preset cannot be applied");
        const auto saveAfterDelete=droneEditRequest("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","After Delete");
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
        });
        check(static_cast<bool>(saveAfterDelete["ok"])
              &&static_cast<juce::int64>(saveAfterDelete["preset"]["id"])==33,
              "Deleted user synth preset ID is never reused; next ID is 33");
        const auto deleteId33=droneEditRequest("userPresetDelete",[&](juce::DynamicObject& o){
            o.setProperty("presetId",33);o.setProperty("expectedLibraryRevision",libraryRevision());
        });
        check(static_cast<bool>(deleteId33["ok"])&&userPresetList()["presets"].size()==31,
              "User preset ID 33 can be deleted while keeping next anchor");
        // Persistence, fresh restore revisions, unknown label honesty and v2 compat.
        const auto fullDrones=snap()["drones"];
        const auto fullListBeforeSave=userPresetList();
        const auto oldLibraryRevision=libraryRevision();
        const auto oldDroneRevision=droneRevision(0);
        juce::MemoryBlock fullState;p->getStateInformation(fullState);
        auto fullXml=p->getXmlFromBinary(fullState.getData(),static_cast<int>(fullState.getSize()));
        check(fullXml!=nullptr,"User preset state is XML");
        auto fullTree=juce::ValueTree::fromXml(*fullXml);
        check(fullTree.isValid(),"User preset state tree valid");
        const auto storedDroneState=fullTree.getChildWithName("DroneState");
        check(storedDroneState.getProperty("version").toString()=="7"
              &&storedDroneState.getChildWithName("DroneSynthPresetLibrary").isValid()
              &&storedDroneState.getChildWithName("DroneSynthPresetLibrary").getProperty("nextPresetId").toString()=="34"
              &&storedDroneState.getChildWithName("DroneSynthPresetLibrary").getNumChildren()==31,
              "DroneState v7 stores bounded user synth preset library with next ID anchor");
        p->setStateInformation(fullState.getData(),static_cast<int>(fullState.getSize()));pump();
        check(juce::JSON::toString(fullDrones,false)==juce::JSON::toString(snap()["drones"],false),
              "User preset session drones survive host reload exactly");
        check(juce::JSON::toString(fullListBeforeSave["presets"],false)==juce::JSON::toString(userPresetList()["presets"],false),
              "User synth preset IDs, names and params survive host reload exactly");
        check(libraryRevision()>oldLibraryRevision&&droneRevision(0)>oldDroneRevision,
              "Reload allocates fresh user preset and drone revisions");
        expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","Pre Reload Stale");
            o.setProperty("expectedRevision",droneRevision(0));
            o.setProperty("expectedLibraryRevision",oldLibraryRevision);
        },"Pre-reload library revision cannot save after restore");
        expectUserReject("userPresetApply",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("presetId",1);
            o.setProperty("expectedRevision",oldDroneRevision);
            o.setProperty("expectedLibraryRevision",libraryRevision());
        },"Pre-reload drone revision cannot apply after restore");
        expectUserReject("userPresetDelete",[&](juce::DynamicObject& o){
            o.setProperty("presetId",5);o.setProperty("expectedLibraryRevision",oldLibraryRevision);
        },"Pre-reload library revision cannot delete after restore");
        const auto afterReloadSave=droneEditRequest("userPresetSave",[&](juce::DynamicObject& o){
            o.setProperty("id",0);o.setProperty("name","After Reload");
            o.setProperty("expectedRevision",droneRevision(0));o.setProperty("expectedLibraryRevision",libraryRevision());
        });
        check(static_cast<bool>(afterReloadSave["ok"])
              &&static_cast<juce::int64>(afterReloadSave["preset"]["id"])==34,
              "Reload preserves monotonic next user preset ID 34");
        command(R"({"operation":"drone","action":"name","id":0,"value":"Destination Synth"})");
        // Unknown saved label remains verbatim alongside the persisted library.
        auto unknownLabelTree=fullTree.createCopy();
        unknownLabelTree.getChildWithName("DroneState").getChild(0).setProperty("synthPreset","Future User Preset",nullptr);
        juce::MemoryBlock unknownLabelState;p->copyXmlToBinary(*unknownLabelTree.createXml(),unknownLabelState);
        p->setStateInformation(unknownLabelState.getData(),static_cast<int>(unknownLabelState.getSize()));pump();
        check(droneState(0)["synthPreset"].toString()=="Future User Preset"
              &&juce::JSON::toString(fullListBeforeSave["presets"],false)==juce::JSON::toString(userPresetList()["presets"],false),
              "Unknown saved label stays honest and preserves user synth library");
        // Restore full state for malformed-load and PCM checks.
        p->setStateInformation(fullState.getData(),static_cast<int>(fullState.getSize()));pump();
        // Older v2 DroneState without library loads empty library and exact drones.
        auto olderStateTree=fullTree.createCopy();
        olderStateTree.getChildWithName("DroneState").removeChild(olderStateTree.getChildWithName("DroneState").getChildWithName("DroneSynthPresetLibrary"),nullptr);
        for(int childIndex=0;childIndex<olderStateTree.getChildWithName("DroneState").getNumChildren();++childIndex){
            auto droneNode=olderStateTree.getChildWithName("DroneState").getChild(childIndex);
            if(droneNode.hasType("Drone"))
                droneNode.removeChild(droneNode.getChildWithName("Freeze"),nullptr);
        }
        olderStateTree.getChildWithName("DroneState").setProperty("version",2,nullptr);
        juce::MemoryBlock olderStateBlock;p->copyXmlToBinary(*olderStateTree.createXml(),olderStateBlock);
        p->setStateInformation(olderStateBlock.getData(),static_cast<int>(olderStateBlock.getSize()));pump();
        check(snap()["droneUserPresets"].size()==0&&userPresetList()["presets"].size()==0,
              "Older DroneState v2 loads with an empty user synth preset library");
        check(juce::JSON::toString(fullDrones,false)==juce::JSON::toString(snap()["drones"],false),
              "Older DroneState v2 keeps drone parameters, notes and chain");
        p->setStateInformation(fullState.getData(),static_cast<int>(fullState.getSize()));pump();
        auto expectMalformedTree=[&](juce::ValueTree bad,const char* why){
            const auto before=stateSignature();
            juce::MemoryBlock block;p->copyXmlToBinary(*bad.createXml(),block);
            p->setStateInformation(block.getData(),static_cast<int>(block.getSize()));pump();
            check(before==stateSignature(),why);
        };
        {
            auto bad=fullTree.createCopy();
            bad.getChildWithName("DroneState").removeChild(bad.getChildWithName("DroneState").getChildWithName("DroneSynthPresetLibrary"),nullptr);
            expectMalformedTree(bad,"DroneState v3 missing library rejected atomically");
        }
        {
            auto bad=fullTree.createCopy();
            auto node=bad.getChildWithName("DroneState").getChildWithName("DroneSynthPresetLibrary").getChild(1);
            node.setProperty("id","1",nullptr);
            expectMalformedTree(bad,"Duplicate user synth preset ID rejected atomically");
        }
        {
            auto bad=fullTree.createCopy();
            auto lib=bad.getChildWithName("DroneState").getChildWithName("DroneSynthPresetLibrary");
            lib.getChild(1).setProperty("name",lib.getChild(0).getProperty("name"),nullptr);
            expectMalformedTree(bad,"Duplicate user synth preset name rejected atomically");
        }
        {
            auto bad=fullTree.createCopy();
            auto node=bad.getChildWithName("DroneState").getChildWithName("DroneSynthPresetLibrary").getChild(0);
            auto tokens=juce::StringArray::fromTokens(node.getProperty("params").toString()," ","");
            tokens.remove(static_cast<int>(tokens.size())-1);
            node.setProperty("params",tokens.joinIntoString(" "),nullptr);
            expectMalformedTree(bad,"Truncated user preset params rejected atomically");
        }
        {
            auto bad=fullTree.createCopy();
            auto node=bad.getChildWithName("DroneState").getChildWithName("DroneSynthPresetLibrary").getChild(0);
            auto tokens=juce::StringArray::fromTokens(node.getProperty("params").toString()," ","");
            tokens.set(0,"9");
            node.setProperty("params",tokens.joinIntoString(" "),nullptr);
            expectMalformedTree(bad,"Out-of-range user preset params rejected atomically");
        }
        {
            auto bad=fullTree.createCopy();
            bad.getChildWithName("DroneState").getChildWithName("DroneSynthPresetLibrary").setProperty("nextPresetId","1",nullptr);
            expectMalformedTree(bad,"User preset ID anchor below stored IDs rejected atomically");
        }
        {
            auto bad=fullTree.createCopy();
            auto lib=bad.getChildWithName("DroneState").getChildWithName("DroneSynthPresetLibrary");
            while(lib.getNumChildren()<=32){
                auto extra=lib.getChild(0).createCopy();
                extra.setProperty("id",juce::String(1000+lib.getNumChildren()),nullptr);
                extra.setProperty("name",juce::String("Extra ")+juce::String(lib.getNumChildren()),nullptr);
                lib.appendChild(extra,nullptr);
            }
            lib.setProperty("nextPresetId","2000",nullptr);
            expectMalformedTree(bad,"Over-capacity saved user preset library rejected atomically");
        }
        // Model-aware user presets, legacy 26-value compatibility, rename and
        // model/sound roundtrip. These run after the analog library regressions
        // so the original analog save/apply/delete/capacity behavior is retained.
        {
            auto findListEntry=[&](const juce::String& name)->juce::var {
                const auto list=userPresetList()["presets"];
                for(int i=0;i<list.size();++i)if(list[i]["name"].toString()==name)return list[i];
                return {};
            };
            const auto analogNamed=findListEntry("My Lead Patch");
            check(analogNamed.isObject(),"Analog user preset fixture is present before model tests");
            const auto analogPresetId=static_cast<juce::int64>(analogNamed["id"]);
            // Legacy saved library entries with exactly 26 space-separated values
            // load as Analog with neutral model controls and remain applicable.
            {
                auto legacyTree=fullTree.createCopy();
                auto lib=legacyTree.getChildWithName("DroneState").getChildWithName("DroneSynthPresetLibrary");
                check(lib.getNumChildren()>0,"Legacy library fixture has a stored preset");
                auto node=lib.getChild(0);
                auto tokens=juce::StringArray::fromTokens(node.getProperty("params").toString()," ","");
                check(tokens.size()==38,"Current saved user preset stores 38 values");
                juce::String legacyText;
                for(int i=0;i<26;++i){if(i)legacyText+=' ';legacyText+=tokens[i];}
                node.setProperty("params",legacyText,nullptr);
                juce::MemoryBlock legacyBlock;p->copyXmlToBinary(*legacyTree.createXml(),legacyBlock);
                p->setStateInformation(legacyBlock.getData(),static_cast<int>(legacyBlock.getSize()));pump();
                const auto list=userPresetList()["presets"];
                check(list.size()>0&&list[0]["params"]["model"].toString()=="0"
                      &&list[0]["params"].getDynamicObject()->getProperties().size()==38,
                      "Legacy 26-value saved user preset loads as Analog with default model controls");
                const auto legacyName=list[0]["name"].toString();
                const auto legacyId=static_cast<juce::int64>(list[0]["id"]);
                const auto legacyApply=droneEditRequest("userPresetApply",[&](juce::DynamicObject& o){
                    o.setProperty("id",0);o.setProperty("presetId",legacyId);
                    o.setProperty("expectedRevision",droneRevision(0));
                    o.setProperty("expectedLibraryRevision",libraryRevision());
                });
                check(static_cast<bool>(legacyApply["ok"])
                      &&droneState(0)["synthPreset"].toString()==legacyName
                      &&static_cast<int>(droneState(0)["params"]["model"])==0,
                      "Legacy 26-value user preset applies as an Analog sound");
                p->setStateInformation(fullState.getData(),static_cast<int>(fullState.getSize()));pump();
            }
            // Rename keeps stable ID and sound, updates remembered drone labels,
            // advances the library revision and rejects conflicts/stale edits.
            {
                const auto beforeRenameDrone=droneState(0);
                const auto beforeParams=analogNamed["params"];
                const auto renamedName=juce::String("Analog Lead Renamed");
                const auto renameReply=droneEditRequest("userPresetRename",[&](juce::DynamicObject& o){
                    o.setProperty("presetId",analogPresetId);
                    o.setProperty("name",renamedName);
                    o.setProperty("expectedLibraryRevision",libraryRevision());
                });
                check(static_cast<bool>(renameReply["ok"])
                      &&static_cast<juce::int64>(renameReply["libraryRevision"])>0,
                      "User preset rename accepted with fresh library revision");
                const auto afterRenameDrone=droneState(0);
                check(afterRenameDrone["synthPreset"].toString()==(""+(beforeRenameDrone["synthPreset"].toString()=="My Lead Patch"?renamedName:beforeRenameDrone["synthPreset"].toString())),
                      "User preset rename updates affected remembered drone labels");
                for(const auto* key:{"steps","gates","vels","chain","signalChain","fxMask","name","muted","playing"})
                    check(juce::JSON::toString(beforeRenameDrone[key],false)==juce::JSON::toString(afterRenameDrone[key],false),
                          (juce::String("User preset rename preserves drone ")+key).toRawUTF8());
                const auto renamedEntry=findListEntry(renamedName);
                check(renamedEntry.isObject()
                      &&static_cast<juce::int64>(renamedEntry["id"])==analogPresetId
                      &&juce::JSON::toString(renamedEntry["params"],false)==juce::JSON::toString(beforeParams,false),
                      "User preset rename keeps stable ID and exact sound parameters");
                const auto sameNameBefore=stateSignature();
                const auto sameNameRevision=libraryRevision();
                const auto sameNameReply=droneEditRequest("userPresetRename",[&](juce::DynamicObject& o){
                    o.setProperty("presetId",analogPresetId);
                    o.setProperty("name",renamedName);
                    o.setProperty("expectedLibraryRevision",sameNameRevision);
                });
                check(static_cast<bool>(sameNameReply["ok"])
                      &&static_cast<juce::int64>(sameNameReply["presetId"])==analogPresetId
                      &&static_cast<juce::int64>(sameNameReply["libraryRevision"])==sameNameRevision
                      &&sameNameBefore==stateSignature(),
                      "Same-name user preset rename is a safe no-op without advancing sound or library state");
                const auto sameNameEntry=findListEntry(renamedName);
                check(sameNameEntry.isObject()
                      &&static_cast<juce::int64>(sameNameEntry["id"])==analogPresetId
                      &&juce::JSON::toString(sameNameEntry["params"],false)==juce::JSON::toString(beforeParams,false),
                      "Same-name user preset rename keeps stable ID and exact sound parameters");
                expectUserReject("userPresetRename",[&](juce::DynamicObject& o){
                    o.setProperty("presetId",analogPresetId);o.setProperty("name",renamedName);
                    o.setProperty("expectedLibraryRevision",libraryRevision()-1);
                },"Stale same-name library revision rename rejected atomically");
                expectUserReject("userPresetRename",[&](juce::DynamicObject& o){
                    o.setProperty("presetId",analogPresetId);o.setProperty("name","Bright Lead");
                    o.setProperty("expectedLibraryRevision",libraryRevision());
                },"Duplicate user preset rename rejected atomically");
                expectUserReject("userPresetRename",[&](juce::DynamicObject& o){
                    o.setProperty("presetId",analogPresetId);o.setProperty("name","Init");
                    o.setProperty("expectedLibraryRevision",libraryRevision());
                },"Factory-name user preset rename rejected atomically");
                expectUserReject("userPresetRename",[&](juce::DynamicObject& o){
                    o.setProperty("presetId",analogPresetId);o.setProperty("name","Bad\nName");
                    o.setProperty("expectedLibraryRevision",libraryRevision());
                },"Invalid user preset rename name rejected atomically");
                expectUserReject("userPresetRename",[&](juce::DynamicObject& o){
                    o.setProperty("presetId",999);o.setProperty("name","Missing Preset");
                    o.setProperty("expectedLibraryRevision",libraryRevision());
                },"Unknown user preset rename rejected atomically");
                expectUserReject("userPresetRename",[&](juce::DynamicObject& o){
                    o.setProperty("presetId",analogPresetId);o.setProperty("name","Stale Rename");
                    o.setProperty("expectedLibraryRevision",libraryRevision()-1);
                },"Stale library revision rename rejected atomically");
                expectUserReject("userPresetRename",[&](juce::DynamicObject& o){
                    o.setProperty("presetId",analogPresetId);o.setProperty("name","Bad Revision");
                    o.setProperty("expectedLibraryRevision","bad");
                },"Malformed library revision rename rejected atomically");
            }
            // Saving with a non-analog model captures model and appended controls;
            // applying restores model/sound while preserving notes, chain, name.
            {
                setDroneParam(0,"model",4);
                setDroneParam(0,"textureMorph",0.82);
                setDroneParam(0,"textureMotion",0.71);
                setDroneParam(0,"textureGrain",0.19);
                setDroneParam(0,"tone",0.44);
                setDroneParam(0,"attack",0.07);
                const auto modelSave=droneEditRequest("userPresetSave",[&](juce::DynamicObject& o){
                    o.setProperty("id",0);o.setProperty("name","Texture User Model");
                    o.setProperty("expectedRevision",droneRevision(0));
                    o.setProperty("expectedLibraryRevision",libraryRevision());
                });
                check(static_cast<bool>(modelSave["ok"]),"Texture user synth preset save accepted");
                const auto modelPresetId=static_cast<juce::int64>(modelSave["preset"]["id"]);
                check(static_cast<int>(modelSave["preset"]["model"])==4
                      &&static_cast<int>(modelSave["preset"]["params"]["model"])==4
                      &&std::abs(double(modelSave["preset"]["params"]["textureMorph"])-0.82)<1e-6,
                      "Saved model user preset captures model and texture sound controls");
                check(snap()["droneUserPresets"][snap()["droneUserPresets"].size()-1]["model"]
                          .toString()=="4",
                      "Snapshot reports saved user preset model for menu grouping");
                // Different live model/sound and notes/sequence to protect on recall.
                setDroneParam(0,"model",1);
                setDroneParam(0,"strike",0.11);
                command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"pitch","value":0.25})");
                command(R"({"operation":"drone","action":"name","id":0,"value":"Model Destination"})");
                const auto beforeModelApply=droneState(0);
                const auto modelApply=droneEditRequest("userPresetApply",[&](juce::DynamicObject& o){
                    o.setProperty("id",0);o.setProperty("presetId",modelPresetId);
                    o.setProperty("expectedRevision",droneRevision(0));
                    o.setProperty("expectedLibraryRevision",libraryRevision());
                });
                check(static_cast<bool>(modelApply["ok"]),"Texture user synth preset apply accepted");
                const auto afterModelApply=droneState(0);
                check(static_cast<int>(afterModelApply["params"]["model"])==4
                      &&std::abs(double(afterModelApply["params"]["textureMorph"])-0.82)<1e-6
                      &&std::abs(double(afterModelApply["params"]["textureMotion"])-0.71)<1e-6
                      &&std::abs(double(afterModelApply["params"]["textureGrain"])-0.19)<1e-6
                      &&std::abs(double(afterModelApply["params"]["attack"])-0.07)<1e-6,
                      "Model user preset restores model and sound parameters");
                check(afterModelApply["synthPreset"].toString()=="Texture User Model"
                      &&afterModelApply["name"].toString()=="Model Destination",
                      "Model user preset restores its label and preserves drone name");
                for(const auto* key:{"steps","gates","vels","chain","signalChain"})
                    check(juce::JSON::toString(beforeModelApply[key],false)==juce::JSON::toString(afterModelApply[key],false),
                          (juce::String("Model user preset preserves drone ")+key).toRawUTF8());
                // Saved-state roundtrip keeps model values and user preset library.
                juce::MemoryBlock modelRoundtrip;p->getStateInformation(modelRoundtrip);
                const auto savedModelDrone=droneState(0);
                const auto savedModelLibrary=userPresetList()["presets"];
                p->setStateInformation(modelRoundtrip.getData(),static_cast<int>(modelRoundtrip.getSize()));pump();
                check(juce::JSON::toString(savedModelDrone,false)==juce::JSON::toString(droneState(0),false)
                      &&juce::JSON::toString(savedModelLibrary,false)==juce::JSON::toString(userPresetList()["presets"],false),
                      "Model-aware drone and user preset library survive saved-state roundtrip");
            }
            // Saving with Natural (model 5) reports model 5 in the save reply,
            // the user preset library and the snapshot catalog used for menu
            // grouping, instead of clamping it to Analog.
            {
                setDroneParam(0,"model",5);
                setDroneParam(0,"strike",0.63);
                setDroneParam(0,"pitchAmount",24.0);
                setDroneParam(0,"pitchDecay",0.07);
                setDroneParam(0,"ampDecay",0.52);
                setDroneParam(0,"modal",0.74);
                setDroneParam(0,"tone",0.41);
                // The shared library reached capacity during earlier model
                // coverage; free the just-verified Texture fixture slot.
                juce::int64 texturePresetId=0;
                const auto existingLibrary=userPresetList()["presets"];
                for(int i=0;i<existingLibrary.size();++i)
                    if(existingLibrary[i]["name"].toString()=="Texture User Model")
                        texturePresetId=static_cast<juce::int64>(existingLibrary[i]["id"]);
                check(texturePresetId>0,"Texture model fixture preset is present before freeing its slot");
                const auto freeNaturalSlot=droneEditRequest("userPresetDelete",[&](juce::DynamicObject& o){
                    o.setProperty("presetId",texturePresetId);
                    o.setProperty("expectedLibraryRevision",libraryRevision());
                });
                check(static_cast<bool>(freeNaturalSlot["ok"]),"Texture fixture preset deleted to free a Natural slot");
                const auto naturalSave=droneEditRequest("userPresetSave",[&](juce::DynamicObject& o){
                    o.setProperty("id",0);o.setProperty("name","Natural User Model");
                    o.setProperty("expectedRevision",droneRevision(0));
                    o.setProperty("expectedLibraryRevision",libraryRevision());
                });
                check(static_cast<bool>(naturalSave["ok"]),
                      (juce::String("Natural user synth preset save rejected: ")+naturalSave["error"].toString()).toRawUTF8());
                const auto naturalPresetId=static_cast<juce::int64>(naturalSave["preset"]["id"]);
                check(static_cast<int>(naturalSave["preset"]["model"])==5
                      &&static_cast<int>(naturalSave["preset"]["params"]["model"])==5
                      &&std::abs(double(naturalSave["preset"]["params"]["strike"])-0.63)<1e-6
                      &&std::abs(double(naturalSave["preset"]["params"]["modal"])-0.74)<1e-6,
                      "Saved Natural user preset reports model 5 and natural sound controls");
                const auto naturalLibrary=userPresetList()["presets"];
                const auto naturalSnapshot=snap();
                check(static_cast<int>(naturalLibrary[naturalLibrary.size()-1]["model"])==5
                      &&naturalSnapshot["droneUserPresets"][naturalSnapshot["droneUserPresets"].size()-1]["model"]
                          .toString()=="5",
                      "User preset library and snapshot report saved Natural model 5 for menu grouping");
                // Different live model/sound and notes/sequence to protect on recall.
                setDroneParam(0,"model",2);
                setDroneParam(0,"strike",0.17);
                command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"pitch","value":0.5})");
                command(R"({"operation":"drone","action":"name","id":0,"value":"Natural Destination"})");
                const auto beforeNaturalApply=droneState(0);
                const auto naturalApply=droneEditRequest("userPresetApply",[&](juce::DynamicObject& o){
                    o.setProperty("id",0);o.setProperty("presetId",naturalPresetId);
                    o.setProperty("expectedRevision",droneRevision(0));
                    o.setProperty("expectedLibraryRevision",libraryRevision());
                });
                check(static_cast<bool>(naturalApply["ok"]),"Natural user synth preset apply accepted");
                const auto afterNaturalApply=droneState(0);
                check(static_cast<int>(afterNaturalApply["params"]["model"])==5
                      &&std::abs(double(afterNaturalApply["params"]["strike"])-0.63)<1e-6
                      &&std::abs(double(afterNaturalApply["params"]["pitchAmount"])-24.0)<1e-6
                      &&std::abs(double(afterNaturalApply["params"]["pitchDecay"])-0.07)<1e-6
                      &&std::abs(double(afterNaturalApply["params"]["ampDecay"])-0.52)<1e-6
                      &&std::abs(double(afterNaturalApply["params"]["modal"])-0.74)<1e-6
                      &&std::abs(double(afterNaturalApply["params"]["tone"])-0.41)<1e-6,
                      "Natural user preset restores model 5 and natural sound parameters");
                check(afterNaturalApply["synthPreset"].toString()=="Natural User Model"
                      &&afterNaturalApply["name"].toString()=="Natural Destination",
                      "Natural user preset restores its label and preserves drone name");
                for(const auto* key:{"steps","gates","vels","chain","signalChain"})
                    check(juce::JSON::toString(beforeNaturalApply[key],false)==juce::JSON::toString(afterNaturalApply[key],false),
                          (juce::String("Natural user preset preserves drone ")+key).toRawUTF8());
                juce::MemoryBlock naturalRoundtrip;p->getStateInformation(naturalRoundtrip);
                const auto savedNaturalDrone=droneState(0);
                const auto savedNaturalLibrary=userPresetList()["presets"];
                p->setStateInformation(naturalRoundtrip.getData(),static_cast<int>(naturalRoundtrip.getSize()));pump();
                check(juce::JSON::toString(savedNaturalDrone,false)==juce::JSON::toString(droneState(0),false)
                      &&juce::JSON::toString(savedNaturalLibrary,false)==juce::JSON::toString(userPresetList()["presets"],false)
                      &&static_cast<int>(userPresetList()["presets"][savedNaturalLibrary.size()-1]["model"])==5,
                      "Natural model-aware drone and user preset library survive saved-state roundtrip");
            }
        }
        // Pre-factory DroneState v6 compatibility: user presets whose names now
        // collide with newly appended factory presets load with exact stable IDs,
        // names, 26-value Analog sound/defaults and remembered drone labels.
        // Both the factory and colliding user preset stay listable/applicable,
        // save/reload preserves them, and new saves/renames still reject factory
        // names atomically (same-name confirmation remains a safe no-op).
        {
            const char* const appendedDefaults[12]={
                "model","strike","pitchAmount","pitchDecay","ampDecay","tone",
                "brightness","variation","modal","textureMorph","textureMotion","textureGrain"};
            const double appendedDefaultValues[12]={0,0.55,18.0,0.035,0.4,0.6,0.55,0.25,0.55,0.35,0.30,0.45};
            auto first26Text=[&](const juce::String& text){
                const auto tokens=juce::StringArray::fromTokens(text," ","");
                check(tokens.size()==38,"Collision fixture starts from 38-value saved params");
                juce::String result;
                for(int i=0;i<26;++i){if(i)result+=' ';result+=tokens[i];}
                return result;
            };
            auto collisionTree=fullTree.createCopy();
            auto collisionRoot=collisionTree.getChildWithName("DroneState");
            auto collisionLib=collisionRoot.getChildWithName("DroneSynthPresetLibrary");
            const auto legacySubKick=first26Text(collisionLib.getChild(0).getProperty("params").toString());
            const auto legacyNoiseSnare=first26Text(collisionLib.getChild(1).getProperty("params").toString());
            while(collisionLib.getNumChildren()>0)collisionLib.removeChild(0,nullptr);
            auto addLegacyPreset=[&](int id,const juce::String& name,const juce::String& params){
                juce::ValueTree node("SynthPreset");
                node.setProperty("id",juce::String(id),nullptr);
                node.setProperty("name",name,nullptr);
                node.setProperty("params",params,nullptr);
                collisionLib.appendChild(node,nullptr);
            };
            addLegacyPreset(7,"Sub Kick",legacySubKick);
            addLegacyPreset(12,"Noise Snare",legacyNoiseSnare);
            collisionLib.setProperty("nextPresetId","13",nullptr);
            collisionRoot.getChild(0).setProperty("synthPreset","Sub Kick",nullptr);
            collisionRoot.getChild(1).setProperty("synthPreset","Noise Snare",nullptr);
            juce::MemoryBlock collisionBlock;
            p->copyXmlToBinary(*collisionTree.createXml(),collisionBlock);
            p->setStateInformation(collisionBlock.getData(),static_cast<int>(collisionBlock.getSize()));pump();
            const auto loadedDrones=snap()["drones"];
            const auto loadedList=userPresetList();
            const auto loadedPresets=loadedList["presets"];
            check(droneState(0)["synthPreset"].toString()=="Sub Kick"
                  &&droneState(1)["synthPreset"].toString()=="Noise Snare",
                  "Legacy factory-colliding user presets preserve remembered drone labels on load");
            check(static_cast<int>(snap()["droneUserPresets"].size())==2
                  &&static_cast<juce::int64>(loadedPresets.size())==2
                  &&static_cast<juce::int64>(loadedPresets[0]["id"])==7
                  &&loadedPresets[0]["name"].toString()=="Sub Kick"
                  &&static_cast<juce::int64>(loadedPresets[1]["id"])==12
                  &&loadedPresets[1]["name"].toString()=="Noise Snare",
                  "Legacy factory-colliding user presets load with exact stable IDs and names");
            const juce::String legacyTexts[2]={legacySubKick,legacyNoiseSnare};
            for(int index=0;index<2;++index){
                const auto entry=loadedPresets[index];
                const auto params=entry["params"];
                check(static_cast<int>(entry["model"])==0
                      &&params.isObject()
                      &&params.getDynamicObject()->getProperties().size()==38,
                      "Legacy factory-colliding user preset loads as 38-value Analog defaults");
                const auto tokens=juce::StringArray::fromTokens(legacyTexts[index]," ","");
                for(int p=0;p<26;++p)
                    check(std::abs(double(params[synthKeys[p]])-tokens[p].getDoubleValue())<1e-6,
                          (juce::String("Legacy colliding preset preserves legacy value ")+synthKeys[p]).toRawUTF8());
                for(int p=0;p<12;++p)
                    check(std::abs(double(params[appendedDefaults[p]])-appendedDefaultValues[p])<1e-6,
                          (juce::String("Legacy colliding preset keeps default ")+appendedDefaults[p]).toRawUTF8());
            }
            bool hasFactorySubKick=false,hasFactoryNoiseSnare=false;
            const auto loadedFactoryCatalog=snap()["dronePresets"];
            for(int i=0;i<loadedFactoryCatalog.size();++i){
                if(loadedFactoryCatalog[i]["name"].toString()=="Sub Kick")hasFactorySubKick=true;
                if(loadedFactoryCatalog[i]["name"].toString()=="Noise Snare")hasFactoryNoiseSnare=true;
            }
            check(loadedFactoryCatalog.size()==48&&hasFactorySubKick&&hasFactoryNoiseSnare,
                  "Factory catalog still exposes both same-named factory presets");
            auto applyUserAndCheck=[&](juce::int64 presetId,const juce::String& expectedName,const juce::String& legacyText){
                const auto beforeRevision=droneRevision(0);
                const auto reply=droneEditRequest("userPresetApply",[&](juce::DynamicObject& o){
                    o.setProperty("id",0);o.setProperty("presetId",presetId);
                    o.setProperty("expectedRevision",beforeRevision);
                    o.setProperty("expectedLibraryRevision",libraryRevision());
                });
                check(static_cast<bool>(reply["ok"]),"Legacy colliding user preset applies by stable ID");
                const auto state=droneState(0);
                const auto tokens=juce::StringArray::fromTokens(legacyText," ","");
                check(state["synthPreset"].toString()==expectedName
                      &&static_cast<int>(state["params"]["model"])==0
                      &&std::abs(double(state["params"]["cutoff"])-tokens[9].getDoubleValue())<1e-6
                      &&std::abs(double(state["params"]["volume"])-tokens[0].getDoubleValue())<1e-6
                      &&std::abs(double(state["params"]["textureMorph"])-0.35)<1e-6,
                      "Applying legacy colliding preset restores 26-value Analog sound and defaults");
                return state;
            };
            applyUserAndCheck(7,"Sub Kick",legacySubKick);
            // Recalling the same-named factory preset uses its exact model/params
            // and leaves the colliding user library entry untouched.
            const auto factorySubKick=droneEditRequest("synthPreset",[&](juce::DynamicObject& o){
                o.setProperty("id",0);o.setProperty("preset","Sub Kick");
                o.setProperty("expectedRevision",droneRevision(0));
            });
            check(static_cast<bool>(factorySubKick["ok"])
                  &&static_cast<int>(droneState(0)["params"]["model"])==1
                  &&std::abs(double(droneState(0)["params"]["pitchAmount"])-40.0)<1e-6
                  &&droneState(0)["synthPreset"].toString()=="Sub Kick"
                  &&static_cast<juce::int64>(userPresetList()["presets"].size())==2,
                  "Same-named factory preset recalls its model without dropping the legacy user preset");
            applyUserAndCheck(12,"Noise Snare",legacyNoiseSnare);
            const auto factoryNoiseSnare=droneEditRequest("synthPreset",[&](juce::DynamicObject& o){
                o.setProperty("id",0);o.setProperty("preset","Noise Snare");
                o.setProperty("expectedRevision",droneRevision(0));
            });
            check(static_cast<bool>(factoryNoiseSnare["ok"])
                  &&static_cast<int>(droneState(0)["params"]["model"])==2
                  &&std::abs(double(droneState(0)["params"]["noiseMix"])-0.85)<1e-6
                  &&droneState(0)["synthPreset"].toString()=="Noise Snare",
                  "Same-named Snare factory preset recalls its model without dropping the legacy user preset");
            // Save/reload preserves the exact IDs, names, params and labels.
            const auto collisionListBeforeSave=userPresetList()["presets"];
            const auto collisionDronesBeforeSave=snap()["drones"];
            juce::MemoryBlock collisionSaved;p->getStateInformation(collisionSaved);
            auto collisionSavedXml=p->getXmlFromBinary(collisionSaved.getData(),static_cast<int>(collisionSaved.getSize()));
            check(collisionSavedXml!=nullptr,"Colliding legacy state saves as valid XML");
            auto collisionSavedTree=juce::ValueTree::fromXml(*collisionSavedXml);
            auto savedLib=collisionSavedTree.getChildWithName("DroneState").getChildWithName("DroneSynthPresetLibrary");
            check(savedLib.getNumChildren()==2
                  &&savedLib.getChild(0).getProperty("name").toString()=="Sub Kick"
                  &&savedLib.getChild(1).getProperty("name").toString()=="Noise Snare"
                  &&savedLib.getProperty("nextPresetId").toString()=="13",
                  "Saved state preserves colliding legacy user preset IDs/names");
            p->setStateInformation(collisionSaved.getData(),static_cast<int>(collisionSaved.getSize()));pump();
            check(juce::JSON::toString(collisionListBeforeSave,false)==juce::JSON::toString(userPresetList()["presets"],false)
                  &&juce::JSON::toString(collisionDronesBeforeSave,false)==juce::JSON::toString(snap()["drones"],false),
                  "Colliding legacy presets and remembered labels survive save/load exactly");
            const auto collisionLibrary=libraryRevision();
            const auto collisionDroneRevision=droneRevision(0);
            const auto collisionSignatureBefore=stateSignature();
            for(const auto* factoryName:{"Sub Kick","Noise Snare"}){
                const auto rejected=expectUserReject("userPresetSave",[&](juce::DynamicObject& o){
                    o.setProperty("id",0);o.setProperty("name",juce::String(factoryName));
                    o.setProperty("expectedRevision",collisionDroneRevision);
                    o.setProperty("expectedLibraryRevision",collisionLibrary);
                },"New user preset save rejects factory-name collision");
                check(rejected["error"].toString().contains("factory preset"),
                      "Rejected factory-name save reports the collision policy");
            }
            const auto sameNameSubKick=droneEditRequest("userPresetRename",[&](juce::DynamicObject& o){
                o.setProperty("presetId",7);o.setProperty("name","Sub Kick");
                o.setProperty("expectedLibraryRevision",collisionLibrary);
            });
            check(static_cast<bool>(sameNameSubKick["ok"])
                  &&static_cast<juce::int64>(sameNameSubKick["presetId"])==7
                  &&static_cast<juce::int64>(sameNameSubKick["libraryRevision"])==collisionLibrary
                  &&collisionSignatureBefore==stateSignature(),
                  "Confirming an unchanged legacy colliding name is a safe no-op");
            const auto renameToFactory=expectUserReject("userPresetRename",[&](juce::DynamicObject& o){
                o.setProperty("presetId",7);o.setProperty("name","Noise Snare");
                o.setProperty("expectedLibraryRevision",collisionLibrary);
            },"Rename to a factory-name collision is rejected atomically");
            check(renameToFactory["error"].toString().contains("factory preset"),
                  "Rejected factory-name rename reports the collision policy");
            const auto collisionDrone0Before=droneState(0);
            const auto collisionDrone1Before=droneState(1);
            const auto renameLegacy=droneEditRequest("userPresetRename",[&](juce::DynamicObject& o){
                o.setProperty("presetId",12);o.setProperty("name","Legacy Snare Renamed");
                o.setProperty("expectedLibraryRevision",collisionLibrary);
            });
            check(static_cast<bool>(renameLegacy["ok"])
                  &&static_cast<juce::int64>(renameLegacy["presetId"])==12
                  &&droneState(0)["synthPreset"].toString()=="Noise Snare"
                  &&static_cast<int>(droneState(0)["params"]["model"])==2
                  &&juce::JSON::toString(droneState(0),false)==juce::JSON::toString(collisionDrone0Before,false)
                  &&droneState(1)["synthPreset"].toString()=="Legacy Snare Renamed"
                  &&static_cast<int>(droneState(1)["params"]["model"])==0
                  &&juce::JSON::toString(droneState(1)["params"],false)==juce::JSON::toString(collisionDrone1Before["params"],false)
                  &&static_cast<juce::int64>(userPresetList()["presets"].size())==2
                  &&userPresetList()["presets"][1]["name"].toString()=="Legacy Snare Renamed",
                  "Renaming a legacy colliding preset relabels only matching-model drones and keeps the factory-labelled model-2 drone");
            // Post-rename recall still resolves the factory name to the model-2
            // synth and the renamed user preset to the Analog legacy sound.
            const auto postRenameFactory=droneEditRequest("synthPreset",[&](juce::DynamicObject& o){
                o.setProperty("id",0);o.setProperty("preset","Noise Snare");
                o.setProperty("expectedRevision",droneRevision(0));
            });
            check(static_cast<bool>(postRenameFactory["ok"])
                  &&droneState(0)["synthPreset"].toString()=="Noise Snare"
                  &&static_cast<int>(droneState(0)["params"]["model"])==2,
                  "Factory Snare recall stays on the model-2 drone after the colliding user preset is renamed");
            const auto postRenameUser=droneEditRequest("userPresetApply",[&](juce::DynamicObject& o){
                o.setProperty("id",1);o.setProperty("presetId",12);
                o.setProperty("expectedRevision",droneRevision(1));
                o.setProperty("expectedLibraryRevision",libraryRevision());
            });
            check(static_cast<bool>(postRenameUser["ok"])
                  &&droneState(1)["synthPreset"].toString()=="Legacy Snare Renamed"
                  &&static_cast<int>(droneState(1)["params"]["model"])==0,
                  "Renamed legacy user preset applies its Analog sound and label by stable ID");
            const auto renamedDrone0=droneState(0);
            const auto renamedDrone1=droneState(1);
            const auto renamedList=userPresetList()["presets"];
            juce::MemoryBlock renamedSaved;p->getStateInformation(renamedSaved);
            p->setStateInformation(renamedSaved.getData(),static_cast<int>(renamedSaved.getSize()));pump();
            check(juce::JSON::toString(renamedDrone0,false)==juce::JSON::toString(droneState(0),false)
                  &&juce::JSON::toString(renamedDrone1,false)==juce::JSON::toString(droneState(1),false)
                  &&juce::JSON::toString(renamedList,false)==juce::JSON::toString(userPresetList()["presets"],false)
                  &&droneState(0)["synthPreset"].toString()=="Noise Snare"
                  &&static_cast<int>(droneState(0)["params"]["model"])==2
                  &&droneState(1)["synthPreset"].toString()=="Legacy Snare Renamed"
                  &&static_cast<int>(droneState(1)["params"]["model"])==0,
                  "Post-rename factory/user labels, models and preset library survive save/reload");
            p->setStateInformation(fullState.getData(),static_cast<int>(fullState.getSize()));pump();
            check(juce::JSON::toString(snap()["drones"],false)==juce::JSON::toString(fullDrones,false),
                  "Restored full state after collision compatibility checks");
        }
        // Audible native PCM for two distinct saved user presets at 64/128 blocks.
        command(R"({"operation":"drone","action":"stopAll"})");
        command(R"({"operation":"drone","action":"mute","id":0,"value":false})");
        command(R"({"operation":"drone","action":"chainReset","id":0})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"stepsCount","value":1})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"rate","value":0.25})");
        command(R"({"operation":"drone","action":"param","id":0,"key":"release","value":0.01})");
        command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"pitch","value":0.5})");
        command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"gate","value":1})");
        command(R"({"operation":"setParameter","id":"syncMode","value":0})");
        command(R"({"operation":"setParameter","id":"masterGain","value":1})");
        juce::MemoryBlock userPcmState;p->getStateInformation(userPcmState);
        auto renderUserPresetPcm=[&](juce::int64 presetId){
            const auto dir=recoveryDirectory.getChildFile("drone-user-synth-pcm-"+juce::Uuid().toString());
            auto q=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},dir);
            q->setPlayConfigDetails(2,2,8000,block);
            q->prepareToPlay(8000,block);
            q->setStateInformation(userPcmState.getData(),static_cast<int>(userPcmState.getSize()));
            juce::AudioBuffer<float> qAudio(2,block);juce::MidiBuffer qMidi;
            auto qPump=[&]{qAudio.clear();q->processBlock(qAudio,qMidi);qMidi.clear();};
            qPump();
            auto qSnap=q->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
            auto qRequest=[&](juce::var r){
                r.getDynamicObject()->setProperty("generation",qSnap["generation"]);
                r.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
                return q->request({r});
            };
            auto* edit=new juce::DynamicObject;
            edit->setProperty("operation","drone");edit->setProperty("action","userPresetApply");edit->setProperty("id",0);
            edit->setProperty("presetId",presetId);
            edit->setProperty("expectedRevision",static_cast<juce::int64>(qSnap["droneParamRevisions"][0]));
            edit->setProperty("expectedLibraryRevision",static_cast<juce::int64>(qSnap["droneUserPresetRevision"]));
            check(static_cast<bool>(qRequest(juce::var(edit))["ok"]),"Fresh processor applies saved user synth preset for PCM");
            auto* play=new juce::DynamicObject;
            play->setProperty("operation","drone");play->setProperty("action","play");play->setProperty("id",0);
            check(static_cast<bool>(qRequest(juce::var(play))["ok"]),"Fresh processor plays saved user synth preset");
            for(int n=0;n<8;++n)qPump();
            std::vector<float> samples;samples.reserve(static_cast<std::size_t>(block)*2*12);
            for(int n=0;n<12;++n){
                qPump();
                for(int channel=0;channel<2;++channel)
                    for(int i=0;i<block;++i)samples.push_back(qAudio.getSample(channel,i));
            }
            q.reset();dir.deleteRecursively();
            return samples;
        };
        const auto leadPcm=renderUserPresetPcm(1);
        const auto brightPcm=renderUserPresetPcm(2);
        double leadEnergy=0,brightEnergy=0,maxUserDifference=0;
        for(const float value:leadPcm)leadEnergy+=std::abs(static_cast<double>(value));
        for(const float value:brightPcm)brightEnergy+=std::abs(static_cast<double>(value));
        if(leadPcm.size()==brightPcm.size())
            for(std::size_t i=0;i<leadPcm.size();++i)
                maxUserDifference=std::max(maxUserDifference,std::abs(static_cast<double>(leadPcm[i])-brightPcm[i]));
        check(leadEnergy>1e-6&&brightEnergy>1e-6,"Saved user synth presets produce audible native stereo PCM");
        check(maxUserDifference>1e-4,"Distinct saved user synth presets change audible native PCM");
        std::cerr<<"AUDIT drone user synth presets lead="<<leadEnergy<<" bright="<<brightEnergy
                 <<" maxDifference="<<maxUserDifference<<'\n';
    }
    droneSoloProcessorTests(block);
    droneExportTests(block);
    std::cout<<"PASS: drone shared command/state, FX chain bus, reproducible editable generation, clear/copy isolation and audible playback\n";
    return 0;
}
static int panicProcessorTests(int block) {
    using namespace aion;
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-panic-" + juce::Uuid().toString());
    check(root.createDirectory().wasOk(), "Panic fixture directory");
    const double rate = 8000.0;
    auto p = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{}, nullptr, nullptr, root.getChildFile("recent.json"),
        root.getChildFile("recovery"));
    p->setMasterRecordLocalStorageForTest(root.getChildFile("master-local"));
    p->setPlayConfigDetails(2, 2, static_cast<int>(rate), block);
    p->prepareToPlay(static_cast<int>(rate), block);
    juce::AudioBuffer<float> audio(2, block);
    juce::MidiBuffer midi;
    auto pump = [&] { audio.clear(); p->processBlock(audio, midi); midi.clear(); };
    auto snap = [&] { return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")}); };
    pump();
    auto req = [&](juce::var request) {
        const auto current = snap();
        request.getDynamicObject()->setProperty("generation", current["generation"]);
        request.getDynamicObject()->setProperty("expiresAt",
            static_cast<double>(juce::Time::currentTimeMillis() + 4000));
        return p->request({request});
    };
    auto command = [&](const char* json) { return req(juce::JSON::parse(json)); };
    auto waitFor = [&](const std::function<bool(const juce::var&)>& predicate, const char* why) {
        for (unsigned n = 0; n < 20000; ++n) {
            const auto value = snap();
            if (predicate(value)) return value;
            pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(false, why);
        return snap();
    };
    auto blockEnergy = [&](int blocks, bool feedInput = false) {
        double energy = 0;
        for (int b = 0; b < blocks; ++b) {
            audio.clear();
            if (feedInput) {
                for (int i = 0; i < block; ++i) {
                    audio.setSample(0, i, 0.25f);
                    audio.setSample(1, i, -0.2f);
                }
            }
            p->processBlock(audio, midi);
            midi.clear();
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < block; ++i)
                    energy += std::abs(static_cast<double>(audio.getSample(c, i)));
        }
        return energy;
    };
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"]),
          "Panic fixture sync off");
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),
          "Panic fixture master gain");
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"inputMonitor","value":0})")["ok"]),
          "Panic fixture monitor off");
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"metronomeEnabled","value":0})")["ok"]),
          "Panic fixture metronome off");
    // Synthetic loop and sampler media.
    std::vector<float> loopLeft(512), loopRight(512);
    for (unsigned i = 0; i < loopLeft.size(); ++i) {
        const double t = static_cast<double>(i) / rate;
        loopLeft[i] = static_cast<float>(0.35 * std::sin(2.0 * 3.141592653589793 * t * 220.0));
        loopRight[i] = static_cast<float>(0.30 * std::cos(2.0 * 3.141592653589793 * t * 330.0));
    }
    const auto loopFile = root.getChildFile("panic-loop.wav");
    const auto loopWav = encodeWav(loopLeft, loopRight, rate, 2, WavEncoding::float32);
    check(loopFile.replaceWithData(loopWav.data(), loopWav.size()), "Panic loop fixture written");
    {
        auto* object = new juce::DynamicObject();
        object->setProperty("operation", "loadLoop");
        object->setProperty("track", 0);
        object->setProperty("path", loopFile.getFullPathName());
        object->setProperty("clearEpoch", static_cast<double>(snap()["tracks"][0]["clearEpoch"]));
        const auto reply = req(juce::var(object));
        check(static_cast<bool>(reply["ok"]), reply["error"].toString().toRawUTF8());
        waitFor([](const juce::var& s) {
            const auto row = s["tracks"][0];
            return row["state"].toString() == "stopped"
                && static_cast<juce::int64>(row["length"]) == 512
                && static_cast<juce::int64>(row["waveformId"]) != 0;
        }, "Panic loop load commits");
    }
    std::vector<float> samplerLeft(400);
    for (unsigned i = 0; i < samplerLeft.size(); ++i)
        samplerLeft[i] = static_cast<float>(0.4 * std::sin(0.05 * static_cast<float>(i)));
    const auto samplerFile = root.getChildFile("panic-sampler.wav");
    const auto samplerWav = encodeWav(samplerLeft, {}, rate, 1, WavEncoding::float32);
    check(samplerFile.replaceWithData(samplerWav.data(), samplerWav.size()), "Panic sampler fixture written");
    {
        auto* object = new juce::DynamicObject();
        object->setProperty("operation", "sampler");
        object->setProperty("action", "load");
        object->setProperty("id", 0);
        object->setProperty("path", samplerFile.getFullPathName());
        const auto reply = req(juce::var(object));
        check(static_cast<bool>(reply["ok"]), reply["error"].toString().toRawUTF8());
        waitFor([](const juce::var& s) {
            const auto row = s["samplers"][0];
            return static_cast<bool>(row["hasClip"])
                && static_cast<juce::int64>(row["clipFrames"]) == 400;
        }, "Panic sampler load commits");
        pump();
    }
    // Drone, loop, sampler, tracker and master recording all active together.
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"stepsCount","value":1})")["ok"]), "Panic drone steps");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"rate","value":32})")["ok"]), "Panic drone rate");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"volume","value":1.0})")["ok"]), "Panic drone volume");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"attack","value":0.001})")["ok"]), "Panic drone attack");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"sustain","value":0.8})")["ok"]), "Panic drone sustain");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"release","value":0.01})")["ok"]), "Panic drone release");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"play","id":0})")["ok"]), "Panic drone play");
    check(static_cast<bool>(command(R"({"operation":"loop","action":"play","track":0,"value":0})")["ok"]), "Panic loop play admitted");
    check(static_cast<bool>(command(R"({"operation":"loop","action":"record","track":1,"value":0})")["ok"]), "Panic active loop record admitted");
    blockEnergy(4, true); // Capture live input into the active take.
    check(static_cast<bool>(command(R"({"operation":"sampler","action":"play","id":0})")["ok"]), "Panic sampler play admitted");
    const auto trackerPlay = command(R"({"operation":"tracker","action":"play","mode":"pattern","pattern":0})");
    check(static_cast<bool>(trackerPlay["ok"]), trackerPlay["error"].toString().toRawUTF8());
    {
        auto* master = new juce::DynamicObject();
        master->setProperty("operation", "masterRecord");
        master->setProperty("action", "start");
        master->setProperty("local", true);
        master->setProperty("generation", snap()["generation"]);
        const auto reply = p->request({juce::var(master)});
        check(static_cast<bool>(reply["ok"]), reply["error"].toString().toRawUTF8());
    }
    const auto active = waitFor([](const juce::var& s) {
        return s["masterRecordState"].toString() == "recording"
            && s["tracks"][0]["state"].toString() == "playing"
            && s["tracks"][1]["state"].toString() == "recording"
            && static_cast<bool>(s["drones"][0]["playing"])
            && static_cast<bool>(s["samplers"][0]["playing"])
            && static_cast<bool>(s["tracker"]["playing"])
            && static_cast<juce::int64>(s["masterRecordFrames"]) > 0;
    }, "Panic fixture all sources and recording active");
    const auto loopLength = static_cast<juce::int64>(active["tracks"][0]["length"]);
    const auto loopWaveform = static_cast<juce::int64>(active["tracks"][0]["waveformId"]);
    const auto samplerClipId = static_cast<juce::int64>(active["samplers"][0]["clipId"]);
    const auto droneVolume = static_cast<double>(active["drones"][0]["params"]["volume"]);
    const auto masterFramesBefore = static_cast<juce::int64>(active["masterRecordFrames"]);
    check(blockEnergy(2) > 1e-6, "Panic fixture is audibly sounding before panic");
    // Saturate regular queues without pumping so panic must bypass capacity.
    unsigned loopAdmitted = 0, samplerAdmitted = 0;
    for (unsigned n = 0; n < 300; ++n) {
        auto reply = command(R"({"operation":"loop","action":"play","track":0,"value":0})");
        if (static_cast<bool>(reply["ok"])) ++loopAdmitted;
    }
    for (unsigned n = 0; n < 200; ++n) {
        auto* object = new juce::DynamicObject();
        object->setProperty("operation", "sampler");
        object->setProperty("action", "play");
        object->setProperty("id", 0);
        const auto reply = req(juce::var(object));
        if (static_cast<bool>(reply["ok"])) ++samplerAdmitted;
    }
    check(loopAdmitted >= 200 && samplerAdmitted >= 100, "Panic fixture saturates regular loop and sampler queues");
    const auto panicReply = p->request({juce::JSON::parse(R"({"operation":"panic"})")});
    check(static_cast<bool>(panicReply["ok"]) && static_cast<bool>(panicReply["panic"]),
          panicReply["error"].toString().toRawUTF8());
    const auto repeatedPanic = p->request({juce::JSON::parse(R"({"operation":"panic"})")});
    check(static_cast<bool>(repeatedPanic["ok"]), "Repeated panic accepted");
    // The priority audio path stops every source and discards pre-panic loop
    // work even though both regular queues were saturated.
    pump();
    check(blockEnergy(12) == 0.0, "Panic immediately silences audible sources including pre-panic queue backlog");
    const auto saved = waitFor([](const juce::var& s) {
        return s["masterRecordState"].toString() == "saved"
            && static_cast<bool>(s["masterRecordLocalFinalized"])
            && s["tracks"][1]["state"].toString() == "stopped"
            && static_cast<juce::int64>(s["tracks"][1]["length"]) > 0
            && static_cast<juce::int64>(s["tracks"][1]["waveformId"]) != 0;
    }, "Panic finalizes the active master and loop takes");
    check(static_cast<juce::int64>(saved["masterRecordFrames"]) >= masterFramesBefore
          && static_cast<juce::int64>(saved["masterRecordFrames"]) > 0,
          "Panic preserves the recording taken before it");
    const auto savedPath = juce::File(saved["masterRecordPath"].toString());
    check(savedPath.existsAsFile() && savedPath.isAChildOf(root.getChildFile("master-local")),
          "Panic finalized local master take exists");
    const auto after = snap();
    check(after["tracks"][0]["state"].toString() == "stopped"
          && static_cast<juce::int64>(after["tracks"][0]["length"]) == loopLength
          && static_cast<juce::int64>(after["tracks"][0]["waveformId"]) == loopWaveform,
          "Panic keeps the loaded loop clip and stale queued PLAY never restarts it");
    check(after["tracks"][1]["state"].toString() == "stopped"
          && static_cast<juce::int64>(after["tracks"][1]["length"]) > 0
          && static_cast<juce::int64>(after["tracks"][1]["waveformId"]) != 0,
          "Panic stops and finalizes the active loop recording without losing the completed take");
    check(!static_cast<bool>(after["drones"][0]["playing"])
          && std::abs(static_cast<double>(after["drones"][0]["params"]["volume"]) - droneVolume) < 1e-9,
          "Panic stops the drone and preserves its settings");
    check(!static_cast<bool>(after["samplers"][0]["playing"])
          && static_cast<bool>(after["samplers"][0]["hasClip"])
          && static_cast<juce::int64>(after["samplers"][0]["clipId"]) == samplerClipId,
          "Panic stops the sampler while keeping its loaded clip and stale PLAY cannot restart it");
    check(!static_cast<bool>(after["tracker"]["playing"]), "Panic stops tracker playback");
    check(blockEnergy(20) == 0.0, "Panic leaves master output silent after the emergency gate");
    // Fresh post-panic playback recovers through the same shared command path.
    check(static_cast<bool>(command(R"({"operation":"loop","action":"play","track":0,"value":0})")["ok"]), "Panic recovery loop play");
    check(static_cast<bool>(command(R"({"operation":"sampler","action":"play","id":0})")["ok"]), "Panic recovery sampler play");
    check(static_cast<bool>(command(R"({"operation":"drone","action":"play","id":0})")["ok"]), "Panic recovery drone play");
    const auto recovered = waitFor([](const juce::var& s) {
        return s["tracks"][0]["state"].toString() == "playing"
            && static_cast<bool>(s["samplers"][0]["playing"])
            && static_cast<bool>(s["drones"][0]["playing"]);
    }, "Panic recovery restarts sources");
    check(static_cast<bool>(recovered["audioReady"]) && blockEnergy(20) > 1e-6,
          "Panic recovery produces audible master output again");
    // A fresh command admitted immediately after panic (before the next audio
    // callback) is newer than the panic boundary and must still recover.
    check(static_cast<bool>(command(R"({"operation":"loop","action":"stop","track":0,"value":0})")["ok"]), "Panic boundary loop stop");
    pump();
    check(static_cast<bool>(p->request({juce::JSON::parse(R"({"operation":"panic"})")})["ok"]), "Panic boundary admission");
    check(static_cast<bool>(command(R"({"operation":"loop","action":"play","track":0,"value":0})")["ok"]), "Post-panic play admitted before callback");
    pump();
    check(snap()["tracks"][0]["state"].toString() == "playing",
          "Post-panic play is preserved while pre-panic queued work is discarded");
    check(blockEnergy(16) > 1e-6, "Post-panic recovery becomes audible after the emergency gate");
    // Monitored live input is gated by panic and resumes with settings intact.
    check(static_cast<bool>(command(R"({"operation":"setParameter","id":"inputMonitor","value":1})")["ok"]), "Panic monitor enable");
    check(blockEnergy(2, true) > 1e-6, "Monitored live input is audible before panic");
    check(static_cast<bool>(p->request({juce::JSON::parse(R"({"operation":"panic"})")})["ok"]), "Panic with monitored input");
    check(blockEnergy(4, true) == 0.0, "Panic emergency gate mutes monitored live input immediately");
    check(blockEnergy(20, true) > 1e-6, "Monitored live input resumes after the emergency gate");
    check(static_cast<bool>(snap()["inputMonitor"]) && static_cast<bool>(snap()["tracks"][0]["state"].toString() == "stopped"),
          "Panic preserves monitoring settings and stops loops with monitored input");
    p.reset();
    root.deleteRecursively();
    std::cout << "PASS: live panic stops loops/drones/samplers/tracker/master recording, drops stale queued work under full queues, preserves clips/settings and finalizes completed takes at " << block << "\n";
    return 0;
}

static void writeScanFixtureLv2(const juce::File& bundle,const juce::String& uri,const juce::String& name){
    check(bundle.createDirectory().wasOk(),"scan fixture LV2 directory");
    const auto manifest=bundle.getChildFile("manifest.ttl");
    const auto plugin=bundle.getChildFile("plugin.ttl");
    check(manifest.replaceWithText(
        "@prefix lv2: <http://lv2plug.in/ns/lv2core#> .\n"
        "@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .\n\n"
        "<"+uri+">\n"
        "    a lv2:Plugin ;\n"
        "    lv2:binary <aion-scan-test.so> ;\n"
        "    rdfs:seeAlso <plugin.ttl> .\n"),"scan fixture manifest");
    check(plugin.replaceWithText(
        "@prefix lv2: <http://lv2plug.in/ns/lv2core#> .\n"
        "@prefix doap: <http://usefulinc.com/ns/doap#> .\n\n"
        "<"+uri+">\n"
        "    a lv2:Plugin, lv2:GeneratorPlugin ;\n"
        "    doap:name \""+name+"\" ;\n"
        "    lv2:port [\n"
        "        a lv2:AudioPort, lv2:OutputPort ;\n"
        "        lv2:index 0 ;\n"
        "        lv2:symbol \"out_l\" ;\n"
        "        lv2:name \"Out L\" ;\n"
        "    ], [\n"
        "        a lv2:AudioPort, lv2:OutputPort ;\n"
        "        lv2:index 1 ;\n"
        "        lv2:symbol \"out_r\" ;\n"
        "        lv2:name \"Out R\" ;\n"
        "    ] .\n"),"scan fixture plugin");
}
static void writeScanFixtureVst3(const juce::File& bundle,const juce::String& name,
                                 const juce::String& cid,const juce::String& category){
    check(bundle.createDirectory().wasOk(),"scan fixture VST3 directory");
    const auto resources=bundle.getChildFile("Contents").getChildFile("Resources");
    check(resources.createDirectory().wasOk(),"scan fixture VST3 resources");
    const auto moduleinfo=resources.getChildFile("moduleinfo.json");
    check(moduleinfo.replaceWithText(
        "{\n"
        "  \"Name\": \"Aion Scan Fixture\",\n"
        "  \"Version\": \"1.0\",\n"
        "  \"Factory Info\": {\n"
        "    \"Vendor\": \"Aion Scan Test\",\n"
        "    \"URL\": \"https://aion.invalid\",\n"
        "    \"E-Mail\": \"mailto:scan@aion.invalid\",\n"
        "    \"Flags\": {\"Unicode\": true, \"Classes Discardable\": false, \"Component Non Discardable\": false}\n"
        "  },\n"
        "  \"Classes\": [{\n"
        "    \"CID\": \""+cid+"\",\n"
        "    \"Category\": \"Audio Module Class\",\n"
        "    \"Name\": \""+name+"\",\n"
        "    \"Vendor\": \"Aion Scan Test\",\n"
        "    \"Version\": \"1.0\",\n"
        "    \"SDKVersion\": \"VST 3.7.4\",\n"
        "    \"Sub Categories\": [\""+category+"\"],\n"
        "    \"Class Flags\": 0,\n"
        "    \"Cardinality\": 2147483647,\n"
        "    \"Snapshots\": []\n"
        "  }]\n"
        "}\n"),"scan fixture VST3 moduleinfo");
}
static bool createScanDirectoryCycle(const juce::File& link,const juce::File& target){
    std::error_code error;
    auto nativePath=[](const juce::File& file){
#if JUCE_WINDOWS
        return std::filesystem::path(file.getFullPathName().toWideCharPointer());
#else
        return std::filesystem::path(file.getFullPathName().toRawUTF8());
#endif
    };
    std::filesystem::create_directory_symlink(nativePath(target),nativePath(link),error);
    if(!error)return true;
#if JUCE_WINDOWS
    // Windows symlink privilege is often unavailable; an NTFS junction is a
    // reparse-point directory cycle and is created without elevation.
    error.clear();
    juce::ChildProcess child;
    if(!child.start(juce::StringArray{"cmd.exe","/c","mklink","/J",
        link.getFullPathName(),target.getFullPathName()}))return false;
    return child.waitForProcessToFinish(5000)&&child.getExitCode()==0&&link.isDirectory();
#else
    return false;
#endif
}
static void curatedPresetAudioTests(int block,const juce::File& root){
    using namespace aion;
    const auto metadataFile=root.getChildFile("curated-config").getChildFile("recent.json");
    check(metadataFile.getParentDirectory().createDirectory().wasOk(),"curated audio config dir");
    auto makeProcessor=[&](){
        auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,metadataFile,root.getChildFile("curated-recovery"));
        p->setPlayConfigDetails(2,2,8000,block);
        p->prepareToPlay(8000,block);
        return p;
    };
    auto snapOf=[&](AionProcessor& p){return p.request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    // Curated full preset audio: every musical recipe must produce real,
    // distinct, finite stereo DSP through the production input mixer and loop
    // full-preset transaction (not just populated menu/state values).
    {
        const char* curatedNames[]={"Vocal Air","Guitar Crunch","Bass Heavy","Dub Echo","Arp Cascade","Ethereal",
            "Drone Void","Drone Grit","Lo-Fi Tape","Industrial Drums","Master Glue"};
        std::array<std::vector<float>,11> inputWindows{};
        for(std::size_t index=0;index<11;++index){
            const auto name=curatedNames[index];
            const auto chain=musicalPresetInputChain(name);
            check(validInputFxChain(chain),"curated input chain valid");
            const auto order=musicalPresetOrder(name,MusicalPresetTarget::input);
            std::string chainOrder;
            for(const auto& fx:chain)if(const char letter=inputFxLetter(fx.backend))chainOrder+=letter;
            check(chainOrder==std::string(order.text()),"curated input chain order matches catalog");
            auto bypassSettings=std::make_unique<MixerSettings>();
            check(validMixerSettings(*bypassSettings),"bypass mixer settings");
            auto recipeSettings=std::make_unique<MixerSettings>();
            recipeSettings->input.fx=chain;
            check(validMixerSettings(*recipeSettings),"curated input mixer settings");
            auto bypassMixer=std::make_unique<InputMixer>();
            auto recipeMixer=std::make_unique<InputMixer>();
            check(bypassMixer->configure(*bypassSettings)&&recipeMixer->configure(*recipeSettings),
                "curated input mixer config");
            bypassMixer->prepare(8000.0);recipeMixer->prepare(8000.0);
            double difference=0.0,peak=0.0,stereo=0.0;
            std::vector<float> window;window.reserve(4096*2);
            for(int n=0;n<24000;++n){
                if(n%block==0){bypassMixer->begin();recipeMixer->begin();}
                const float phase=static_cast<float>(n)*0.011f;
                const float left=0.25f*std::sin(phase)+0.08f*std::sin(phase*3.0f);
                const float right=0.20f*std::cos(phase*1.25f)+0.07f*std::sin(phase*2.9f);
                const auto dry=bypassMixer->process(left,right);
                const auto wet=recipeMixer->process(left,right);
                check(std::isfinite(wet.wet.left)&&std::isfinite(wet.wet.right),"curated input PCM finite");
                difference+=std::abs(static_cast<double>(wet.wet.left)-dry.wet.left)
                    +std::abs(static_cast<double>(wet.wet.right)-dry.wet.right);
                peak=std::max(peak,std::max(std::abs(static_cast<double>(wet.wet.left)),
                    std::abs(static_cast<double>(wet.wet.right))));
                stereo+=std::abs(static_cast<double>(wet.wet.left)-wet.wet.right);
                if(n>=24000-4096){window.push_back(wet.wet.left);window.push_back(wet.wet.right);}
            }
            check(difference>0.05,"curated input recipe audibly changes PCM");
            check(peak>0.005&&peak<2.0,"curated input recipe has sane finite peak");
            check(stereo>1e-3,"curated input recipe preserves stereo");
            inputWindows[index]=std::move(window);
            std::cerr<<"AUDIT curated input preset "<<name<<" diff="<<difference<<" peak="<<peak
                <<" stereo="<<stereo<<'\n';
        }
        for(std::size_t a=0;a<11;++a)for(std::size_t b=a+1;b<11;++b){
            double diff=0.0;
            for(std::size_t i=0;i<inputWindows[a].size()&&i<inputWindows[b].size();++i)
                diff+=std::abs(static_cast<double>(inputWindows[a][i])-inputWindows[b][i]);
            check(diff>1e-3,"curated input recipes are audibly distinct");
        }
        // Production loop full-preset path with a real loaded stereo clip.
        auto loopProcessor=makeProcessor();
        juce::AudioBuffer<float> loopAudio(2,block);
        juce::MidiBuffer loopMidi;
        auto loopSend=[&](juce::var value){
            auto state=snapOf(*loopProcessor);
            auto* object=value.getDynamicObject();
            if(!object)return juce::var{};
            object->setProperty("generation",state["generation"]);
            object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return loopProcessor->request({value});
        };
        auto loopCommand=[&](const char* json){return loopSend(juce::JSON::parse(json));};
        auto loopPump=[&]{
            loopAudio.clear();loopProcessor->processBlock(loopAudio,loopMidi);loopMidi.clear();
        };
        auto waitLoop=[&](const std::function<bool(const juce::var&)>& predicate,const char* why){
            for(unsigned n=0;n<40000;++n){
                const auto state=snapOf(*loopProcessor);
                if(predicate(state))return state;
                loopPump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(false,why);
            return snapOf(*loopProcessor);
        };
        loopPump();
        check(static_cast<bool>(loopCommand(R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"]),
            "curated loop fixture sync off");
        check(static_cast<bool>(loopCommand(R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),
            "curated loop fixture master gain");
        check(static_cast<bool>(loopCommand(R"({"operation":"setParameter","id":"inputMonitor","value":0})")["ok"]),
            "curated loop fixture monitor off");
        check(static_cast<bool>(loopCommand(R"({"operation":"setParameter","id":"metronomeEnabled","value":0})")["ok"]),
            "curated loop fixture metronome off");
        std::vector<float> loopLeft(512),loopRight(512);
        for(unsigned i=0;i<loopLeft.size();++i){
            const double t=static_cast<double>(i)/8000.0;
            loopLeft[i]=static_cast<float>(0.34*std::sin(2.0*3.141592653589793*t*220.0)
                +0.10*std::sin(2.0*3.141592653589793*t*660.0));
            loopRight[i]=static_cast<float>(0.28*std::cos(2.0*3.141592653589793*t*330.0)
                +0.08*std::sin(2.0*3.141592653589793*t*880.0));
        }
        const auto loopFile=root.getChildFile("curated-loop.wav");
        const auto loopWav=encodeWav(loopLeft,loopRight,8000.0,2,WavEncoding::float32);
        check(loopFile.replaceWithData(loopWav.data(),loopWav.size()),"curated loop fixture written");
        {
            juce::var load(new juce::DynamicObject());
            auto* object=load.getDynamicObject();
            object->setProperty("operation","loadLoop");
            object->setProperty("track",0);
            object->setProperty("path",loopFile.getFullPathName());
            object->setProperty("clearEpoch",static_cast<double>(snapOf(*loopProcessor)["tracks"][0]["clearEpoch"]));
            const auto reply=loopSend(load);
            check(static_cast<bool>(reply["ok"]),reply["error"].toString().toRawUTF8());
            const auto loaded=waitLoop([](const juce::var& s){
                return s["tracks"][0]["state"].toString()=="stopped"
                    &&static_cast<juce::int64>(s["tracks"][0]["length"])==512
                    &&static_cast<juce::int64>(s["tracks"][0]["waveformId"])!=0;
            },"curated loop fixture loads");
            check(static_cast<juce::int64>(loaded["tracks"][0]["length"])==512,"curated loop length");
        }
        const auto baseline=snapOf(*loopProcessor);
        const auto baselineWaveform=static_cast<juce::int64>(baseline["tracks"][0]["waveformId"]);
        const auto baselineLength=static_cast<juce::int64>(baseline["tracks"][0]["length"]);
        auto stopLoop=[&]{
            check(static_cast<bool>(loopCommand(R"({"operation":"loop","action":"stopImmediate","track":0,"value":0})")["ok"]),
                "curated loop stop admitted");
            waitLoop([](const juce::var& s){return s["tracks"][0]["state"].toString()=="stopped";},
                "curated loop stopped");
            check(static_cast<bool>(loopCommand(R"({"operation":"panic"})")["ok"]),"curated loop panic reset admitted");
            for(int n=0;n<4;++n)loopPump();
        };
        auto applyCurated=[&](const char* name){
            juce::var request(new juce::DynamicObject());
            auto* object=request.getDynamicObject();
            object->setProperty("operation","fullPreset");
            object->setProperty("action","apply");
            object->setProperty("track",0);
            object->setProperty("name",name);
            const auto reply=loopSend(request);
            check(static_cast<bool>(reply["ok"]),reply["error"].toString().toRawUTF8());
            const auto requestId=static_cast<juce::int64>(reply["requestId"]);
            const auto done=waitLoop([&](const juce::var& s){
                const auto terminal=s["fullPresetTerminal"];
                return !static_cast<bool>(s["fullPresetPending"])
                    &&static_cast<bool>(terminal["present"])
                    &&static_cast<juce::int64>(terminal["request"])==requestId
                    &&static_cast<int>(terminal["target"])==0
                    &&terminal["status"].toString()=="ready"
                    &&static_cast<bool>(terminal["audioReady"]);
            },"curated full preset ready");
            check(static_cast<int>(done["fullPresetTarget"])==0,"curated full preset target");
            return done;
        };
        auto captureLoopWindow=[&](int settleBlocks,int measureBlocks){
            check(static_cast<bool>(loopCommand(R"({"operation":"loop","action":"play","track":0,"value":0})")["ok"]),
                "curated loop play admitted");
            const auto playing=waitLoop([](const juce::var& s){
                return s["tracks"][0]["state"].toString()=="playing";
            },"curated loop playing");
            check(static_cast<juce::int64>(playing["tracks"][0]["waveformId"])==baselineWaveform
                &&static_cast<juce::int64>(playing["tracks"][0]["length"])==baselineLength,
                "curated full preset preserves loop clip identity");
            std::vector<float> samples;samples.reserve(static_cast<std::size_t>(measureBlocks)*block*2);
            for(int b=0;b<settleBlocks+measureBlocks;++b){
                loopPump();
                if(b>=settleBlocks)for(int c=0;c<2;++c)for(int i=0;i<block;++i)
                    samples.push_back(loopAudio.getSample(c,i));
            }
            return samples;
        };
        stopLoop();
        applyCurated("Init / Clean");
        const auto clean=captureLoopWindow(20,64);
        stopLoop();
        std::array<std::vector<float>,11> loopWindows{};
        for(std::size_t index=0;index<11;++index){
            const auto name=curatedNames[index];
            const auto applied=applyCurated(name);
            if(std::string_view(name)=="Lo-Fi Tape"){
                const auto* curated=musicalPresetSettings(name);
                check(curated!=nullptr,"curated Lo-Fi Tape recipe available");
                check(applied["tracks"][0]["signalChain"].toString()=="ZGCQDATFOBK",
                    "Lo-Fi Tape loop full preset resolves the curated no-V chain");
                const auto settings=applied["fullPresetTerminal"]["settings"];
                const auto enabled=[&](const char* path){
                    return static_cast<bool>(settings[path]["enabled"]);
                };
                check(enabled("equalizer")==curated->equalizer.enabled
                    &&enabled("compressor")==curated->compressor.enabled
                    &&enabled("delay")==curated->delay.enabled
                    &&enabled("reverb")==curated->reverb.enabled
                    &&enabled("dusk")==curated->dusk.enabled
                    &&enabled("zigZ")==curated->zigZ.enabled
                    &&enabled("griz")==curated->griz.enabled
                    &&enabled("arp")==curated->arp.enabled
                    &&static_cast<bool>(settings["drives"]["distortion"]["enabled"])==curated->drives[0].enabled
                    &&static_cast<bool>(settings["drives"]["overdrive"]["enabled"])==curated->drives[1].enabled
                    &&static_cast<bool>(settings["drives"]["fuzz"]["enabled"])==curated->drives[2].enabled,
                    "Lo-Fi Tape loop full preset restores curated enables");
                check(std::abs(static_cast<double>(settings["equalizer"]["values"]["lcFreq"])
                        -static_cast<double>(curated->equalizer.values[0]))<1e-4
                    &&std::abs(static_cast<double>(settings["compressor"]["values"]["threshold"])
                        -static_cast<double>(curated->compressor.values[0]))<1e-4
                    &&std::abs(static_cast<double>(settings["delay"]["values"]["time"])
                        -static_cast<double>(curated->delay.values[0]))<1e-6
                    &&std::abs(static_cast<double>(settings["drives"]["overdrive"]["values"]["drive"])
                        -static_cast<double>(curated->drives[1].values[0]))<1e-4
                    &&std::abs(static_cast<double>(settings["zigZ"]["values"]["rate"])
                        -static_cast<double>(curated->zigZ.values[0]))<1e-6
                    &&std::abs(static_cast<double>(settings["griz"]["values"]["rate"])
                        -static_cast<double>(curated->griz.values[0]))<1e-6,
                    "Lo-Fi Tape loop full preset restores curated tuned values");
            }
            const auto samples=captureLoopWindow(20,64);
            stopLoop();
            double energy=0.0,peak=0.0,stereo=0.0,difference=0.0;
            check(samples.size()==clean.size(),"curated loop capture size");
            for(std::size_t i=0;i+1<samples.size();i+=2){
                const float l=samples[i],r=samples[i+1];
                check(std::isfinite(l)&&std::isfinite(r),"curated loop PCM finite");
                energy+=static_cast<double>(l)*l+static_cast<double>(r)*r;
                peak=std::max(peak,std::max(std::abs(static_cast<double>(l)),std::abs(static_cast<double>(r))));
                stereo+=std::abs(static_cast<double>(l)-r);
                difference+=std::abs(static_cast<double>(l)-clean[i])+std::abs(static_cast<double>(r)-clean[i+1]);
            }
            check(energy>1e-4,"curated loop preset produces audible output");
            check(peak>0.01&&peak<0.98,"curated loop preset has sane non-rail peak");
            check(stereo>1e-2,"curated loop preset preserves stereo output");
            check(difference>1.0,"curated loop preset audibly differs from clean");
            loopWindows[index]=samples;
            std::cerr<<"AUDIT curated loop preset "<<name<<" energy="<<energy<<" peak="<<peak
                <<" stereo="<<stereo<<" cleanDiff="<<difference<<'\n';
        }
        for(std::size_t a=0;a<11;++a)for(std::size_t b=a+1;b<11;++b){
            const auto& x=loopWindows[a];const auto& y=loopWindows[b];
            double diff=0.0;
            for(std::size_t i=0;i<x.size()&&i<y.size();++i)
                diff+=std::abs(static_cast<double>(x[i])-y[i]);
            check(diff>1e-2,"curated loop recipes are audibly distinct");
        }
        // Safe live transitions while a loop is already playing.
        stopLoop();
        applyCurated("Init / Clean");
        check(static_cast<bool>(loopCommand(R"({"operation":"loop","action":"play","track":0,"value":0})")["ok"]),
            "curated transition play admitted");
        waitLoop([](const juce::var& s){return s["tracks"][0]["state"].toString()=="playing";},
            "curated transition playing");
        for(const char* name:{"Master Glue","Dub Echo","Vocal Air","Lo-Fi Tape","Init / Clean"}){
            applyCurated(name);
            double peak=0.0;
            for(int b=0;b<8;++b){
                loopPump();
                for(int c=0;c<2;++c)for(int i=0;i<block;++i){
                    const float sample=loopAudio.getSample(c,i);
                    check(std::isfinite(sample),"curated live transition PCM finite");
                    peak=std::max(peak,std::abs(static_cast<double>(sample)));
                }
            }
            const auto state=snapOf(*loopProcessor);
            check(state["tracks"][0]["state"].toString()=="playing","curated live transition keeps playing");
            check(static_cast<juce::int64>(state["tracks"][0]["waveformId"])==baselineWaveform
                &&static_cast<juce::int64>(state["tracks"][0]["length"])==baselineLength,
                "curated live transition preserves loop clip");
            check(peak>0.005&&peak<=0.98,"curated live transition has sane output");
        }
        loopCommand(R"({"operation":"loop","action":"stopImmediate","track":0,"value":0})");
        loopProcessor.reset();
    }
}
static int liveWorkflowDisabledArpConfigureTests(){
    using namespace aion;
    // Bypassed Arp configuration must not prepare a graph or allocate; an
    // enabled Arp slot still prepares its graph off the audio callback.
    {
        using namespace aion;
        InputMixer mixer;
        mixer.prepare(48000.0);
        MixerSettings disabled{};
        disabled.input.fx[2].backend=InputFxBackend::arpDelay;
        check(validMixerSettings(disabled),"disabled input Arp configuration valid");
        const auto before=operations;
        watching=true;
        const bool configured=mixer.configure(disabled);
        watching=false;
        check(configured&&operations==before,
            "bypassed input Arp configure prepares no graph or allocation");
        auto enabled=disabled;
        enabled.input.fx[2].enabled=true;enabled.input.fx[2].arp.enabled=true;
        check(validMixerSettings(enabled),"enabled input Arp configuration valid");
        const auto beforeEnabled=operations;
        watching=true;
        const bool prepared=mixer.configure(enabled);
        watching=false;
        check(prepared&&operations>beforeEnabled,
            "enabled input Arp configure prepares a graph off audio");
        mixer.begin();
        const auto tap=mixer.process(0.25f,-0.2f);
        check(std::isfinite(tap.wet.left)&&std::isfinite(tap.wet.right),
            "prepared input Arp processes finite output");
    }
    return 0;
}
static int liveWorkflowOverdriveTests(int block,const juce::File& root){
    using namespace aion;
    const auto metadataFile=root.getChildFile("config").getChildFile("recent.json");
    auto makeProcessor=[&](){
        auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,metadataFile,root.getChildFile("aux-recovery"));
        p->setPlayConfigDetails(2,2,8000,block);
        p->prepareToPlay(8000,block);
        return p;
    };
    auto pressAudio=[&](AionProcessor& p){
        juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;audio.clear();
        p.processBlock(audio,midi);
    };
    auto snapOf=[&](AionProcessor& p){return p.request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto sendTo=[&](AionProcessor& p,juce::DynamicObject* object){
        const auto state=snapOf(p);
        juce::var value(object);
        object->setProperty("generation",state["generation"]);
        object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p.request({value});
    };
    auto commandTo=[&](AionProcessor& p,const char* json){
        auto value=juce::JSON::parse(json);
        return sendTo(p,value.getDynamicObject());
    };
    // Input Overdrive production processing is real DSP with zero callback
    // allocation/free, including the live bypass transition in the probe.
    {
        auto p=makeProcessor();
        check(static_cast<bool>(commandTo(*p,R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"]),
            "input Overdrive probe sync off");
        check(static_cast<bool>(commandTo(*p,R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),
            "input Overdrive probe master gain");
        check(static_cast<bool>(commandTo(*p,R"({"operation":"setParameter","id":"inputMonitor","value":1})")["ok"]),
            "input Overdrive probe monitor on");
        check(static_cast<bool>(commandTo(*p,R"({"operation":"setParameter","id":"metronomeEnabled","value":0})")["ok"]),
            "input Overdrive probe metronome off");
        for(int n=0;n<8;++n)pressAudio(*p);
        const int probeBlocks=192;
        auto probe=[&](AionProcessor& proc,std::vector<float>* record,const std::vector<float>* reference,
                       double& energy,double& difference){
            juce::AudioBuffer<float> buffer(2,block);
            juce::MidiBuffer midi;
            energy=0.0;difference=0.0;
            for(int b=0;b<probeBlocks;++b){
                for(int i=0;i<block;++i){
                    const int n=b*block+i;
                    const float phase=static_cast<float>(n)*0.031f;
                    buffer.setSample(0,i,0.25f*std::sin(phase)+0.08f*std::sin(phase*3.0f));
                    buffer.setSample(1,i,0.20f*std::cos(phase*1.25f)+0.07f*std::sin(phase*2.9f));
                }
                watching=true;
                proc.processBlock(buffer,midi);
                watching=false;
                midi.clear();
                for(int c=0;c<2;++c)for(int i=0;i<block;++i){
                    const float sample=buffer.getSample(c,i);
                    check(std::isfinite(sample),"input Overdrive probe finite PCM");
                    energy+=std::abs(static_cast<double>(sample));
                    const std::size_t offset=(static_cast<std::size_t>(b)*block+i)*2u+static_cast<std::size_t>(c);
                    if(record)(*record)[offset]=sample;
                    if(reference)difference+=std::abs(static_cast<double>(sample)-(*reference)[offset]);
                }
            }
        };
        auto setOverdrive=[&](AionProcessor& proc,bool enabled){
            juce::var request=juce::JSON::parse(R"({"operation":"mixer","action":"fx","inputId":0,"slot":5})");
            auto* object=request.getDynamicObject();
            object->setProperty("enabled",enabled);
            return sendTo(proc,object);
        };
        const auto initial=snapOf(*p);
        const auto* slots=initial["mixer"]["inputs"][0]["fxSlots"].getArray();
        check(slots&&slots->size()==11
            &&(*slots)[5].getProperty("backend",{}).toString()=="native:overdrive"
            &&!static_cast<bool>((*slots)[5].getProperty("enabled",true)),
            "fresh default input Overdrive slot is bypassed native:overdrive");
        std::vector<float> baseline(static_cast<std::size_t>(probeBlocks)*block*2u,0.0f);
        double baseEnergy=0.0,baseDiff=0.0;
        probe(*p,&baseline,nullptr,baseEnergy,baseDiff);
        check(baseEnergy>0.5,"input Overdrive dry baseline is audible");
        const auto enabledReply=setOverdrive(*p,true);
        check(static_cast<bool>(enabledReply["ok"]),enabledReply["error"].toString().toRawUTF8());
        double onEnergy=0.0,onDiff=0.0;
        const auto beforeOnOps=operations;
        probe(*p,nullptr,&baseline,onEnergy,onDiff);
        check(operations==beforeOnOps,"input Overdrive callback zero allocation/free");
        check(onEnergy>0.5&&onDiff>1e-4,"live input Overdrive produces real DSP");
        const auto disabledReply=setOverdrive(*p,false);
        check(static_cast<bool>(disabledReply["ok"]),disabledReply["error"].toString().toRawUTF8());
        // Let the bounded 10 ms bypass fade settle before requiring dry output.
        const int settleBlocks=(4096+block-1)/block;
        for(int n=0;n<settleBlocks;++n)pressAudio(*p);
        double offEnergy=0.0,offDiff=0.0;
        probe(*p,nullptr,&baseline,offEnergy,offDiff);
        check(offEnergy>0.5&&offDiff<1e-6,"input Overdrive bypass returns exact dry output");
        p.reset();
    }
    return 0;
}
static int liveWorkflowDirectMixerTempoRaceTests(int block){
    using namespace aion;
    // Concurrent audio tempo publication and message Arp graph preparation.
    // Both production configure and project-open prepareAdopt paths are
    // exercised while the audio owner changes tempo and processes blocks.
    {
        using namespace aion;
        InputMixer mixer;
        MixerSettings arpSettings{};
        arpSettings.input.fx[2].backend=InputFxBackend::arpDelay;
        arpSettings.input.fx[2].enabled=true;
        arpSettings.input.fx[2].arp.enabled=true;
        MixerSettings emptySettings=arpSettings;
        emptySettings.input.fx[2]={};
        check(validMixerSettings(arpSettings)&&validMixerSettings(emptySettings),
            "concurrent input Arp settings valid");
        check(mixer.configure(emptySettings),"concurrent input Arp base configure");
        mixer.prepare(48000.0);
        std::atomic<bool> stop{false},finite{true};
        std::atomic<unsigned> configs{0},adopts{0};
        std::thread audio([&]{
            unsigned frame=0,blocks=0;
            double bpm=90.0;
            while(!stop.load(std::memory_order_acquire)){
                mixer.setTempo(bpm);
                mixer.begin();
                for(int i=0;i<block;++i,++frame){
                    const float phase=static_cast<float>(frame)*0.017f;
                    const auto tap=mixer.process(0.25f*std::sin(phase),0.21f*std::cos(phase*1.1f));
                    if(!std::isfinite(tap.wet.left)||!std::isfinite(tap.wet.right))
                        finite.store(false,std::memory_order_relaxed);
                }
                bpm=30.0+static_cast<double>((blocks*37)%240)+0.5;
                if((++blocks&63u)==0)std::this_thread::yield();
            }
        });
        std::thread message([&]{
            for(int cycle=0;cycle<80;++cycle){
                for(const auto* settings: {&emptySettings,&arpSettings}){
                    for(int tries=0;tries<400;++tries){
                        if(mixer.configure(*settings)){++configs;break;}
                        std::this_thread::yield();
                    }
                }
                for(int tries=0;tries<400;++tries){
                    if(mixer.prepareAdopt(arpSettings,48000.0)){++adopts;break;}
                    std::this_thread::yield();
                }
                mixer.cancelAdopt();
            }
            stop.store(true,std::memory_order_release);
        });
        message.join();
        audio.join();
        check(finite.load(std::memory_order_relaxed),
            "concurrent input tempo/prepare PCM finite");
        check(configs.load()>=160,"concurrent input configure completed graph handoffs");
        check(adopts.load()>=80,"concurrent input prepareAdopt completed graph handoffs");
    }
    return 0;
}
static int liveWorkflowProcessorTempoRaceTests(int block,const juce::File& root){
    using namespace aion;
    const auto metadataFile=root.getChildFile("config").getChildFile("recent.json");
    auto makeProcessor=[&](){
        auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,metadataFile,root.getChildFile("aux-recovery"));
        p->setPlayConfigDetails(2,2,8000,block);
        p->prepareToPlay(8000,block);
        return p;
    };
    auto pressAudio=[&](AionProcessor& p){
        juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;audio.clear();
        p.processBlock(audio,midi);
    };
    auto snapOf=[&](AionProcessor& p){return p.request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto sendTo=[&](AionProcessor& p,juce::DynamicObject* object){
        const auto state=snapOf(p);
        juce::var value(object);
        object->setProperty("generation",state["generation"]);
        object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p.request({value});
    };
    auto commandTo=[&](AionProcessor& p,const char* json){
        auto value=juce::JSON::parse(json);
        return sendTo(p,value.getDynamicObject());
    };
    {
        auto p=makeProcessor();
        check(static_cast<bool>(commandTo(*p,R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"]),
            "tempo race sync mode off");
        check(static_cast<bool>(commandTo(*p,R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),
            "tempo race master gain");
        check(static_cast<bool>(commandTo(*p,R"({"operation":"setParameter","id":"inputMonitor","value":1})")["ok"]),
            "tempo race monitor on");
        check(static_cast<bool>(commandTo(*p,R"({"operation":"setParameter","id":"metronomeEnabled","value":0})")["ok"]),
            "tempo race metronome off");
        for(int n=0;n<8;++n)pressAudio(*p);
        const auto generation=snapOf(*p)["generation"];
        auto sendEnvelope=[&](juce::DynamicObject* object){
            object->setProperty("generation",generation);
            object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return p->request({juce::var(object)});
        };
        auto fxEdit=[&](const char* backend,const char* expected,bool enabled){
            auto* object=new juce::DynamicObject();
            object->setProperty("operation","mixer");object->setProperty("action","fx");
            object->setProperty("inputId",0);object->setProperty("slot",2);
            object->setProperty("backend",backend);object->setProperty("expectedBackend",expected);
            object->setProperty("enabled",enabled);
            return static_cast<bool>(sendEnvelope(object)["ok"]);
        };
        check(fxEdit("empty","native:arpDelay",false),"tempo race base slot clear");
        std::atomic<bool> stop{false},finite{true};
        operations=0;
        std::thread audio([&]{
            juce::AudioBuffer<float> buffer(2,block);
            juce::MidiBuffer midi;
            unsigned frame=0,blocks=0;
            while(!stop.load(std::memory_order_acquire)){
                for(int i=0;i<block;++i,++frame){
                    const float phase=static_cast<float>(frame)*0.021f;
                    buffer.setSample(0,i,0.25f*std::sin(phase)+0.07f*std::sin(phase*3.1f));
                    buffer.setSample(1,i,0.20f*std::cos(phase*1.2f));
                }
                watching=true;
                p->processBlock(buffer,midi);
                watching=false;
                midi.clear();
                for(int c=0;c<2;++c)for(int i=0;i<block;++i)
                    if(!std::isfinite(buffer.getSample(c,i)))
                        finite.store(false,std::memory_order_relaxed);
                if((++blocks&63u)==0)std::this_thread::yield();
            }
        });
        for(int iter=0;iter<120;++iter){
            auto* param=new juce::DynamicObject();
            param->setProperty("operation","setParameter");param->setProperty("id","syncBpm");
            param->setProperty("value",30.0+static_cast<double>((iter*37)%240)+0.5);
            check(static_cast<bool>(sendEnvelope(param)["ok"]),"tempo race syncBpm accepted");
            const bool enable=(iter%2)==0;
            bool edited=false;
            for(int tries=0;tries<600&&!edited;++tries){
                edited=enable?fxEdit("native:arpDelay","empty",true)
                             :fxEdit("empty","native:arpDelay",false);
                if(!edited)std::this_thread::yield();
            }
            check(edited,"tempo race input Arp handoff accepted");
        }
        stop.store(true,std::memory_order_release);
        audio.join();
        check(finite.load(std::memory_order_relaxed),"tempo race processor PCM finite");
        check(operations==0,"tempo race processor callback zero allocation/free");
        for(int n=0;n<8;++n)pressAudio(*p);
        check(snapOf(*p)["mixer"]["inputs"][0]["fxSlots"][2]["backend"].toString()!="native:arpDelay",
            "tempo race final mixer state reflects the last accepted transition");
        p.reset();
    }
    return 0;
}
int liveWorkflowBatchTests(int block){
    using namespace aion;
    check(block==64||block==128,"live workflow block size");
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-live-batch-"+juce::Uuid().toString());
    check(root.createDirectory().wasOk(),"live batch isolated root");
    const auto configDir=root.getChildFile("config");
    check(configDir.createDirectory().wasOk(),"live batch config dir");
    const auto metadataFile=configDir.getChildFile("recent.json");
    auto makeProcessor=[&](){
        auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,metadataFile,root.getChildFile("recovery"));
        p->setPlayConfigDetails(2,2,8000,block);
        p->prepareToPlay(8000,block);
        return p;
    };
    auto pressAudio=[&](AionProcessor& p){
        juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;audio.clear();
        p.processBlock(audio,midi);
    };
    auto snapOf=[&](AionProcessor& p){return p.request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto sendTo=[&](AionProcessor& p,juce::DynamicObject* object){
        const auto state=snapOf(p);
        juce::var value(object);
        object->setProperty("generation",state["generation"]);
        object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p.request({value});
    };
    auto commandTo=[&](AionProcessor& p,const char* json){
        auto value=juce::JSON::parse(json);
        return sendTo(p,value.getDynamicObject());
    };
    auto pluginCall=[&](AionProcessor& p,const char* action,
                        const std::function<void(juce::DynamicObject&)>& build={}){
        auto* request=new juce::DynamicObject();
        request->setProperty("operation","pluginLibrary");
        request->setProperty("action",action);
        const auto state=snapOf(p);
        request->setProperty("generation",state["generation"]);
        request->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        if(build)build(*request);
        juce::var value(request);
        return p.request({value});
    };
    auto findEntry=[](const juce::var& array,const char* name)->juce::var{
        if(const auto* list=array.getArray())
            for(const auto& entry:*list)
                if(entry.getProperty("name",{}).toString()==name)return entry;
        return {};
    };
    // Curated catalogs and the real 11-slot input default.
    {
        auto p=makeProcessor();
        pressAudio(*p);
        auto state=snapOf(*p);
        const auto* slots=state["mixer"]["inputs"][0]["fxSlots"].getArray();
        const char* expectedBackends[]={"native:eq","native:compressor","native:arpDelay","native:drive",
            "native:fuzz","native:overdrive","native:delay","native:reverb","native:dusk","native:zigZ","native:griz"};
        check(slots&&slots->size()==11,"fresh input chain has eleven native placements");
        for(std::size_t i=0;i<11;++i){
            check(static_cast<int>((*slots)[i].getProperty("slot",{}))==static_cast<int>(i)
                &&(*slots)[i].getProperty("backend",{}).toString()==expectedBackends[i]
                &&!static_cast<bool>((*slots)[i].getProperty("enabled",true)),
                "fresh input slot order/bypass matches QCATFODBKZG");
        }
        check(state["hostedEffectChain"]["order"].toString()=="QCATFODBKZG","fresh input chain order excludes V");
        check(state["tracks"][0]["signalChain"].toString()==defaultSignalChain.data(),
            "loop default chain remains unchanged");
        const auto* chainInput=state["presetCatalog"]["chain"]["input"].getArray();
        check(chainInput&&chainInput->size()==11,"curated input chain catalog has eleven choices");
        auto checkOrder=[&](const juce::var& catalog,const char* name,const char* order){
            const auto entry=findEntry(catalog,name);
            check(entry.getProperty("name",{}).toString()==name
                &&entry.getProperty("order",{}).toString()==order
                &&!entry.getProperty("group",{}).toString().isEmpty(),
                "curated catalog name/group/order");
        };
        checkOrder(state["presetCatalog"]["chain"]["input"],"Vocal Air","CQATFODBKZG");
        checkOrder(state["presetCatalog"]["chain"]["input"],"Guitar Crunch","OCQATFDBKZG");
        checkOrder(state["presetCatalog"]["chain"]["input"],"Dub Echo","DQCATFOBKZG");
        checkOrder(state["presetCatalog"]["chain"]["input"],"Drone Grit","FTQCAODBKZG");
        for(const auto& entry:*chainInput){
            const auto order=entry.getProperty("order",{}).toString();
            check(order.length()<=11&&!order.containsChar('V')&&!order.containsChar('v'),
                "input curated orders stay within eleven letters and exclude V");
        }
        for(const char* target:{"loop","drone","sampler"}){
            const auto* targetList=state["presetCatalog"]["chain"][target].getArray();
            check(targetList&&targetList->size()==11,"curated chain catalog for loop/drone/sampler");
        }
        const auto* fullLoop=state["presetCatalog"]["full"]["loop"].getArray();
        check(fullLoop&&fullLoop->size()>=31,"grouped factory full catalog includes legacy and curated choices");
        for(const auto& entry:*fullLoop)
            check(!entry.getProperty("group",{}).toString().isEmpty(),"every factory full preset carries a use group");
        for(const char* name:{"Vocal Air","Guitar Crunch","Bass Heavy","Dub Echo","Arp Cascade","Ethereal",
                              "Drone Void","Drone Grit","Lo-Fi Tape","Industrial Drums","Master Glue"}){
            const auto entry=findEntry(state["fullPresets"],name);
            check(entry.getProperty("name",{}).toString()==name,"curated full preset present in loop catalog");
            const auto inputEntry=findEntry(state["presetCatalog"]["full"]["input"],name);
            check(inputEntry.getProperty("name",{}).toString()==name&&static_cast<bool>(inputEntry.getProperty("available",false)),
                "curated full preset available for input");
            check(static_cast<bool>(entry.getProperty("available",false)),
                "curated loop full preset available");
        }
        // Apply full input preset: values, enabled state and order together.
        auto applied=commandTo(*p.get(),R"({"operation":"mixer","action":"applyFactoryPreset","inputId":0,"name":"Vocal Air"})");
        check(static_cast<bool>(applied["ok"]),"input full preset applies");
        const auto after=snapOf(*p);
        check(after["hostedEffectChain"]["order"].toString()=="CQATFODBKZG","input full preset sets order");
        const auto* afterSlots=after["mixer"]["inputs"][0]["fxSlots"].getArray();
        check(afterSlots&&afterSlots->size()==11,"input full preset retains all eleven real slots");
        const auto* vocal=musicalPresetSettings("Vocal Air");
        check(vocal!=nullptr,"curated vocal settings available");
        check((*afterSlots)[0].getProperty("backend",{}).toString()=="native:compressor"
            &&static_cast<bool>((*afterSlots)[0].getProperty("enabled",false))
            &&static_cast<double>((*afterSlots)[0]["parameters"]["threshold"])==static_cast<double>(vocal->compressor.values[0]),
            "input full preset restores tuned compressor settings and enable");
        check((*afterSlots)[1].getProperty("backend",{}).toString()=="native:eq"
            &&static_cast<bool>((*afterSlots)[1].getProperty("enabled",false))
            &&static_cast<double>((*afterSlots)[1]["parameters"]["p1Freq"])==static_cast<double>(vocal->equalizer.values[3]),
            "input full preset restores tuned EQ settings and enable");
        check((*afterSlots)[7].getProperty("backend",{}).toString()=="native:reverb"
            &&static_cast<bool>((*afterSlots)[7].getProperty("enabled",false))
            &&static_cast<double>((*afterSlots)[7]["parameters"]["mix"])==static_cast<double>(vocal->reverb.values[1]),
            "input full preset restores tuned reverb settings and enable");
        int activeCount=0;for(const auto& slot:*afterSlots)if(static_cast<bool>(slot.getProperty("enabled",false)))++activeCount;
        check(activeCount==3,"input full preset enabled only the tuned effects");
        // Chain preset changes order only, preserving retained settings/enabled.
        auto reordered=commandTo(*p.get(),R"({"operation":"mixer","action":"chain","inputId":0,"order":"DQCATFOBKZG"})");
        check(static_cast<bool>(reordered["ok"]),"curated chain order applies");
        const auto chainState=snapOf(*p);
        const auto* ordered=chainState["mixer"]["inputs"][0]["fxSlots"].getArray();
        check(chainState["hostedEffectChain"]["order"].toString()=="DQCATFOBKZG"
            &&ordered&&ordered->size()==11,"input chain preset changes order only");
        check((*ordered)[0].getProperty("backend",{}).toString()=="native:delay"
            &&!static_cast<bool>((*ordered)[0].getProperty("enabled",true))
            &&(*ordered)[1].getProperty("backend",{}).toString()=="native:eq"
            &&static_cast<bool>((*ordered)[1].getProperty("enabled",false))
            &&static_cast<double>((*ordered)[1]["parameters"]["p1Freq"])==static_cast<double>(vocal->equalizer.values[3])
            &&(*ordered)[2].getProperty("backend",{}).toString()=="native:compressor"
            &&static_cast<bool>((*ordered)[2].getProperty("enabled",false))
            &&static_cast<double>((*ordered)[2]["parameters"]["threshold"])==static_cast<double>(vocal->compressor.values[0])
            &&(*ordered)[7].getProperty("backend",{}).toString()=="native:reverb"
            &&static_cast<bool>((*ordered)[7].getProperty("enabled",false)),
            "input chain recall preserves matching effect settings and enables");
        // Drone/sampler full presets adapt the same curated recipe.
        auto droneFull=commandTo(*p.get(),R"({"operation":"drone","action":"fullPreset","id":0,"preset":"Drone Grit"})");
        check(static_cast<bool>(droneFull["ok"]),"drone curated full preset accepted");
        const auto droneOrder=musicalPresetOrder("Drone Grit",MusicalPresetTarget::drone).text();
        const auto droneOrderText=juce::String::fromUTF8(droneOrder.data(),static_cast<int>(droneOrder.size()));
        juce::var droneState;
        for(unsigned n=0;n<500;++n){
            pressAudio(*p);droneState=snapOf(*p);
            if(droneState["drones"][0]["signalChain"].toString()==droneOrderText)break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(droneState["drones"][0]["signalChain"].toString()==droneOrderText,
            "drone full preset sets adapted supported order");
        check(static_cast<bool>(droneState["drones"][0]["chain"]["equalizer"]["enabled"])
            &&!droneState["drones"][0]["signalChain"].toString().containsChar('A'),
            "drone full preset restores tuned values without unsupported Arp");
        auto samplerFull=commandTo(*p.get(),R"({"operation":"sampler","action":"fullPreset","id":0,"name":"Drone Grit"})");
        check(static_cast<bool>(samplerFull["ok"]),samplerFull["error"].toString().toRawUTF8());
        const auto samplerOrder=musicalPresetOrder("Drone Grit",MusicalPresetTarget::sampler).text();
        const auto samplerOrderText=juce::String::fromUTF8(samplerOrder.data(),static_cast<int>(samplerOrder.size()));
        juce::var samplerState;
        for(unsigned n=0;n<500;++n){
            pressAudio(*p);samplerState=snapOf(*p);
            if(samplerState["samplers"][0]["signalChain"].toString()==samplerOrderText)break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(samplerState["samplers"][0]["signalChain"].toString()==samplerOrderText,
            "sampler full preset sets adapted supported order");
        // Explicit empty chain persists; missing MixerState falls back to default.
        check(static_cast<bool>(commandTo(*p.get(),R"({"operation":"mixer","action":"chain","inputId":0,"order":""})")["ok"]),
            "explicit empty input chain admitted");
        const auto emptyState=snapOf(*p);
        check(emptyState["mixer"]["inputs"][0]["fxSlots"].size()==0
            &&emptyState["hostedEffectChain"]["order"].toString().isEmpty(),
            "explicit empty chain remains empty");
        juce::MemoryBlock savedEmpty;p->getStateInformation(savedEmpty);
        auto pEmpty=makeProcessor();
        pEmpty->setStateInformation(savedEmpty.getData(),static_cast<int>(savedEmpty.getSize()));
        for(unsigned n=0;n<8;++n)pressAudio(*pEmpty);
        const auto restoredEmpty=snapOf(*pEmpty);
        check(restoredEmpty["mixer"]["inputs"][0]["fxSlots"].size()==0
            &&restoredEmpty["hostedEffectChain"]["order"].toString().isEmpty(),
            "saved explicit empty chain restores empty");
        juce::MemoryBlock savedDefault;
        auto pDefault=makeProcessor();pDefault->getStateInformation(savedDefault);
        auto xml=pDefault->getXmlFromBinary(savedDefault.getData(),static_cast<int>(savedDefault.getSize()));
        check(xml!=nullptr,"default state XML decodes");
        xml->removeChildElement(xml->getChildByName("MixerState"),true);
        juce::MemoryBlock missingMixer;pDefault->copyXmlToBinary(*xml,missingMixer);
        auto pMissing=makeProcessor();
        pMissing->setStateInformation(missingMixer.getData(),static_cast<int>(missingMixer.getSize()));
        for(unsigned n=0;n<8;++n)pressAudio(*pMissing);
        const auto restoredMissing=snapOf(*pMissing);
        check(restoredMissing["mixer"]["inputs"][0]["fxSlots"].size()==11
            &&restoredMissing["hostedEffectChain"]["order"].toString()=="QCATFODBKZG",
            "missing MixerState falls back to QCATFODBKZG");
        // Direct InputMixer processing proves slots beyond four and both new
        // native backends are real DSP rather than list-only entries.
        {
            InputMixer bypass, slot10;
            MixerSettings base{};base.input.fx[10].backend=InputFxBackend::griz;base.input.fx[10].enabled=true;
            MixerSettings off=base;off.input.fx[10].enabled=false;
            check(validMixerSettings(base)&&slot10.configure(base)&&bypass.configure(off),
                "slot ten Griz configuration admitted on both mixers");
            slot10.prepare(48000);bypass.prepare(48000);
            double difference=0.0;
            for(int n=0;n<4096;++n){
                if(n%block==0){slot10.begin();bypass.begin();}
                const float phase=static_cast<float>(n)*0.13f;
                const float left=0.25f*std::sin(phase),right=0.2f*std::cos(phase);
                const auto on=slot10.process(left,right);
                const auto dry=bypass.process(left,right);
                difference+=std::abs(static_cast<double>(on.wet.left)-dry.wet.left)
                    +std::abs(static_cast<double>(on.wet.right)-dry.wet.right);
                check(std::isfinite(on.wet.left)&&std::isfinite(on.wet.right),"slot ten processing finite");
            }
            check(difference>1e-4,"slot ten processes audible DSP beyond old four-slot capacity");
            auto realBackend=[&](InputFxBackend backend,bool arp){
                InputMixer mixer;MixerSettings settings{};
                auto& fx=settings.input.fx[0];fx.backend=backend;fx.enabled=true;
                if(arp){fx.arp=ArpSettings{};fx.arp.enabled=true;}
                check(validMixerSettings(settings),"input backend validation");
                check(mixer.configure(settings),"input mixer configure");
                mixer.prepare(48000);
                double changed=0.0;
                for(int n=0;n<26000;++n){
                    if(n%block==0)mixer.begin();
                    const float phase=static_cast<float>(n)*0.11f;
                    const float left=0.3f*std::sin(phase),right=0.22f*std::cos(phase);
                    const auto taps=mixer.process(left,right);
                    changed+=std::abs(static_cast<double>(taps.wet.left)-left)
                        +std::abs(static_cast<double>(taps.wet.right)-right);
                }
                check(changed>1e-3,"real input DSP changes output for new/upper input backend");
            };
            realBackend(InputFxBackend::arpDelay,true);
            realBackend(InputFxBackend::overdrive,false);
        }
        // Live InputId 0 Arp Delay graph handoff after fresh prepare. The default
        // QCATFODBKZG slot 2 is bypassed native:arpDelay; a later shared mixer enable,
        // toggle or curated input preset must reuse the prepared graph with real Arp
        // DSP and zero audio-callback allocations at 64/128.
        {
            auto setInputProbe=[&](AionProcessor& p){
                check(static_cast<bool>(commandTo(p,R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"]),
                    "input Arp probe sync off");
                check(static_cast<bool>(commandTo(p,R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),
                    "input Arp probe master gain");
                check(static_cast<bool>(commandTo(p,R"({"operation":"setParameter","id":"inputMonitor","value":1})")["ok"]),
                    "input Arp probe monitor on");
                check(static_cast<bool>(commandTo(p,R"({"operation":"setParameter","id":"metronomeEnabled","value":0})")["ok"]),
                    "input Arp probe metronome off");
                for(int n=0;n<8;++n)pressAudio(p);
            };
            const int probeBlocks=192;
            auto probeInput=[&](AionProcessor& p,std::vector<float>* record,const std::vector<float>* reference,
                    double& energy,double& difference){
                juce::AudioBuffer<float> buffer(2,block);
                juce::MidiBuffer midi;
                energy=0.0;difference=0.0;
                for(int b=0;b<probeBlocks;++b){
                    for(int i=0;i<block;++i){
                        const int n=b*block+i;
                        const float phase=static_cast<float>(n)*0.031f;
                        buffer.setSample(0,i,0.25f*std::sin(phase)+0.08f*std::sin(phase*3.0f));
                        buffer.setSample(1,i,0.20f*std::cos(phase*1.25f)+0.07f*std::sin(phase*2.9f));
                    }
                    watching=true;p.processBlock(buffer,midi);watching=false;
                    midi.clear();
                    for(int c=0;c<2;++c)for(int i=0;i<block;++i){
                        const float sample=buffer.getSample(c,i);
                        check(std::isfinite(sample),"input Arp probe finite PCM");
                        energy+=std::abs(static_cast<double>(sample));
                        const std::size_t offset=(static_cast<std::size_t>(b)*block+i)*2u+static_cast<std::size_t>(c);
                        if(record)(*record)[offset]=sample;
                        if(reference)difference+=std::abs(static_cast<double>(sample)-(*reference)[offset]);
                    }
                }
            };
            auto mixerFxSet=[&](AionProcessor& p,int slot,bool enabled){
                juce::var request=juce::JSON::parse(R"({"operation":"mixer","action":"fx","inputId":0})");
                auto* object=request.getDynamicObject();
                object->setProperty("slot",slot);
                object->setProperty("enabled",enabled);
                return sendTo(p,object);
            };
            {
                auto p=makeProcessor();
                setInputProbe(*p);
                const auto dryState=snapOf(*p);
                const auto* drySlots=dryState["mixer"]["inputs"][0]["fxSlots"].getArray();
                check(drySlots&&drySlots->size()==11
                    &&(*drySlots)[2].getProperty("backend",{}).toString()=="native:arpDelay"
                    &&!static_cast<bool>((*drySlots)[2].getProperty("enabled",true)),
                    "fresh default input Arp slot is bypassed native:arpDelay");
                std::vector<float> baseline(static_cast<std::size_t>(probeBlocks)*block*2u,0.0f);
                double baseEnergy=0.0,baseDiff=0.0;
                probeInput(*p,&baseline,nullptr,baseEnergy,baseDiff);
                check(baseEnergy>0.5,"live input Arp dry baseline is audible");
                const auto enabledReply=mixerFxSet(*p,2,true);
                check(static_cast<bool>(enabledReply["ok"]),enabledReply["error"].toString().toRawUTF8());
                double onEnergy=0.0,onDiff=0.0;
                const auto beforeOnOps=operations;
                probeInput(*p,nullptr,&baseline,onEnergy,onDiff);
                check(operations==beforeOnOps,"live input Arp enable callback zero allocation/free");
                check(onEnergy>0.5&&onDiff>1e-4,"live-enabled input Arp produces real DSP");
                const auto disabledReply=mixerFxSet(*p,2,false);
                check(static_cast<bool>(disabledReply["ok"]),disabledReply["error"].toString().toRawUTF8());
                double offEnergy=0.0,offDiff=0.0;
                probeInput(*p,nullptr,&baseline,offEnergy,offDiff);
                check(offEnergy>0.5&&offDiff<1e-6,"input Arp bypass returns exact dry output");
                const auto reenabledReply=mixerFxSet(*p,2,true);
                check(static_cast<bool>(reenabledReply["ok"]),reenabledReply["error"].toString().toRawUTF8());
                double reEnergy=0.0,reDiff=0.0;
                const auto beforeReOps=operations;
                probeInput(*p,nullptr,&baseline,reEnergy,reDiff);
                check(operations==beforeReOps,"re-enabled input Arp callback zero allocation/free");
                check(reEnergy>0.5&&reDiff>1e-4,"re-enabled input Arp produces real DSP");
                p.reset();
            }
            {
                auto makeEthereal=[&](bool disableArp){
                    auto p=makeProcessor();
                    setInputProbe(*p);
                    auto applied=commandTo(*p,R"({"operation":"mixer","action":"applyFactoryPreset","inputId":0,"name":"Ethereal"})");
                    check(static_cast<bool>(applied["ok"]),applied["error"].toString().toRawUTF8());
                    if(disableArp){
                        auto disabled=mixerFxSet(*p,2,false);
                        check(static_cast<bool>(disabled["ok"]),disabled["error"].toString().toRawUTF8());
                    }
                    return p;
                };
                auto withArp=makeEthereal(false);
                const auto etherealState=snapOf(*withArp);
                const auto* etherealSlots=etherealState["mixer"]["inputs"][0]["fxSlots"].getArray();
                check(etherealState["hostedEffectChain"]["order"].toString()=="KBAQCTFODZG"
                    &&etherealSlots&&etherealSlots->size()==11
                    &&(*etherealSlots)[2].getProperty("backend",{}).toString()=="native:arpDelay"
                    &&static_cast<bool>((*etherealSlots)[2].getProperty("enabled",false)),
                    "Ethereal input preset keeps enabled A at slot 2");
                auto withoutArp=makeEthereal(true);
                const auto withoutState=snapOf(*withoutArp);
                const auto* withoutSlots=withoutState["mixer"]["inputs"][0]["fxSlots"].getArray();
                check(withoutSlots&&withoutSlots->size()==11
                    &&(*withoutSlots)[2].getProperty("backend",{}).toString()=="native:arpDelay"
                    &&!static_cast<bool>((*withoutSlots)[2].getProperty("enabled",true)),
                    "Ethereal A-disabled reference keeps slot 2 bypassed");
                std::vector<float> withWindow(static_cast<std::size_t>(probeBlocks)*block*2u,0.0f);
                std::vector<float> withoutWindow(withWindow.size(),0.0f);
                double withEnergy=0.0,dummy=0.0,withoutEnergy=0.0;
                const auto beforeEtherealOps=operations;
                probeInput(*withArp,&withWindow,nullptr,withEnergy,dummy);
                check(operations==beforeEtherealOps,"Ethereal input Arp callback zero allocation/free");
                probeInput(*withoutArp,&withoutWindow,nullptr,withoutEnergy,dummy);
                double arpDifference=0.0;
                for(std::size_t i=0;i<withWindow.size();++i)
                    arpDifference+=std::abs(static_cast<double>(withWindow[i])-withoutWindow[i]);
                check(withEnergy>0.5&&withoutEnergy>0.5,"Ethereal input window is audible");
                check(arpDifference>1e-4,"Ethereal slot-2 A adds real Arp DSP");
                withArp.reset();withoutArp.reset();
            }
        }
        // Enabled native input A with an unavailable prepared graph must fail
        // closed to silence instead of silently bypassing to the dry signal,
        // with zero allocation on the audio callback.
        {
            InputMixer unavailable;
            MixerSettings settings{};
            auto& arp=settings.input.fx[0];
            arp.backend=InputFxBackend::arpDelay;arp.enabled=true;arp.arp=ArpSettings{};arp.arp.enabled=true;
            check(validMixerSettings(settings),"fail-closed input Arp settings valid");
            check(unavailable.configure(settings),"fail-closed input Arp configure");
            unavailable.forceArpGraphUnavailableForTest(true);
            unavailable.prepare(48000.0);
            const auto beforeOps=operations;
            watching=true;
            double wetEnergy=0.0,dryEnergy=0.0;
            bool finite=true;
            for(int n=0;n<4096;++n){
                if(n%block==0)unavailable.begin();
                const float phase=static_cast<float>(n)*0.017f;
                const float left=0.30f*std::sin(phase),right=0.22f*std::cos(phase*1.1f);
                const auto taps=unavailable.process(left,right);
                finite=finite&&std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right);
                wetEnergy+=std::abs(static_cast<double>(taps.wet.left))
                    +std::abs(static_cast<double>(taps.wet.right));
                dryEnergy+=std::abs(static_cast<double>(taps.dry.left))
                    +std::abs(static_cast<double>(taps.dry.right));
            }
            watching=false;
            check(operations==beforeOps,"unavailable input Arp callback zero allocation/free");
            check(finite&&dryEnergy>1.0,"unavailable input Arp dry tap remains valid input");
            check(wetEnergy==0.0,"enabled input Arp without prepared graph fails closed instead of dry bypass");
        }
        // Non-Standalone unit tests must fail closed for device configuration.
        auto noStandalone=commandTo(*p.get(),R"({"operation":"audioConfig","action":"get"})");
        check(!static_cast<bool>(noStandalone["ok"])
            &&noStandalone["error"].toString().containsIgnoreCase("Standalone"),
            "audioConfig rejects unavailable Standalone holder");
        p.reset();pEmpty.reset();pDefault.reset();pMissing.reset();
    }
    if(const auto result=liveWorkflowDisabledArpConfigureTests())return result;
    if(const auto result=liveWorkflowOverdriveTests(block,root))return result;
    if(const auto result=liveWorkflowDirectMixerTempoRaceTests(block))return result;
    if(const auto result=liveWorkflowProcessorTempoRaceTests(block,root))return result;
    curatedPresetAudioTests(block,root);
    // Persistent multi-folder discovery, Unicode/spaces, nested bundles, dedupe,
    // async scan, cancellation and safe failure handling.
    {
        const auto rootA=root.getChildFile(juce::String::fromUTF8("scan root \xC3\xBC with spaces"));
        const auto rootB=root.getChildFile("scan root B");
        const auto rootC=root.getChildFile("scan root C slow");
        check(rootA.createDirectory().wasOk()&&rootB.createDirectory().wasOk()&&rootC.createDirectory().wasOk(),
            "scan test roots create");
        const auto nested=rootA.getChildFile("nested").getChildFile("deep");
        check(nested.createDirectory().wasOk(),"nested scan directory");
        const auto bundleA=nested.getChildFile("nested-a.lv2");
        const auto bundleB=rootB.getChildFile("root-b.lv2");
        writeScanFixtureLv2(bundleA,"http://aion.invalid/scan/nested-a","Scan Nested A");
        writeScanFixtureLv2(bundleB,"http://aion.invalid/scan/root-b","Scan Root B");
        // Metadata-only VST3 bundles: moduleinfo.json describes the classes and
        // there is no binary module to load. Invalid bundles are skipped safely.
        const auto bundleVst3A=nested.getChildFile("nested-vst3.vst3");
        const auto bundleVst3B=rootB.getChildFile("root-vst3.vst3");
        writeScanFixtureVst3(bundleVst3A,"Scan Nested VST3","41494F4E5343414E0000000000000001","Instrument");
        writeScanFixtureVst3(bundleVst3B,"Scan Root VST3","41494F4E5343414E0000000000000002","Fx");
        const auto invalidVst3=rootB.getChildFile("invalid-vst3.vst3");
        check(invalidVst3.getChildFile("Contents").getChildFile("Resources").createDirectory().wasOk(),
            "invalid VST3 fixture directory");
        check(invalidVst3.getChildFile("Contents").getChildFile("Resources")
            .getChildFile("moduleinfo.json").replaceWithText("{ not valid json"),"invalid VST3 moduleinfo");
        const auto invalidLv2=rootB.getChildFile("invalid-lv2.lv2");
        check(invalidLv2.createDirectory().wasOk(),"invalid LV2 fixture directory");
        // Optional symlink/junction cycle; if the platform denies creation,
        // report it in evidence instead of claiming cycle coverage.
        const auto cycleLink=rootA.getChildFile("nested").getChildFile("cycle-to-root");
        auto nativePath=[](const juce::File& file){
#if JUCE_WINDOWS
            return std::filesystem::path(file.getFullPathName().toWideCharPointer());
#else
            return std::filesystem::path(file.getFullPathName().toRawUTF8());
#endif
        };
        const bool cycleCreated=createScanDirectoryCycle(cycleLink,rootA);
        auto p=makeProcessor();
        pressAudio(*p);
        p->setProjectAutosaveDebounceForTest(0);
        p->setProjectAutosaveRetryDelayForTest(0);
        const auto configRevisionBefore=p->projectOpenEditRevisionForTest();
        auto paths=pluginCall(*p,"getPaths");
        check(static_cast<bool>(paths["ok"])&&paths["folders"].size()==0,"fresh plugin scan folders empty");
        const auto notDirectory=root.getChildFile("not-a-directory.txt");
        check(notDirectory.replaceWithText("x"),"non-directory fixture");
        auto invalid=pluginCall(*p,"addPath",[&](juce::DynamicObject& o){o.setProperty("path",root.getChildFile("missing").getFullPathName());});
        check(!static_cast<bool>(invalid["ok"]),"missing plugin scan folder rejected");
        invalid=pluginCall(*p,"addPath",[&](juce::DynamicObject& o){o.setProperty("path",notDirectory.getFullPathName());});
        check(!static_cast<bool>(invalid["ok"]),"file plugin scan path rejected");
        auto added=pluginCall(*p,"addPath",[&](juce::DynamicObject& o){o.setProperty("path",rootA.getFullPathName());});
        check(static_cast<bool>(added["ok"])&&added["folders"].size()==1,"root A added persistently");
        auto duplicate=pluginCall(*p,"addPath",[&](juce::DynamicObject& o){o.setProperty("path",rootA.getFullPathName()+"/");});
        check(!static_cast<bool>(duplicate["ok"])&&duplicate["error"].toString().containsIgnoreCase("already exists"),
            "duplicate canonical plugin folder rejected");
        added=pluginCall(*p,"addPath",[&](juce::DynamicObject& o){o.setProperty("path",rootB.getFullPathName());});
        check(static_cast<bool>(added["ok"])&&added["folders"].size()==2,"multiple plugin scan folders persist");
        // Overlapping configured roots prove canonical candidate deduplication.
        added=pluginCall(*p,"addPath",[&](juce::DynamicObject& o){o.setProperty("path",nested.getFullPathName());});
        check(static_cast<bool>(added["ok"])&&added["folders"].size()==3,"overlapping nested plugin scan folder persists");
        check(snapOf(*p)["pluginScanFolders"].size()==3,"snapshot exposes persistent plugin folders");
        check(configDir.getChildFile("plugin-scan-folders.json").existsAsFile(),"plugin folder metadata persisted beside config");
        for(unsigned n=0;n<32;++n){pressAudio(*p);(void)snapOf(*p);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        check(p->projectOpenEditRevisionForTest()==configRevisionBefore
            &&p->projectAutosaveAttemptsForTest()==0
            &&snapOf(*p)["projectAutosaveState"].toString()=="idle",
            "plugin folder add/remove is not a durable project edit or autosave trigger");
        p.reset();
        auto reloaded=makeProcessor();
        pressAudio(*reloaded);
        reloaded->setProjectAutosaveDebounceForTest(0);
        reloaded->setProjectAutosaveRetryDelayForTest(0);
        const auto reloadedConfigRevision=reloaded->projectOpenEditRevisionForTest();
        paths=pluginCall(*reloaded,"getPaths");
        check(static_cast<bool>(paths["ok"])&&paths["folders"].size()==3,"plugin folders reload after restart");
        auto started=pluginCall(*reloaded,"scanFolders");
        check(static_cast<bool>(started["ok"])&&static_cast<bool>(started["scanning"]),"async plugin scan starts");
        const auto startedSerial=static_cast<juce::int64>(started["scanState"]["serial"]);
        juce::var result;
        bool finished=false;
        for(unsigned n=0;n<5000;++n){
            result=pluginCall(*reloaded,"scanResult");
            if(static_cast<bool>(result["ok"])&&!static_cast<bool>(result["scanState"]["active"])
                &&static_cast<juce::int64>(result["scanState"]["completedSerial"])>=startedSerial){finished=true;break;}
            pressAudio(*reloaded);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(finished,"async plugin scan completes with message-owned service");
        check(result["status"].toString().startsWith("Scan complete"),result["status"].toString().toRawUTF8());
        const auto* found=result["plugins"].getArray();
        check(found!=nullptr,"scan result plugin array");
        int countA=0,countB=0,countVst3A=0,countVst3B=0,countInvalid=0;
        for(const auto& item:*found){
            const auto name=item.getProperty("name",{}).toString();
            const auto format=item.getProperty("format",{}).toString();
            const auto identifier=item.getProperty("identifier",{}).toString();
            if(name=="Scan Nested A"
                &&identifier=="http://aion.invalid/scan/nested-a"
                &&format=="LV2")++countA;
            if(name=="Scan Root B"
                &&identifier=="http://aion.invalid/scan/root-b"
                &&format=="LV2")++countB;
            if(name=="Scan Nested VST3"&&format=="VST3"
                &&identifier.toLowerCase().contains("nested-vst3.vst3")
                &&static_cast<bool>(item.getProperty("isInstrument",false))
                &&static_cast<juce::int64>(item.getProperty("uniqueId",static_cast<juce::int64>(0)))!=0)++countVst3A;
            if(name=="Scan Root VST3"&&format=="VST3"
                &&identifier.toLowerCase().contains("root-vst3.vst3")
                &&!static_cast<bool>(item.getProperty("isInstrument",true))
                &&static_cast<juce::int64>(item.getProperty("uniqueId",static_cast<juce::int64>(0)))!=0)++countVst3B;
            if(name.containsIgnoreCase("invalid"))++countInvalid;
        }
        check(countA==1&&countB==1&&countVst3A==1&&countVst3B==1&&countInvalid==0
            &&found->size()==4,
            "nested recursive scan deduplicates VST3/LV2 bundles, skips invalid bundles and rejects cycles");
        // Cancellation: a large harmless folder makes cancellation deterministic;
        // worker checks the atomic flag inside directory/file iteration.
        for(unsigned n=0;n<3500;++n){
            const auto file=rootC.getChildFile("noise-"+juce::String(static_cast<int>(n))+".txt");
            std::ofstream stream(file.getFullPathName().toStdString(),std::ios::binary);
            stream.put('x');
        }
        added=pluginCall(*reloaded,"addPath",[&](juce::DynamicObject& o){o.setProperty("path",rootC.getFullPathName());});
        check(static_cast<bool>(added["ok"])&&added["folders"].size()==4,"slow scan folder added");
        started=pluginCall(*reloaded,"scanFolders");
        check(static_cast<bool>(started["ok"]),"slow plugin scan starts");
        auto cancelled=pluginCall(*reloaded,"cancelScan");
        check(static_cast<bool>(cancelled["ok"]),"cancelScan admitted");
        finished=false;
        for(unsigned n=0;n<5000;++n){
            result=pluginCall(*reloaded,"scanResult");
            if(!static_cast<bool>(result["scanState"]["active"])){finished=true;break;}
            pressAudio(*reloaded);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(finished&&result["status"].toString().containsIgnoreCase("cancel"),
            "plugin scan cancellation reports honest cancelled status");
        // Safe failures: configured root disappears before scan.
        auto removed=pluginCall(*reloaded,"removePath",[&](juce::DynamicObject& o){o.setProperty("path",rootC.getFullPathName());});
        check(static_cast<bool>(removed["ok"])&&removed["folders"].size()==3,"slow scan root removed");
        removed=pluginCall(*reloaded,"removePath",[&](juce::DynamicObject& o){o.setProperty("path",rootB.getFullPathName());});
        check(static_cast<bool>(removed["ok"])&&removed["folders"].size()==2,"second scan root removed");
        if(cycleCreated){std::error_code removeError;std::filesystem::remove(nativePath(cycleLink),removeError);}
        check(rootA.deleteRecursively(),"scan root A removed for failure fixture");
        started=pluginCall(*reloaded,"scanFolders");
        check(static_cast<bool>(started["ok"]),"failing scan starts");
        finished=false;
        for(unsigned n=0;n<5000;++n){
            result=pluginCall(*reloaded,"scanResult");
            if(!static_cast<bool>(result["scanState"]["active"])){finished=true;break;}
            pressAudio(*reloaded);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(finished&&result["status"].toString().startsWith("Scan failed")
            &&result["error"].toString().containsIgnoreCase("Unavailable scan path"),
            "missing plugin root fails safely with useful status");
        removed=pluginCall(*reloaded,"removePath",[&](juce::DynamicObject& o){o.setProperty("path",nested.getFullPathName());});
        check(static_cast<bool>(removed["ok"])&&removed["folders"].size()==1,"overlapping nested scan root removed");
        removed=pluginCall(*reloaded,"removePath",[&](juce::DynamicObject& o){o.setProperty("path",rootA.getFullPathName());});
        check(static_cast<bool>(removed["ok"])&&removed["folders"].size()==0,"all persistent plugin roots removed");
        for(unsigned n=0;n<32;++n){pressAudio(*reloaded);(void)snapOf(*reloaded);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        check(reloaded->projectOpenEditRevisionForTest()==reloadedConfigRevision
            &&reloaded->projectAutosaveAttemptsForTest()==0
            &&snapOf(*reloaded)["projectAutosaveState"].toString()=="idle",
            "plugin scans and folder removal are not durable project edits or autosave triggers");
        reloaded.reset();
        auto finalCheck=makeProcessor();
        paths=pluginCall(*finalCheck,"getPaths");
        check(static_cast<bool>(paths["ok"])&&paths["folders"].size()==0,"removed plugin roots persist across restart");
        // Focused plugin scan-folder settings publication: read-only overwrite,
        // write/publication rollback, cleanup recovery naming and temporary cleanup.
        {
            const auto readonlyRoot=root.getChildFile("plugin-folder-settings");
            check(readonlyRoot.createDirectory().wasOk(),"plugin folder settings fixture root");
            const auto folderA=readonlyRoot.getChildFile("folder-a");
            const auto folderB=readonlyRoot.getChildFile("folder-b");
            const auto folderC=readonlyRoot.getChildFile("folder-c");
            const auto folderD=readonlyRoot.getChildFile("folder-d");
            check(folderA.createDirectory().wasOk()&&folderB.createDirectory().wasOk()
                &&folderC.createDirectory().wasOk()&&folderD.createDirectory().wasOk(),
                "plugin folder settings fixture directories");
            const auto folderFile=configDir.getChildFile("plugin-scan-folders.json");
            check(folderFile.existsAsFile(),"plugin folder settings file exists before focused checks");
            auto folderProcessor=makeProcessor();
            const auto expectedFolders=[&](const std::vector<juce::String>& folders){
                juce::Array<juce::var> array;
                for(const auto& folder:folders)array.add(folder);
                return juce::JSON::toString(juce::var(array),true);
            };
            const auto noFolderLeftovers=[&]{
                return configDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty()
                    &&configDir.findChildFiles(juce::File::findFiles,false,"*aion-backup*").isEmpty();
            };
            auto addFolder=[&](const juce::File& folder){
                return pluginCall(*folderProcessor,"addPath",[&](juce::DynamicObject& o){
                    o.setProperty("path",folder.getFullPathName());});
            };
            auto removeFolder=[&](const juce::File& folder){
                return pluginCall(*folderProcessor,"removePath",[&](juce::DynamicObject& o){
                    o.setProperty("path",folder.getFullPathName());});
            };
            auto firstAdd=addFolder(folderA);
            check(static_cast<bool>(firstAdd["ok"])&&firstAdd["folders"].size()==1
                &&folderFile.loadFileAsString()==expectedFolders({folderA.getFullPathName()})
                &&noFolderLeftovers(),"plugin folder settings initial exact JSON");
            auto secondAdd=addFolder(folderB);
            check(static_cast<bool>(secondAdd["ok"])&&secondAdd["folders"].size()==2
                &&folderFile.loadFileAsString()==expectedFolders({folderA.getFullPathName(),
                    folderB.getFullPathName()}),"plugin folder settings second add exact JSON");
            check(folderFile.setReadOnly(true),"plugin folder settings marked read-only");
            auto readOnlyAdd=addFolder(folderC);
            check(static_cast<bool>(readOnlyAdd["ok"])&&readOnlyAdd["folders"].size()==3
                &&folderFile.loadFileAsString()==expectedFolders({folderA.getFullPathName(),
                    folderB.getFullPathName(),folderC.getFullPathName()})
                &&noFolderLeftovers(),
                "read-only plugin scan folder settings overwrite writes exact valid JSON and cleans up");
            // Write failure on add preserves the previous read-only JSON and restores the folder list.
            const auto beforeWriteFailure=folderFile.loadFileAsString();
            check(folderFile.setReadOnly(true),"plugin folder write failure target read-only");
            folderProcessor->injectPluginScanFolderFailureForTest(
                AionProcessor::PluginScanFolderInjectedFailure::write);
            auto writeFailedAdd=addFolder(folderD);
            check(!static_cast<bool>(writeFailedAdd["ok"])
                &&writeFailedAdd["error"].toString().containsIgnoreCase("write")
                &&folderFile.loadFileAsString()==beforeWriteFailure
                &&!folderFile.hasWriteAccess()&&noFolderLeftovers()
                &&snapOf(*folderProcessor)["pluginScanFolders"].size()==3,
                "plugin folder write failure preserves previous read-only file and folder list");
            // Publication failure on remove restores the previous read-only JSON
            // and rolls back the in-memory removal.
            folderProcessor->injectPluginScanFolderFailureForTest(
                AionProcessor::PluginScanFolderInjectedFailure::publication);
            auto publicationFailedRemove=removeFolder(folderC);
            check(!static_cast<bool>(publicationFailedRemove["ok"])
                &&publicationFailedRemove["error"].toString().containsIgnoreCase("publish")
                &&folderFile.loadFileAsString()==beforeWriteFailure
                &&!folderFile.hasWriteAccess()&&noFolderLeftovers()
                &&snapOf(*folderProcessor)["pluginScanFolders"].size()==3,
                "plugin folder publication failure restores previous read-only file and remove flow");
            // Post-publication backup cleanup failure keeps exact new JSON,
            // reports explicit recovery naming the surviving read-only backup,
            // and leaves no temporary file.
            folderProcessor->injectPluginScanFolderFailureForTest(
                AionProcessor::PluginScanFolderInjectedFailure::backupCleanup);
            auto cleanupAdd=addFolder(folderD);
            const auto folderBackups=configDir.findChildFiles(juce::File::findFiles,false,
                "plugin-scan-folders.json.aion-backup*");
            const auto cleanupWarning=cleanupAdd["warning"].toString();
            check(static_cast<bool>(cleanupAdd["ok"])&&cleanupAdd["folders"].size()==4
                &&folderFile.loadFileAsString()==expectedFolders({folderA.getFullPathName(),
                    folderB.getFullPathName(),folderC.getFullPathName(),folderD.getFullPathName()}),
                "plugin folder cleanup failure keeps exact updated JSON");
            check(folderBackups.size()==1
                &&cleanupWarning.containsIgnoreCase("backup cleanup recovery")
                &&cleanupWarning.containsIgnoreCase("backup")
                &&cleanupWarning.contains(folderBackups[0].getFileName())
                &&configDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty(),
                "plugin folder cleanup failure reports explicit recovery naming surviving backup");
            if(folderBackups.size()==1){
                check(folderBackups[0].loadFileAsString()==beforeWriteFailure,
                    "plugin folder cleanup failure leaves staged previous settings");
                (void)folderBackups[0].setReadOnly(false);
                check(folderBackups[0].deleteFile()&&noFolderLeftovers(),
                    "plugin folder cleanup failure fixture cleanup");
            }
            auto normalRemove=removeFolder(folderD);
            check(static_cast<bool>(normalRemove["ok"])&&normalRemove["folders"].size()==3
                &&normalRemove["warning"].toString().isEmpty()
                &&folderFile.loadFileAsString()==expectedFolders({folderA.getFullPathName(),
                    folderB.getFullPathName(),folderC.getFullPathName()})
                &&noFolderLeftovers(),"plugin folder normal remove after cleanup recovery");
            folderProcessor.reset();
            auto reloadedFolderProcessor=makeProcessor();
            auto reloadedPaths=pluginCall(*reloadedFolderProcessor,"getPaths");
            check(static_cast<bool>(reloadedPaths["ok"])&&reloadedPaths["folders"].size()==3
                &&reloadedPaths["folders"][0].toString()==folderA.getFullPathName()
                &&reloadedPaths["folders"][2].toString()==folderC.getFullPathName(),
                "plugin folder exact JSON reloads after read-only overwrite");
        }
        std::cout<<"PASS live workflow batch at "<<block<<": curated full/chain presets, default 11-slot input processing, "
            "explicit/missing state, concurrent input tempo/Arp handoff, zero-allocation Arp/Overdrive, "
            "persistent VST3/LV2 recursive scan/dedupe/invalid/failure"
            <<(cycleCreated?" with symlink cycle":" (symlink cycle unavailable on this host)")<<"\n";
    }
    root.deleteRecursively();
    return 0;
}
// Explicit saved-state compatibility: curated Lo-Fi Tape state round-trips
// order/enables/values, and an older saved chain containing reverse V remains
// loadable unchanged. Kept shallow (main -> helper -> setStateInformation) to
// avoid stacking the large host-state parser on top of the live-batch frames.
static int savedStateCompatibilityTests(int block){
    using namespace aion;
    check(block==64||block==128,"saved state compatibility block size");
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-saved-state-"+juce::Uuid().toString());
    check(root.createDirectory().wasOk(),"saved state isolated root");
    const auto metadataFile=root.getChildFile("config").getChildFile("recent.json");
    check(metadataFile.getParentDirectory().createDirectory().wasOk(),"saved state config dir");
    auto makeProcessor=[&](){
        auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,metadataFile,root.getChildFile("recovery"));
        p->setPlayConfigDetails(2,2,8000,block);
        p->prepareToPlay(8000,block);
        return p;
    };
    juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
    auto pumpOne=[&](AionProcessor& p){
        audio.clear();p.processBlock(audio,midi);midi.clear();
    };
    auto snapshotOf=[](AionProcessor& p){
        return p.request({juce::JSON::parse(R"({"operation":"snapshot"})")});
    };
    auto sendCommand=[&](AionProcessor& p,juce::var request){
        auto state=snapshotOf(p);
        auto* object=request.getDynamicObject();
        object->setProperty("generation",state["generation"]);
        object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p.request({request});
    };
    auto matchesCuratedLoFi=[&](const juce::var& track){
        const auto* curated=musicalPresetSettings("Lo-Fi Tape");
        if(!curated)return false;
        return track["signalChain"].toString()=="ZGCQDATFOBK"
            &&static_cast<bool>(track["equalizer"]["enabled"])==curated->equalizer.enabled
            &&static_cast<bool>(track["compressor"]["enabled"])==curated->compressor.enabled
            &&static_cast<bool>(track["delay"]["enabled"])==curated->delay.enabled
            &&static_cast<bool>(track["reverb"]["enabled"])==curated->reverb.enabled
            &&static_cast<bool>(track["dusk"]["enabled"])==curated->dusk.enabled
            &&static_cast<bool>(track["zigZ"]["enabled"])==curated->zigZ.enabled
            &&static_cast<bool>(track["griz"]["enabled"])==curated->griz.enabled
            &&static_cast<bool>(track["drives"]["overdrive"]["enabled"])==curated->drives[1].enabled
            &&std::abs(static_cast<double>(track["equalizer"]["values"]["lcFreq"])
                -static_cast<double>(curated->equalizer.values[0]))<1e-4
            &&std::abs(static_cast<double>(track["compressor"]["values"]["threshold"])
                -static_cast<double>(curated->compressor.values[0]))<1e-4
            &&std::abs(static_cast<double>(track["delay"]["values"]["time"])
                -static_cast<double>(curated->delay.values[0]))<1e-6
            &&std::abs(static_cast<double>(track["drives"]["overdrive"]["values"]["drive"])
                -static_cast<double>(curated->drives[1].values[0]))<1e-4
            &&std::abs(static_cast<double>(track["zigZ"]["values"]["rate"])
                -static_cast<double>(curated->zigZ.values[0]))<1e-6
            &&std::abs(static_cast<double>(track["griz"]["values"]["rate"])
                -static_cast<double>(curated->griz.values[0]))<1e-6;
    };
    {
        auto p=makeProcessor();
        for(int n=0;n<4;++n)pumpOne(*p);
        juce::var request(new juce::DynamicObject());
        auto* object=request.getDynamicObject();
        object->setProperty("operation","fullPreset");
        object->setProperty("action","apply");
        object->setProperty("track",0);
        object->setProperty("name","Lo-Fi Tape");
        const auto reply=sendCommand(*p,request);
        check(static_cast<bool>(reply["ok"]),reply["error"].toString().toRawUTF8());
        const auto wanted=static_cast<int>(reply["requestId"]);
        juce::var applied;
        for(unsigned n=0;n<40000;++n){
            pumpOne(*p);applied=snapshotOf(*p);
            const auto terminal=applied["fullPresetTerminal"];
            if(!static_cast<bool>(applied["fullPresetPending"])
                &&static_cast<bool>(terminal["present"])
                &&static_cast<int>(terminal["request"])==wanted
                &&terminal["status"].toString()=="ready"
                &&static_cast<bool>(terminal["audioReady"]))break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(static_cast<bool>(applied["fullPresetTerminal"]["audioReady"])
            &&matchesCuratedLoFi(applied["tracks"][0]),
            "curated Lo-Fi Tape full preset applies order/enables/values before save");
        juce::MemoryBlock saved;p->getStateInformation(saved);
        auto restored=makeProcessor();
        restored->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
        juce::var restoredState;
        bool restoredReady=false;
        for(unsigned n=0;n<20000;++n){
            pumpOne(*restored);restoredState=snapshotOf(*restored);
            if(matchesCuratedLoFi(restoredState["tracks"][0])){restoredReady=true;break;}
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(restoredReady,
            "saved curated Lo-Fi Tape state restores order/enables/values");
    }
    {
        auto legacy=makeProcessor();
        for(int n=0;n<4;++n)pumpOne(*legacy);
        juce::var chainRequest(new juce::DynamicObject());
        auto* object=chainRequest.getDynamicObject();
        object->setProperty("operation","signalChain");
        object->setProperty("action","set");
        object->setProperty("track",0);
        object->setProperty("order","ZGCQDATFOVBK");
        const auto chainReply=sendCommand(*legacy,chainRequest);
        check(static_cast<bool>(chainReply["ok"]),chainReply["error"].toString().toRawUTF8());
        for(int n=0;n<8;++n)pumpOne(*legacy);
        check(snapshotOf(*legacy)["tracks"][0]["signalChain"].toString()=="ZGCQDATFOVBK",
            "legacy reversed-V chain applied before save");
        juce::MemoryBlock saved;legacy->getStateInformation(saved);
        auto restored=makeProcessor();
        restored->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
        juce::var restoredState;
        bool restoredLegacy=false;
        for(unsigned n=0;n<20000;++n){
            pumpOne(*restored);restoredState=snapshotOf(*restored);
            if(restoredState["tracks"][0]["signalChain"].toString()=="ZGCQDATFOVBK"){
                restoredLegacy=true;break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(restoredLegacy,"saved legacy Lo-Fi reversed-V chain restores unchanged");
    }
    root.deleteRecursively();
    return 0;
}
void diagnosticsLogUnitTests() {
    using Category=aion::DiagnosticLog::Category;
    aion::DiagnosticLog log;
    check(!log.enabled()&&log.size()==0&&log.droppedCount()==0&&log.session()==0,"diagnostics log disabled default");
    const auto addRaw=[&](const char* text,std::int64_t timestamp){
        return log.add(Category::command,text,std::strlen(text),timestamp);
    };
    check(!addRaw("hidden",1),"disabled diagnostics rejects entries");
    log.enable();
    check(log.enabled()&&log.session()==1,"diagnostics log enable starts session");
    auto sanitize=[&](const char* input){
        char out[aion::DiagnosticLog::maxStoredText]{};
        const auto n=aion::DiagnosticLog::sanitize(input,std::strlen(input),out,sizeof(out));
        check(out[n]=='\0'&&n<aion::DiagnosticLog::maxStoredText,"diagnostics sanitizer termination");
        return juce::String::fromUTF8(out);
    };
    check(sanitize("C:\\Users\\jorge\\private\\voice.wav")=="<path>","drive path redacted");
    check(sanitize("/home/jorge/private/take.wav")=="<path>","posix path redacted");
    check(sanitize("\\\\server\\share\\secret.aionp")=="<path>","unc path redacted");
    check(sanitize("loop.wav")=="<path>","audio file token redacted");
    check(sanitize("notes.txt")=="notes.txt","ordinary token retained");
    check(sanitize("a\r\nb\tc")=="a b c","controls normalized");
    check(sanitize("C:\\My Folder\\voice.wav")=="<path>","path with spaces redacted");
    std::string opaque(80,'A');
    check(sanitize(opaque.c_str())=="<redacted>","long opaque token redacted");
    for(int i=0;i<300;++i){
        char text[32]{};
        std::snprintf(text,sizeof(text),"entry-%d",i);
        check(log.add(Category::command,text,std::strlen(text),1000+i),"diagnostics entry accepted");
    }
    check(log.size()==aion::DiagnosticLog::capacity&&log.droppedCount()==44&&log.nextSequence()==301,
        "diagnostics ring rollover counts");
    check(log.at(0).sequence==45&&log.at(log.size()-1).sequence==300,
        "diagnostics ring chronological order");
    check(std::string_view(log.at(0).text.data())==std::string_view("entry-44"),
        "diagnostics oldest retained entry");
    log.disable();
    check(!log.enabled()&&log.size()==256,"disable retains entries");
    check(!addRaw("hidden2",2),"disabled diagnostics rejects new entries");
    log.enable();
    check(log.session()==2&&log.size()==0&&log.droppedCount()==0&&log.nextSequence()==1,
        "reenable resets bounded session");
    std::string longText(599,'x');
    for(std::size_t i=5;i<longText.size();i+=6)longText[i]=' ';
    check(log.add(Category::command,longText.c_str(),longText.size(),5),"long text accepted");
    check(log.at(0).length<=aion::DiagnosticLog::maxMessageLength&&log.at(0).length>0,
        "diagnostics text bounded");
    log.clear();
    check(log.enabled()&&log.size()==0&&log.droppedCount()==0,"clear retains enabled state");
    log.disable();
    check(!log.enabled()&&log.size()==0,"disable after clear");
}
int diagnosticsProcessorTests(int block) {
    diagnosticsLogUnitTests();
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-diagnostics-"+juce::Uuid().toString());
    auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    p->setPlayConfigDetails(2,2,8000,block);
    p->prepareToPlay(8000,block);
    juce::AudioBuffer<float> audio(2,block);
    juce::MidiBuffer midi;
    auto pump=[&](){audio.clear();p->processBlock(audio,midi);midi.clear();};
    auto request=[&](juce::var value){return p->request({value});};
    auto command=[&](std::initializer_list<std::pair<const char*,juce::var>> fields){
        return request(object(fields));
    };
    auto diagnostics=[&](const char* action){
        return request(object({{"operation","diagnostics"},{"action",action}}));
    };
    auto snapshot=[&](){return request(object({{"operation","snapshot"}}));};
    auto timed=[&](juce::var value){
        const auto s=snapshot();
        if(auto* o=value.getDynamicObject()){
            o->setProperty("generation",static_cast<int>(s["generation"]));
            o->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        }
        return request(value);
    };
    pump();
    auto initial=diagnostics("get");
    check(bool(initial["ok"])&&initial["diagnostics"].isObject(),"diagnostics get available");
    check(!bool(initial["diagnostics"]["enabled"])&&int(initial["diagnostics"]["count"])==0
        &&int(initial["diagnostics"]["dropped"])==0&&initial["diagnostics"]["entries"].size()==0,
        "diagnostics disabled default");
    check(int(initial["diagnostics"]["capacity"])==static_cast<int>(aion::DiagnosticLog::capacity)
        &&int(initial["diagnostics"]["maxMessageLength"])==static_cast<int>(aion::DiagnosticLog::maxMessageLength)
        &&bool(initial["diagnostics"]["redacted"])&&!bool(initial["diagnostics"]["telemetry"]),
        "diagnostics bounded metadata exposes no telemetry");
    check(!bool(command({{"operation","unknownDisabledProbe"}})["ok"]),
        "unknown command rejected while diagnostics disabled");
    check(int(diagnostics("status")["diagnostics"]["count"])==0,
        "disabled diagnostics do not record requests");
    juce::MemoryBlock beforeState;
    p->getStateInformation(beforeState);
    check(bool(diagnostics("enable")["ok"]),"diagnostics enable accepted");
    check(bool(diagnostics("enable")["ok"]),"diagnostics enable idempotent");
    check(bool(diagnostics("get")["ok"]),"diagnostics get after enable");
    check(bool(diagnostics("disable")["ok"]),"diagnostics disable accepted");
    juce::MemoryBlock afterState;
    p->getStateInformation(afterState);
    check(beforeState.getSize()==afterState.getSize()
        &&std::memcmp(beforeState.getData(),afterState.getData(),beforeState.getSize())==0,
        "diagnostics lifecycle leaves saved state byte-identical");
    auto restored=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    restored->setStateInformation(beforeState.getData(),static_cast<int>(beforeState.getSize()));
    const auto restoredDiag=restored->request({object({{"operation","diagnostics"},{"action","get"}})});
    check(bool(restoredDiag["ok"])&&!bool(restoredDiag["diagnostics"]["enabled"])
        &&int(restoredDiag["diagnostics"]["count"])==0,
        "restored processor diagnostics disabled default");
    restored.reset();
    pump();
    auto enabled=diagnostics("enable");
    check(bool(enabled["ok"])&&bool(enabled["diagnostics"]["enabled"]),"diagnostics enabled for capture");
    const auto session=static_cast<juce::int64>(enabled["diagnostics"]["session"]);
    check(session>=2,"diagnostics enable starts fresh session");
    auto capturedInitial=diagnostics("get");
    check(static_cast<juce::int64>(capturedInitial["diagnostics"]["session"])==session,
        "diagnostics session stable");
    check(int(capturedInitial["diagnostics"]["count"])==1,"enable records system event");
    check(bool(command({{"operation","setParameter"},{"id","inputMonitor"},{"value",0}})["ok"]),
        "routing fixture accepted");
    check(bool(command({{"operation","setParameter"},{"id","autoPlayAfterRecord"},{"value",0}})["ok"]),
        "recording fixture accepted");
    check(bool(timed(object({{"operation","dusk"},{"track",0},{"action","enable"},{"enabled",true}}))["ok"]),
        "fx fixture accepted");
    check(bool(timed(object({{"operation","signalChain"},{"track",0},{"action","preset"},{"preset","Vocal Air"}}))["ok"]),
        "preset fixture accepted");
    check(!bool(command({{"operation","setParameter"},{"id","noSuchParameter"},{"value",1}})["ok"]),
        "error fixture rejected");
    check(!bool(command({{"operation","diagnosticsRedactionProbe"},
        {"action","C:\\Users\\jorge\\private\\voice.wav"}})["ok"]),
        "redaction request rejected");
    auto captured=diagnostics("get");
    check(bool(captured["ok"])&&bool(captured["diagnostics"]["enabled"]),"diagnostics captured");
    const auto entries=captured["diagnostics"]["entries"];
    check(entries.isArray()&&entries.size()>0,"diagnostics entries returned");
    bool sawRecording=false,sawRouting=false,sawFx=false,sawPreset=false,sawError=false,sawTiming=false;
    bool sawRedactedPath=false;
    const auto fullText=captured["diagnostics"]["text"].toString();
    check(fullText.startsWith("AION DIAGNOSTICS "),"diagnostics copy header");
    check(fullText.contains("entries="),"diagnostics copy summary");
    for(int i=0;i<entries.size();++i){
        const auto& entry=entries[i];
        const auto category=entry["category"].toString();
        const auto text=entry["text"].toString();
        check(static_cast<juce::int64>(entry["sequence"])>0&&entry["timestampMs"].isInt64(),
            "diagnostics entry identity retained");
        check(text.length()>0&&text.length()<=aion::DiagnosticLog::maxMessageLength,
            "diagnostics message bounded");
        if(category=="recording")sawRecording=true;
        if(category=="routing")sawRouting=true;
        if(category=="fx")sawFx=true;
        if(category=="preset")sawPreset=true;
        if(category=="error")sawError=true;
        if(category=="timing")sawTiming=true;
        if(text.contains("<path>"))sawRedactedPath=true;
        check(!text.containsIgnoreCase("jorge")&&!text.containsIgnoreCase("Users")
            &&!text.containsIgnoreCase("voice.wav")&&!fullText.containsIgnoreCase("jorge")
            &&!fullText.containsIgnoreCase("voice.wav"),
            "diagnostics redacts private path data");
        check(!text.containsIgnoreCase("samples="),"diagnostics never includes audio data");
    }
    check(sawRecording&&sawRouting&&sawFx&&sawPreset&&sawError&&sawTiming,
        "diagnostics categories captured");
    check(sawRedactedPath,"diagnostics request path redacted");
    check(fullText.contains("[recording]")&&fullText.contains("[routing]")
        &&fullText.contains("[fx]")&&fullText.contains("[preset]")
        &&fullText.contains("[error]")&&fullText.contains("[timing]"),
        "diagnostics copy includes categories");
    const auto status=diagnostics("status");
    check(bool(status["ok"])&&bool(status["diagnostics"]["enabled"]),"diagnostics status ok");
    check(int(status["diagnostics"]["count"])==entries.size(),"status count matches entries");
    const auto cleared=diagnostics("clear");
    check(bool(cleared["ok"])&&bool(cleared["diagnostics"]["enabled"])
        &&int(cleared["diagnostics"]["count"])==0&&int(cleared["diagnostics"]["dropped"])==0,
        "diagnostics clear resets bounded entries");
    const auto seqBefore=static_cast<juce::int64>(cleared["diagnostics"]["nextSequence"]);
    constexpr int storm=400;
    for(int i=0;i<storm;++i)
        check(!bool(command({{"operation","diagnosticsStorm"},{"action","x"}})["ok"]),
            "storm unknown command rejected");
    auto stormResult=diagnostics("get");
    const auto stormEntries=stormResult["diagnostics"]["entries"];
    const auto seqAfter=static_cast<juce::int64>(stormResult["diagnostics"]["nextSequence"]);
    const auto added=seqAfter-seqBefore;
    check(added==static_cast<juce::int64>(storm)*2,"diagnostics storm recorded every entry");
    check(int(stormResult["diagnostics"]["count"])==static_cast<int>(aion::DiagnosticLog::capacity),
        "diagnostics ring bounded during storm");
    check(static_cast<juce::int64>(stormResult["diagnostics"]["dropped"])
        ==added-static_cast<juce::int64>(aion::DiagnosticLog::capacity),
        "diagnostics dropped count exact");
    check(stormEntries.size()==static_cast<int>(aion::DiagnosticLog::capacity)
        &&static_cast<juce::int64>(stormEntries[0]["sequence"])
            ==seqAfter-static_cast<juce::int64>(aion::DiagnosticLog::capacity)
        &&static_cast<juce::int64>(stormEntries[stormEntries.size()-1]["sequence"])==seqAfter-1,
        "diagnostics rollover order exact");
    check(stormResult["diagnostics"]["text"].toString().length()<120000,
        "diagnostics copy text bounded");
    const auto disabled=diagnostics("disable");
    check(bool(disabled["ok"])&&!bool(disabled["diagnostics"]["enabled"]),
        "diagnostics disable accepted");
    const auto retained=disabled["diagnostics"]["entries"].size();
    check(retained>0,"disable retains entries for copy");
    check(!bool(command({{"operation","diagnosticsStormDisabled"}})["ok"]),
        "disabled storm probe rejected");
    check(int(diagnostics("status")["diagnostics"]["count"])==retained,
        "disabled state stops logging");
    const auto reenabled=diagnostics("enable");
    check(bool(reenabled["ok"])&&bool(reenabled["diagnostics"]["enabled"])
        &&static_cast<juce::int64>(reenabled["diagnostics"]["session"])>session
        &&int(reenabled["diagnostics"]["count"])==1&&int(reenabled["diagnostics"]["dropped"])==0,
        "diagnostics reenable starts fresh bounded session");
    p.reset();
    recoveryDirectory.deleteRecursively();
    std::cout<<"PASS diagnostics bounded redacted opt-in lifecycle at "<<block<<'\n';
    return 0;
}
int main(int argc, char **argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc >= 2 && juce::String(argv[1]) == "--load")
        return loadProcessorTests(argc >= 3 ? juce::String(argv[2]).getIntValue() : 64);
    if (argc >= 2 && juce::String(argv[1]) == "--drone")
        return droneProcessorTests(argc >= 3 ? juce::String(argv[2]).getIntValue() : 64);
    if (argc >= 2 && juce::String(argv[1]) == "--sampler") {
        const auto block=argc >= 3 ? juce::String(argv[2]).getIntValue() : 64;
        if(const auto diagnosticsResult=diagnosticsProcessorTests(block))return diagnosticsResult;
        return samplerProcessorTests(block);
    }
    if (argc >= 2 && juce::String(argv[1]) == "--wav-export")
        return loopWavExportProcessorTests(argc >= 3 ? juce::String(argv[2]).getIntValue() : 64);
    if (argc >= 2 && juce::String(argv[1]) == "--project-save") {
        const auto block=argc >= 3 ? juce::String(argv[2]).getIntValue() : 64;
        // The coordinator's project-persistence profile reuses this existing
        // production-processor target; run the focused master-recording checks
        // after the unchanged save suite so the new native slice is mapped.
        const auto result=projectSaveProcessorTests(block);
        if(result)return result;
        if(const auto diagnosticsResult=diagnosticsProcessorTests(block))return diagnosticsResult;
        if(const auto wavResult=loopWavExportProcessorTests(block))return wavResult;
        const auto droneResult=droneProcessorTests(block);
        if(droneResult)return droneResult;
        const auto masterResult=masterRecordProcessorTests(block);
        if(masterResult)return masterResult;
        if(const auto panicResult=panicProcessorTests(block))return panicResult;
        if(const auto liveBatchResult=liveWorkflowBatchTests(block))return liveBatchResult;
        if(const auto savedStateResult=savedStateCompatibilityTests(block))return savedStateResult;
        if(const auto hostedCore=hostedInstrumentCoreTests(block))return hostedCore;
        return hostedInstrumentProcessorTests(block);
    }
    if (argc >= 2 && juce::String(argv[1]) == "--hosted-instrument") {
        const auto block=argc >= 3 ? juce::String(argv[2]).getIntValue() : 64;
        if(const auto result=hostedInstrumentCoreTests(block))return result;
        return hostedInstrumentProcessorTests(block);
    }
    if (argc >= 2 && juce::String(argv[1]) == "--panic")
        return panicProcessorTests(argc >= 3 ? juce::String(argv[2]).getIntValue() : 64);
    if (argc >= 2 && juce::String(argv[1]) == "--live-batch") {
        const auto block=argc >= 3 ? juce::String(argv[2]).getIntValue() : 64;
        if(const auto result=liveWorkflowBatchTests(block))return result;
        return savedStateCompatibilityTests(block);
    }
    if (argc >= 2 && juce::String(argv[1]) == "--master-record") {
        const auto block=argc >= 3 ? juce::String(argv[2]).getIntValue() : 64;
        if(const auto result=hostedInstrumentCoreTests(block))return result;
        const auto result=masterRecordProcessorTests(block);
        if(result)return result;
        return hostedInstrumentProcessorTests(block);
    }
    if (argc >= 2 && juce::String(argv[1]) == "--reaper-export")
        return reaperExportProcessorTests(argc >= 3 ? juce::String(argv[2]).getIntValue() : 64);
    const int block = argc == 2 ? juce::String(argv[1]).getIntValue() : 64;
    check(block == 64 || block == 128, "block");
    if(const auto liveBatchResult=liveWorkflowBatchTests(block))return liveBatchResult;
    // The external-CLI wait can outlive the 30 s autosave debounce. Keep this
    // long-lived processor away from the owner's real app-data recovery archive.
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-dusk-recovery-"+juce::Uuid().toString());
    const auto cliExportDirectory=std::make_shared<juce::File>();
    auto p = std::make_unique<AionProcessor>([cliExportDirectory](const juce::String& filename,
            std::function<void(juce::File)> complete){
        if(cliExportDirectory->isDirectory())complete(cliExportDirectory->getChildFile(filename));
        else complete(juce::File{});
    },AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    p->setPlayConfigDetails(2, 2, 8000, block);
    p->prepareToPlay(8000, block);
    juce::AudioBuffer<float> audio(2, block);
    juce::MidiBuffer midi;
    auto pump = [&] {
        audio.clear();
        p->processBlock(audio, midi);
        midi.clear();
    };
    auto snap = [&] { return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")}); };
    pump();
    auto s = snap();
    auto req = [&](juce::var r) {
        r.getDynamicObject()->setProperty("generation", s["generation"]);
        r.getDynamicObject()->setProperty("expiresAt",
                                          static_cast<double>(juce::Time::currentTimeMillis() + 4000));
        return p->request({r});
    };
    auto command = [&](const char *json) { return req(juce::JSON::parse(json)); };
    auto settle = [&] {
        for (unsigned n = 0; n < 4000; ++n) {
            pump();
            s = snap();
            if (!static_cast<bool>(s["tracks"][0]["duskPending"])) {
                check(s["tracks"][0]["duskReady"], "Dusk ready receipt");
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(false, "Dusk restore deadline");
    };
    unsigned queued=0;
    for(;queued<300;++queued)if(!static_cast<bool>(command(R"({"operation":"loop","track":0,"action":"volume","value":1})")["ok"]))break;
    check(queued>0&&queued<300,"bounded ordinary queue saturated while processing paused");
    check(!static_cast<bool>(command(R"({"operation":"dusk","track":0,"action":"toggle"})")["ok"]),"full queue rejects K before intent mutation");
    check(!static_cast<bool>(snap()["tracks"][0]["dusk"]["enabled"]),"failed admission preserves message intent");
    for(unsigned n=0;n<32;++n)pump();s=snap();
    check(command(R"({"operation":"dusk","track":0,"action":"enable","enabled":true})")["queued"], "enable");
    settle();
    for (unsigned i = 0; i < 8; ++i) {
        auto r = juce::JSON::parse(R"({"operation":"dusk","track":0,"action":"preset"})");
        r.getDynamicObject()->setProperty("preset", juce::String(aion::duskPresetNames[i].data()));
        check(req(r)["queued"], "preset accepted");
        settle();
        check(p->inspectAudioThread(0).track.dusk.values == aion::duskPresetValues[i],
              "exact preset values, including fractional controls");
    }
    check(
        command(
            R"({"operation":"dusk","track":0,"action":"set","parameter":"grainMix","value":0.12345678901234566})")
            ["queued"],
        "precision command");
    settle();
    check(p->inspectAudioThread(0).track.dusk.values[1] == .12345678901234566, "exact double");
    const auto before = p->inspectAudioThread(0).track.dusk;
    check(!static_cast<bool>(command(
              R"({"operation":"dusk","track":0,"action":"set","parameter":"haunt","value":881})")["ok"]),
          "reject range");
    pump();
    check(p->inspectAudioThread(0).track.dusk == before, "rejection atomicity");
    juce::MemoryBlock saved;
    p->getStateInformation(saved);
    auto xml = p->getXmlFromBinary(saved.getData(), static_cast<int>(saved.getSize()));
    check(xml && xml->getChildByName("LoopDusks") &&
              xml->getChildByName("LoopDusks")->getIntAttribute("version") == 1,
          "LoopDusks v1");
    check(xml->getChildByName("MidiSettings")->getIntAttribute("version") == 14, "MIDI v14");
    check(command(R"({"operation":"dusk","track":0,"action":"reset"})")["queued"], "reset");
    settle();
    check(p->inspectAudioThread(0).track.dusk.values == aion::duskDefaults() &&
              p->inspectAudioThread(0).track.dusk.enabled,
          "reset preserves enabled");
    p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    settle();
    check(p->inspectAudioThread(0).track.dusk == before, "joint state restore");
    // Malformed K must reject the entire state before APVTS/MIDI changes.
    auto bad = std::make_unique<juce::XmlElement>(*xml);
    bad->getChildByName("LoopDusks")->getChildElement(0)->setAttribute("time", "nan");
    juce::MemoryBlock corrupt;
    AionProcessor::copyXmlToBinary(*bad, corrupt);
    p->setStateInformation(corrupt.getData(), static_cast<int>(corrupt.getSize()));
    pump();
    s = snap();
    check(p->inspectAudioThread(0).track.dusk == before && !static_cast<bool>(s["tracks"][0]["duskPending"]),
          "malformed restore unchanged");
    // Complete historical v10 schema has 159 bindings, without inventing K values.
    auto legacy = std::make_unique<juce::XmlElement>(*xml);
    legacy->removeChildElement(legacy->getChildByName("LoopDusks"), true);
    auto *mappings = legacy->getChildByName("MidiSettings");
    mappings->setAttribute("version", 10);
    for (unsigned i = aion::MidiSettings::duskBase; i < aion::MidiSettings::bindingCount; ++i)
        mappings->removeAttribute("binding" + juce::String(i));
    juce::MemoryBlock old;
    AionProcessor::copyXmlToBinary(*legacy, old);
    p->setStateInformation(old.getData(), static_cast<int>(old.getSize()));
    settle();
    check(p->inspectAudioThread(0).track.dusk == aion::DuskSettings{}, "old sessions default disabled K");
    check(command(R"({"operation":"midiConfig","action":"enable","enabled":true})")["ok"], "MIDI enable");
    for (unsigned i = 0; i < 8; ++i) {
        auto learn = juce::JSON::parse(R"({"operation":"midiConfig","action":"learn"})");
        learn.getDynamicObject()->setProperty("target", static_cast<int>(159 + i));
        check(req(learn)["ok"], "K learn");
        midi.addEvent(juce::MidiMessage::controllerEvent(2, 40 + static_cast<int>(i), 0), 0);
        midi.addEvent(juce::MidiMessage::controllerEvent(2, 40 + static_cast<int>(i), 100), 17);
        pump();
        s = snap();
        check(p->inspectAudioThread(0).track.dusk.values[i] == aion::duskMidiValue(i, 100),
              "learn consumes first event then applies same-block value");
    }
    p->getStateInformation(saved);
    xml = p->getXmlFromBinary(saved.getData(), static_cast<int>(saved.getSize()));
    for (unsigned i = 0; i < 8; ++i)
        check(xml->getChildByName("MidiSettings")->getIntAttribute("binding" + juce::String(159 + i)) != 0,
              "K Learn persisted");
    check(command(R"({"operation":"loop","track":0,"action":"clear"})")["queued"], "clear");
    settle();
    check(p->inspectAudioThread(0).track.dusk == aion::DuskSettings{},
          "DEL clears audio and native settings");
    if (const auto samplerResult = samplerProcessorTests(block)) return samplerResult;
    const auto root = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                          .getParentDirectory()
                          .getChildFile("dusk-cli-" + juce::Uuid().toString());
    const auto exportRoot=root.getParentDirectory().getChildFile(root.getFileName()+"-export");
    check(exportRoot.createDirectory().wasOk(),"Dusk CLI export directory");
    *cliExportDirectory=exportRoot;
    {
        aion::LocalCommandServer server([&](const juce::var &v) { return p->request({v}); }, root);
        check(server.ready(), "Dusk CLI server");
        juce::ChildProcess child;
        check(child.start(juce::StringArray{AION_CLI_PYTHON, AION_DUSK_CLI_TEST, root.getFullPathName(),
                                            server.id(), exportRoot.getFullPathName()}),
              "external CLI start");
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 40000;
        while (child.isRunning() && juce::Time::getMillisecondCounterHiRes() < deadline) {
            server.serviceOnceForTest();
            pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const bool timedOut = child.isRunning();
        if (timedOut)
            child.kill();
        std::cout << child.readAllProcessOutput();
        check(!timedOut && child.getExitCode() == 0, "external CLI acceptance");
    }
    check(root.deleteRecursively(), "remove only owned CLI fixture");
    check(exportRoot.deleteRecursively(), "remove only owned CLI export fixture");
    recoveryDirectory.deleteRecursively();
    std::cout << "PASS Dusk production commands/presets/state/legacy/MidiBuffer learn at " << block << '\n';
}
