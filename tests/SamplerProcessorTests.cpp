// SPDX-License-Identifier: AGPL-3.0-only
// Focused native sampler command/state/playback coverage through the same
// AionProcessor request path the GUI and CLI use. Embedded into the existing
// production-processor test target so the protected CMake list is unchanged.
#ifdef AION_SAMPLER_PROCESSOR_TESTS_EMBEDDED
#include "core/Wav.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>
#include <vector>

static int samplerProcessorTests(int block) {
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
              && std::abs(double(samplerState(0)["volume"]) - 0.8) < 1e-6,
          "Older state without sampler bank loads reference defaults");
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
    p.reset();
    root.deleteRecursively();
    std::cout << "PASS: sampler shared command/state, WAV load/reject, audible playback, "
                 "one-shot/loop, mute/solo/pan, clear ownership, project archive PCM roundtrip "
                 "and versioned roundtrip\n";
    return 0;
}
#endif
