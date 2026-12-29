// SPDX-License-Identifier: AGPL-3.0-only
// Focused native sampler command/state/playback coverage through the same
// AionProcessor request path the GUI and CLI use. Embedded into the existing
// production-processor test target so the protected CMake list is unchanged.
#include "ProcessorTestSupport.h"
#ifdef AION_SAMPLER_PROCESSOR_TESTS_EMBEDDED
#include "core/Wav.h"
#include "plugin/LocalCommandServer.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#ifndef AION_CLI_PYTHON
#define AION_CLI_PYTHON "python"
#endif

// Native test access only: observe the production sampler bank after the
// AionProcessor restore/prepare message path without adding RPC or DSP.
struct AionSamplerProcessorTestAccess {
    static aion::SamplerBank& samplerBank(AionProcessor& processor) {
        return processor.engine.samplerBank();
    }
    static aion::SamplerFxSettings samplerFx(AionProcessor& processor, unsigned id = 0) {
        return processor.samplerSession.samplers[id].fx;
    }
};

int samplerProcessorTests(int block) {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-sampler-tests-" + juce::Uuid().toString());
    check(root.createDirectory().wasOk(), "Sampler fixture directory");
    const auto recoveryDirectory = root.getChildFile("recovery");
    const auto metadataFile = root.getChildFile("recent.json");
    auto p = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{}, nullptr, nullptr, metadataFile, recoveryDirectory);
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
    auto req = [&](juce::var request) {
        const auto current = snap();
        request.getDynamicObject()->setProperty("generation", current["generation"]);
        request.getDynamicObject()->setProperty("expiresAt",
            static_cast<double>(juce::Time::currentTimeMillis() + 4000));
        return p->request({request});
    };
    auto command = [&](const char* json) { return req(juce::JSON::parse(json)); };
    auto samplerState = [&](int id) { return snap()["samplers"][id]; };
    auto energy = [&](unsigned blocks) {
        double total = 0;
        for (unsigned n = 0; n < blocks; ++n) {
            pump();
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < block; ++i) total += std::abs(audio.getSample(c, i));
        }
        return total;
    };
    auto channelEnergy = [&](int channel, unsigned blocks) {
        double total = 0;
        for (unsigned n = 0; n < blocks; ++n) {
            pump();
            for (int i = 0; i < block; ++i) total += std::abs(audio.getSample(channel, i));
        }
        return total;
    };
    auto waitFor = [&](auto predicate, const char* why) {
        for (unsigned n = 0; n < 12000; ++n) {
            auto value = snap();
            if (predicate(value)) return value;
            pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::cerr << "timeout: " << why << " state=" << juce::JSON::toString(snap()) << '\n';
        check(false, why);
        return snap();
    };
    // Stable inventory and defaults.
    auto reply = command(R"({"operation":"sampler","action":"get","id":0})");
    check(static_cast<bool>(reply["ok"]), "Sampler get accepted");
    check(static_cast<int>(reply["samplerCount"]) == 10, "Existing ten-sampler inventory");
    check(reply["samplers"].size() == 10, "Every sampler is reported");
    const auto st0 = samplerState(0);
    check(!static_cast<bool>(st0["hasClip"]) && st0["state"].toString() == "empty",
          "Default sampler is empty");
    check(std::abs(double(st0["volume"]) - 0.8) < 1e-6
              && static_cast<int>(st0["pan"]) == 5 && static_cast<bool>(st0["looping"]),
          "Reference sampler defaults");
    // Synthetic stereo WAV fixture at the prepared rate.
    std::vector<float> left(400), right(400);
    for (unsigned i = 0; i < 400; ++i) {
        left[i] = 0.5f * std::sin(0.05f * static_cast<float>(i));
        right[i] = 0.4f * std::cos(0.07f * static_cast<float>(i));
    }
    const auto wav = aion::encodeWav(left, right, 8000.0, 2, aion::WavEncoding::float32);
    const auto tone = root.getChildFile("tone.wav");
    check(tone.replaceWithData(wav.data(), wav.size()), "Sampler WAV fixture written");
    const auto bad = root.getChildFile("bad.wav");
    const char notWav[] = "RIFFxxxxWAVEjunk";
    check(bad.replaceWithData(notWav, sizeof(notWav) - 1), "Malformed sampler fixture written");
    const auto oversized = root.getChildFile("oversized.wav");
    {
        juce::FileOutputStream stream(oversized);
        check(stream.openedOk(), "Oversized sampler fixture created");
        stream.writeRepeatedByte(0, 64u * 1024u * 1024u + 1u);
    }
    auto loadRequest = [&](int id, const juce::File& file) {
        auto* object = new juce::DynamicObject();
        object->setProperty("operation", "sampler");
        object->setProperty("action", "load");
        object->setProperty("id", id);
        object->setProperty("path", file.getFullPathName());
        return req(juce::var(object));
    };
    reply = loadRequest(0, tone);
    check(static_cast<bool>(reply["ok"]), "Stereo WAV loads into sampler 0");
    check(samplerState(0)["name"].toString() == "tone.wav", "Preserved ten-character file-name semantics");
    check(static_cast<bool>(samplerState(0)["hasClip"]), "Loaded clip is reported");
    check(static_cast<int>(samplerState(0)["clipFrames"]) == 400, "Loaded clip length");
    reply = loadRequest(0, bad);
    check(!static_cast<bool>(reply["ok"]), "Malformed WAV is rejected");
    check(static_cast<bool>(samplerState(0)["hasClip"]) && static_cast<int>(samplerState(0)["clipFrames"]) == 400,
          "Failed load preserves the existing take");
    reply = loadRequest(0, oversized);
    check(!static_cast<bool>(reply["ok"]), "Oversized WAV is rejected");
    reply = loadRequest(0, root.getChildFile("missing.wav"));
    check(!static_cast<bool>(reply["ok"]), "Missing sample file is rejected");
    check(static_cast<bool>(samplerState(0)["hasClip"]) && static_cast<int>(samplerState(0)["clipFrames"]) == 400,
          "Missing/oversized loads preserve the existing take");
    reply = command(R"({"operation":"sampler","action":"play","id":99})");
    check(!static_cast<bool>(reply["ok"]), "Out-of-inventory sampler ID rejected");
    // Audible native playback through the production Engine.
    command(R"({"operation":"setParameter","id":"masterGain","value":1})");
    reply = command(R"({"operation":"sampler","action":"play","id":0})");
    check(static_cast<bool>(reply["ok"]), "Sampler play accepted");
    check(energy(8) > 1e-6, "Sampler produces nonzero stereo audio");
    // A same-rate device/buffer reconfigure keeps the loaded PCM and its
    // adopted identity; playback resumes instead of silently losing the take.
    p->prepareToPlay(8000, block);
    pump();
    check(static_cast<bool>(samplerState(0)["hasClip"]), "Same-rate prepare retains sampler PCM");
    check(static_cast<int>(samplerState(0)["clipFrames"]) == 400, "Same-rate prepare retains sampler length");
    command(R"({"operation":"setParameter","id":"masterGain","value":1})");
    reply = command(R"({"operation":"sampler","action":"play","id":0})");
    check(static_cast<bool>(reply["ok"]) && energy(8) > 1e-6, "Sampler audio resumes after prepare");
    // A real device-rate change re-prepares the Engine and sampler bank. The
    // adopted take must survive, its source increment is recomputed from the
    // new rate, and playback stays audible instead of silently losing PCM.
    p->prepareToPlay(16000, block);
    pump();
    check(static_cast<bool>(samplerState(0)["hasClip"]), "Rate change retains sampler PCM");
    check(static_cast<int>(samplerState(0)["clipFrames"]) == 400, "Rate change retains sampler length");
    command(R"({"operation":"setParameter","id":"masterGain","value":1})");
    reply = command(R"({"operation":"sampler","action":"play","id":0})");
    check(static_cast<bool>(reply["ok"]) && energy(8) > 1e-6, "Sampler audio resumes after a real rate change");
    p->prepareToPlay(8000, block);
    pump();
    // One-shot completion: a short non-looping clip stops on its own.
    command(R"({"operation":"sampler","action":"loop","id":0,"value":false})");
    command(R"({"operation":"sampler","action":"play","id":0})");
    energy(8); // 512 samples cover the 400-frame clip.
    check(!static_cast<bool>(samplerState(0)["playing"]), "One-shot completion clears playing");
    command(R"({"operation":"sampler","action":"loop","id":0,"value":true})");
    command(R"({"operation":"sampler","action":"play","id":0})");
    energy(8);
    check(static_cast<bool>(samplerState(0)["playing"]), "Looping sampler keeps playing");
    // Mute, solo isolation and pan through the real output.
    command(R"({"operation":"sampler","action":"mute","id":0,"value":true})");
    energy(4); // consume the 20 ms gain ramp
    check(energy(2) < 1e-6, "Muted sampler is silent");
    command(R"({"operation":"sampler","action":"mute","id":0,"value":false})");
    command(R"({"operation":"sampler","action":"pan","id":0,"value":0})");
    reply = command(R"({"operation":"sampler","action":"pan","id":0,"value":11})");
    check(!static_cast<bool>(reply["ok"]) && static_cast<int>(samplerState(0)["pan"]) == 0,
          "Out-of-range pan rejected without mutation");
    reply = command(R"({"operation":"sampler","action":"speed","id":0,"value":9})");
    check(!static_cast<bool>(reply["ok"]), "Out-of-range speed rejected");
    check(static_cast<bool>(loadRequest(1, tone)["ok"]), "Second sampler clip loads");
    command(R"({"operation":"sampler","action":"pan","id":1,"value":10})");
    command(R"({"operation":"sampler","action":"play","id":0})");
    command(R"({"operation":"sampler","action":"play","id":1})");
    energy(2);
    const auto bothRight = channelEnergy(1, 4);
    check(bothRight > 1e-6, "Right-panned sampler reaches the right channel");
    command(R"({"operation":"sampler","action":"solo","id":0})");
    energy(4); // consume the 20 ms gain ramp on the non-soloed sampler
    const auto soloRight = channelEnergy(1, 4);
    check(soloRight < 1e-6, "Solo mutes the other sampler");
    const auto soloLeft = channelEnergy(0, 4);
    check(soloLeft > 1e-6, "Soloed left-panned sampler remains audible");
    command(R"({"operation":"sampler","action":"solo","id":0})");
    command(R"({"operation":"sampler","action":"stopAll","id":0})");
    check(energy(2) < 1e-6, "Stop all releases every sampler");
    // Clear retires the take but keeps the reference track settings; a reload
    // therefore sounds with the same pan instead of the bank defaults.
    command(R"({"operation":"sampler","action":"pan","id":0,"value":0})");
    command(R"({"operation":"sampler","action":"clear","id":0})");
    energy(2);
    check(!static_cast<bool>(samplerState(0)["hasClip"]), "Clear retires the sampler clip");
    check(static_cast<bool>(loadRequest(0, tone)["ok"]), "Reload after clear");
    command(R"({"operation":"sampler","action":"play","id":0})");
    energy(2);
    check(channelEnergy(0, 2) > channelEnergy(1, 2), "Clear keeps the track pan setting");
    command(R"({"operation":"sampler","action":"stopAll","id":0})");
    // Exact project archive roundtrip: save, reopen, save again, and compare
    // the sampler WAV entry bytes (float32 project audio preserves every bit).
    const auto projectPath = root.getChildFile("sampler-roundtrip.aionp");
    const auto projectPath2 = root.getChildFile("sampler-roundtrip-2.aionp");
    auto saveProject = [&](const juce::File& target) {
        auto* object = new juce::DynamicObject();
        object->setProperty("operation", "project");
        object->setProperty("action", "save");
        object->setProperty("path", target.getFullPathName());
        object->setProperty("overwrite", true);
        object->setProperty("projectName", "Sampler Roundtrip");
        auto save = req(juce::var(object));
        check(static_cast<bool>(save["ok"]) && static_cast<bool>(save["queued"]), "Sampler project save admitted");
        waitFor([](const juce::var& value) {
            return value["projectSaveState"].toString() == "saved";
        }, "Sampler project save completes");
    };
    auto archiveEntry = [&](const juce::File& file, const juce::String& path) {
        juce::ZipFile archive(file);
        const auto* entry = archive.getEntry(path);
        check(entry != nullptr, "Sampler project audio entry present");
        std::unique_ptr<juce::InputStream> stream(archive.createStreamForEntry(*entry));
        check(stream != nullptr, "Sampler project audio entry stream");
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(entry->uncompressedSize));
        check(stream->read(bytes.data(), static_cast<int>(bytes.size())) == static_cast<int>(bytes.size()),
              "Sampler project audio entry read");
        return bytes;
    };
    auto openProject = [&](const juce::File& file, const char* why) {
        auto* object = new juce::DynamicObject();
        object->setProperty("operation", "project");
        object->setProperty("action", "open");
        object->setProperty("path", file.getFullPathName());
        object->setProperty("replace", true);
        auto reply = req(juce::var(object));
        check(static_cast<bool>(reply["ok"]) && static_cast<bool>(reply["queued"]), why);
        waitFor([](const juce::var& value) {
            return value["projectOpenState"].toString() == "opened"
                && !static_cast<bool>(value["projectOpenBusy"]);
        }, why);
    };
    saveProject(projectPath);
    const auto firstWav = archiveEntry(projectPath, "audio/sampler-00.wav");
    check(firstWav.size() > 56, "Sampler project audio is nonempty");
    // Project open restores the saved metadata and republishes the archived PCM:
    // a different live take must stop sounding instead of outliving the restored
    // session under the old clip identity.
    command(R"({"operation":"sampler","action":"name","id":0,"value":"Live Take"})");
    command(R"({"operation":"sampler","action":"volume","id":0,"value":0.35})");
    command(R"({"operation":"sampler","action":"pan","id":0,"value":9})");
    command(R"({"operation":"sampler","action":"loop","id":0,"value":true})");
    command(R"({"operation":"sampler","action":"play","id":0})");
    check(energy(4) > 1e-6, "Sampler audible before project open");
    const auto beforeOpenClip = samplerState(0);
    auto* openObject = new juce::DynamicObject();
    openObject->setProperty("operation", "project");
    openObject->setProperty("action", "open");
    openObject->setProperty("path", projectPath.getFullPathName());
    openObject->setProperty("replace", true);
    auto open = req(juce::var(openObject));
    check(static_cast<bool>(open["ok"]) && static_cast<bool>(open["queued"]), "Sampler project open admitted");
    waitFor([](const juce::var& value) {
        return value["projectOpenState"].toString() == "opened"
            && !static_cast<bool>(value["projectOpenBusy"]);
    }, "Sampler project opens");
    const auto reopened = samplerState(0);
    check(static_cast<bool>(reopened["hasClip"]), "Project open restores sampler audio");
    check(static_cast<int>(reopened["clipFrames"]) == 400, "Project open restores sampler length");
    check(std::abs(double(reopened["clipSampleRate"]) - 8000.0) < 1e-9, "Project open restores sampler rate");
    check(reopened["name"].toString() == "tone.wav"
              && std::abs(double(reopened["volume"]) - 0.8) < 1e-6
              && static_cast<int>(reopened["pan"]) == 0
              && !static_cast<bool>(reopened["muted"])
              && static_cast<bool>(reopened["looping"])
              && !static_cast<bool>(reopened["playing"]),
          "Project open restores sampler metadata and stops playback");
    check(reopened["clipId"].toString() != beforeOpenClip["clipId"].toString(),
          "Project open republishes archived PCM under a fresh identity");
    check(energy(2) < 1e-6, "Project open retires the old audible sampler PCM");
    saveProject(projectPath2);
    check(archiveEntry(projectPath2, "audio/sampler-00.wav") == firstWav,
          "Sampler project PCM roundtrips exactly");
    // Native sampler REVERSE/NORMALIZE through the shared request path. The
    // fixture clip is exact float32 PCM so the saved archive compares bit-exact
    // against the focused transform oracles. A fresh unused sampler ID keeps
    // the surrounding shared-session fixture intact.
    {
        const std::vector<float> transformLeft = {
            0.125f, -0.375f, 0.75f, 0.0625f, -0.5f, 0.25f, -0.125f, 0.375f};
        const std::vector<float> transformRight = {
            -0.25f, 0.5f, -0.0625f, 0.375f, 0.125f, -0.75f, 0.0625f, -0.25f};
        const std::vector<float> monoClip = {
            0.2f, -0.4f, 0.1f, 0.3f, -0.05f, 0.25f};
        const auto stereoWav = aion::encodeWav(transformLeft, transformRight, 8000.0, 2,
                                               aion::WavEncoding::float32);
        const auto stereoFile = root.getChildFile("transform-stereo.wav");
        check(stereoFile.replaceWithData(stereoWav.data(), stereoWav.size()),
              "Stereo transform fixture written");
        const auto monoWav = aion::encodeWav(monoClip, {}, 8000.0, 1,
                                             aion::WavEncoding::float32);
        const auto monoFile = root.getChildFile("transform-mono.wav");
        check(monoFile.replaceWithData(monoWav.data(), monoWav.size()),
              "Mono transform fixture written");
        auto expectSamples = [](const std::vector<float>& actual,
                                const std::vector<float>& expected, const char* why) {
            bool equal = actual.size() == expected.size();
            for (std::size_t i = 0; equal && i < actual.size(); ++i)
                if (actual[i] != expected[i]) equal = false;
            if (!equal)
                std::cerr << why << " actual=" << actual.size()
                          << " expected=" << expected.size() << '\n';
            check(equal, why);
        };
        auto decodeArchive = [&](const juce::File& file, const char* path, aion::WavData& decoded) {
            const auto bytes = archiveEntry(file, path);
            return aion::decodeWavProjectFloat32(
                       std::span<const std::uint8_t>(bytes.data(), bytes.size()), 8000.0,
                       aion::samplerMaxFrames, decoded) == aion::WavDecodeStatus::ok;
        };
        // Focused peak-normalize oracle matching the preserved reference guard.
        auto normalizeExpected = [](const std::vector<float>& left,
                                    const std::vector<float>& right, bool mono) {
            double peak = 0;
            for (float value : left) peak = std::max(peak, std::abs(static_cast<double>(value)));
            if (!mono)
                for (float value : right) peak = std::max(peak, std::abs(static_cast<double>(value)));
            const double ratio = 1.0 / peak;
            std::pair<std::vector<float>, std::vector<float>> result;
            for (float value : left)
                result.first.push_back(static_cast<float>(static_cast<double>(value) * ratio));
            if (!mono)
                for (float value : right)
                    result.second.push_back(static_cast<float>(static_cast<double>(value) * ratio));
            return result;
        };
        const auto normalizedStereo = normalizeExpected(transformLeft, transformRight, false);
        std::vector<float> reversedLeft = normalizedStereo.first;
        std::vector<float> reversedRight = normalizedStereo.second;
        std::reverse(reversedLeft.begin(), reversedLeft.end());
        std::reverse(reversedRight.begin(), reversedRight.end());
        const auto normalizedMono = normalizeExpected(monoClip, {}, true);
        std::vector<float> reversedMono = monoClip;
        std::reverse(reversedMono.begin(), reversedMono.end());
        std::vector<float> reversedNormalizedMono = normalizedMono.first;
        std::reverse(reversedNormalizedMono.begin(), reversedNormalizedMono.end());

        check(static_cast<bool>(loadRequest(6, stereoFile)["ok"]), "Transform stereo clip loads");
        const auto initial6 = waitFor([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][6]["hasClip"])
                && static_cast<int>(value["samplers"][6]["clipFrames"]) == 8;
        }, "Transform stereo clip is adopted");
        const auto loadedName = initial6["samplers"][6]["name"].toString();
        const auto initialClip = initial6["samplers"][6]["clipId"].toString();
        // Normalize a stopped clip: fresh identity, same metadata, exact PCM.
        reply = command(R"({"operation":"sampler","action":"normalize","id":6})");
        check(static_cast<bool>(reply["ok"]) && static_cast<bool>(reply["changed"])
                  && reply["clipId"].toString() != initialClip,
              "Normalize stages a fresh immutable clip identity");
        const auto normalized6 = waitFor([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][6]["hasClip"])
                && static_cast<int>(value["samplers"][6]["clipFrames"]) == 8;
        }, "Normalized clip remains published");
        check(normalized6["samplers"][6]["name"].toString() == loadedName
                  && normalized6["samplers"][6]["state"].toString() == "stopped"
                  && !static_cast<bool>(normalized6["samplers"][6]["playing"]),
              "Normalize keeps name and stopped state");
        const auto transformProjectA = root.getChildFile("sampler-transform-a.aionp");
        saveProject(transformProjectA);
        {
            aion::WavData decoded;
            check(decodeArchive(transformProjectA, "audio/sampler-06.wav", decoded)
                      && decoded.channels == 2 && decoded.left.size() == 8,
                  "Normalized stereo project archive decodes");
            expectSamples(decoded.left, normalizedStereo.first,
                          "Normalize stereo left matches exact peak-scaled PCM");
            expectSamples(decoded.right, normalizedStereo.second,
                          "Normalize stereo right matches exact peak-scaled PCM");
        }
        const auto normalizedClip = normalized6["samplers"][6]["clipId"].toString();
        // Normalize no-op guard: playing is stopped as in the reference, while
        // the immutable clip identity and PCM remain untouched.
        command(R"({"operation":"sampler","action":"play","id":6})");
        energy(2);
        check(static_cast<bool>(samplerState(6)["playing"]), "Normalized clip plays before no-op guard");
        reply = command(R"({"operation":"sampler","action":"normalize","id":6})");
        check(static_cast<bool>(reply["ok"]) && !static_cast<bool>(reply["changed"])
                  && reply["clipId"].toString() == normalizedClip,
              "Already-normalized clip returns unchanged without a new identity");
        check(!static_cast<bool>(samplerState(6)["playing"]),
              "Normalize no-op still stops the sampler transport");
        // Reverse while sounding: the audio owner stops the voice and adopts a
        // fresh reversed immutable take with exact PCM.
        command(R"({"operation":"sampler","action":"play","id":6})");
        check(energy(2) > 1e-6 && static_cast<bool>(samplerState(6)["playing"]),
              "Sampler remains audible before reverse");
        reply = command(R"({"operation":"sampler","action":"reverse","id":6})");
        check(static_cast<bool>(reply["ok"]) && static_cast<bool>(reply["changed"])
                  && reply["clipId"].toString() != normalizedClip,
              "Reverse while playing stages a fresh reversed clip");
        check(!static_cast<bool>(samplerState(6)["playing"]),
              "Reverse stops playback immediately");
        const auto transformProjectB = root.getChildFile("sampler-transform-b.aionp");
        saveProject(transformProjectB);
        const auto reversedArchive = archiveEntry(transformProjectB, "audio/sampler-06.wav");
        {
            aion::WavData decoded;
            check(aion::decodeWavProjectFloat32(
                      std::span<const std::uint8_t>(reversedArchive.data(), reversedArchive.size()),
                      8000.0, aion::samplerMaxFrames, decoded) == aion::WavDecodeStatus::ok
                      && decoded.channels == 2 && decoded.left.size() == 8,
                  "Reversed stereo project archive decodes");
            expectSamples(decoded.left, reversedLeft,
                          "Reverse stereo left matches exact reversed normalized PCM");
            expectSamples(decoded.right, reversedRight,
                          "Reverse stereo right matches exact reversed normalized PCM");
        }
        // A second reverse restores the normalized order and identity moves on.
        reply = command(R"({"operation":"sampler","action":"reverse","id":6})");
        check(static_cast<bool>(reply["ok"]) && static_cast<bool>(reply["changed"]),
              "Second reverse publishes another fresh identity");
        const auto transformProjectC = root.getChildFile("sampler-transform-c.aionp");
        saveProject(transformProjectC);
        {
            aion::WavData decoded;
            check(decodeArchive(transformProjectC, "audio/sampler-06.wav", decoded)
                      && decoded.channels == 2,
                  "Double-reversed stereo archive decodes");
            expectSamples(decoded.left, normalizedStereo.first,
                          "Double reverse restores exact stereo left PCM");
            expectSamples(decoded.right, normalizedStereo.second,
                          "Double reverse restores exact stereo right PCM");
        }
        // Mono clips preserve channel identity through both transforms.
        check(static_cast<bool>(loadRequest(6, monoFile)["ok"]), "Transform mono clip loads");
        waitFor([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][6]["hasClip"])
                && static_cast<int>(value["samplers"][6]["clipFrames"]) == 6;
        }, "Transform mono clip is adopted");
        reply = command(R"({"operation":"sampler","action":"reverse","id":6})");
        check(static_cast<bool>(reply["ok"]) && static_cast<bool>(reply["changed"]),
              "Mono reverse accepted");
        const auto transformProjectD = root.getChildFile("sampler-transform-d.aionp");
        saveProject(transformProjectD);
        {
            aion::WavData decoded;
            check(decodeArchive(transformProjectD, "audio/sampler-06.wav", decoded)
                      && decoded.channels == 1 && decoded.right.empty(),
                  "Mono reversed archive stays one channel");
            expectSamples(decoded.left, reversedMono,
                          "Mono reverse matches exact reversed PCM");
        }
        reply = command(R"({"operation":"sampler","action":"normalize","id":6})");
        check(static_cast<bool>(reply["ok"]) && static_cast<bool>(reply["changed"]),
              "Mono normalize accepted");
        const auto transformProjectE = root.getChildFile("sampler-transform-e.aionp");
        saveProject(transformProjectE);
        {
            aion::WavData decoded;
            check(decodeArchive(transformProjectE, "audio/sampler-06.wav", decoded)
                      && decoded.channels == 1 && decoded.right.empty(),
                  "Mono normalized archive stays one channel");
            expectSamples(decoded.left, reversedNormalizedMono,
                          "Mono normalize after reverse matches exact peak-scaled PCM");
        }
        // No-clip requests reject without creating clip state.
        command(R"({"operation":"sampler","action":"clear","id":6})");
        energy(4);
        waitFor([](const juce::var& value) {
            return !static_cast<bool>(value["samplers"][6]["hasClip"]);
        }, "Transform fixture clears");
        reply = command(R"({"operation":"sampler","action":"reverse","id":6})");
        check(!static_cast<bool>(reply["ok"])
                  && reply["error"].toString().containsIgnoreCase("no loaded clip"),
              "Reverse without a clip rejects with a truthful guard");
        reply = command(R"({"operation":"sampler","action":"normalize","id":6})");
        check(!static_cast<bool>(reply["ok"])
                  && reply["error"].toString().containsIgnoreCase("no loaded clip"),
              "Normalize without a clip rejects with a truthful guard");
        check(!static_cast<bool>(samplerState(6)["hasClip"]), "Rejected transform leaves pad empty");
        // Project open republishes the transformed archive exactly.
        openProject(transformProjectB, "Transformed sampler project opens");
        const auto restored6 = waitFor([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][6]["hasClip"])
                && static_cast<int>(value["samplers"][6]["clipFrames"]) == 8
                && !static_cast<bool>(value["samplers"][6]["playing"]);
        }, "Project open restores transformed sampler clip");
        check(restored6["samplers"][6]["clipId"].toString() != normalizedClip,
              "Project open publishes restored transformed PCM under a fresh identity");
        const auto transformProjectF = root.getChildFile("sampler-transform-f.aionp");
        saveProject(transformProjectF);
        check(archiveEntry(transformProjectF, "audio/sampler-06.wav") == reversedArchive,
              "Transformed sampler PCM roundtrips exactly through project reopen");
        command(R"({"operation":"sampler","action":"clear","id":6})");
        energy(4);
        waitFor([](const juce::var& value) {
            return !static_cast<bool>(value["samplers"][6]["hasClip"]);
        }, "Transformed fixture clears after reopen");
        // Bounded storage/queue guards reject without replacing the current take.
        {
            auto guard = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{}, nullptr, nullptr,
                root.getChildFile("sampler-guard-recent.json"),
                root.getChildFile("sampler-guard-recovery"));
            guard->setPlayConfigDetails(2, 2, 8000, block);
            guard->prepareToPlay(8000, block);
            juce::AudioBuffer<float> guardAudio(2, block);
            juce::MidiBuffer guardMidi;
            auto guardPump = [&] {
                guardAudio.clear();
                guardMidi.clear();
                guard->processBlock(guardAudio, guardMidi);
            };
            guardPump();
            auto guardSnap = [&] {
                return guard->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
            };
            auto guardReq = [&](juce::var request) {
                const auto current = guardSnap();
                request.getDynamicObject()->setProperty("generation", current["generation"]);
                request.getDynamicObject()->setProperty("expiresAt",
                    static_cast<double>(juce::Time::currentTimeMillis() + 4000));
                return guard->request({request});
            };
            auto* guardLoad = new juce::DynamicObject();
            guardLoad->setProperty("operation", "sampler");
            guardLoad->setProperty("action", "load");
            guardLoad->setProperty("id", 1);
            guardLoad->setProperty("path", stereoFile.getFullPathName());
            check(static_cast<bool>(guardReq(juce::var(guardLoad))["ok"]),
                  "Guard fixture loads into an isolated sampler");
            for (unsigned n = 0; n < 4; ++n) guardPump();
            const auto guardBefore = guardSnap();
            const auto guardClip = guardBefore["samplers"][1]["clipId"].toString();
            guard->saturateSamplerCommandsForTest();
            reply = guardReq(juce::JSON::parse(R"({"operation":"sampler","action":"reverse","id":1})"));
            check(!static_cast<bool>(reply["ok"])
                      && reply["error"].toString().containsIgnoreCase("command queue"),
                  "Queue-saturated transform rejects without mutation");
            auto guardAfter = guardSnap();
            check(static_cast<bool>(guardAfter["samplers"][1]["hasClip"])
                      && guardAfter["samplers"][1]["clipId"].toString() == guardClip,
                  "Queue-saturated transform preserves the current take");
            for (unsigned n = 0; n < 40; ++n) guardPump();
            guard->saturateSamplerSlotsForTest(aion::samplerClipSlots);
            reply = guardReq(juce::JSON::parse(R"({"operation":"sampler","action":"normalize","id":1})"));
            check(!static_cast<bool>(reply["ok"])
                      && reply["error"].toString().containsIgnoreCase("storage"),
                  "Slot-saturated transform rejects without mutation");
            guardAfter = guardSnap();
            check(static_cast<bool>(guardAfter["samplers"][1]["hasClip"])
                      && guardAfter["samplers"][1]["clipId"].toString() == guardClip,
                  "Slot-saturated transform preserves the current take");
        }
    }
    // Versioned metadata state roundtrip and older/malformed handling.
    command(R"({"operation":"sampler","action":"name","id":0,"value":"Lead Pad"})");
    command(R"({"operation":"sampler","action":"volume","id":0,"value":0.25})");
    command(R"({"operation":"sampler","action":"mute","id":0,"value":true})");
    command(R"({"operation":"sampler","action":"loop","id":0,"value":false})");
    command(R"({"operation":"sampler","action":"solo","id":2})");
    const auto beforeSave = snap();
    juce::MemoryBlock saved;
    p->getStateInformation(saved);
    // Host state carries sampler metadata only. A loaded take must not stay
    // behind the restored bank where it could sound or be captured again.
    check(static_cast<bool>(samplerState(0)["hasClip"]), "Sampler loaded before host state restore");
    p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    pump();
    check(!static_cast<bool>(samplerState(0)["hasClip"]),
          "Host state restore retires loaded sampler PCM");
    const auto afterLoad = snap();
    for (int id = 0; id < 10; ++id) {
        for (const char* key : {"name", "speed", "volume", "pan", "muted", "looping"}) {
            const auto before = beforeSave["samplers"][id][key];
            const auto after = afterLoad["samplers"][id][key];
            if (before != after)
                std::cerr << "sampler " << id << " " << key << " before=" << before.toString()
                          << " after=" << after.toString() << "\n";
            check(before == after, "Exact sampler metadata roundtrip");
        }
    }
    check(static_cast<int>(beforeSave["soloId"]) == static_cast<int>(afterLoad["soloId"]),
          "Solo owner roundtrip");
    // Audible case: the restored bank cannot identify this PCM either, so the
    // sounding take must stop, not just its metadata. Sampler 2 is the saved
    // solo owner, so its playback is not masked.
    check(static_cast<bool>(loadRequest(2, tone)["ok"]), "Reload for audible restore case");
    command(R"({"operation":"sampler","action":"loop","id":2,"value":true})");
    command(R"({"operation":"sampler","action":"play","id":2})");
    check(energy(4) > 1e-6, "Sampler audible before host state restore");
    p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    pump();
    check(!static_cast<bool>(samplerState(2)["hasClip"]),
          "Host state restore retires the audible sampler take");
    check(energy(2) < 1e-6, "Host state restore leaves no stale sampler audio");
    auto xml = p->getXmlFromBinary(saved.getData(), static_cast<int>(saved.getSize()));
    check(xml != nullptr, "Sampler state is XML");
    auto tree = juce::ValueTree::fromXml(*xml);
    check(tree.isValid() && tree.getChildWithName("SamplerState").isValid(), "Sampler state tree");
    auto older = tree.createCopy();
    older.removeChild(older.getChildWithName("SamplerState"), nullptr);
    juce::MemoryBlock olderState;
    p->copyXmlToBinary(*older.createXml(), olderState);
    // An older state has no SamplerState at all; it must still retire the
    // previous session's audio instead of leaving it playing.
    check(static_cast<bool>(loadRequest(2, tone)["ok"]), "Reload for older-state restore case");
    command(R"({"operation":"sampler","action":"loop","id":2,"value":true})");
    command(R"({"operation":"sampler","action":"play","id":2})");
    check(energy(4) > 1e-6, "Sampler audible before older-state restore");
    p->setStateInformation(olderState.getData(), static_cast<int>(olderState.getSize()));
    pump();
    check(!static_cast<bool>(samplerState(2)["hasClip"]) && energy(2) < 1e-6,
          "Older state without sampler bank retires previous sampler audio");
    check(samplerState(0)["name"].toString() == "Sampler 1"
              && std::abs(double(samplerState(0)["volume"]) - 0.8) < 1e-6
              && samplerState(0)["signalChain"].toString() == "QCTFODBKZG"
              && samplerState(0)["chain"]["order"].toString() == "QCTFODBKZG"
              && !static_cast<bool>(samplerState(0)["chain"]["equalizer"]["enabled"])
              && !static_cast<bool>(samplerState(0)["chain"]["reverse"]),
          "Older state without sampler bank loads reference defaults and neutral default chain");
    auto malformed = tree.createCopy();
    malformed.getChildWithName("SamplerState").setProperty("version", 9, nullptr);
    juce::MemoryBlock malformedState;
    p->copyXmlToBinary(*malformed.createXml(), malformedState);
    const auto beforeReject = snap();
    p->setStateInformation(malformedState.getData(), static_cast<int>(malformedState.getSize()));
    pump();
    check(juce::JSON::toString(beforeReject["samplers"], false)
              == juce::JSON::toString(snap()["samplers"], false),
          "Malformed sampler state preserves the previous bank");
    // A real one-channel WAV keeps its source-channel identity through the
    // project archive: equal-power mono pan gain before and after the reload,
    // while stereo behaviour is unchanged. A fresh processor isolates this from
    // the loop/effect tails owned by the shared fixture above.
    {
        auto fresh = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{}, nullptr, nullptr,
            root.getChildFile("mono-recent.json"), root.getChildFile("mono-recovery"));
        fresh->setPlayConfigDetails(2, 2, 8000, block);
        fresh->prepareToPlay(8000, block);
        juce::AudioBuffer<float> monoAudio(2, block);
        juce::MidiBuffer monoMidi;
        auto monoPump = [&] {
            monoAudio.clear();
            monoMidi.clear();
            fresh->processBlock(monoAudio, monoMidi);
        };
        monoPump(); // publish the accepted audio view the request generation comes from
        auto monoSnap = [&] { return fresh->request({juce::JSON::parse(R"({"operation":"snapshot"})")}); };
        auto monoReq = [&](juce::var request) {
            const auto current = monoSnap();
            request.getDynamicObject()->setProperty("generation", current["generation"]);
            request.getDynamicObject()->setProperty("expiresAt",
                static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return fresh->request({request});
        };
        auto monoWait = [&](auto predicate, const char* why) {
            for (unsigned n = 0; n < 12000; ++n) {
                auto value = monoSnap();
                if (predicate(value)) return value;
                monoPump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            std::cerr << "timeout: " << why << " state=" << juce::JSON::toString(monoSnap()) << '\n';
            check(false, why);
            return monoSnap();
        };
        auto monoCommand = [&](const char* json) { return monoReq(juce::JSON::parse(json)); };
        auto measure = [&](double& leftEnergy, double& rightEnergy) {
            leftEnergy = rightEnergy = 0;
            for (unsigned n = 0; n < 2; ++n) {
                monoPump();
                for (int i = 0; i < block; ++i) {
                    leftEnergy += std::abs(monoAudio.getSample(0, i));
                    rightEnergy += std::abs(monoAudio.getSample(1, i));
                }
            }
        };
        const std::vector<float> mono(400, 0.25f);
        const std::vector<float> noRight;
        const auto monoWav = aion::encodeWav(mono, noRight, 8000.0, 1, aion::WavEncoding::float32);
        const auto monoFile = root.getChildFile("mono-source.wav");
        check(monoFile.replaceWithData(monoWav.data(), monoWav.size()), "Mono sampler WAV fixture written");
        auto* loadObject = new juce::DynamicObject();
        loadObject->setProperty("operation", "sampler");
        loadObject->setProperty("action", "load");
        loadObject->setProperty("id", 3);
        loadObject->setProperty("path", monoFile.getFullPathName());
        const auto loadReply = monoReq(juce::var(loadObject));
        if (!static_cast<bool>(loadReply["ok"]))
            std::cerr << "mono load refused: " << juce::JSON::toString(loadReply, true) << '\n';
        check(static_cast<bool>(loadReply["ok"]), "Mono WAV loads into sampler 3");
        monoWait([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][3]["hasClip"]);
        }, "Mono take is adopted");
        check(static_cast<bool>(monoCommand(R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),
              "Mono fixture master gain admitted");
        monoCommand(R"({"operation":"sampler","action":"pan","id":3,"value":5})");
        check(static_cast<bool>(monoCommand(R"({"operation":"sampler","action":"play","id":3})")["ok"]),
              "Mono take play admitted");
        monoWait([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][3]["playing"]);
        }, "Mono take is playing");
        for (unsigned n = 0; n < 8; ++n) monoPump(); // finish the 20 ms gain ramp
        const double expected = 0.8 * 0.25 * std::sqrt(0.5) * 2.0 * block;
        double monoLeft = 0, monoRight = 0;
        measure(monoLeft, monoRight);
        if (!(std::abs(monoLeft - monoRight) < 1e-6 && std::abs(monoLeft - expected) < 1e-3))
            std::cerr << "mono centre left=" << monoLeft << " right=" << monoRight
                      << " expected=" << expected << '\n';
        check(std::abs(monoLeft - monoRight) < 1e-6 && std::abs(monoLeft - expected) < 1e-3,
              "Mono centre is exactly equal-power before reload");
        const auto monoProject = root.getChildFile("sampler-mono.aionp");
        auto* saveObject = new juce::DynamicObject();
        saveObject->setProperty("operation", "project");
        saveObject->setProperty("action", "save");
        saveObject->setProperty("path", monoProject.getFullPathName());
        saveObject->setProperty("overwrite", true);
        saveObject->setProperty("projectName", "Mono Roundtrip");
        auto saveReply = monoReq(juce::var(saveObject));
        check(static_cast<bool>(saveReply["ok"]) && static_cast<bool>(saveReply["queued"]),
              "Mono project save admitted");
        monoWait([](const juce::var& value) {
            return value["projectSaveState"].toString() == "saved";
        }, "Mono project save completes");
        const auto monoEntry = archiveEntry(monoProject, "audio/sampler-03.wav");
        check(monoEntry.size() > 56 && monoEntry[22] == 1,
              "Mono project entry stays one channel");
        monoCommand(R"({"operation":"sampler","action":"stop","id":3})");
        auto* openObject = new juce::DynamicObject();
        openObject->setProperty("operation", "project");
        openObject->setProperty("action", "open");
        openObject->setProperty("path", monoProject.getFullPathName());
        openObject->setProperty("replace", true);
        auto openReply = monoReq(juce::var(openObject));
        check(static_cast<bool>(openReply["ok"]) && static_cast<bool>(openReply["queued"]),
              "Mono project open admitted");
        monoWait([](const juce::var& value) {
            return value["projectOpenState"].toString() == "opened"
                && !static_cast<bool>(value["projectOpenBusy"]);
        }, "Mono project opens");
        check(static_cast<bool>(monoSnap()["samplers"][3]["hasClip"]),
              "Mono project open restores the take");
        check(static_cast<bool>(monoCommand(R"({"operation":"sampler","action":"play","id":3})")["ok"]),
              "Reloaded mono take play admitted");
        monoWait([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][3]["playing"]);
        }, "Reloaded mono take is playing");
        for (unsigned n = 0; n < 8; ++n) monoPump();
        double reloadedLeft = 0, reloadedRight = 0;
        measure(reloadedLeft, reloadedRight);
        check(std::abs(reloadedLeft - expected) < 1e-3
                  && std::abs(reloadedRight - expected) < 1e-3,
              "Mono equal-power pan gain survives the project reload");
        monoCommand(R"({"operation":"sampler","action":"pan","id":3,"value":0})");
        for (unsigned n = 0; n < 4; ++n) monoPump();
        measure(reloadedLeft, reloadedRight);
        check(std::abs(reloadedLeft - 0.8 * 0.25 * 2.0 * block) < 1e-3 && reloadedRight < 1e-6,
              "Reloaded mono hard pan reaches one channel at unity");
        monoCommand(R"({"operation":"sampler","action":"stop","id":3})");
    }

    // An archive entry that is absent for a sampler must clear an existing take
    // rather than leave the previous session audible.
    {
        check(static_cast<bool>(loadRequest(0, tone)["ok"]), "Absent-entry fixture sampler 0 loads");
        check(static_cast<bool>(loadRequest(1, tone)["ok"]), "Absent-entry fixture sampler 1 loads");
        waitFor([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][0]["hasClip"])
                && static_cast<bool>(value["samplers"][1]["hasClip"]);
        }, "Absent-entry fixture takes are adopted");
        command(R"({"operation":"sampler","action":"clear","id":1})");
        waitFor([](const juce::var& value) {
            return !static_cast<bool>(value["samplers"][1]["hasClip"]);
        }, "Absent-entry fixture sampler 1 clears");
        const auto onlyZero = root.getChildFile("sampler-only-zero.aionp");
        saveProject(onlyZero);
        check(static_cast<bool>(loadRequest(1, tone)["ok"]), "Sampler 1 reloads after the save");
        waitFor([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][1]["hasClip"]);
        }, "Reloaded sampler 1 is adopted");
        openProject(onlyZero, "Absent-entry project opens");
        check(!static_cast<bool>(samplerState(1)["hasClip"]),
              "An absent archive entry clears the existing take");
        check(static_cast<bool>(samplerState(0)["hasClip"]),
              "A present archive entry still installs");
    }

    // A one-shot completion keeps its own take identity: it cannot clear a newer
    // play/toggle that is already queued but not yet applied by audio.
    {
        check(static_cast<bool>(loadRequest(5, tone)["ok"]), "One-shot race fixture loads");
        waitFor([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][5]["hasClip"]);
        }, "One-shot race fixture is adopted");
        command(R"({"operation":"sampler","action":"loop","id":5,"value":false})");
        command(R"({"operation":"sampler","action":"play","id":5})");
        energy(8);
        check(!static_cast<bool>(samplerState(5)["playing"]), "One-shot race fixture completed");
        check(static_cast<bool>(command(R"({"operation":"sampler","action":"play","id":5})")["ok"]),
              "Newer play after one-shot completion admitted");
        check(static_cast<bool>(samplerState(5)["playing"]),
              "Older one-shot completion cannot clear the newer take");
        energy(2);
        check(static_cast<bool>(samplerState(5)["playing"]),
              "Newer take remains playing after audio applies it");
        command(R"({"operation":"sampler","action":"loop","id":5,"value":true})");
        command(R"({"operation":"sampler","action":"stop","id":5})");
    }

    // The shared request path validates generation and deadline before any
    // sampler mutation: stale or expired load/play/stop/clear changes neither
    // audio nor state.
    {
        check(static_cast<bool>(loadRequest(4, tone)["ok"]), "Envelope fixture take loads");
        waitFor([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][4]["hasClip"]);
        }, "Envelope fixture take is adopted");
        command(R"({"operation":"sampler","action":"play","id":4})");
        waitFor([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][4]["playing"]);
        }, "Envelope fixture take plays");
        const auto generation = static_cast<int>(snap()["generation"]);
        const auto now = static_cast<double>(juce::Time::currentTimeMillis());
        const auto requestWith = [&](juce::var request, int requestGeneration, double expiresAt) {
            auto* fields = request.getDynamicObject();
            fields->setProperty("generation", requestGeneration);
            fields->setProperty("expiresAt", expiresAt);
            return p->request({request});
        };
        const auto beforeEnvelope = samplerState(4);
        auto staleLoad = juce::JSON::parse(R"({"operation":"sampler","action":"load","id":4})");
        staleLoad.getDynamicObject()->setProperty("path", tone.getFullPathName());
        check(!static_cast<bool>(requestWith(staleLoad, generation - 1, now + 4000)["ok"]),
              "Stale-generation sampler load rejected");
        check(!static_cast<bool>(requestWith(
                  juce::JSON::parse(R"({"operation":"sampler","action":"play","id":4})"),
                  generation, now - 1)["ok"]),
              "Expired sampler play rejected");
        check(!static_cast<bool>(requestWith(
                  juce::JSON::parse(R"({"operation":"sampler","action":"stop","id":4})"),
                  generation - 1, now + 4000)["ok"]),
              "Stale-generation sampler stop rejected");
        check(!static_cast<bool>(requestWith(
                  juce::JSON::parse(R"({"operation":"sampler","action":"clear","id":4})"),
                  generation, now - 1)["ok"]),
              "Expired sampler clear rejected");
        check(!static_cast<bool>(p->request(
                  {juce::JSON::parse(R"({"operation":"sampler","action":"stop","id":4})")})["ok"]),
              "Sampler mutation without an envelope is rejected");
        const auto afterEnvelope = samplerState(4);
        check(static_cast<bool>(afterEnvelope["hasClip"])
                  && static_cast<int>(afterEnvelope["clipFrames"])
                      == static_cast<int>(beforeEnvelope["clipFrames"])
                  && static_cast<bool>(afterEnvelope["playing"]),
              "Stale/expired sampler requests leave the take and playback unchanged");
        command(R"({"operation":"sampler","action":"stop","id":4})");
    }

    // Restore R1, a newer sample load, then restore R2 before audio adoption.
    // R2 must not consider R1's older in-flight clear batch sufficient.
    {
        command(R"({"operation":"sampler","action":"stopAll","id":0})");
        check(static_cast<bool>(loadRequest(0, tone)["ok"]), "Retire interleave fixture loads");
        waitFor([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][0]["hasClip"]);
        }, "Retire interleave fixture is adopted");
        command(R"({"operation":"sampler","action":"mute","id":0,"value":false})");
        juce::MemoryBlock retireState;
        p->getStateInformation(retireState);
        p->setStateInformation(retireState.getData(), static_cast<int>(retireState.getSize())); // R1
        check(static_cast<bool>(loadRequest(0, tone)["ok"]),
              "Newer sample load admitted during the retire batch");
        p->setStateInformation(retireState.getData(), static_cast<int>(retireState.getSize())); // R2
        for (unsigned n = 0; n < 40; ++n) pump(); // clears, the load and the second batch
        check(!static_cast<bool>(samplerState(0)["hasClip"]),
              "A second restore is not satisfied by the older in-flight retire batch");
        const auto playAfter = command(R"({"operation":"sampler","action":"play","id":0})");
        check(!static_cast<bool>(playAfter["ok"]) && energy(2) < 1e-6,
              "The newer take does not survive the second restore audibly");
    }

    // Native sampler file picker: one intent at a time, superseded completions
    // ignored, and a completed selection installed by the ordinary service
    // through the same native WAV decoder as the CLI load.
    {
        const auto token = p->beginSamplerChooserForTest(9);
        check(token != 0 && p->samplerChooserOpenForTest(), "Native sampler picker opens");
        check(p->beginSamplerChooserForTest(9) == 0, "One sampler picker at a time");
        p->completeSamplerChooserForTest(token + 1, tone.getFullPathName());
        check(p->samplerChooserOpenForTest(), "Superseded sampler picker completion is ignored");
        p->completeSamplerChooserForTest(token, tone.getFullPathName());
        check(!p->samplerChooserOpenForTest(), "Sampler picker completes once");
        const auto loaded = waitFor([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][9]["hasClip"]);
        }, "Picker selection installs through the native WAV decoder");
        check(loaded["samplers"][9]["waveformPeaks"].size() == 64,
              "Loaded sampler publishes bounded waveform peaks");
        check(loaded["samplerChooserStatus"].toString() == "Sampler 10 loaded",
              "Picker reports the installed take");
        const auto cancelled = p->beginSamplerChooserForTest(9);
        p->cancelSamplerChooser();
        check(!p->samplerChooserOpenForTest() && cancelled != 0, "Sampler picker cancels");
        p->completeSamplerChooserForTest(cancelled, tone.getFullPathName());
        pump();
        check(samplerState(9)["name"].toString() == "tone.wav",
              "Cancelled picker cannot install a late selection");
        const auto stale = p->beginSamplerChooserForTest(9);
        p->prepareToPlay(16000, block);
        pump();
        p->completeSamplerChooserForTest(stale, tone.getFullPathName());
        const auto staleState = waitFor([](const juce::var& value) {
            return value["samplerChooserStatus"].toString().contains("configuration changed");
        }, "Stale picker generation retires");
        check(staleState["samplers"][9]["name"].toString() == "tone.wav",
              "Stale picker cannot install into the new generation");
        p->prepareToPlay(8000, block);
        pump();
        command(R"({"operation":"sampler","action":"clear","id":9})");
        energy(2);
        // A host state restore supersedes a picker selection completed under the
        // previous session even before the service tick installed it.
        const auto restoreToken = p->beginSamplerChooserForTest(8);
        p->completeSamplerChooserForTest(restoreToken, tone.getFullPathName());
        juce::MemoryBlock restoredState;
        p->getStateInformation(restoredState);
        p->setStateInformation(restoredState.getData(), static_cast<int>(restoredState.getSize()));
        const auto restored = waitFor([](const juce::var& value) {
            return value["samplerChooserStatus"].toString().contains("session state restored");
        }, "Host restore cancels pending sampler picker selection");
        check(!static_cast<bool>(restored["samplers"][8]["hasClip"])
                  && !static_cast<bool>(restored["samplers"][8]["playing"]),
              "Host restore cannot install a stale picker selection");
        pump();
        check(energy(2) < 1e-6, "Host restore leaves no stale picker audio");

        // A restore that commits after the unlocked picker pre-check but before
        // the locked install must retire the completed selection instead of
        // loading it into the restored session. The message-only test seam runs
        // exactly between serviceSamplerPicker() and midiSettingsMutex.
        {
            juce::MemoryBlock raceState;
            p->getStateInformation(raceState);
            const auto raceToken = p->beginSamplerChooserForTest(7);
            p->completeSamplerChooserForTest(raceToken, tone.getFullPathName());
            bool restoreRan = false;
            p->setSamplerPickerBeforeLockHookForTest([&] {
                std::thread host([&] {
                    p->setStateInformation(raceState.getData(), static_cast<int>(raceState.getSize()));
                });
                host.join();
                restoreRan = true;
            });
            const auto raced = waitFor([](const juce::var& value) {
                return value["samplerChooserStatus"].toString().contains("session state restored");
            }, "Host restore between picker pre-check and locked install retires selection");
            p->setSamplerPickerBeforeLockHookForTest({});
            check(restoreRan, "Restore race hook ran between picker pre-check and locked install");
            check(!static_cast<bool>(raced["samplers"][7]["hasClip"])
                      && !static_cast<bool>(raced["samplers"][7]["playing"]),
                  "Restore race cannot install a stale picker selection");
            for (unsigned n = 0; n < 4; ++n) pump();
            check(!static_cast<bool>(samplerState(7)["hasClip"]),
                  "Retired restore-race selection does not install on a later tick");
            check(energy(2) < 1e-6, "Restore race leaves no stale picker audio");
        }
    }

    // Saturated sampler resources refuse the project adoption before mutating
    // any other message state; the prior coherent session is kept, not a hybrid.
    {
        command(R"({"operation":"setParameter","id":"masterGain","value":0.77})");
        const auto settle = [&] {
            for (unsigned n = 0; n < 4000 && !p->effectsAndPresetSettledForTest(); ++n) {
                (void)snap();
                pump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(p->effectsAndPresetSettledForTest(), "Sampler restores settle before the saturation open");
        };
        const auto heldOpen = [&](const char* why) {
            settle();
            p->holdProjectOpenStageForTest(2);
            auto* openObject = new juce::DynamicObject();
            openObject->setProperty("operation", "project");
            openObject->setProperty("action", "open");
            openObject->setProperty("path", projectPath.getFullPathName());
            openObject->setProperty("replace", true);
            auto held = req(juce::var(openObject));
            check(static_cast<bool>(held["ok"]) && static_cast<bool>(held["queued"]), why);
            for (unsigned n = 0; n < 12000 && !p->projectOpenStageHeldForTest(); ++n) {
                (void)snap(); // project open state is serviced by the message owner
                pump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(p->projectOpenStageHeldForTest(), "Saturation open reached the pre-commit hold");
        };
        const auto beforeName = samplerState(0)["name"].toString();
        heldOpen("Queue-saturation open admitted");
        p->saturateSamplerCommandsForTest();
        p->holdProjectOpenStageForTest(0);
        auto refused = waitFor([](const juce::var& value) {
            return value["projectOpenState"].toString() == "failed";
        }, "Queue-saturated open refuses");
        check(refused["projectOpenStatus"].toString().containsIgnoreCase("sampler command queue"),
              "Queue-saturated open names the sampler command queue");
        check(samplerState(0)["name"].toString() == beforeName,
              "Refused queue-saturated open keeps the prior sampler session");
        check(std::abs(static_cast<double>(snap()["masterGain"]) - 0.77) < 1e-6,
              "Refused queue-saturated open keeps the prior global state");
        for (unsigned n = 0; n < 64; ++n) { (void)snap(); pump(); } // drain the queued controls
        heldOpen("Slot-saturation open admitted");
        p->saturateSamplerSlotsForTest(aion::samplerClipSlots);
        p->holdProjectOpenStageForTest(0);
        refused = waitFor([](const juce::var& value) {
            return value["projectOpenState"].toString() == "failed";
        }, "Slot-saturated open refuses");
        check(refused["projectOpenStatus"].toString().containsIgnoreCase("sampler storage"),
              "Slot-saturated open names sampler storage");
        check(samplerState(0)["name"].toString() == beforeName,
              "Refused slot-saturated open keeps the prior sampler session");
    }
    // Isolated native sampler regular FX chain: validated chain/effect edits,
    // non-destructive chain Reverse, shared chain/full presets, deferred Delay/
    // Reverb audio-owner adoption and exact state restore.
    {
        auto fxp = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{}, nullptr, nullptr,
            root.getChildFile("sampler-fx-recent.json"), root.getChildFile("sampler-fx-recovery"));
        fxp->setPlayConfigDetails(2, 2, 8000, block);
        fxp->prepareToPlay(8000, block);
        juce::AudioBuffer<float> fxAudio(2, block);
        juce::MidiBuffer fxMidi;
        auto fxPump = [&] {
            fxAudio.clear(); fxMidi.clear();
            fxp->processBlock(fxAudio, fxMidi);
        };
        fxPump();
        auto fxSnap = [&] { return fxp->request({juce::JSON::parse(R"({"operation":"snapshot"})")}); };
        auto fxReq = [&](juce::var request) {
            const auto current = fxSnap();
            request.getDynamicObject()->setProperty("generation", current["generation"]);
            request.getDynamicObject()->setProperty("expiresAt",
                static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return fxp->request({request});
        };
        auto fxCmd = [&](const char* json) { return fxReq(juce::JSON::parse(json)); };
        auto fxState = [&] { return fxSnap()["samplers"][0]; };
        const auto field = [](const juce::var& value, const char* name) {
            return value.isObject() ? value.getDynamicObject()->getProperty(name) : juce::var{};
        };
        auto fxPumpUntil = [&](auto predicate, const char* why) {
            for (unsigned n = 0; n < 800; ++n) {
                auto state = fxSnap();
                if (predicate(state)) return state;
                fxPump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(false, why);
            return fxSnap();
        };
        std::string expectedDefaultOrder;
        for (const char code : aion::defaultSignalChain)
            if (aion::samplerEffectSupported(code)) expectedDefaultOrder.push_back(code);
        check(expectedDefaultOrder == "QCTFODBKZG",
              "Sampler default order derives from shared regular loop default metadata");
        auto chainGet = fxCmd(R"({"operation":"sampler","action":"chainGet","id":0})");
        const auto initialChain = chainGet["chain"];
        check(static_cast<bool>(chainGet["ok"])
                  && field(initialChain, "order").toString() == juce::String(expectedDefaultOrder)
                  && static_cast<bool>(field(field(initialChain, "equalizer"), "enabled")) == false
                  && static_cast<bool>(field(field(initialChain, "compressor"), "enabled")) == false
                  && static_cast<bool>(field(field(initialChain, "delay"), "enabled")) == false
                  && static_cast<bool>(field(field(initialChain, "reverb"), "enabled")) == false
                  && static_cast<bool>(field(field(initialChain, "dusk"), "enabled")) == false
                  && static_cast<bool>(field(field(initialChain, "zigZ"), "enabled")) == false
                  && static_cast<bool>(field(field(initialChain, "griz"), "enabled")) == false
                  && !static_cast<bool>(field(initialChain, "reverse")),
              "New sampler starts with the regular loop default chain, neutral and bypassed");
        auto initialRevision = static_cast<juce::int64>(chainGet["chainRevision"]);
        const auto reject = [&](const char* json, const char* why) {
            const auto before = fxState();
            const auto reply = fxCmd(json);
            const auto after = fxState();
            check(!static_cast<bool>(reply["ok"]) && why, why);
            check(after["signalChain"].toString() == before["signalChain"].toString()
                      && after["chainRevision"].toString() == before["chainRevision"].toString(),
                  "Rejected sampler FX request is atomic");
        };
        reject(R"({"operation":"sampler","action":"chainSet","id":0,"order":"QZ!"})",
               "Unknown sampler chain letter rejects");
        reject(R"({"operation":"sampler","action":"chainSet","id":0,"order":"QQ"})",
               "Duplicate sampler chain letter rejects");
        reject(R"({"operation":"sampler","action":"chainSet","id":0,"effect":"reverb","engine":"machine"})",
               "Machine reverb engine rejects for samplers");
        reject(R"({"operation":"sampler","action":"chainPreset","id":0,"preset":"No Such Preset"})",
               "Unknown factory chain preset rejects");
        reject(R"({"operation":"sampler","action":"fullPreset","id":0,"name":"Unknown Full Preset"})",
               "Unknown full preset rejects");
        reject(R"({"operation":"sampler","action":"fullPreset","id":0,"name":"Electronic Pulse"})",
               "Full preset requiring Arp rejects atomically");
        auto reply = fxCmd(R"({"operation":"sampler","action":"chainSet","id":0,"order":"QCD"})");
        check(static_cast<bool>(reply["ok"])
                  && field(reply["chain"], "order").toString() == "QCD"
                  && static_cast<juce::int64>(reply["chainRevision"]) > initialRevision,
              "Valid sampler chain order publishes a new revision");
        check(fxState()["signalChain"].toString() == "QCD"
                  && fxSnap()["samplers"][1]["signalChain"].toString() == juce::String(expectedDefaultOrder),
              "Sampler chain targets stay isolated while untouched sampler keeps its default");
        // Isolate the audio behaviour: load the existing fixture tone and play.
        auto* loadFx = new juce::DynamicObject();
        loadFx->setProperty("operation", "sampler");
        loadFx->setProperty("action", "load");
        loadFx->setProperty("id", 0);
        loadFx->setProperty("path", tone.getFullPathName());
        check(static_cast<bool>(fxReq(juce::var(loadFx))["ok"]), "Sampler FX fixture loads");
        for (unsigned n = 0; n < 8; ++n) fxPump();
        check(static_cast<bool>(fxCmd(R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),
              "Sampler FX master gain admitted");
        check(static_cast<bool>(fxCmd(R"({"operation":"sampler","action":"play","id":0})")["ok"]),
              "Sampler FX playback admitted");
        reply = fxCmd(R"({"operation":"sampler","action":"chainSet","id":0,"effect":"equalizer","enabled":true,"preset":1})");
        check(static_cast<bool>(reply["ok"])
                  && static_cast<bool>(reply["chain"]["equalizer"]["enabled"])
                  && static_cast<int>(reply["chain"]["equalizer"]["preset"]) == 1,
              "Sampler equalizer preset edit accepted through shared path");
        const auto clipBeforeReverse = fxState()["clipId"].toString();
        reply = fxCmd(R"({"operation":"sampler","action":"chainSet","id":0,"effect":"reverse","enabled":true})");
        check(static_cast<bool>(reply["ok"])
                  && static_cast<bool>(reply["chain"]["reverse"])
                  && fxState()["clipId"].toString() == clipBeforeReverse,
              "Non-destructive sampler chain Reverse preserves clip identity");
        reply = fxCmd(R"({"operation":"sampler","action":"chainSet","id":0,"effect":"reverse","enabled":false})");
        check(static_cast<bool>(reply["ok"]) && !static_cast<bool>(reply["chain"]["reverse"]),
              "Sampler chain Reverse clears independently");
        // Exact repeat count requires a prepared Delay ring handoff.
        reply = fxCmd(R"({"operation":"sampler","action":"chainSet","id":0,"effect":"delay","enabled":true,"preset":1,"repeatMode":"exact","repeatCount":5})");
        check(static_cast<bool>(reply["ok"]) && static_cast<bool>(reply["queued"]),
              "Sampler exact-repeat Delay requests prepared ring adoption");
        const auto delayAdopted = fxPumpUntil([&](const juce::var& value) {
            const auto delay = field(field(value["samplers"][0], "chain"), "delay");
            return field(delay, "repeatMode").toString() == "exact"
                && static_cast<int>(field(delay, "repeatCount")) == 5
                && static_cast<bool>(field(delay, "enabled"));
        }, "Sampler exact-repeat Delay ring commits");
        check(static_cast<bool>(delayAdopted["samplers"][0]["chain"]["delay"]["enabled"]),
              "Adopted Delay mirror keeps exact repeat settings");
        // Reverb preset prepares shared convolution storage and adopts it.
        reply = fxCmd(R"({"operation":"sampler","action":"chainSet","id":0,"order":"QCDB"})");
        check(static_cast<bool>(reply["ok"]), "Sampler chain adds Reverb position");
        reply = fxCmd(R"({"operation":"sampler","action":"chainSet","id":0,"effect":"reverb","enabled":true,"preset":"hall"})");
        check(static_cast<bool>(reply["ok"]) && static_cast<bool>(reply["queued"]),
              "Sampler Reverb enable/preset requests prepared convolution adoption");
        const auto reverbAdopted = fxPumpUntil([&](const juce::var& value) {
            const auto reverb = field(field(value["samplers"][0], "chain"), "reverb");
            return static_cast<bool>(field(reverb, "enabled"))
                && static_cast<int>(field(reverb, "preset")) == 5;
        }, "Sampler Reverb preset commits");
        check(static_cast<bool>(reverbAdopted["samplers"][0]["chain"]["reverb"]["enabled"])
                  && reverbAdopted["samplers"][0]["signalChain"].toString() == "QCDB",
              "Sampler Reverb and chain order stay coherent after adoption");
        // Named sampler Reverb preset state must stay valid through manual
        // value edits, resets and preset reselection: both preset identities,
        // room and values must agree with the shared ReverbSettings contract.
        auto samplerReverb = [&] {
            return AionSamplerProcessorTestAccess::samplerFx(*fxp, 0).reverb;
        };
        aion::ReverbSettings expectedHall{};
        check(aion::applyReverbPreset(expectedHall, 5), "Sampler Reverb hall preset oracle");
        {
            const auto named = samplerReverb();
            check(named.enabled && named.preset == 5 && named.convolutionPreset == 5
                      && named.room == expectedHall.room && named.values == expectedHall.values
                      && aion::validReverbSettings(named),
                  "Named sampler Reverb preset keeps identities and room consistent");
        }
        check(field(field(field(reverbAdopted["samplers"][0], "chain"), "reverb"), "room").toString() == "hall",
              "Sampler Reverb snapshot exposes the named room");
        reply = fxCmd(R"({"operation":"sampler","action":"chainSet","id":0,"effect":"reverb","values":[1,0.4,2.5,1.8,5300,0.02]})");
        check(static_cast<bool>(reply["ok"]) && !static_cast<bool>(reply["queued"])
                  && static_cast<int>(field(field(reply["chain"], "reverb"), "preset")) == 0
                  && field(field(reply["chain"], "reverb"), "room").toString() == "hall",
              "Named sampler Reverb preset followed by manual values edit succeeds");
        {
            const auto edited = samplerReverb();
            check(edited.enabled && edited.preset == 0 && edited.convolutionPreset == 0
                      && edited.room == expectedHall.room
                      && edited.values == aion::ReverbValues{{1, 0.4, 2.5, 1.8, 5300, 0.02}}
                      && aion::validReverbSettings(edited),
                  "Manual sampler Reverb edit clears convolutionPreset and keeps valid room/values");
        }
        reply = fxCmd(R"({"operation":"sampler","action":"chainSet","id":0,"effect":"reverb","preset":"hall"})");
        check(static_cast<bool>(reply["ok"]), "Sampler Reverb returns to named preset after manual edit");
        reply = fxCmd(R"({"operation":"sampler","action":"chainSet","id":0,"effect":"reverb","reset":true})");
        check(static_cast<bool>(reply["ok"]) && static_cast<bool>(reply["queued"]),
              "Named sampler Reverb preset followed by reset is admitted");
        fxPumpUntil([&](const juce::var& value) {
            const auto reverb = field(field(value["samplers"][0], "chain"), "reverb");
            return static_cast<bool>(field(reverb, "enabled"))
                && static_cast<int>(field(reverb, "preset")) == 0
                && field(reverb, "room").toString() == "studio";
        }, "Sampler Reverb reset after named preset commits");
        {
            const auto reset = samplerReverb();
            check(reset.enabled && reset.preset == 0 && reset.convolutionPreset == 0
                      && reset.room == aion::ReverbRoom::studio
                      && reset.values == aion::reverbDefaults()
                      && aion::validReverbSettings(reset),
                  "Sampler Reverb reset clears convolutionPreset and restores studio defaults");
        }
        reply = fxCmd(R"({"operation":"sampler","action":"chainSet","id":0,"effect":"reverb","preset":"hall"})");
        check(static_cast<bool>(reply["ok"]), "Sampler Reverb named preset reselects after reset");
        fxPumpUntil([&](const juce::var& value) {
            const auto reverb = field(field(value["samplers"][0], "chain"), "reverb");
            return static_cast<bool>(field(reverb, "enabled"))
                && static_cast<int>(field(reverb, "preset")) == 5
                && field(reverb, "room").toString() == "hall";
        }, "Sampler Reverb hall reselection commits");
        {
            const auto again = samplerReverb();
            check(again.preset == 5 && again.convolutionPreset == 5
                      && again.room == expectedHall.room && again.values == expectedHall.values
                      && aion::validReverbSettings(again),
                  "Reselected sampler Reverb preset stays internally consistent");
        }
        // Shared EQ/Compressor curve endpoints accept an explicit sampler target
        // and remain read-only without touching the sampler or loop settings.
        const auto eqCurve = fxCmd(R"({"operation":"equalizer","action":"curve","samplerId":0})");
        check(static_cast<bool>(eqCurve["ok"]) && eqCurve["points"].size() == 256
                  && static_cast<bool>(eqCurve["equalizer"]["enabled"]),
              "Sampler EQ curve returns the shared native curve and sampler settings");
        const auto compCurve = fxCmd(R"({"operation":"compressor","action":"curve","samplerId":0})");
        check(static_cast<bool>(compCurve["ok"]) && compCurve["points"].size() == 321,
              "Sampler Compressor curve returns the shared display curve");
        const auto samplerCurveBefore = fxState();
        check(!static_cast<bool>(fxCmd(R"({"operation":"equalizer","action":"curve","samplerId":10})")["ok"])
                  && !static_cast<bool>(fxCmd(R"({"operation":"compressor","action":"curve","samplerId":-1})")["ok"])
                  && !static_cast<bool>(fxCmd(R"({"operation":"equalizer","action":"set","samplerId":0})")["ok"])
                  && fxState()["chainRevision"].toString() == samplerCurveBefore["chainRevision"].toString(),
              "Sampler curve rejects invalid targets and write actions atomically");
        // Chain preset order-only recalls supported shared presets.
        reply = fxCmd(R"({"operation":"sampler","action":"chainPreset","id":0,"preset":"Master Glue"})");
        check(static_cast<bool>(reply["ok"]) && fxState()["signalChain"].toString() == "QCG",
              "Factory chain preset recalls order only");
        check(static_cast<bool>(fxState()["chain"]["reverb"]["enabled"]),
              "Chain preset preserves retained effect settings");
        // Save the sampler chain to the shared user chain preset library and recall by ID.
        auto* savePreset = new juce::DynamicObject();
        savePreset->setProperty("operation", "mixer");
        savePreset->setProperty("action", "saveChainPreset");
        savePreset->setProperty("target", "sampler");
        savePreset->setProperty("samplerId", 0);
        savePreset->setProperty("name", "Sampler FX Test Chain");
        const auto savedPreset = fxReq(juce::var(savePreset));
        const auto savedPresetId = static_cast<int>(field(savedPreset["chainPreset"], "id"));
        check(static_cast<bool>(savedPreset["ok"]) && savedPresetId > 0,
              "Sampler chain saves into shared user chain preset library");
        const auto presetId = savedPresetId;
        reply = fxCmd(R"({"operation":"sampler","action":"chainReset","id":0})");
        check(static_cast<bool>(reply["ok"]) && fxState()["signalChain"].toString().isEmpty(),
              "Sampler chain reset clears order and settings");
        auto* applyPreset = new juce::DynamicObject();
        applyPreset->setProperty("operation", "sampler");
        applyPreset->setProperty("action", "chainPresetById");
        applyPreset->setProperty("id", 0);
        applyPreset->setProperty("presetId", presetId);
        reply = fxReq(juce::var(applyPreset));
        check(static_cast<bool>(reply["ok"]) && fxState()["signalChain"].toString() == "QCG",
              "User sampler chain preset recalls order by stable ID");
        // Compatible full preset loads complete settings; incompatible ones already rejected.
        reply = fxCmd(R"({"operation":"sampler","action":"fullPreset","id":0,"name":"Init / Clean"})");
        check(static_cast<bool>(reply["ok"])
                  && fxState()["signalChain"].toString() == "QCATFODBVKZG"
                  && !static_cast<bool>(fxState()["chain"]["equalizer"]["enabled"])
                  && !static_cast<bool>(fxState()["chain"]["delay"]["enabled"]),
              "Compatible full preset applies complete sampler settings atomically");
        // Host state roundtrip preserves the isolated chain; malformed state rejects.
        reply = fxCmd(R"({"operation":"sampler","action":"chainSet","id":0,"order":"QCG","effect":"equalizer","enabled":true,"preset":2})");
        check(static_cast<bool>(reply["ok"]), "Sampler state fixture chain accepted");
        juce::MemoryBlock savedSamplerState;
        fxp->getStateInformation(savedSamplerState);
        reply = fxCmd(R"({"operation":"sampler","action":"chainReset","id":0})");
        check(static_cast<bool>(reply["ok"]), "Sampler chain reset before state restore");
        fxp->setStateInformation(savedSamplerState.getData(), static_cast<int>(savedSamplerState.getSize()));
        for (unsigned n = 0; n < 4; ++n) fxPump();
        const auto restoredState = fxState();
        check(restoredState["signalChain"].toString() == "QCG"
                  && static_cast<bool>(restoredState["chain"]["equalizer"]["enabled"])
                  && static_cast<int>(restoredState["chain"]["equalizer"]["preset"]) == 2
                  && !static_cast<bool>(restoredState["hasClip"]),
              "Host state restore carries sampler chain while retiring transient audio");
        // Explicitly empty chains must roundtrip as empty instead of regaining
        // the default chain.
        reply = fxCmd(R"({"operation":"sampler","action":"chainReset","id":0})");
        check(static_cast<bool>(reply["ok"]) && fxState()["signalChain"].toString().isEmpty()
                  && fxState()["chain"]["order"].toString().isEmpty(),
              "Sampler chain reset produces an explicit empty chain");
        juce::MemoryBlock emptySamplerState;
        fxp->getStateInformation(emptySamplerState);
        check(static_cast<bool>(fxCmd(
                  R"({"operation":"sampler","action":"chainSet","id":0,"order":"G","effect":"griz","enabled":true})")["ok"]),
              "Sampler chain mutated after explicit empty save");
        fxp->setStateInformation(emptySamplerState.getData(), static_cast<int>(emptySamplerState.getSize()));
        for (unsigned n = 0; n < 4; ++n) fxPump();
        const auto restoredEmpty = fxState();
        check(restoredEmpty["signalChain"].toString().isEmpty()
                  && restoredEmpty["chain"]["order"].toString().isEmpty()
                  && !static_cast<bool>(restoredEmpty["chain"]["griz"]["enabled"])
                  && !static_cast<bool>(restoredEmpty["chain"]["reverse"]),
              "Explicitly empty sampler chain roundtrips unchanged through host state");
        auto stateXml = fxp->getXmlFromBinary(savedSamplerState.getData(), static_cast<int>(savedSamplerState.getSize()));
        check(stateXml != nullptr, "Sampler FX state is XML");
        auto stateTree = juce::ValueTree::fromXml(*stateXml);
        check(stateTree.isValid() && stateTree.getChildWithName("SamplerState").getProperty("version").toString() == "2",
              "Sampler FX state writes version 2");
        // Older v1 state without Chain fields loads the neutral default chain.
        auto legacyTree = stateTree.createCopy();
        auto legacyRoot = legacyTree.getChildWithName("SamplerState");
        legacyRoot.setProperty("version", 1, nullptr);
        for (int i = 0; i < legacyRoot.getNumChildren(); ++i) {
            auto child = legacyRoot.getChild(i);
            for (int c = child.getNumChildren() - 1; c >= 0; --c) child.removeChild(c, nullptr);
        }
        juce::MemoryBlock legacyState;
        fxp->copyXmlToBinary(*legacyTree.createXml(), legacyState);
        fxp->setStateInformation(legacyState.getData(), static_cast<int>(legacyState.getSize()));
        for (unsigned n = 0; n < 4; ++n) fxPump();
        const auto legacyStateSnapshot = fxState();
        check(legacyStateSnapshot["signalChain"].toString() == juce::String(expectedDefaultOrder)
                  && legacyStateSnapshot["chain"]["order"].toString() == juce::String(expectedDefaultOrder)
                  && !static_cast<bool>(legacyStateSnapshot["chain"]["equalizer"]["enabled"])
                  && !static_cast<bool>(legacyStateSnapshot["chain"]["reverse"]),
              "Legacy v1 sampler state loads the neutral default chain");
        auto missingChainTree = stateTree.createCopy();
        auto missingChainRoot = missingChainTree.getChildWithName("SamplerState");
        for (int i = 0; i < missingChainRoot.getNumChildren(); ++i) {
            auto sampler = missingChainRoot.getChild(i);
            if (sampler.hasType("Sampler") && static_cast<int>(sampler.getProperty("id")) == 0) {
                auto chain = sampler.getChildWithName("Chain");
                if (chain.isValid()) sampler.removeChild(chain, nullptr);
            }
        }
        juce::MemoryBlock missingChainState;
        fxp->copyXmlToBinary(*missingChainTree.createXml(), missingChainState);
        fxp->setStateInformation(missingChainState.getData(), static_cast<int>(missingChainState.getSize()));
        for (unsigned n = 0; n < 4; ++n) fxPump();
        const auto missingChainSnapshot = fxState();
        check(missingChainSnapshot["signalChain"].toString() == juce::String(expectedDefaultOrder)
                  && missingChainSnapshot["chain"]["order"].toString() == juce::String(expectedDefaultOrder)
                  && !static_cast<bool>(missingChainSnapshot["chain"]["griz"]["enabled"])
                  && !static_cast<bool>(missingChainSnapshot["chain"]["reverse"]),
              "Legacy-missing v2 sampler Chain loads the neutral default chain");
        auto malformedTree = stateTree.createCopy();
        malformedTree.getChildWithName("SamplerState").setProperty("version", 9, nullptr);
        juce::MemoryBlock malformedState;
        fxp->copyXmlToBinary(*malformedTree.createXml(), malformedState);
        const auto beforeMalformed = fxState();
        fxp->setStateInformation(malformedState.getData(), static_cast<int>(malformedState.getSize()));
        for (unsigned n = 0; n < 4; ++n) fxPump();
        check(fxState()["signalChain"].toString() == beforeMalformed["signalChain"].toString(),
              "Malformed sampler FX state rejects atomically");
        // External CLI acceptance for documented sampler FX and chain preset
        // commands plus parser/native rejections against this production owner.
        {
            const auto cliRoot = root.getChildFile("sampler-fx-cli-" + juce::Uuid().toString());
            auto cliScript = juce::File(juce::String(__FILE__)).getSiblingFile("SamplerCliTests.py");
            if (!cliScript.existsAsFile())
                cliScript = juce::File::getCurrentWorkingDirectory().getChildFile("tests/SamplerCliTests.py");
            check(cliScript.existsAsFile(), "Sampler CLI test script exists");
            aion::LocalCommandServer server(
                [&](const juce::var& command) { return fxp->request({command}); }, cliRoot);
            check(server.ready(), "Sampler CLI mailbox ready");
            juce::ChildProcess child;
            check(child.start(juce::StringArray{AION_CLI_PYTHON, cliScript.getFullPathName(),
                    cliRoot.getFullPathName(), server.id()}), "External sampler CLI starts");
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 60000;
            struct CliPump final : juce::Timer {
                std::function<void()> tick;
                void timerCallback() override { tick(); }
            } pump;
            pump.tick = [&] {
                fxPump();
                if (!child.isRunning() || juce::Time::getMillisecondCounterHiRes() > deadline)
                    juce::MessageManager::getInstance()->stopDispatchLoop();
            };
            pump.startTimer(3);
            juce::MessageManager::getInstance()->runDispatchLoop();
            pump.stopTimer();
            const bool timedOut = child.isRunning();
            if (timedOut) child.kill();
            std::cout << child.readAllProcessOutput();
            check(!timedOut && child.getExitCode() == 0, "External sampler CLI acceptance");
        }
    }
    // Rejected Delay/Reverb replacements are atomic at the audio boundary and
    // failed live restores never publish enabled unrenderable effects.
    {
        struct FxHarness {
            std::unique_ptr<AionProcessor> processor;
            juce::AudioBuffer<float> audio;
            juce::MidiBuffer midi;
        };
        const auto field = [](const juce::var& value, const char* name) {
            return value.isObject() ? value.getDynamicObject()->getProperty(name) : juce::var{};
        };
        auto makeFxHarness = [&](const juce::String& tag) {
            auto harness = std::make_unique<FxHarness>();
            harness->audio.setSize(2, block);
            harness->processor = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{}, nullptr, nullptr,
                root.getChildFile(tag + "-recent.json"), root.getChildFile(tag + "-recovery"));
            harness->processor->setPlayConfigDetails(2, 2, 8000, block);
            harness->processor->prepareToPlay(8000, block);
            return harness;
        };
        auto pumpFx = [&](FxHarness& harness) {
            harness.audio.clear();
            harness.midi.clear();
            harness.processor->processBlock(harness.audio, harness.midi);
        };
        auto snapFx = [&](FxHarness& harness) {
            return harness.processor->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
        };
        auto sendFx = [&](FxHarness& harness, juce::var request) {
            const auto current = snapFx(harness);
            request.getDynamicObject()->setProperty("generation", current["generation"]);
            request.getDynamicObject()->setProperty("expiresAt",
                static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return harness.processor->request({request});
        };
        auto commandFx = [&](FxHarness& harness, const char* json) {
            return sendFx(harness, juce::JSON::parse(json));
        };
        auto loadFxTone = [&](FxHarness& harness) {
            auto* load = new juce::DynamicObject();
            load->setProperty("operation", "sampler");
            load->setProperty("action", "load");
            load->setProperty("id", 0);
            load->setProperty("path", tone.getFullPathName());
            return sendFx(harness, juce::var(load));
        };
        auto pumpPair = [&](FxHarness& a, FxHarness& b, unsigned blocks) {
            for (unsigned n = 0; n < blocks; ++n) { pumpFx(a); pumpFx(b); }
        };
        auto waitPair = [&](FxHarness& a, FxHarness& b, auto predicate, const char* why) {
            for (unsigned n = 0; n < 1200; ++n) {
                const auto sa = snapFx(a), sb = snapFx(b);
                if (predicate(sa) && predicate(sb)) return;
                pumpFx(a); pumpFx(b);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(false, why);
        };
        auto waitSingle = [&](FxHarness& harness, auto predicate, const char* why) {
            for (unsigned n = 0; n < 1200; ++n) {
                const auto state = snapFx(harness);
                if (predicate(state)) return;
                pumpFx(harness);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(false, why);
        };
        auto active = makeFxHarness("sampler-fx-reject-a");
        auto control = makeFxHarness("sampler-fx-reject-b");
        pumpFx(*active); pumpFx(*control);
        check(static_cast<bool>(loadFxTone(*active)["ok"])
                  && static_cast<bool>(loadFxTone(*control)["ok"]),
              "Rejected replacement fixture loads");
        pumpPair(*active, *control, 8);
        check(static_cast<bool>(commandFx(*active, R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"])
                  && static_cast<bool>(commandFx(*control, R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"])
                  && static_cast<bool>(commandFx(*active, R"({"operation":"sampler","action":"play","id":0})")["ok"])
                  && static_cast<bool>(commandFx(*control, R"({"operation":"sampler","action":"play","id":0})")["ok"]),
              "Rejected replacement fixture plays");
        pumpPair(*active, *control, 4);
        for (FxHarness* harness : {active.get(), control.get()}) {
            // The default chain already prepares the default feedback Delay
            // ring, so use exact repeats (not in the prepared ring) to exercise
            // the active Delay replacement handoff.
            const auto reply = commandFx(*harness,
                R"({"operation":"sampler","action":"chainSet","id":0,"order":"D","effect":"delay","enabled":true,"preset":1,"repeatMode":"exact","repeatCount":3})");
            check(static_cast<bool>(reply["ok"]) && static_cast<bool>(reply["queued"]),
                  "Rejected replacement fixture queues exact-repeat Delay replacement");
        }
        auto delayReady = [&](const juce::var& snap) {
            const auto s = snap["samplers"][0];
            return s["signalChain"].toString() == "D"
                && static_cast<bool>(field(field(field(s, "chain"), "delay"), "enabled"));
        };
        waitPair(*active, *control, delayReady, "Rejected replacement fixture Delay commits");
        for (FxHarness* harness : {active.get(), control.get()}) {
            const auto reply = commandFx(*harness,
                R"({"operation":"sampler","action":"chainSet","id":0,"effect":"reverb","enabled":true,"preset":"hall"})");
            check(static_cast<bool>(reply["ok"]), "Rejected replacement fixture stores absent Reverb settings");
        }
        pumpPair(*active, *control, 24);
        const auto beforeActive = snapFx(*active)["samplers"][0];
        check(beforeActive["signalChain"].toString() == "D"
                  && static_cast<bool>(field(field(field(beforeActive, "chain"), "delay"), "enabled"))
                  && static_cast<bool>(field(field(field(beforeActive, "chain"), "reverb"), "enabled")),
              "Rejected replacement fixture has active Delay and stored Reverb");
        auto& activeBank = AionSamplerProcessorTestAccess::samplerBank(*active->processor);
        auto comparePair = [&](unsigned blocks, const char* why) {
            double maxDiff = 0, energy = 0;
            for (unsigned n = 0; n < blocks; ++n) {
                pumpFx(*active); pumpFx(*control);
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < block; ++i) {
                        const float sampleA = active->audio.getSample(c, i);
                        const float sampleB = control->audio.getSample(c, i);
                        maxDiff = std::max(maxDiff, static_cast<double>(std::abs(sampleA - sampleB)));
                        energy += std::abs(static_cast<double>(sampleA));
                    }
            }
            check(maxDiff < 1e-7 && energy > 1e-6,
                  why);
        };
        const char* rejectedOrder =
            R"({"operation":"sampler","action":"chainSet","id":0,"order":"DB","effect":"delay","enabled":true,"repeatMode":"exact","repeatCount":5})";
        activeBank.injectNextDelayReplacementFailureForTest();
        const auto delayReject = commandFx(*active, rejectedOrder);
        const auto afterDelayReject = snapFx(*active)["samplers"][0];
        check(!static_cast<bool>(delayReject["ok"])
                  && afterDelayReject["signalChain"].toString() == beforeActive["signalChain"].toString()
                  && afterDelayReject["chainRevision"].toString() == beforeActive["chainRevision"].toString()
                  && juce::JSON::toString(afterDelayReject["chain"]) == juce::JSON::toString(beforeActive["chain"])
                  && activeBank.delayReplacementState(0) == 0
                  && activeBank.reverbReplacementState(0) == 0,
              "Rejected Delay replacement leaves accepted chain and staging untouched");
        comparePair(8, "Rejected Delay replacement leaves rendered audio unchanged");
        bool interleaveHookRan = false;
        active->processor->setSamplerFxAfterDelayStageHookForTest([&] {
            interleaveHookRan = true;
            activeBank.beginBlock(); // Simulates an audio callback between staging steps.
        });
        activeBank.injectNextReverbReplacementFailureForTest();
        const auto reverbReject = commandFx(*active, rejectedOrder);
        const auto afterReverbReject = snapFx(*active)["samplers"][0];
        check(interleaveHookRan && !static_cast<bool>(reverbReject["ok"])
                  && afterReverbReject["signalChain"].toString() == beforeActive["signalChain"].toString()
                  && afterReverbReject["chainRevision"].toString() == beforeActive["chainRevision"].toString()
                  && juce::JSON::toString(afterReverbReject["chain"]) == juce::JSON::toString(beforeActive["chain"])
                  && activeBank.delayReplacementState(0) == 0
                  && activeBank.reverbReplacementState(0) == 0,
              "Rejected Reverb replacement discards staged Delay atomically");
        comparePair(16, "Rejected Reverb replacement leaves rendered audio unchanged");

        auto author = makeFxHarness("sampler-fx-restore-author");
        pumpFx(*author);
        check(static_cast<bool>(loadFxTone(*author)["ok"]), "Restore failure fixture loads author");
        pumpFx(*author);
        pumpFx(*author);
        const auto authorDelay = commandFx(*author,
            R"({"operation":"sampler","action":"chainSet","id":0,"order":"DB","effect":"delay","enabled":true,"preset":1,"repeatMode":"exact","repeatCount":5})");
        check(static_cast<bool>(authorDelay["ok"]) && static_cast<bool>(authorDelay["queued"]),
              "Restore failure fixture queues author exact-repeat Delay replacement");
        auto authorDelayReady = [&](const juce::var& snap) {
            const auto s = snap["samplers"][0];
            return s["signalChain"].toString() == "DB"
                && static_cast<bool>(field(field(field(s, "chain"), "delay"), "enabled"));
        };
        waitSingle(*author, authorDelayReady, "Restore failure fixture author Delay commits");
        const auto authorReverb = commandFx(*author,
            R"({"operation":"sampler","action":"chainSet","id":0,"effect":"reverb","enabled":true,"values":[1,0.4,0.6,1.8,5500,0.02]})");
        check(static_cast<bool>(authorReverb["ok"]) && static_cast<bool>(authorReverb["queued"]),
              "Restore failure fixture queues author Reverb");
        waitSingle(*author, [&](const juce::var& snap) {
            const auto s = snap["samplers"][0];
            return authorDelayReady(snap)
                && static_cast<bool>(field(field(field(s, "chain"), "reverb"), "enabled"));
        }, "Restore failure fixture author Reverb commits");
        const auto savedFx = AionSamplerProcessorTestAccess::samplerFx(*author->processor, 0);
        juce::MemoryBlock savedFxState;
        author->processor->getStateInformation(savedFxState);
        check(savedFxState.getSize() > 0, "Restore failure fixture saves host state");

        auto targetBoth = makeFxHarness("sampler-fx-restore-both");
        pumpFx(*targetBoth);
        auto& bankBoth = AionSamplerProcessorTestAccess::samplerBank(*targetBoth->processor);
        bankBoth.injectNextDelayReplacementFailureForTest();
        bankBoth.injectNextReverbReplacementFailureForTest();
        targetBoth->processor->setStateInformation(savedFxState.getData(),
            static_cast<int>(savedFxState.getSize()));
        pumpFx(*targetBoth);
        const auto stateBoth = snapFx(*targetBoth)["samplers"][0];
        const auto chainBoth = field(stateBoth, "chain");
        check(stateBoth["signalChain"].toString() == "DB"
                  && !static_cast<bool>(field(field(chainBoth, "delay"), "enabled"))
                  && !static_cast<bool>(field(field(chainBoth, "reverb"), "enabled")),
              "Failed restore replacements disable enabled unrenderable effects");
        const auto getBoth = commandFx(*targetBoth, R"({"operation":"sampler","action":"chainGet","id":0})");
        check(static_cast<bool>(getBoth["ok"]) && !static_cast<bool>(getBoth["queued"])
                  && !bankBoth.canRenderDelay(0, savedFx.delay)
                  && !bankBoth.canRenderReverb(0, savedFx.reverb)
                  && bankBoth.delayReplacementState(0) == 0
                  && bankBoth.reverbReplacementState(0) == 0,
              "Failed restore replacements publish no pending or renderable claim");

        auto targetReverb = makeFxHarness("sampler-fx-restore-reverb");
        pumpFx(*targetReverb);
        auto& bankReverb = AionSamplerProcessorTestAccess::samplerBank(*targetReverb->processor);
        bankReverb.injectNextReverbReplacementFailureForTest();
        targetReverb->processor->setStateInformation(savedFxState.getData(),
            static_cast<int>(savedFxState.getSize()));
        const auto stateReverbPending = snapFx(*targetReverb)["samplers"][0];
        const auto chainReverbPending = field(stateReverbPending, "chain");
        check(static_cast<bool>(field(field(chainReverbPending, "delay"), "enabled"))
                  && !static_cast<bool>(field(field(chainReverbPending, "reverb"), "enabled")),
              "Failed restored Reverb leaves the independently prepared Delay enabled");
        for (unsigned n = 0; n < 1200 && !bankReverb.canRenderDelay(0, savedFx.delay); ++n) {
            snapFx(*targetReverb);
            pumpFx(*targetReverb);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto stateReverbSettled = snapFx(*targetReverb)["samplers"][0];
        const auto chainReverbSettled = field(stateReverbSettled, "chain");
        const auto getReverb = commandFx(*targetReverb, R"({"operation":"sampler","action":"chainGet","id":0})");
        check(bankReverb.canRenderDelay(0, savedFx.delay)
                  && static_cast<bool>(field(field(chainReverbSettled, "delay"), "enabled"))
                  && !static_cast<bool>(field(field(chainReverbSettled, "reverb"), "enabled"))
                  && !bankReverb.canRenderReverb(0, savedFx.reverb)
                  && !static_cast<bool>(getReverb["queued"]),
              "Failed restored Reverb stays disabled after the Delay replacement commits");

        auto targetDelay = makeFxHarness("sampler-fx-restore-delay");
        pumpFx(*targetDelay);
        auto& bankDelay = AionSamplerProcessorTestAccess::samplerBank(*targetDelay->processor);
        bankDelay.injectNextDelayReplacementFailureForTest();
        targetDelay->processor->setStateInformation(savedFxState.getData(),
            static_cast<int>(savedFxState.getSize()));
        const auto stateDelayPending = snapFx(*targetDelay)["samplers"][0];
        const auto chainDelayPending = field(stateDelayPending, "chain");
        check(!static_cast<bool>(field(field(chainDelayPending, "delay"), "enabled"))
                  && static_cast<bool>(field(field(chainDelayPending, "reverb"), "enabled")),
              "Failed restored Delay leaves the independently prepared Reverb enabled");
        for (unsigned n = 0; n < 1200 && !bankDelay.canRenderReverb(0, savedFx.reverb); ++n) {
            snapFx(*targetDelay);
            pumpFx(*targetDelay);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto stateDelaySettled = snapFx(*targetDelay)["samplers"][0];
        const auto chainDelaySettled = field(stateDelaySettled, "chain");
        const auto getDelay = commandFx(*targetDelay, R"({"operation":"sampler","action":"chainGet","id":0})");
        check(bankDelay.canRenderReverb(0, savedFx.reverb)
                  && static_cast<bool>(field(field(chainDelaySettled, "reverb"), "enabled"))
                  && !static_cast<bool>(field(field(chainDelaySettled, "delay"), "enabled"))
                  && !bankDelay.canRenderDelay(0, savedFx.delay)
                  && !static_cast<bool>(getDelay["queued"]),
              "Failed restored Delay stays disabled after the Reverb replacement commits");
    }
    // Named sampler Reverb preset host-state roundtrip: exact settings and PCM
    // after restore, custom preset=0 roundtrip, and mismatch rejection.
    {
        const auto reverbRoot = root.getChildFile("sampler-reverb-state");
        check(reverbRoot.createDirectory().wasOk(), "Sampler Reverb state fixture directory");
        struct ReverbHarness {
            std::unique_ptr<AionProcessor> processor;
            juce::AudioBuffer<float> audio;
            juce::MidiBuffer midi;
        };
        auto makeHarness = [&](const juce::String& tag) {
            auto harness = std::make_unique<ReverbHarness>();
            harness->audio.setSize(2, block);
            harness->processor = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{}, nullptr, nullptr,
                reverbRoot.getChildFile(tag + "-recent.json"), reverbRoot.getChildFile(tag + "-recovery"));
            harness->processor->setPlayConfigDetails(2, 2, 8000, block);
            harness->processor->prepareToPlay(8000, block);
            return harness;
        };
        auto pump = [&](ReverbHarness& h) {
            h.audio.clear(); h.midi.clear();
            h.processor->processBlock(h.audio, h.midi);
        };
        auto snapshot = [&](ReverbHarness& h) {
            return h.processor->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
        };
        auto request = [&](ReverbHarness& h, juce::var req) {
            const auto current = snapshot(h);
            req.getDynamicObject()->setProperty("generation", current["generation"]);
            req.getDynamicObject()->setProperty("expiresAt",
                static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return h.processor->request({req});
        };
        auto command = [&](ReverbHarness& h, const char* json) {
            return request(h, juce::JSON::parse(json));
        };
        auto wait = [&](ReverbHarness& h, auto predicate, const char* why) {
            for (unsigned n = 0; n < 1200; ++n) {
                auto state = snapshot(h);
                if (predicate(state)) return state;
                pump(h);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(false, why);
            return snapshot(h);
        };
        auto loadTone = [&](ReverbHarness& h) {
            auto* load = new juce::DynamicObject();
            load->setProperty("operation", "sampler");
            load->setProperty("action", "load");
            load->setProperty("id", 0);
            load->setProperty("path", tone.getFullPathName());
            return request(h, juce::var(load));
        };
        auto capturePcm = [&](ReverbHarness& h, std::vector<float>& left, std::vector<float>& right) {
            left.clear(); right.clear();
            for (unsigned n = 0; n < 24; ++n) {
                pump(h);
                for (int i = 0; i < block; ++i) {
                    left.push_back(h.audio.getSample(0, i));
                    right.push_back(h.audio.getSample(1, i));
                }
            }
        };
        auto field = [](const juce::var& value, const char* name) {
            return value.isObject() ? value.getDynamicObject()->getProperty(name) : juce::var{};
        };
        auto author = makeHarness("author");
        pump(*author);
        check(static_cast<bool>(command(*author,
                  R"({"operation":"setParameter","id":"masterGain","value":1})")["ok"]),
              "Sampler Reverb state author gain");
        auto reply = command(*author,
            R"({"operation":"sampler","action":"chainSet","id":0,"order":"B","effect":"reverb","enabled":true,"preset":"hall"})");
        check(static_cast<bool>(reply["ok"]), "Sampler Reverb state author chainSet accepted");
        wait(*author, [&](const juce::var& s) {
            const auto chain = field(s["samplers"][0], "chain");
            const auto reverb = field(chain, "reverb");
            return s["samplers"][0]["signalChain"].toString() == "B"
                && static_cast<bool>(field(reverb, "enabled"))
                && static_cast<int>(field(reverb, "preset")) == 5
                && field(reverb, "room").toString() == "hall";
        }, "Sampler Reverb state author hall commits");
        const auto authorFx = AionSamplerProcessorTestAccess::samplerFx(*author->processor, 0);
        aion::ReverbSettings expectedHall{};
        check(aion::applyReverbPreset(expectedHall, 5), "Sampler Reverb state hall oracle");
        check(authorFx.reverb.preset == 5 && authorFx.reverb.convolutionPreset == 5
                  && authorFx.reverb.room == expectedHall.room
                  && authorFx.reverb.values == expectedHall.values
                  && aion::validReverbSettings(authorFx.reverb),
              "Sampler Reverb state author reverb canonical");
        check(static_cast<bool>(loadTone(*author)["ok"]), "Sampler Reverb state author loads tone");
        wait(*author, [](const juce::var& s) {
            return static_cast<bool>(s["samplers"][0]["hasClip"]);
        }, "Sampler Reverb state author clip adopted");
        for (unsigned n = 0; n < 8; ++n) pump(*author);
        check(static_cast<bool>(command(*author, R"({"operation":"sampler","action":"play","id":0})")["ok"]),
              "Sampler Reverb state author plays");
        std::vector<float> authorLeft, authorRight;
        capturePcm(*author, authorLeft, authorRight);
        double authorEnergy = 0;
        for (std::size_t i = 0; i < authorLeft.size(); ++i) {
            authorEnergy += std::abs(static_cast<double>(authorLeft[i]))
                + std::abs(static_cast<double>(authorRight[i]));
        }
        check(authorEnergy > 1e-6, "Sampler Reverb state author renders nonzero PCM");
        juce::MemoryBlock namedState;
        author->processor->getStateInformation(namedState);
        check(namedState.getSize() > 0, "Sampler Reverb named state saved");

        auto restored = makeHarness("restored");
        restored->processor->setStateInformation(namedState.getData(), static_cast<int>(namedState.getSize()));
        pump(*restored);
        const auto restoredFx = AionSamplerProcessorTestAccess::samplerFx(*restored->processor, 0);
        check(restoredFx.chain.text() == "B" && restoredFx.reverb == authorFx.reverb
                  && aion::validReverbSettings(restoredFx.reverb)
                  && restoredFx.reverb.preset == 5 && restoredFx.reverb.convolutionPreset == 5
                  && restoredFx.reverb.room == expectedHall.room,
              "Named sampler Reverb host state restores exact settings");
        check(static_cast<bool>(loadTone(*restored)["ok"]), "Sampler Reverb restored loads tone");
        wait(*restored, [](const juce::var& s) {
            return static_cast<bool>(s["samplers"][0]["hasClip"]);
        }, "Sampler Reverb restored clip adopted");
        for (unsigned n = 0; n < 8; ++n) pump(*restored);
        check(static_cast<bool>(command(*restored, R"({"operation":"sampler","action":"play","id":0})")["ok"]),
              "Sampler Reverb restored plays");
        std::vector<float> restoredLeft, restoredRight;
        capturePcm(*restored, restoredLeft, restoredRight);
        double maxDiff = 0;
        check(restoredLeft.size() == authorLeft.size() && restoredRight.size() == authorRight.size(),
              "Sampler Reverb host restore PCM length");
        for (std::size_t i = 0; i < authorLeft.size() && i < restoredLeft.size(); ++i) {
            maxDiff = std::max(maxDiff, static_cast<double>(std::abs(authorLeft[i] - restoredLeft[i])));
            maxDiff = std::max(maxDiff, static_cast<double>(std::abs(authorRight[i] - restoredRight[i])));
        }
        check(maxDiff < 1e-7, "Named sampler Reverb host restore preserves PCM behavior");

        auto stateXml = author->processor->getXmlFromBinary(
            namedState.getData(), static_cast<int>(namedState.getSize()));
        check(stateXml != nullptr, "Sampler Reverb named state is XML");
        auto stateTree = juce::ValueTree::fromXml(*stateXml);
        auto findChain = [](juce::ValueTree tree) {
            auto rootTree = tree.getChildWithName("SamplerState");
            for (int i = 0; i < rootTree.getNumChildren(); ++i) {
                auto sampler = rootTree.getChild(i);
                if (sampler.hasType("Sampler") && static_cast<int>(sampler.getProperty("id")) == 0)
                    return sampler.getChildWithName("Chain");
            }
            return juce::ValueTree{};
        };
        {
            auto chainTree = findChain(stateTree.createCopy());
            check(chainTree.isValid() && chainTree.getProperty("reverbPreset").toString() == "5"
                      && chainTree.getProperty("reverbRoom").toString() == "hall",
                  "Sampler Reverb named state records preset and room");
        }
        auto installState = [&](juce::ValueTree tree, const char* why) {
            juce::MemoryBlock block;
            author->processor->copyXmlToBinary(*tree.createXml(), block);
            const auto before = snapshot(*restored);
            restored->processor->setStateInformation(block.getData(), static_cast<int>(block.getSize()));
            for (unsigned n = 0; n < 4; ++n) pump(*restored);
            const auto after = snapshot(*restored);
            check(juce::JSON::toString(before["samplers"][0]["chain"], false)
                      == juce::JSON::toString(after["samplers"][0]["chain"], false)
                      && before["samplers"][0]["chainRevision"].toString()
                          == after["samplers"][0]["chainRevision"].toString(),
                  why);
        };
        auto valuesMismatch = stateTree.createCopy();
        findChain(valuesMismatch).setProperty("reverb", "1 0.4 2.5 1.8 5500 0.04", nullptr);
        installState(valuesMismatch, "Sampler Reverb state rejects preset/value mismatch atomically");
        auto roomMismatch = stateTree.createCopy();
        findChain(roomMismatch).setProperty("reverbRoom", "studio", nullptr);
        installState(roomMismatch, "Sampler Reverb state rejects preset/room mismatch atomically");
        auto presetMismatch = stateTree.createCopy();
        findChain(presetMismatch).setProperty("reverbPreset", 18, nullptr);
        installState(presetMismatch, "Sampler Reverb state rejects out-of-range preset atomically");
        auto unknownRoom = stateTree.createCopy();
        findChain(unknownRoom).setProperty("reverbRoom", "bogus", nullptr);
        installState(unknownRoom, "Sampler Reverb state rejects unknown room atomically");

        // Custom preset=0 roundtrip preserves exact settings and serialized room.
        reply = command(*author,
            R"({"operation":"sampler","action":"chainSet","id":0,"effect":"reverb","values":[1,0.4,2.5,1.8,5300,0.02]})");
        check(static_cast<bool>(reply["ok"]), "Sampler Reverb custom edit for state roundtrip");
        const auto customFx = AionSamplerProcessorTestAccess::samplerFx(*author->processor, 0);
        check(customFx.reverb.preset == 0 && customFx.reverb.convolutionPreset == 0
                  && customFx.reverb.room == expectedHall.room
                  && aion::validReverbSettings(customFx.reverb),
              "Sampler Reverb custom edit canonical before state save");
        juce::MemoryBlock customState;
        author->processor->getStateInformation(customState);
        auto customRestored = makeHarness("custom-restored");
        customRestored->processor->setStateInformation(customState.getData(),
            static_cast<int>(customState.getSize()));
        pump(*customRestored);
        const auto customRestoredFx = AionSamplerProcessorTestAccess::samplerFx(*customRestored->processor, 0);
        check(customRestoredFx.reverb == customFx.reverb
                  && customRestoredFx.reverb.preset == 0
                  && customRestoredFx.reverb.convolutionPreset == 0
                  && customRestoredFx.reverb.room == expectedHall.room,
              "Sampler Reverb custom preset=0 state roundtrip preserves exact settings");
        auto legacyCustomXml = author->processor->getXmlFromBinary(
            customState.getData(), static_cast<int>(customState.getSize()));
        check(legacyCustomXml != nullptr, "Sampler Reverb custom state is XML");
        auto legacyCustomTree = juce::ValueTree::fromXml(*legacyCustomXml);
        findChain(legacyCustomTree).removeProperty("reverbRoom", nullptr);
        juce::MemoryBlock legacyCustomState;
        author->processor->copyXmlToBinary(*legacyCustomTree.createXml(), legacyCustomState);
        auto legacyRestored = makeHarness("legacy-custom");
        legacyRestored->processor->setStateInformation(legacyCustomState.getData(),
            static_cast<int>(legacyCustomState.getSize()));
        pump(*legacyRestored);
        const auto legacyFx = AionSamplerProcessorTestAccess::samplerFx(*legacyRestored->processor, 0);
        check(legacyFx.reverb.preset == 0 && legacyFx.reverb.convolutionPreset == 0
                  && legacyFx.reverb.room == aion::ReverbRoom::studio
                  && legacyFx.reverb.values == customFx.reverb.values
                  && aion::validReverbSettings(legacyFx.reverb),
              "Legacy custom sampler Reverb state without room loads studio default");
    }
    // Prepare-time activation after host restore-before-prepare and after a
    // reprepare. Every shared sampler effect must be active on the first
    // callback after prepare/reprepare without a revision bump; DRY stays the
    // exact source bus and empty/disabled chains remain identical.
    {
        const auto fxRoot = root.getChildFile("sampler-fx-prepare");
        check(fxRoot.createDirectory().wasOk(), "Sampler FX prepare fixture directory");
        const std::vector<float> sourceLeft = {
            0.125f, -0.375f, 0.75f, 0.0625f, -0.5f, 0.25f, -0.125f, 0.375f,
            0.5f, -0.25f, 0.0625f, -0.75f, 0.25f, 0.125f, -0.375f, 0.5f};
        const std::vector<float> sourceRight = {
            -0.25f, 0.5f, -0.0625f, 0.375f, 0.125f, -0.75f, 0.0625f, -0.25f,
            0.375f, -0.125f, 0.5f, 0.0625f, -0.375f, 0.25f, -0.5f, 0.125f};
        struct ChainCase {
            const char* label;
            char code;
            const char* effect;
        };
        const std::array<ChainCase, 5> chainCases{{
            {"Delay D", 'D', "delay"},
            {"Reverb B", 'B', "reverb"},
            {"Dusk K", 'K', "dusk"},
            {"ZigZ Z", 'Z', "zigZ"},
            {"Griz G", 'G', "griz"}}};
        auto fieldValue = [](const juce::var& value, const char* name) {
            return value.isObject() ? value.getDynamicObject()->getProperty(name) : juce::var{};
        };
        for (std::size_t caseIndex = 0; caseIndex < chainCases.size(); ++caseIndex) {
            const auto& test = chainCases[caseIndex];
            const auto caseDir = fxRoot.getChildFile(
                juce::String("case-") + juce::String(static_cast<int>(caseIndex)));
            check(caseDir.createDirectory().wasOk(), "Sampler FX case directory");
            const auto order = juce::String::fromUTF8(std::string(1, test.code).c_str());
            auto author = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{}, nullptr, nullptr,
                caseDir.getChildFile("author-recent.json"), caseDir.getChildFile("author-recovery"));
            author->setPlayConfigDetails(2, 2, 8000, block);
            author->prepareToPlay(8000, block);
            juce::AudioBuffer<float> authorAudio(2, block);
            juce::MidiBuffer authorMidi;
            auto authorPump = [&] {
                authorAudio.clear();
                author->processBlock(authorAudio, authorMidi);
                authorMidi.clear();
            };
            authorPump();
            auto authorSnap = [&] {
                return author->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
            };
            auto authorReq = [&](juce::var request) {
                const auto current = authorSnap();
                request.getDynamicObject()->setProperty("generation", current["generation"]);
                request.getDynamicObject()->setProperty("expiresAt",
                    static_cast<double>(juce::Time::currentTimeMillis() + 4000));
                return author->request({request});
            };
            auto chainSet = [&](int id, bool active) {
                auto* object = new juce::DynamicObject();
                object->setProperty("operation", "sampler");
                object->setProperty("action", "chainSet");
                object->setProperty("id", id);
                object->setProperty("order", order);
                if (active) {
                    object->setProperty("effect", juce::String::fromUTF8(test.effect));
                    object->setProperty("enabled", true);
                    if (std::string_view(test.effect) == "delay") {
                        juce::Array<juce::var> values;
                        for (const double value : {0.05, 4.0, 3000.0, 0.4, 0.0, 0.8, 0.0})
                            values.add(value);
                        object->setProperty("values", values);
                        object->setProperty("repeatMode", "feedback");
                        object->setProperty("repeatCount", 1);
                    } else if (std::string_view(test.effect) == "reverb") {
                        juce::Array<juce::var> values;
                        for (const double value : {1.0, 0.35, 0.5, 1.8, 20000.0, 0.0})
                            values.add(value);
                        object->setProperty("values", values);
                    }
                }
                return authorReq(juce::var(object));
            };
            auto reply = chainSet(0, true);
            check(static_cast<bool>(reply["ok"]),
                  (std::string(test.label) + " restored active chain authored").c_str());
            reply = chainSet(1, false); // same letter, effect disabled
            check(static_cast<bool>(reply["ok"]),
                  (std::string(test.label) + " disabled same-letter bypass chain authored").c_str());
            bool committed = false;
            for (unsigned n = 0; n < 1200; ++n) {
                const auto state = authorSnap()["samplers"][0];
                const auto effectState = fieldValue(state["chain"], test.effect);
                if (state["signalChain"].toString() == order
                    && static_cast<bool>(fieldValue(effectState, "enabled"))) {
                    committed = true;
                    break;
                }
                authorPump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(committed, (std::string(test.label) + " authored chain commits").c_str());
            juce::MemoryBlock savedState;
            author->getStateInformation(savedState);
            author.reset();

            auto restored = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{}, nullptr, nullptr,
                caseDir.getChildFile("restore-recent.json"), caseDir.getChildFile("restore-recovery"));
            restored->setPlayConfigDetails(2, 2, 8000, block);
            restored->setStateInformation(savedState.getData(), static_cast<int>(savedState.getSize()));
            restored->prepareToPlay(8000, block);
            juce::AudioBuffer<float> flush(2, 0);
            juce::MidiBuffer restoredMidi;
            auto measure = [&](const char* phase, bool reprepare) {
                if (reprepare) restored->prepareToPlay(8000, block);
                restored->processBlock(flush, restoredMidi);
                restoredMidi.clear();
                auto& bank = AionSamplerProcessorTestAccess::samplerBank(*restored);
                for (unsigned track = 0; track < 3; ++track) {
                    if (!reprepare) {
                        std::uint64_t id = 0;
                        check(bank.loadClip(track, std::vector<float>(sourceLeft),
                                            std::vector<float>(sourceRight), 8000.0, id),
                              (std::string(test.label) + " restored " + phase + " clip loads").c_str());
                    }
                    check(bank.control(aion::SamplerCommandType::play, track),
                          (std::string(test.label) + " restored " + phase + " play admitted").c_str());
                }
                std::array<float, aion::samplerCapacity> dryL{}, dryR{}, wetL{}, wetR{};
                double dryEnergy = 0, wetEnergy = 0, diff = 0, bypassDiff = 0, sourceError = 0;
                float peak = 0;
                bool finite = true;
                const std::uint64_t frames = 48u * static_cast<std::uint64_t>(block);
                for (std::uint64_t n = 0; n < frames; ++n) {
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
                const std::string prefix = std::string("Sampler FX restore ") + test.label + " " + phase;
                check(finite && peak < 16.0f, (prefix + " finite bounded output").c_str());
                check(sourceError < 1e-7, (prefix + " DRY remains exact source bus").c_str());
                check(dryEnergy > 1e-6 && wetEnergy > 1e-6, (prefix + " stems stay audible").c_str());
                check(diff > 1e-4, (prefix + " effect changes sampler WET").c_str());
                check(bypassDiff < 1e-7, (prefix + " empty/disabled chains stay identical").c_str());
            };
            measure("restore-before-prepare", false);
            measure("reprepare", true);
        }
    }
    // Restored sampler FX revisions must come from the live monotonic counter:
    // a second restore with a different chain must apply to actual SamplerBank
    // WET audio instead of colliding with the revision already in the audio
    // owner and silently keeping the first chain.
    {
        const std::vector<float> sourceLeft = {
            0.125f, -0.375f, 0.75f, 0.0625f, -0.5f, 0.25f, -0.125f, 0.375f,
            0.5f, -0.25f, 0.0625f, -0.75f, 0.25f, 0.125f, -0.375f, 0.5f};
        const std::vector<float> sourceRight = {
            -0.25f, 0.5f, -0.0625f, 0.375f, 0.125f, -0.75f, 0.0625f, -0.25f,
            0.375f, -0.125f, 0.5f, 0.0625f, -0.375f, 0.25f, -0.5f, 0.125f};
        const auto revRoot = root.getChildFile("sampler-fx-revisions");
        check(revRoot.createDirectory().wasOk(), "Sampler FX revision fixture directory");
        auto author = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{}, nullptr, nullptr,
            revRoot.getChildFile("author-recent.json"), revRoot.getChildFile("author-recovery"));
        author->setPlayConfigDetails(2, 2, 8000, block);
        author->prepareToPlay(8000, block);
        juce::AudioBuffer<float> authorAudio(2, block);
        juce::MidiBuffer authorMidi;
        auto authorPump = [&] {
            authorAudio.clear(); authorMidi.clear();
            author->processBlock(authorAudio, authorMidi);
        };
        authorPump();
        auto authorSnap = [&] {
            return author->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
        };
        auto authorReq = [&](juce::var request) {
            const auto current = authorSnap();
            request.getDynamicObject()->setProperty("generation", current["generation"]);
            request.getDynamicObject()->setProperty("expiresAt",
                static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return author->request({request});
        };
        auto reply = authorReq(juce::JSON::parse(
            R"({"operation":"sampler","action":"chainSet","id":0,"order":"G","effect":"griz","enabled":true})"));
        check(static_cast<bool>(reply["ok"]), "Restore fixture Griz chain authored");
        authorPump();
        juce::MemoryBlock stateGriz;
        author->getStateInformation(stateGriz);
        author.reset();

        auto restoredFx = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{}, nullptr, nullptr,
            revRoot.getChildFile("restore-recent.json"), revRoot.getChildFile("restore-recovery"));
        restoredFx->setPlayConfigDetails(2, 2, 8000, block);
        restoredFx->prepareToPlay(8000, block);
        juce::AudioBuffer<float> flush(2, 0);
        juce::MidiBuffer flushMidi;
        auto applyState = [&](const juce::MemoryBlock& state) {
            restoredFx->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
            restoredFx->processBlock(flush, flushMidi);
            flushMidi.clear();
        };
        juce::MemoryBlock stateEmpty;
        restoredFx->getStateInformation(stateEmpty);
        applyState(stateEmpty);
        applyState(stateGriz);
        {
            juce::AudioBuffer<float> drain(2, block);
            juce::MidiBuffer drainMidi;
            for (unsigned n = 0; n < 4; ++n) {
                drain.clear(); drainMidi.clear();
                restoredFx->processBlock(drain, drainMidi);
            }
        }
        const auto restoredSnapshot = restoredFx->request(
            {juce::JSON::parse(R"({"operation":"snapshot"})")});
        check(restoredSnapshot["samplers"][0]["signalChain"].toString() == "G"
                  && static_cast<bool>(restoredSnapshot["samplers"][0]["chain"]["griz"]["enabled"]),
              "Second successive restore owns the restored Griz chain");
        {
            juce::AudioBuffer<float> controlsDrain(2, block);
            juce::MidiBuffer controlsMidi;
            for (unsigned n = 0; n < 8; ++n) {
                controlsDrain.clear(); controlsMidi.clear();
                restoredFx->processBlock(controlsDrain, controlsMidi);
            }
        }
        auto& bank = AionSamplerProcessorTestAccess::samplerBank(*restoredFx);
        std::uint64_t clipId = 0;
        check(bank.loadClip(0, std::vector<float>(sourceLeft), std::vector<float>(sourceRight),
                            8000.0, clipId), "Restore revision regression clip loads");
        check(bank.control(aion::SamplerCommandType::play, 0), "Restore revision regression plays");
        std::array<float, aion::samplerCapacity> dryL{}, dryR{}, wetL{}, wetR{};
        double dryEnergy = 0, wetEnergy = 0, diff = 0, sourceError = 0;
        float peak = 0;
        bool finite = true;
        const std::uint64_t frames = 48u * static_cast<std::uint64_t>(block);
        for (std::uint64_t n = 0; n < frames; ++n) {
            std::fill(dryL.begin(), dryL.end(), 0.0f);
            std::fill(dryR.begin(), dryR.end(), 0.0f);
            std::fill(wetL.begin(), wetL.end(), 0.0f);
            std::fill(wetR.begin(), wetR.end(), 0.0f);
            const auto mixed = bank.renderWithStems(n, 1u, dryL.data(), dryR.data(),
                                                   wetL.data(), wetR.data());
            const float expectedL = sourceLeft[static_cast<std::size_t>(n) % sourceLeft.size()];
            const float expectedR = sourceRight[static_cast<std::size_t>(n) % sourceRight.size()];
            if (!std::isfinite(mixed.left) || !std::isfinite(mixed.right)
                || !std::isfinite(dryL[0]) || !std::isfinite(dryR[0])
                || !std::isfinite(wetL[0]) || !std::isfinite(wetR[0])) finite = false;
            sourceError += std::abs(dryL[0] - expectedL) + std::abs(dryR[0] - expectedR);
            peak = std::max(peak, std::max(std::abs(dryL[0]), std::abs(wetL[0])));
            dryEnergy += std::abs(dryL[0]) + std::abs(dryR[0]);
            wetEnergy += std::abs(wetL[0]) + std::abs(wetR[0]);
            diff += std::abs(dryL[0] - wetL[0]) + std::abs(dryR[0] - wetR[0]);
        }
        check(finite && peak < 16.0f, "Second restore bounded finite audio");
        check(sourceError < 1e-7, "Second restore DRY stays exact source bus");
        check(dryEnergy > 1e-6 && wetEnergy > 1e-6, "Second restore stems stay audible");
        check(diff > 1e-4, "Second successive restore applies its chain to SamplerBank WET audio");
    }
    // Project adoption uses the same strictly newer revision allocation: two
    // successive project opens with different chains must leave the second
    // chain audible in actual WET output rather than retaining the first.
    {
        const std::vector<float> sourceLeft = {
            0.125f, -0.375f, 0.75f, 0.0625f, -0.5f, 0.25f, -0.125f, 0.375f,
            0.5f, -0.25f, 0.0625f, -0.75f, 0.25f, 0.125f, -0.375f, 0.5f};
        const std::vector<float> sourceRight = {
            -0.25f, 0.5f, -0.0625f, 0.375f, 0.125f, -0.75f, 0.0625f, -0.25f,
            0.375f, -0.125f, 0.5f, 0.0625f, -0.375f, 0.25f, -0.5f, 0.125f};
        const auto projectRoot = root.getChildFile("sampler-fx-project-open");
        check(projectRoot.createDirectory().wasOk(), "Sampler FX project revision fixture directory");
        const auto fixtureWav = aion::encodeWav(sourceLeft, sourceRight, 8000.0, 2,
                                                aion::WavEncoding::float32);
        const auto fixtureFile = projectRoot.getChildFile("fx-revision.wav");
        check(fixtureFile.replaceWithData(fixtureWav.data(), fixtureWav.size()),
              "Project FX revision WAV written");
        auto projectFx = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{}, nullptr, nullptr,
            projectRoot.getChildFile("recent.json"), projectRoot.getChildFile("recovery"));
        projectFx->setPlayConfigDetails(2, 2, 8000, block);
        projectFx->prepareToPlay(8000, block);
        juce::AudioBuffer<float> audio(2, block);
        juce::MidiBuffer midi;
        auto projectPump = [&] {
            audio.clear(); midi.clear();
            projectFx->processBlock(audio, midi);
        };
        projectPump();
        auto projectSnap = [&] {
            return projectFx->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
        };
        auto projectReq = [&](juce::var request) {
            const auto current = projectSnap();
            request.getDynamicObject()->setProperty("generation", current["generation"]);
            request.getDynamicObject()->setProperty("expiresAt",
                static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return projectFx->request({request});
        };
        auto projectWait = [&](auto predicate, const char* why) {
            for (unsigned n = 0; n < 12000; ++n) {
                auto state = projectSnap();
                if (predicate(state)) return state;
                projectPump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(false, why);
            return projectSnap();
        };
        auto saveProject = [&](const juce::File& file) {
            auto* object = new juce::DynamicObject();
            object->setProperty("operation", "project");
            object->setProperty("action", "save");
            object->setProperty("path", file.getFullPathName());
            object->setProperty("overwrite", true);
            object->setProperty("projectName", "Sampler FX Project Revision");
            const auto saved = projectReq(juce::var(object));
            check(static_cast<bool>(saved["ok"]) && static_cast<bool>(saved["queued"]),
                  "FX revision project save admitted");
            projectWait([](const juce::var& value) {
                return value["projectSaveState"].toString() == "saved"
                    && !static_cast<bool>(value["projectSaveBusy"]);
            }, "FX revision project save completes");
        };
        auto openProject = [&](const juce::File& file, const char* why) {
            auto* object = new juce::DynamicObject();
            object->setProperty("operation", "project");
            object->setProperty("action", "open");
            object->setProperty("path", file.getFullPathName());
            object->setProperty("replace", true);
            const auto opened = projectReq(juce::var(object));
            check(static_cast<bool>(opened["ok"]) && static_cast<bool>(opened["queued"]), why);
            projectWait([](const juce::var& value) {
                return value["projectOpenState"].toString() == "opened"
                    && !static_cast<bool>(value["projectOpenBusy"]);
            }, why);
        };
        check(static_cast<bool>(projectReq(
                  juce::JSON::parse(R"({"operation":"sampler","action":"chainReset","id":0})"))["ok"]),
              "Project FX revision empty chain reset");
        const auto emptyProject = projectRoot.getChildFile("empty.aionp");
        saveProject(emptyProject);

        auto reply = projectReq(juce::JSON::parse(
            R"({"operation":"sampler","action":"chainSet","id":0,"order":"G","effect":"griz","enabled":true})"));
        check(static_cast<bool>(reply["ok"]), "Project FX revision Griz chain accepted");
        auto* load = new juce::DynamicObject();
        load->setProperty("operation", "sampler");
        load->setProperty("action", "load");
        load->setProperty("id", 0);
        load->setProperty("path", fixtureFile.getFullPathName());
        check(static_cast<bool>(projectReq(juce::var(load))["ok"]), "Project FX revision fixture loads");
        projectWait([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][0]["hasClip"]);
        }, "Project FX revision fixture adopted");
        const auto grizProject = projectRoot.getChildFile("griz.aionp");
        saveProject(grizProject);

        openProject(emptyProject, "First project open (empty chain) admitted");
        const auto emptyProjectReopened = projectSnap();
        check(emptyProjectReopened["samplers"][0]["signalChain"].toString().isEmpty()
                  && emptyProjectReopened["samplers"][0]["chain"]["order"].toString().isEmpty()
                  && !static_cast<bool>(emptyProjectReopened["samplers"][0]["chain"]["reverse"])
                  && emptyProjectReopened["samplers"][1]["signalChain"].toString() == "QCTFODBKZG",
              "Project roundtrip preserves explicit empty and default sampler chains");
        openProject(grizProject, "Second project open (Griz chain) admitted");
        const auto reopened = projectWait([](const juce::var& value) {
            return static_cast<bool>(value["samplers"][0]["hasClip"])
                && value["samplers"][0]["signalChain"].toString() == "G"
                && static_cast<bool>(value["samplers"][0]["chain"]["griz"]["enabled"])
                && !static_cast<bool>(value["samplers"][0]["playing"]);
        }, "Second project open restores Griz chain and clip");
        check(!static_cast<bool>(reopened["samplers"][0]["playing"]),
              "Project FX revision restore stays stopped");
        for (unsigned n = 0; n < 4; ++n) projectPump();
        auto& bank = AionSamplerProcessorTestAccess::samplerBank(*projectFx);
        check(bank.control(aion::SamplerCommandType::play, 0), "Project FX revision restored clip plays");
        std::array<float, aion::samplerCapacity> dryL{}, dryR{}, wetL{}, wetR{};
        double dryEnergy = 0, wetEnergy = 0, diff = 0, sourceError = 0;
        float peak = 0;
        bool finite = true;
        const std::uint64_t frames = 48u * static_cast<std::uint64_t>(block);
        for (std::uint64_t n = 0; n < frames; ++n) {
            std::fill(dryL.begin(), dryL.end(), 0.0f);
            std::fill(dryR.begin(), dryR.end(), 0.0f);
            std::fill(wetL.begin(), wetL.end(), 0.0f);
            std::fill(wetR.begin(), wetR.end(), 0.0f);
            const auto mixed = bank.renderWithStems(n, 1u, dryL.data(), dryR.data(),
                                                   wetL.data(), wetR.data());
            const float expectedL = sourceLeft[static_cast<std::size_t>(n) % sourceLeft.size()];
            const float expectedR = sourceRight[static_cast<std::size_t>(n) % sourceRight.size()];
            if (!std::isfinite(mixed.left) || !std::isfinite(mixed.right)
                || !std::isfinite(dryL[0]) || !std::isfinite(dryR[0])
                || !std::isfinite(wetL[0]) || !std::isfinite(wetR[0])) finite = false;
            sourceError += std::abs(dryL[0] - expectedL) + std::abs(dryR[0] - expectedR);
            peak = std::max(peak, std::max(std::abs(dryL[0]), std::abs(wetL[0])));
            dryEnergy += std::abs(dryL[0]) + std::abs(dryR[0]);
            wetEnergy += std::abs(wetL[0]) + std::abs(wetR[0]);
            diff += std::abs(dryL[0] - wetL[0]) + std::abs(dryR[0] - wetR[0]);
        }
        check(finite && peak < 16.0f, "Second project open bounded finite audio");
        check(sourceError < 1e-7, "Second project open DRY stays exact source bus");
        check(dryEnergy > 1e-6 && wetEnergy > 1e-6, "Second project open stems stay audible");
        check(diff > 1e-4, "Second successive project open applies its chain to SamplerBank WET audio");

        // Project archive restore with a named sampler Reverb preset preserves
        // the canonical preset/room state and renders wet audio after reopen.
        auto reverbReply = projectReq(juce::JSON::parse(
            R"({"operation":"sampler","action":"chainSet","id":0,"order":"B","effect":"reverb","enabled":true,"preset":"hall"})"));
        check(static_cast<bool>(reverbReply["ok"]), "Project named Reverb chainSet accepted");
        projectWait([](const juce::var& value) {
            const auto reverb = value["samplers"][0]["chain"]["reverb"];
            return value["samplers"][0]["signalChain"].toString() == "B"
                && static_cast<bool>(reverb["enabled"])
                && static_cast<int>(reverb["preset"]) == 5
                && reverb["room"].toString() == "hall";
        }, "Project named Reverb preset commits");
        const auto reverbProject = projectRoot.getChildFile("reverb-hall.aionp");
        saveProject(reverbProject);
        check(static_cast<bool>(projectReq(
                  juce::JSON::parse(R"({"operation":"sampler","action":"chainReset","id":0})"))["ok"]),
              "Project named Reverb chain reset before reopen");
        openProject(reverbProject, "Named Reverb project open admitted");
        projectWait([](const juce::var& value) {
            const auto reverb = value["samplers"][0]["chain"]["reverb"];
            return value["samplers"][0]["signalChain"].toString() == "B"
                && static_cast<bool>(reverb["enabled"])
                && static_cast<int>(reverb["preset"]) == 5
                && reverb["room"].toString() == "hall"
                && static_cast<bool>(value["samplers"][0]["hasClip"]);
        }, "Named Reverb project open restores canonical state");
        const auto projectReverb = AionSamplerProcessorTestAccess::samplerFx(*projectFx, 0).reverb;
        aion::ReverbSettings projectHall{};
        check(aion::applyReverbPreset(projectHall, 5) && projectReverb.preset == 5
                  && projectReverb.convolutionPreset == 5 && projectReverb.room == projectHall.room
                  && projectReverb.values == projectHall.values
                  && aion::validReverbSettings(projectReverb),
              "Named Reverb project open restores exact settings");
        for (unsigned n = 0; n < 4; ++n) projectPump();
        auto& reverbBank = AionSamplerProcessorTestAccess::samplerBank(*projectFx);
        check(reverbBank.control(aion::SamplerCommandType::play, 0), "Named Reverb project clip plays");
        double reverbDry = 0, reverbWet = 0, reverbDiff = 0;
        bool reverbFinite = true;
        float reverbPeak = 0;
        for (std::uint64_t n = 0; n < 48u * static_cast<std::uint64_t>(block); ++n) {
            std::fill(dryL.begin(), dryL.end(), 0.0f);
            std::fill(dryR.begin(), dryR.end(), 0.0f);
            std::fill(wetL.begin(), wetL.end(), 0.0f);
            std::fill(wetR.begin(), wetR.end(), 0.0f);
            const auto mixed = reverbBank.renderWithStems(n, 1u, dryL.data(), dryR.data(),
                                                          wetL.data(), wetR.data());
            if (!std::isfinite(mixed.left) || !std::isfinite(mixed.right)
                || !std::isfinite(dryL[0]) || !std::isfinite(dryR[0])
                || !std::isfinite(wetL[0]) || !std::isfinite(wetR[0])) reverbFinite = false;
            reverbPeak = std::max(reverbPeak, std::max(std::abs(dryL[0]), std::abs(wetL[0])));
            reverbDry += std::abs(dryL[0]) + std::abs(dryR[0]);
            reverbWet += std::abs(wetL[0]) + std::abs(wetR[0]);
            reverbDiff += std::abs(dryL[0] - wetL[0]) + std::abs(dryR[0] - wetR[0]);
        }
        check(reverbFinite && reverbPeak < 16.0f, "Named Reverb project open bounded finite audio");
        check(reverbDry > 1e-6 && reverbWet > 1e-6, "Named Reverb project open stems audible");
        check(reverbDiff > 1e-4, "Named Reverb project open applies Reverb to sampler WET audio");
    }
    p.reset();
    root.deleteRecursively();
    std::cout << "PASS: sampler shared command/state, WAV load/reject, audible playback, "
                 "one-shot/loop, mute/solo/pan, clear ownership, project archive PCM roundtrip "
                 "and versioned roundtrip\n";
    return 0;
}
#endif
