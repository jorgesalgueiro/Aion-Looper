// SPDX-License-Identifier: AGPL-3.0-only
// REAPER single-loop export slice. Compiled into the existing production
// processor test target because the CMake source list is owner-protected.
#include "core/ReaperProject.h"
#include "core/Wav.h"
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <thread>
#include <vector>

namespace {
std::vector<std::uint8_t> reaperFileBytes(const juce::File& file) {
    juce::FileInputStream input(file);
    loadCheck(input.openedOk(), "REAPER fixture file opens");
    const auto size = input.getTotalLength();
    loadCheck(size >= 0, "REAPER fixture file size");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!bytes.empty())
        loadCheck(input.read(bytes.data(), static_cast<int>(bytes.size()))
            == static_cast<int>(bytes.size()), "REAPER fixture file read");
    return bytes;
}
std::string reaperText(const juce::File& file) {
    const auto bytes = reaperFileBytes(file);
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}
// True only for a complete RPP token at the start of a line. This distinguishes
// the item-scope MUTE token from the track-scope MUTESOLO token, whose name
// starts with the same four characters.
bool hasRppTokenLine(std::string_view text, std::string_view token) {
    std::size_t start = 0;
    while (start < text.size()) {
        const auto end = text.find('\n', start);
        const auto line = text.substr(start, end == std::string_view::npos
            ? std::string_view::npos : end - start);
        const auto first = line.find_first_not_of(" \t");
        if (first != std::string_view::npos
            && line.substr(first, token.size()) == token
            && (line.size() == first + token.size() || line[first + token.size()] == ' '))
            return true;
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return false;
}
// Independent spec text: it deliberately does not call buildProject.
std::string expectedProjectText(std::string_view tempo, std::string_view rate,
                                std::string_view length, std::string_view offset,
                                std::string_view quotedName, std::string_view quotedMedia) {
    std::string text;
    text += "<REAPER_PROJECT 0.1 \"7.0\" 0\n";
    text += "  TEMPO "; text += tempo; text += " 4 4 0\n";
    text += "  SAMPLERATE "; text += rate; text += " 0 0\n";
    text += "  <TRACK\n";
    text += "    NAME "; text += quotedName; text += "\n";
    text += "    <ITEM\n";
    text += "      POSITION 0\n";
    text += "      LENGTH "; text += length; text += "\n";
    text += "      LOOP 1\n";
    text += "      NAME "; text += quotedName; text += "\n";
    text += "      SOFFS "; text += offset; text += "\n";
    text += "      <SOURCE WAVE\n";
    text += "        FILE "; text += quotedMedia; text += "\n";
    text += "      >\n";
    text += "    >\n";
    text += "  >\n";
    text += ">\n";
    return text;
}
struct ExpectedPerformanceTrack {
    std::string quotedName, length, offset, quotedMedia;
    std::string gain = "1", pan = "0", mute = "0", solo = "0";
};
std::string expectedPerformanceProjectText(std::string_view tempo, std::string_view rate,
    const std::vector<ExpectedPerformanceTrack>& tracks) {
    std::string text;
    text += "<REAPER_PROJECT 0.1 \"7.0\" 0\n";
    text += "  TEMPO "; text += tempo; text += " 4 4 0\n";
    text += "  SAMPLERATE "; text += rate; text += " 0 0\n";
    for (const auto& track : tracks) {
        text += "  <TRACK\n";
        text += "    NAME " + track.quotedName + "\n";
        text += "    VOLPAN " + track.gain + " " + track.pan + "\n";
        text += "    MUTESOLO " + track.mute + " " + track.solo + " 0\n";
        text += "    <ITEM\n";
        text += "      POSITION 0\n";
        text += "      LENGTH " + track.length + "\n";
        text += "      LOOP 1\n";
        text += "      NAME " + track.quotedName + "\n";
        text += "      SOFFS " + track.offset + "\n";
        text += "      <SOURCE WAVE\n";
        text += "        FILE " + track.quotedMedia + "\n";
        text += "      >\n";
        text += "    >\n";
        text += "  >\n";
    }
    text += ">\n";
    return text;
}
struct ReaperProcessorFixture {
    juce::File root;
    std::unique_ptr<AionProcessor> processor;
    juce::AudioBuffer<float> audio;
    juce::MidiBuffer midi;
    int block = 64;
    double rate = 44100;
    unsigned pumpCount = 0;
    explicit ReaperProcessorFixture(double sampleRate, int blockSize)
        : root(juce::File::getSpecialLocation(juce::File::tempDirectory)
              .getChildFile("aion-reaper-export-" + juce::Uuid().toString())),
          audio(2, blockSize), block(blockSize), rate(sampleRate) {
        loadCheck(root.createDirectory().wasOk(), "REAPER fixture directory");
        const auto recent = root.getChildFile("recent.json");
        const auto recovery = root.getChildFile("recovery");
        processor = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{}, nullptr, nullptr, recent, recovery);
        processor->setPlayConfigDetails(2, 2, rate, block);
        processor->prepareToPlay(rate, block);
        midi.ensureSize(2048);
        loadCheck(static_cast<bool>(pump()["audioReady"]), "REAPER fixture audio ready");
    }
    ~ReaperProcessorFixture() {
        processor.reset();
        root.deleteRecursively();
    }
    juce::var snapshot() {
        return processor->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
    }
    juce::var pump() {
        audio.clear();
        const auto before = operations;
        watching = true;
        processor->processBlock(audio, midi);
        watching = false;
        loadCheck(operations == before, "REAPER export callback performs no heap new/delete");
        ++pumpCount;
        return snapshot();
    }
    juce::var send(juce::var request) {
        auto* object = request.getDynamicObject();
        loadCheck(object != nullptr, "REAPER request object");
        if (!object->hasProperty("generation"))
            object->setProperty("generation", snapshot()["generation"]);
        if (!object->hasProperty("expiresAt"))
            object->setProperty("expiresAt",
                static_cast<double>(juce::Time::currentTimeMillis() + 4000));
        return processor->request({request});
    }
    juce::var waitFor(std::function<bool(const juce::var&)> predicate, const char* why) {
        for (unsigned n = 0; n < 12000; ++n) {
            auto state = pump();
            if (predicate(state)) return state;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::cerr << why << " reaperExportState='"
                  << snapshot()["reaperExportState"].toString().toRawUTF8()
                  << "' status='" << snapshot()["reaperExportStatus"].toString().toRawUTF8()
                  << "'\n";
        loadCheck(false, why);
        return {};
    }
    void load(unsigned track, const juce::File& file, const char* why) {
        const auto state = snapshot();
        const auto reply = send(object({{"operation", "loadLoop"},
            {"track", static_cast<int>(track)}, {"path", file.getFullPathName()},
            {"clearEpoch", state["tracks"][track]["clearEpoch"]}}));
        if (!(reply["ok"] && reply["queued"]))
            std::cerr << "load admission error='" << reply["error"].toString().toRawUTF8() << "'\n";
        loadCheck(reply["ok"] && reply["queued"], why);
        for (unsigned n = 0; n < 12000; ++n) {
            const auto observed = pump();
            if (!static_cast<bool>(observed["loadBusy"])
                && static_cast<int>(observed["tracks"][track]["length"]) > 0) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::cerr << "loadStatus='" << snapshot()["loadStatus"].toString().toRawUTF8()
                  << "' loadBusy='" << snapshot()["loadBusy"].toString().toRawUTF8()
                  << "' state='" << snapshot()["tracks"][track]["state"].toString().toRawUTF8()
                  << "'\n";
        loadCheck(false, why);
    }
    void rename(unsigned track, const juce::String& name, const char* why) {
        loadCheck(send(object({{"operation", "renameLoop"}, {"track", static_cast<int>(track)},
            {"name", name}}))["ok"], why);
    }
    void tempo(double bpm, const char* why) {
        const auto reply = send(object({{"operation", "setParameter"}, {"id", "syncBpm"},
            {"value", bpm}}));
        if (!reply["ok"]) std::cerr << "tempo error='" << reply["error"].toString().toRawUTF8() << "'\n";
        loadCheck(reply["ok"], why);
        waitFor([&](const juce::var& state) {
            return std::abs(static_cast<double>(state["syncBpm"]) - bpm) < 1e-9;
        }, why);
    }
    void startDelay(unsigned track, double value, const char* why) {
        loadCheck(send(object({{"operation", "loop"}, {"track", static_cast<int>(track)},
            {"action", "startDelay"}, {"value", value}}))["ok"], why);
        waitFor([&](const juce::var& state) {
            return std::abs(static_cast<double>(state["tracks"][track]["startDelay"]) - value) < 1e-9;
        }, why);
    }
    void mixer(unsigned track, const char* action, double value, const char* why) {
        loadCheck(send(object({{"operation", "loop"}, {"track", static_cast<int>(track)},
            {"action", action}, {"value", value}}))["ok"], why);
        waitFor([&](const juce::var& state) {
            return std::abs(static_cast<double>(state["tracks"][track][action]) - value) < 1e-6;
        }, why);
    }
    void muted(unsigned track, bool value, const char* why) {
        loadCheck(send(object({{"operation", "loop"}, {"track", static_cast<int>(track)},
            {"action", "mute"}, {"value", value ? 1 : 0}}))["ok"], why);
        waitFor([&](const juce::var& state) {
            return static_cast<bool>(state["tracks"][track]["muted"]) == value;
        }, why);
    }
    void soloed(unsigned track, bool value, const char* why) {
        loadCheck(send(object({{"operation", "loop"}, {"track", static_cast<int>(track)},
            {"action", "solo"}, {"value", value ? 1 : 0}}))["ok"], why);
        waitFor([&](const juce::var& state) {
            return static_cast<bool>(state["tracks"][track]["solo"]) == value;
        }, why);
    }
    juce::var exportTo(unsigned track, const juce::File& output, const char* why) {
        return send(object({{"operation", "reaperExport"}, {"track", static_cast<int>(track)},
            {"output", output.getFullPathName()}}));
    }
    juce::var exportPerformance(const juce::File& output) {
        return send(object({{"operation", "reaperExportPerformance"},
            {"output", output.getFullPathName()}}));
    }
    juce::var waitExport(const juce::var& reply, const char* why) {
        const auto wanted = static_cast<int>(reply["requestId"]);
        return waitFor([&](const juce::var& state) {
            return static_cast<int>(state["reaperExportRequest"]) == wanted
                && !static_cast<bool>(state["reaperExportBusy"]);
        }, why);
    }
};
std::vector<std::uint8_t> reaperWav(unsigned channels, std::uint32_t sampleRate,
                                    const std::vector<std::int16_t>& samples) {
    return wav(channels, sampleRate, samples);
}
constexpr int reaperStaleFrames = 4410;
void loadReaperStaleFixture(ReaperProcessorFixture& fixture) {
    const juce::File input = fixture.root.getChildFile("stale-input.wav");
    std::vector<std::int16_t> samples;
    samples.reserve(reaperStaleFrames * 2);
    for (int i = 0; i < reaperStaleFrames; ++i) {
        samples.push_back(static_cast<std::int16_t>((i * 41) % 12000 - 6000));
        samples.push_back(static_cast<std::int16_t>((i * 67) % 10000 - 5000));
    }
    writeFile(input, reaperWav(2, 44100, samples));
    fixture.load(0, input, "stale REAPER fixture load");
    fixture.rename(0, "Stale Take", "stale REAPER fixture rename");
    fixture.tempo(60, "stale REAPER fixture tempo");
}
// Completion-time stale changes are applied after the bounded encoder output is
// ready but before the owner validates it. This is the exact race the admission
// snapshot must refuse rather than publish a project for an outdated loop.
void reaperExportStaleTests(int block) {
    const auto runStale = [&](const char* label,
            const std::function<void(ReaperProcessorFixture&)>& mutate,
            const char* expected) {
        ReaperProcessorFixture fixture(44100, block);
        loadReaperStaleFixture(fixture);
        const auto output = fixture.root.getChildFile(juce::String("stale-") + label);
        loadCheck(output.createDirectory().wasOk(), "stale REAPER output directory");
        fixture.processor->pauseReaperExportCompletionForTest(true);
        const auto reply = fixture.exportTo(0, output, "stale REAPER export admission");
        loadCheck(reply["ok"] && reply["queued"], "stale REAPER export queued");
        fixture.waitFor([&](const juce::var&) {
            return fixture.processor->reaperExportCompletionPausedForTest();
        }, "stale REAPER export completion paused");
        mutate(fixture);
        fixture.processor->pauseReaperExportCompletionForTest(false);
        const auto state = fixture.waitExport(reply, "stale REAPER export completion");
        loadCheck(state["reaperExportState"].toString() == "failed",
            (juce::String("stale REAPER export refused: ") + label).toRawUTF8());
        const auto status = state["reaperExportStatus"].toString();
        loadCheck(status.containsIgnoreCase(expected),
            (juce::String("stale REAPER status names ") + label + ": " + status).toRawUTF8());
        loadCheck(output.findChildFiles(juce::File::findFiles, false).isEmpty(),
            "stale REAPER export leaves no project or media");
    };
    runStale("generation", [](ReaperProcessorFixture& fixture) {
        fixture.processor->setPlayConfigDetails(2, 2, 48000, fixture.block);
        fixture.processor->prepareToPlay(48000, fixture.block);
    }, "audio configuration changed");
    runStale("waveform", [](ReaperProcessorFixture& fixture) {
        const auto before = static_cast<juce::int64>(
            fixture.snapshot()["tracks"][0]["waveformId"]);
        loadCheck(fixture.send(object({{"operation", "loop"}, {"track", 0},
            {"action", "normalize"}}))["ok"],
            "stale REAPER normalize admission");
        fixture.waitFor([&](const juce::var& state) {
            return state["tracks"][0]["state"].toString() == "stopped"
                && static_cast<juce::int64>(state["tracks"][0]["waveformId"]) != before;
        }, "stale REAPER normalize changes the waveform identity");
    }, "loop changed during export");
    runStale("name", [](ReaperProcessorFixture& fixture) {
        fixture.rename(0, "Renamed During Export", "stale REAPER rename");
    }, "loop name changed");
    runStale("tempo", [](ReaperProcessorFixture& fixture) {
        loadCheck(fixture.send(object({{"operation", "setParameter"}, {"id", "syncBpm"},
            {"value", 90}}))["ok"], "stale REAPER tempo admission");
        fixture.waitFor([](const juce::var& state) {
            return std::abs(static_cast<double>(state["syncBpm"]) - 90) < 1e-9;
        }, "stale REAPER tempo applied");
    }, "session tempo changed");
    runStale("sample-rate", [](ReaperProcessorFixture& fixture) {
        // A real rate change also advances the audio generation and is refused
        // there; this seam isolates the independent captured-rate guard.
        fixture.processor->setReaperExportExpectedRateForTest(48000);
    }, "session sample rate changed");
}
void reaperExportWriteFailureTests(int block) {
    const auto runFailure = [&](const char* label, AionProcessor::ReaperExportInjectedFailure failure,
            const char* expected, const std::function<void(const juce::File&)>& verify) {
        ReaperProcessorFixture fixture(44100, block);
        loadReaperStaleFixture(fixture);
        const auto output = fixture.root.getChildFile(juce::String("fail-") + label);
        loadCheck(output.createDirectory().wasOk(), "failed REAPER output directory");
        fixture.processor->injectReaperExportFailureForTest(failure);
        const auto reply = fixture.exportTo(0, output, "failed REAPER export admission");
        loadCheck(reply["ok"] && reply["queued"], "failed REAPER export queued");
        const auto state = fixture.waitExport(reply, "failed REAPER export completion");
        loadCheck(state["reaperExportState"].toString() == "failed",
            (juce::String("injected REAPER failure refused: ") + label).toRawUTF8());
        const auto status = state["reaperExportStatus"].toString();
        loadCheck(status.containsIgnoreCase(expected),
            (juce::String("injected REAPER status names ") + label + ": " + status).toRawUTF8());
        loadCheck(!static_cast<bool>(state["reaperExportBusy"]),
            "injected REAPER failure returns the exporter to idle");
        // The writer publishes its terminal status just before its temporary
        // files unwind. Wait for that bounded worker cleanup before inspecting
        // the destination so this fixture never races the destructor.
        bool temporariesGone = false;
        for (unsigned n = 0; n < 2000 && !temporariesGone; ++n) {
            temporariesGone = output.findChildFiles(
                juce::File::findFiles, false, "*_temp*").isEmpty();
            if (!temporariesGone) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(temporariesGone, "failed REAPER export temporary-file cleanup");
        verify(output);
    };
    runFailure("media-write", AionProcessor::ReaperExportInjectedFailure::mediaWrite,
        "could not write the media file", [](const juce::File& output) {
            loadCheck(!output.getChildFile("loop-01-Stale_Take.rpp").existsAsFile()
                && !output.getChildFile("loop-01-Stale_Take.wav").existsAsFile(),
                "media write failure leaves no project or media");
        });
    runFailure("project-write", AionProcessor::ReaperExportInjectedFailure::projectWrite,
        "could not write the project file", [](const juce::File& output) {
            loadCheck(!output.getChildFile("loop-01-Stale_Take.rpp").existsAsFile()
                && !output.getChildFile("loop-01-Stale_Take.wav").existsAsFile(),
                "project write failure leaves no project or media");
        });
    runFailure("destination-appears", AionProcessor::ReaperExportInjectedFailure::destinationAppears,
        "destination appeared during export", [](const juce::File& output) {
            const auto media = output.getChildFile("loop-01-Stale_Take.wav");
            loadCheck(reaperText(media) == "competing export destination",
                "competing media is not overwritten");
            loadCheck(!output.getChildFile("loop-01-Stale_Take.rpp").existsAsFile(),
                "destination race publishes no project");
            loadCheck(media.deleteFile(), "destination race fixture cleanup");
        });
    runFailure("project-publish", AionProcessor::ReaperExportInjectedFailure::projectPublish,
        "could not publish the project file", [](const juce::File& output) {
            loadCheck(!output.getChildFile("loop-01-Stale_Take.rpp").existsAsFile()
                && !output.getChildFile("loop-01-Stale_Take.wav").existsAsFile(),
                "failed project publish removes its media");
        });
    runFailure("media-cleanup", AionProcessor::ReaperExportInjectedFailure::mediaCleanup,
        "could not publish the project file", [](const juce::File& output) {
            const auto media = output.getChildFile("loop-01-Stale_Take.wav");
            loadCheck(!output.getChildFile("loop-01-Stale_Take.rpp").existsAsFile(),
                "cleanup failure publishes no project");
#if JUCE_WINDOWS
            loadCheck(media.existsAsFile(), "read-only media survives cleanup failure");
            media.setReadOnly(false);
            loadCheck(media.deleteFile(), "cleanup failure fixture cleanup");
#else
            loadCheck(!media.existsAsFile(), "POSIX cleanup removes the media");
#endif
        });
}
std::vector<std::uint8_t> performanceWavFile(const juce::File& file, int frames,
                                             int sampleRate, int seed) {
    std::vector<std::int16_t> samples;
    samples.reserve(static_cast<std::size_t>(frames) * 2);
    for (int i = 0; i < frames; ++i) {
        samples.push_back(static_cast<std::int16_t>((i * seed) % 20000 - 10000));
        samples.push_back(static_cast<std::int16_t>(-((i * (seed + 7)) % 18000) + 9000));
    }
    const auto bytes = reaperWav(2, static_cast<std::uint32_t>(sampleRate), samples);
    writeFile(file, bytes);
    return bytes;
}
bool noPerformanceFiles(const juce::File& output) {
    return output.findChildFiles(juce::File::findFiles, false).isEmpty();
}
void waitForNoReaperTemporaries(const juce::File& output, const char* why) {
    bool gone = false;
    for (unsigned n = 0; n < 2000 && !gone; ++n) {
        gone = output.findChildFiles(juce::File::findFiles, false, "*_temp*").isEmpty();
        if (!gone) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(gone, why);
}
void reaperPerformanceExportTests(int block) {
    // Three committed loops in non-adjacent slots: names, order, lengths and
    // all three Start phases must survive into one project and three media files.
    ReaperProcessorFixture fixture(44100, block);
    const auto output = fixture.root.getChildFile("performance-out");
    loadCheck(output.createDirectory().wasOk(), "performance output directory");
    const auto input0 = fixture.root.getChildFile("performance-0.wav");
    const auto input2 = fixture.root.getChildFile("performance-2.wav");
    const auto input5 = fixture.root.getChildFile("performance-5.wav");
    const auto bytes0 = performanceWavFile(input0, 4410, 44100, 37);
    const auto bytes2 = performanceWavFile(input2, 2205, 44100, 53);
    const auto bytes5 = performanceWavFile(input5, 8820, 44100, 71);
    fixture.load(0, input0, "performance fixture load 1");
    fixture.load(2, input2, "performance fixture load 3");
    fixture.load(5, input5, "performance fixture load 6");
    const juce::String name0 = juce::String::fromUTF8("Alpha \"One\" \\ X");
    const juce::String name2 = juce::String::fromUTF8("Bater\xC3\xAD" "a \xF0\x9F\x8E\xB5");
    const juce::String name5 = "Slot 6";
    fixture.rename(0, name0, "performance fixture rename 1");
    fixture.rename(2, name2, "performance fixture rename 3");
    fixture.rename(5, name5, "performance fixture rename 6");
    fixture.tempo(90, "performance fixture tempo");
    fixture.startDelay(0, 0, "performance fixture phase 1");
    fixture.startDelay(2, 0.25, "performance fixture phase 3");
    fixture.startDelay(5, 1, "performance fixture phase 6");
    fixture.mixer(2, "volume", 0, "performance fixture zero volume");
    fixture.mixer(2, "pan", 0, "performance fixture pan left");
    fixture.muted(2, true, "performance fixture mute");
    fixture.mixer(5, "volume", 2, "performance fixture full volume");
    fixture.mixer(5, "pan", 10, "performance fixture pan right");
    fixture.soloed(5, true, "performance fixture solo");
    const auto before = fixture.snapshot();
    const auto reply = fixture.exportPerformance(output);
    loadCheck(reply["ok"] && reply["queued"], "performance export queued");
    const auto state = fixture.waitExport(reply, "performance export completion");
    if (state["reaperExportState"].toString() != "saved")
        std::cerr << "performance export state='" << state["reaperExportState"].toString().toRawUTF8()
                  << "' status='" << state["reaperExportStatus"].toString().toRawUTF8() << "'\n";
    loadCheck(state["reaperExportState"].toString() == "saved", "performance export saved");
    const auto project = output.getChildFile("performance.rpp");
    const auto media0 = output.getChildFile("loop-01-Alpha_One_X.wav");
    const auto media2 = output.getChildFile("loop-03-Bater_a.wav");
    const auto media5 = output.getChildFile("loop-06-Slot_6.wav");
    loadCheck(project.existsAsFile() && media0.existsAsFile() && media2.existsAsFile()
        && media5.existsAsFile(), "performance project and per-track media exist");
    std::vector<ExpectedPerformanceTrack> expected{
        {"'Alpha \"One\" \\ X'", "0.1", "0", "\"loop-01-Alpha_One_X.wav\"", "1", "0", "0"},
        {"\"Bater\xC3\xAD" "a \xF0\x9F\x8E\xB5\"", "0.05", "0.012494331",
            "\"loop-03-Bater_a.wav\"", "0", "-1", "1"},
        {"\"Slot 6\"", "0.2", "0.2", "\"loop-06-Slot_6.wav\"", "2", "1", "0", "1"}};
    const auto performanceText = reaperText(project);
    loadCheck(performanceText == expectedPerformanceProjectText("90", "44100", expected),
        "performance exact project text, names, order and phases");
    loadCheck(!hasRppTokenLine(performanceText, "MUTE"),
        "performance export never writes a track-scope MUTE token");
    loadCheck(performanceText.find("    MUTESOLO 1 0 0\n") != std::string::npos,
        "performance export writes the muted track as MUTESOLO 1");
    loadCheck(performanceText.find("    MUTESOLO 0 0 0\n") != std::string::npos,
        "performance export writes unmuted tracks as MUTESOLO 0");
    loadCheck(performanceText.find("    MUTESOLO 0 1 0\n") != std::string::npos,
        "performance export writes the soloed track as MUTESOLO solo 1");
    const auto checkMedia = [&](const juce::File& file, const std::vector<std::uint8_t>& input,
            const char* why) {
        aion::WavData decoded;
        loadCheck(aion::decodeWavPcm16({input.data(), input.size()}, 44100, 44100, decoded)
            == aion::WavDecodeStatus::ok, why);
        loadCheck(reaperFileBytes(file) == aion::encodeWav(decoded.left, decoded.right,
            44100, 2, aion::WavEncoding::pcm16), why);
    };
    checkMedia(media0, bytes0, "performance track 1 media is exact PCM16");
    checkMedia(media2, bytes2, "performance track 3 media is exact PCM16");
    checkMedia(media5, bytes5, "performance track 6 media is exact PCM16");
    loadCheck(!output.getChildFile("loop-02-Alpha_One_X.wav").existsAsFile(),
        "performance skips an empty slot");
    const auto mediaPaths = state["reaperExportMediaPaths"];
    loadCheck(static_cast<int>(mediaPaths.size()) == 3, "performance reports three media paths");
    const auto after = fixture.snapshot();
    for (const unsigned track : {0u, 2u, 5u}) {
        loadCheck(after["tracks"][static_cast<int>(track)]["waveformId"]
            == before["tracks"][static_cast<int>(track)]["waveformId"],
            "performance export leaves clip identity unchanged");
        loadCheck(after["tracks"][static_cast<int>(track)]["name"]
            == before["tracks"][static_cast<int>(track)]["name"],
            "performance export leaves loop names unchanged");
    }
    loadCheck(after["tracks"][1]["state"].toString() == "empty",
        "performance export leaves unused slots empty");

    // Existing project and media destinations are refused without overwriting.
    const auto collisionProjectDir = fixture.root.getChildFile("performance-project-collision");
    loadCheck(collisionProjectDir.createDirectory().wasOk(), "performance project collision directory");
    const auto protectedProject = collisionProjectDir.getChildFile("protected-set.rpp");
    protectedProject.replaceWithText("previous performance");
    const auto protectedBefore = reaperFileBytes(protectedProject);
    auto refused = fixture.exportPerformance(protectedProject);
    loadCheck(!refused["ok"], "performance existing .rpp refused");
    loadCheck(reaperFileBytes(protectedProject) == protectedBefore,
        "performance collision preserves the existing .rpp");
    loadCheck(!collisionProjectDir.getChildFile("loop-01-Alpha_One_X.wav").existsAsFile(),
        "performance project collision leaves media targets untouched");
    const auto collisionDir = fixture.root.getChildFile("performance-collision");
    loadCheck(collisionDir.createDirectory().wasOk(), "performance collision directory");
    const auto collisionMedia = collisionDir.getChildFile("loop-01-Alpha_One_X.wav");
    collisionMedia.replaceWithText("other media");
    const auto collisionBefore = reaperFileBytes(collisionMedia);
    refused = fixture.exportPerformance(collisionDir);
    loadCheck(!refused["ok"], "performance existing media refused");
    loadCheck(reaperFileBytes(collisionMedia) == collisionBefore,
        "performance collision preserves the existing media");
    loadCheck(!collisionDir.getChildFile("performance.rpp").existsAsFile()
        && !collisionDir.getChildFile("loop-03-Bater_a.wav").existsAsFile(),
        "performance media collision leaves no other files");

    // A playing loop aborts the complete export before any file is created.
    loadCheck(fixture.send(object({{"operation", "setParameter"}, {"id", "syncMode"},
        {"value", 0}}))["ok"], "performance playing fixture sync off");
    loadCheck(fixture.send(object({{"operation", "loop"}, {"track", 0},
        {"action", "play"}}))["ok"], "performance playing fixture admission");
    fixture.waitFor([](const juce::var& s) {
        return s["tracks"][0]["state"].toString() == "playing";
    }, "performance playing fixture");
    const auto playingOut = fixture.root.getChildFile("performance-playing");
    loadCheck(playingOut.createDirectory().wasOk(), "performance playing directory");
    refused = fixture.exportPerformance(playingOut);
    loadCheck(!refused["ok"] && refused["error"].toString().containsIgnoreCase("playing"),
        "performance export refuses a playing loop");
    loadCheck(noPerformanceFiles(playingOut), "performance playing refusal leaves no files");
    loadCheck(fixture.send(object({{"operation", "loop"}, {"track", 0},
        {"action", "stopImmediate"}}))["ok"], "performance playing fixture stop");
    fixture.waitFor([](const juce::var& s) {
        return s["tracks"][0]["state"].toString() == "stopped";
    }, "performance playing fixture stopped");

    // An empty session has no complete performance to export.
    {
        ReaperProcessorFixture empty(44100, block);
        const auto emptyOut = empty.root.getChildFile("performance-empty");
        loadCheck(emptyOut.createDirectory().wasOk(), "performance empty directory");
        const auto emptyReply = empty.exportPerformance(emptyOut);
        loadCheck(!emptyReply["ok"]
            && emptyReply["error"].toString().containsIgnoreCase("no committed"),
            "performance export refuses an empty session");
        loadCheck(noPerformanceFiles(emptyOut), "performance empty refusal leaves no files");
    }
}
void reaperPerformanceFailureTests(int block) {
    ReaperProcessorFixture fixture(44100, block);
    const auto input0 = fixture.root.getChildFile("failure-0.wav");
    const auto input1 = fixture.root.getChildFile("failure-1.wav");
    performanceWavFile(input0, 4410, 44100, 41);
    performanceWavFile(input1, 4410, 44100, 43);
    fixture.load(0, input0, "performance failure fixture load 1");
    fixture.load(1, input1, "performance failure fixture load 2");
    fixture.rename(0, "First", "performance failure fixture rename 1");
    fixture.rename(1, "Second", "performance failure fixture rename 2");
    const auto runFailure = [&](const char* label, AionProcessor::ReaperExportInjectedFailure failure,
            const char* expected, const std::function<void(const juce::File&)>& verify) {
        const auto output = fixture.root.getChildFile(juce::String("performance-fail-") + label);
        loadCheck(output.createDirectory().wasOk(), "performance failure output directory");
        fixture.processor->injectReaperExportFailureForTest(failure);
        const auto reply = fixture.exportPerformance(output);
        loadCheck(reply["ok"] && reply["queued"], "performance failure export queued");
        const auto state = fixture.waitExport(reply, "performance failure completion");
        loadCheck(state["reaperExportState"].toString() == "failed",
            (juce::String("performance injected failure refused: ") + label).toRawUTF8());
        const auto status = state["reaperExportStatus"].toString();
        loadCheck(status.containsIgnoreCase(expected),
            (juce::String("performance failure status names ") + label + ": " + status).toRawUTF8());
        loadCheck(!static_cast<bool>(state["reaperExportBusy"]),
            "performance injected failure returns the exporter to idle");
        waitForNoReaperTemporaries(output, "performance failure temporary cleanup");
        verify(output);
    };
    runFailure("media-write", AionProcessor::ReaperExportInjectedFailure::mediaWrite,
        "could not write the media file", [](const juce::File& output) {
            loadCheck(noPerformanceFiles(output), "media write failure leaves no final files");
        });
    runFailure("media-write-later", AionProcessor::ReaperExportInjectedFailure::mediaWriteLater,
        "could not write the media file", [](const juce::File& output) {
            loadCheck(noPerformanceFiles(output),
                "later media write failure cleans the earlier temporary");
        });
    runFailure("project-write", AionProcessor::ReaperExportInjectedFailure::projectWrite,
        "could not write the project file", [](const juce::File& output) {
            loadCheck(noPerformanceFiles(output), "project write failure leaves no final files");
        });
    runFailure("destination-appears",
        AionProcessor::ReaperExportInjectedFailure::destinationAppears,
        "destination appeared during export", [](const juce::File& output) {
            const auto competing = output.getChildFile("loop-01-First.wav");
            loadCheck(reaperText(competing) == "competing export destination",
                "performance competing media is not overwritten");
            loadCheck(!output.getChildFile("performance.rpp").existsAsFile(),
                "performance destination race publishes no project");
            loadCheck(!output.getChildFile("loop-02-Second.wav").existsAsFile(),
                "performance destination race publishes no later media");
            loadCheck(competing.deleteFile(), "performance destination race fixture cleanup");
        });
    runFailure("project-publish",
        AionProcessor::ReaperExportInjectedFailure::projectPublish,
        "could not publish the project file", [](const juce::File& output) {
            loadCheck(noPerformanceFiles(output),
                "failed project publish removes every published media file");
        });
    runFailure("media-cleanup", AionProcessor::ReaperExportInjectedFailure::mediaCleanup,
        "could not publish the project file", [](const juce::File& output) {
            const auto first = output.getChildFile("loop-01-First.wav");
            loadCheck(!output.getChildFile("performance.rpp").existsAsFile(),
                "performance cleanup failure publishes no project");
#if JUCE_WINDOWS
            loadCheck(first.existsAsFile(), "read-only performance media survives cleanup failure");
            first.setReadOnly(false);
            loadCheck(first.deleteFile(), "performance cleanup failure fixture cleanup");
#else
            loadCheck(!first.existsAsFile(), "POSIX performance cleanup removes the media");
#endif
            loadCheck(!output.getChildFile("loop-02-Second.wav").existsAsFile(),
                "performance cleanup failure removes later media");
        });
}
void reaperPerformanceStaleTests(int block) {
    // A mixer change to an already-encoded track is caught by the same final
    // whole-performance validation as a name or phase change. The paused
    // completion fixture leaves the earlier media temporary on disk, so these
    // cases also prove atomic refusal and temporary cleanup.
    const auto runStaleMixer = [&](const char* label, const char* expected,
            const std::function<void(ReaperProcessorFixture&)>& mutate) {
        ReaperProcessorFixture fixture(44100, block);
        const auto input0 = fixture.root.getChildFile(
            juce::String("stale-mixer-") + label + "-0.wav");
        const auto input1 = fixture.root.getChildFile(
            juce::String("stale-mixer-") + label + "-1.wav");
        performanceWavFile(input0, 4410, 44100, 61);
        performanceWavFile(input1, 2205, 44100, 67);
        fixture.load(0, input0, "stale mixer fixture load 1");
        fixture.load(1, input1, "stale mixer fixture load 2");
        fixture.rename(0, "Mixer One", "stale mixer fixture rename 1");
        fixture.rename(1, "Mixer Two", "stale mixer fixture rename 2");
        const auto output = fixture.root.getChildFile(
            juce::String("performance-stale-") + label);
        loadCheck(output.createDirectory().wasOk(), "stale mixer output directory");
        fixture.processor->pauseReaperExportCompletionForTest(true);
        const auto reply = fixture.exportPerformance(output);
        loadCheck(reply["ok"] && reply["queued"], "stale mixer export queued");
        fixture.waitFor([&](const juce::var&) {
            return fixture.processor->reaperExportCompletionPausedForTest();
        }, "stale mixer export completion paused");
        mutate(fixture);
        fixture.processor->pauseReaperExportCompletionForTest(false);
        const auto state = fixture.waitExport(reply, "stale mixer export completion");
        loadCheck(state["reaperExportState"].toString() == "failed",
            "stale mixer export refused");
        loadCheck(state["reaperExportStatus"].toString().containsIgnoreCase(expected),
            "stale mixer status names the changed state");
        waitForNoReaperTemporaries(output, "stale mixer temporary cleanup");
        loadCheck(noPerformanceFiles(output), "stale mixer export leaves no final files");
    };
    runStaleMixer("volume", "loop volume changed", [](ReaperProcessorFixture& fixture) {
        fixture.mixer(0, "volume", 0.5, "stale mixer volume change");
    });
    runStaleMixer("pan", "loop pan changed", [](ReaperProcessorFixture& fixture) {
        fixture.mixer(0, "pan", 2, "stale mixer pan change");
    });
    runStaleMixer("mute", "loop mute changed", [](ReaperProcessorFixture& fixture) {
        fixture.muted(0, true, "stale mixer mute change");
    });
    runStaleMixer("solo", "loop solo changed", [](ReaperProcessorFixture& fixture) {
        fixture.soloed(0, true, "stale mixer solo change");
    });
    // A change to an already-encoded track must be caught by the final
    // whole-performance validation, after its media temporary has been written.
    {
        ReaperProcessorFixture fixture(44100, block);
        const auto input0 = fixture.root.getChildFile("stale-performance-0.wav");
        const auto input1 = fixture.root.getChildFile("stale-performance-1.wav");
        performanceWavFile(input0, 4410, 44100, 47);
        performanceWavFile(input1, 4410, 44100, 49);
        fixture.load(0, input0, "stale performance fixture load 1");
        fixture.load(1, input1, "stale performance fixture load 2");
        fixture.rename(0, "Stale One", "stale performance fixture rename 1");
        fixture.rename(1, "Stale Two", "stale performance fixture rename 2");
        const auto output = fixture.root.getChildFile("performance-stale-name");
        loadCheck(output.createDirectory().wasOk(), "stale performance output directory");
        fixture.processor->pauseReaperExportCompletionForTest(true);
        const auto reply = fixture.exportPerformance(output);
        loadCheck(reply["ok"] && reply["queued"], "stale performance export queued");
        fixture.waitFor([&](const juce::var&) {
            return fixture.processor->reaperExportCompletionPausedForTest();
        }, "stale performance export completion paused");
        fixture.rename(0, "Renamed During Performance", "stale performance rename");
        fixture.processor->pauseReaperExportCompletionForTest(false);
        const auto state = fixture.waitExport(reply, "stale performance export completion");
        loadCheck(state["reaperExportState"].toString() == "failed",
            "stale performance export refused");
        loadCheck(state["reaperExportStatus"].toString().containsIgnoreCase("loop name changed"),
            "stale performance status names the changed loop");
        waitForNoReaperTemporaries(output, "stale performance temporary cleanup");
        loadCheck(noPerformanceFiles(output), "stale performance export leaves no final files");
    }
    // A loop loaded into a previously empty slot after admission would make the
    // exported performance incomplete; the final set check must refuse it.
    {
        ReaperProcessorFixture fixture(44100, block);
        const auto input0 = fixture.root.getChildFile("late-performance-0.wav");
        const auto input1 = fixture.root.getChildFile("late-performance-1.wav");
        performanceWavFile(input0, 4410, 44100, 51);
        performanceWavFile(input1, 2205, 44100, 53);
        fixture.load(0, input0, "late performance fixture load 1");
        fixture.rename(0, "Late One", "late performance fixture rename 1");
        const auto output = fixture.root.getChildFile("performance-stale-set");
        loadCheck(output.createDirectory().wasOk(), "late performance output directory");
        fixture.processor->pauseReaperExportCompletionForTest(true);
        const auto reply = fixture.exportPerformance(output);
        loadCheck(reply["ok"] && reply["queued"], "late performance export queued");
        fixture.waitFor([&](const juce::var&) {
            return fixture.processor->reaperExportCompletionPausedForTest();
        }, "late performance export completion paused");
        fixture.load(1, input1, "late performance fixture load 2");
        fixture.processor->pauseReaperExportCompletionForTest(false);
        const auto state = fixture.waitExport(reply, "late performance export completion");
        loadCheck(state["reaperExportState"].toString() == "failed",
            "late performance loop refused");
        loadCheck(state["reaperExportStatus"].toString().containsIgnoreCase("loops changed"),
            "late performance status names the changed loop set");
        waitForNoReaperTemporaries(output, "late performance temporary cleanup");
        loadCheck(noPerformanceFiles(output), "late performance export leaves no final files");
    }
}
void reaperPerformanceChooserTests(int block) {
    struct Pending {juce::String suggested;std::function<void(juce::File)> done;};
    // Success: the GUI action opens the production chooser seam, then the same
    // path-taking admission queues the exact performance bytes.
    {
        ReaperProcessorFixture fixture(44100, block);
        std::vector<Pending> pending;
        fixture.processor->setReaperExportDestinationForTest(
            [&pending](const juce::String& suggested,std::function<void(juce::File)> done){
                pending.push_back({suggested,std::move(done)});
            });
        const auto input0 = fixture.root.getChildFile("chooser-0.wav");
        const auto input1 = fixture.root.getChildFile("chooser-1.wav");
        const auto bytes0 = performanceWavFile(input0, 4410, 44100, 91);
        const auto bytes1 = performanceWavFile(input1, 2205, 44100, 93);
        fixture.load(0, input0, "chooser fixture load 1");
        fixture.load(1, input1, "chooser fixture load 2");
        fixture.rename(0, "Chooser One", "chooser fixture rename 1");
        fixture.rename(1, "Chooser Two", "chooser fixture rename 2");
        fixture.startDelay(0, 0.25, "chooser fixture phase 1");
        fixture.tempo(90, "chooser fixture tempo");
        const auto before = fixture.snapshot();
        const auto choice = fixture.send(object({{"operation", "reaperExportPerformance"},
            {"choose", true}}));
        loadCheck(choice["ok"] && static_cast<bool>(choice["choosing"]),
            "chooser action accepted");
        loadCheck(pending.size() == 1 && pending.front().suggested == "performance.rpp",
            "chooser suggests performance.rpp");
        auto choosing = fixture.snapshot();
        loadCheck(choosing["reaperExportState"].toString() == "choosing"
            && static_cast<bool>(choosing["reaperExportBusy"]),
            "chooser publishes its live state");
        loadCheck(choosing["reaperExportStatus"].toString() == "Choose a REAPER project destination",
            "chooser publishes its status");
        const auto output = fixture.root.getChildFile("chooser-out");
        loadCheck(output.createDirectory().wasOk(), "chooser output directory");
        pending.front().done(output.getChildFile("performance.rpp"));
        pending.clear();
        const auto saved = fixture.waitFor([](const juce::var& s) {
            return s["reaperExportState"].toString() == "saved"
                && !static_cast<bool>(s["reaperExportBusy"]);
        }, "chooser export saved");
        loadCheck(saved["reaperExportStatus"].toString()
            == "REAPER performance project saved: performance.rpp",
            "chooser success status");
        const auto project = output.getChildFile("performance.rpp");
        const auto media0 = output.getChildFile("loop-01-Chooser_One.wav");
        const auto media1 = output.getChildFile("loop-02-Chooser_Two.wav");
        loadCheck(project.existsAsFile() && media0.existsAsFile() && media1.existsAsFile(),
            "chooser project and media exist");
        const auto text = reaperText(project);
        loadCheck(text.find("      POSITION 0\n") != std::string::npos,
            "chooser item position");
        loadCheck(text.find("      LENGTH 0.1\n") != std::string::npos,
            "chooser item length");
        loadCheck(text.find("      SOFFS 0.025011338\n") != std::string::npos,
            "chooser item source offset");
        std::vector<ExpectedPerformanceTrack> expected{
            {"\"Chooser One\"", "0.1", "0.025011338", "\"loop-01-Chooser_One.wav\""},
            {"\"Chooser Two\"", "0.05", "0", "\"loop-02-Chooser_Two.wav\""}};
        loadCheck(text == expectedPerformanceProjectText("90", "44100", expected),
            "chooser exact project bytes");
        const auto exactMedia = [&](const juce::File& file,
                const std::vector<std::uint8_t>& input, const char* why) {
            aion::WavData decoded;
            loadCheck(aion::decodeWavPcm16({input.data(), input.size()},
                44100, 44100, decoded) == aion::WavDecodeStatus::ok, why);
            loadCheck(reaperFileBytes(file) == aion::encodeWav(decoded.left, decoded.right,
                44100, 2, aion::WavEncoding::pcm16), why);
        };
        exactMedia(media0, bytes0, "chooser media 1 exact PCM16");
        exactMedia(media1, bytes1, "chooser media 2 exact PCM16");
        const auto after = fixture.snapshot();
        for (const unsigned track : {0u, 1u}) {
            loadCheck(after["tracks"][static_cast<int>(track)]["waveformId"]
                == before["tracks"][static_cast<int>(track)]["waveformId"],
                "chooser leaves clip identity unchanged");
            loadCheck(after["tracks"][static_cast<int>(track)]["name"]
                == before["tracks"][static_cast<int>(track)]["name"],
                "chooser leaves loop names unchanged");
            loadCheck(after["tracks"][static_cast<int>(track)]["state"]
                == before["tracks"][static_cast<int>(track)]["state"],
                "chooser leaves loop state unchanged");
            loadCheck(after["tracks"][static_cast<int>(track)]["undoCount"]
                == before["tracks"][static_cast<int>(track)]["undoCount"],
                "chooser leaves loop history unchanged");
        }
        loadCheck(after["lastRequestId"] == before["lastRequestId"],
            "chooser leaves transport commands unchanged");
    }
    // Native picker cancellation: no files, no export, no session mutation.
    {
        ReaperProcessorFixture fixture(44100, block);
        std::vector<Pending> pending;
        fixture.processor->setReaperExportDestinationForTest(
            [&pending](const juce::String& suggested,std::function<void(juce::File)> done){
                pending.push_back({suggested,std::move(done)});
            });
        const auto input = fixture.root.getChildFile("chooser-cancel.wav");
        performanceWavFile(input, 4410, 44100, 97);
        fixture.load(0, input, "chooser cancel fixture load");
        const auto before = fixture.snapshot();
        const auto choice = fixture.send(object({{"operation", "reaperExportPerformance"},
            {"choose", true}}));
        loadCheck(choice["ok"] && pending.size() == 1, "chooser cancel admitted");
        pending.front().done(juce::File{});
        const auto cancelled = fixture.waitFor([](const juce::var& s) {
            return s["reaperExportState"].toString() == "cancelled"
                && !static_cast<bool>(s["reaperExportBusy"]);
        }, "chooser user cancel");
        loadCheck(cancelled["reaperExportStatus"].toString() == "REAPER export cancelled",
            "chooser cancel status");
        loadCheck(fixture.root.findChildFiles(juce::File::findFiles, false, "*.rpp").isEmpty()
            && fixture.root.findChildFiles(juce::File::findFiles, false, "*.wav").size() == 1,
            "chooser cancel writes no project or media");
        const auto after = fixture.snapshot();
        loadCheck(after["tracks"][0]["waveformId"] == before["tracks"][0]["waveformId"]
            && after["tracks"][0]["state"] == before["tracks"][0]["state"],
            "chooser cancel leaves the clip unchanged");
    }
    // Replacement while a chooser is pending: the retired callback cannot write
    // anything or alter the new picker; an explicit export is refused meanwhile.
    {
        ReaperProcessorFixture fixture(44100, block);
        std::vector<Pending> pending;
        fixture.processor->setReaperExportDestinationForTest(
            [&pending](const juce::String& suggested,std::function<void(juce::File)> done){
                pending.push_back({suggested,std::move(done)});
            });
        const auto input = fixture.root.getChildFile("chooser-replace.wav");
        const auto bytes = performanceWavFile(input, 4410, 44100, 101);
        fixture.load(0, input, "chooser replace fixture load");
        fixture.rename(0, "Replace One", "chooser replace fixture rename");
        const auto output = fixture.root.getChildFile("chooser-replace-out");
        loadCheck(output.createDirectory().wasOk(), "chooser replacement output directory");
        loadCheck(fixture.send(object({{"operation", "reaperExportPerformance"},
            {"choose", true}}))["ok"] && pending.size() == 1,
            "chooser replacement old picker");
        const auto direct = fixture.exportPerformance(fixture.root.getChildFile("chooser-blocked"));
        loadCheck(!direct["ok"] && direct["error"].toString().containsIgnoreCase("already in progress"),
            "explicit export is refused while a chooser is pending");
        loadCheck(fixture.send(object({{"operation", "cancelExport"}}))["ok"],
            "chooser replacement cancel");
        fixture.waitFor([](const juce::var& s) {
            return s["reaperExportState"].toString() == "cancelled";
        }, "chooser replacement old cancelled");
        loadCheck(fixture.send(object({{"operation", "reaperExportPerformance"},
            {"choose", true}}))["ok"] && pending.size() == 2,
            "chooser replacement new picker");
        auto obsolete = std::move(pending.front());
        pending.erase(pending.begin());
        obsolete.done(output.getChildFile("performance.rpp"));
        const auto still = fixture.pump();
        loadCheck(still["reaperExportState"].toString() == "choosing"
            && static_cast<bool>(still["reaperExportBusy"]),
            "obsolete callback cannot finish the replacement picker");
        loadCheck(!output.getChildFile("performance.rpp").existsAsFile()
            && output.findChildFiles(juce::File::findFiles, false, "*.wav").isEmpty(),
            "obsolete callback writes no files");
        pending.front().done(output.getChildFile("performance.rpp"));
        fixture.waitFor([](const juce::var& s) {
            return s["reaperExportState"].toString() == "saved"
                && !static_cast<bool>(s["reaperExportBusy"]);
        }, "chooser replacement saved");
        loadCheck(reaperFileBytes(output.getChildFile("loop-01-Replace_One.wav"))
            == [&]{
                aion::WavData decoded;
                loadCheck(aion::decodeWavPcm16({bytes.data(), bytes.size()},
                    44100, 44100, decoded) == aion::WavDecodeStatus::ok,
                    "replacement fixture decodes");
                return aion::encodeWav(decoded.left, decoded.right, 44100, 2,
                    aion::WavEncoding::pcm16);
            }(),
            "replacement media is the exact committed PCM16");
    }
    // Injected failure after the picker returns leaves no project or partial
    // media and publishes the exact existing failure status.
    {
        ReaperProcessorFixture fixture(44100, block);
        std::vector<Pending> pending;
        fixture.processor->setReaperExportDestinationForTest(
            [&pending](const juce::String& suggested,std::function<void(juce::File)> done){
                pending.push_back({suggested,std::move(done)});
            });
        const auto input = fixture.root.getChildFile("chooser-fail.wav");
        performanceWavFile(input, 4410, 44100, 103);
        fixture.load(0, input, "chooser failure fixture load");
        fixture.rename(0, "Fail One", "chooser failure fixture rename");
        const auto output = fixture.root.getChildFile("chooser-fail-out");
        loadCheck(output.createDirectory().wasOk(), "chooser failure output directory");
        loadCheck(fixture.send(object({{"operation", "reaperExportPerformance"},
            {"choose", true}}))["ok"] && pending.size() == 1,
            "chooser failure admitted");
        fixture.processor->injectReaperExportFailureForTest(
            AionProcessor::ReaperExportInjectedFailure::mediaWrite);
        pending.front().done(output.getChildFile("performance.rpp"));
        fixture.waitFor([](const juce::var& s) {
            return s["reaperExportState"].toString() == "failed"
                && !static_cast<bool>(s["reaperExportBusy"]);
        }, "chooser failure completion");
        waitForNoReaperTemporaries(output, "chooser failure temporary cleanup");
        loadCheck(noPerformanceFiles(output), "chooser failure leaves no final files");
    }
    // Session admission still refuses empty/playing/recording before a dialog.
    {
        std::vector<Pending> pending;
        ReaperProcessorFixture empty(44100, block);
        empty.processor->setReaperExportDestinationForTest(
            [&pending](const juce::String& suggested,std::function<void(juce::File)> done){
                pending.push_back({suggested,std::move(done)});
            });
        const auto refused = empty.send(object({{"operation", "reaperExportPerformance"},
            {"choose", true}}));
        loadCheck(!refused["ok"] && refused["error"].toString().containsIgnoreCase("no committed")
            && pending.empty(), "chooser refuses an empty session before the picker");
    }
    {
        std::vector<Pending> pending;
        ReaperProcessorFixture fixture(44100, block);
        fixture.processor->setReaperExportDestinationForTest(
            [&pending](const juce::String& suggested,std::function<void(juce::File)> done){
                pending.push_back({suggested,std::move(done)});
            });
        const auto input = fixture.root.getChildFile("chooser-playing.wav");
        performanceWavFile(input, 4410, 44100, 107);
        fixture.load(0, input, "chooser playing fixture load");
        loadCheck(fixture.send(object({{"operation", "setParameter"}, {"id", "syncMode"},
            {"value", 0}}))["ok"], "chooser playing fixture sync off");
        loadCheck(fixture.send(object({{"operation", "loop"}, {"track", 0},
            {"action", "play"}}))["ok"], "chooser playing fixture play");
        fixture.waitFor([](const juce::var& s) {
            return s["tracks"][0]["state"].toString() == "playing";
        }, "chooser playing fixture");
        const auto refused = fixture.send(object({{"operation", "reaperExportPerformance"},
            {"choose", true}}));
        loadCheck(!refused["ok"] && refused["error"].toString().containsIgnoreCase("playing")
            && pending.empty(), "chooser refuses a playing loop before the picker");
        loadCheck(fixture.send(object({{"operation", "loop"}, {"track", 0},
            {"action", "stopImmediate"}}))["ok"], "chooser playing fixture stop");
        fixture.waitFor([](const juce::var& s) {
            return s["tracks"][0]["state"].toString() == "stopped";
        }, "chooser playing fixture stopped");
    }
    {
        std::vector<Pending> pending;
        ReaperProcessorFixture fixture(44100, block);
        fixture.processor->setReaperExportDestinationForTest(
            [&pending](const juce::String& suggested,std::function<void(juce::File)> done){
                pending.push_back({suggested,std::move(done)});
            });
        const auto input = fixture.root.getChildFile("chooser-recording.wav");
        performanceWavFile(input, 4410, 44100, 109);
        fixture.load(0, input, "chooser recording fixture load");
        loadCheck(fixture.send(object({{"operation", "setParameter"}, {"id", "syncMode"},
            {"value", 0}}))["ok"], "chooser recording fixture sync off");
        loadCheck(fixture.send(object({{"operation", "loop"}, {"track", 1},
            {"action", "record"}}))["ok"], "chooser recording fixture record");
        fixture.waitFor([](const juce::var& s) {
            return s["tracks"][1]["state"].toString() == "recording";
        }, "chooser recording fixture");
        const auto refused = fixture.send(object({{"operation", "reaperExportPerformance"},
            {"choose", true}}));
        loadCheck(!refused["ok"] && refused["error"].toString().containsIgnoreCase("recording")
            && pending.empty(), "chooser refuses a recording loop before the picker");
    }
}
} // namespace

int reaperExportProcessorTests(int block) {
    loadCheck(block == 64 || block == 128, "REAPER export 64/128 only");

    // One reusable exact export used for the retained-render fixture matrix:
    // a real committed loop at the requested Start phase, with the project text
    // and re-encoded media checked before REAPER opens either file.
    const auto exportPhase = [&](ReaperProcessorFixture& fixture, const juce::File& output,
            const juce::String& name, double phase, const char* offsetText,
            const std::vector<std::uint8_t>& inputBytes, double rate, const char* why) {
        loadCheck(output.createDirectory().wasOk() || output.isDirectory(), why);
        fixture.rename(0, name, why);
        fixture.startDelay(0, phase, why);
        const auto reply = fixture.exportTo(0, output, why);
        loadCheck(reply["ok"] && reply["queued"], why);
        const auto state = fixture.waitExport(reply, why);
        loadCheck(state["reaperExportState"].toString() == "saved", why);
        const auto stem = juce::String(aion::reaper::mediaStem(0, name.toStdString()));
        const auto project = output.getChildFile(stem + ".rpp");
        const auto media = output.getChildFile(stem + ".wav");
        loadCheck(project.existsAsFile() && media.existsAsFile(), why);
        const auto text = reaperText(project);
        loadCheck(text.find("      SOFFS " + std::string(offsetText) + "\n") != std::string::npos,
            why);
        aion::WavData decoded;
        loadCheck(aion::decodeWavPcm16({inputBytes.data(), inputBytes.size()},
            rate, rate, decoded) == aion::WavDecodeStatus::ok, why);
        loadCheck(reaperFileBytes(media) == aion::encodeWav(decoded.left, decoded.right,
            rate, 2, aion::WavEncoding::pcm16), why);
        const auto keep = juce::SystemStats::getEnvironmentVariable("AION_REAPER_EXPORT_KEEP", {});
        if (keep.isNotEmpty()) {
            juce::File directory(keep);
            loadCheck(directory.createDirectory().wasOk() || directory.isDirectory(),
                "REAPER keep directory");
            loadCheck(project.copyFileTo(directory.getChildFile(project.getFileName())), why);
            loadCheck(media.copyFileTo(directory.getChildFile(media.getFileName())), why);
        }
    };

    // Pure formatter: exact bytes, quoting, Unicode, literal backslash and the
    // explicit newline representation.
    {
        aion::reaper::SingleLoopProject project;
        project.trackName = "Plain Loop";
        project.bpm = 60; project.sampleRate = 44100;
        project.lengthFrames = 44100; project.startOffsetFrames = 0;
        project.mediaFilename = "loop-01-Plain_Loop.wav";
        std::string text, error;
        loadCheck(aion::reaper::buildProject(project, text, error), "plain RPP formatting");
        loadCheck(text == expectedProjectText("60", "44100", "1", "0",
            "\"Plain Loop\"", "\"loop-01-Plain_Loop.wav\""), "plain RPP exact text");
        loadCheck(aion::reaper::mediaStem(0, "Plain Loop") == "loop-01-Plain_Loop",
            "plain media stem");
        loadCheck(aion::reaper::mediaStem(0, "A/B:C *?\"<>|") == "loop-01-A_B_C",
            "safe media stem");
        loadCheck(aion::reaper::safeMediaFilename("loop-01-A_B_C.wav"),
            "safe relative media name accepted");
        loadCheck(!aion::reaper::safeMediaFilename("bad/name.wav"),
            "path separator rejected in media name");
    }
    {
        const auto unicode = juce::String::fromUTF8("Bater\xC3\xAD" "a \xF0\x9F\x8E\xB5 \\ take").toStdString();
        aion::reaper::SingleLoopProject project;
        project.trackName = unicode;
        project.bpm = 240; project.sampleRate = 48000;
        project.lengthFrames = 24000; project.startOffsetFrames = 12000;
        project.mediaFilename = "loop-02-Bater_a_take.wav";
        std::string text, error;
        loadCheck(aion::reaper::buildProject(project, text, error), "Unicode RPP formatting");
        loadCheck(text.find("  TEMPO 240 4 4 0\n") != std::string::npos, "Unicode RPP tempo");
        loadCheck(text.find("  SAMPLERATE 48000 0 0\n") != std::string::npos, "Unicode RPP rate");
        loadCheck(text.find("      LENGTH 0.5\n") != std::string::npos, "Unicode RPP length");
        loadCheck(text.find("      SOFFS 0.25\n") != std::string::npos, "Unicode RPP offset");
        loadCheck(text.find("    NAME \"Bater\xC3\xAD" "a \xF0\x9F\x8E\xB5 \\ take\"\n") != std::string::npos,
            "Unicode and literal backslash preserved");
    }
    {
        aion::reaper::SingleLoopProject project;
        project.trackName = "Quote ' and \" both";
        project.bpm = 120; project.sampleRate = 44100;
        project.lengthFrames = 44100;
        project.mediaFilename = "loop-01-quotes.wav";
        std::string text, error;
        loadCheck(aion::reaper::buildProject(project, text, error), "mixed quote RPP formatting");
        loadCheck(text.find("    NAME `Quote ' and \" both`\n") != std::string::npos,
            "mixed quotes use a backtick delimiter");
    }
    {
        aion::reaper::SingleLoopProject project;
        project.trackName = "line\nbreak\r\n";
        project.bpm = 120; project.sampleRate = 44100;
        project.lengthFrames = 44100;
        project.mediaFilename = "loop-01-lines.wav";
        std::string text, error;
        loadCheck(aion::reaper::buildProject(project, text, error), "newline RPP formatting");
        loadCheck(text.find("    NAME \"line\\nbreak\\n\"\n") != std::string::npos,
            "newlines become one visible RPP escape");
    }
    {
        aion::reaper::SingleLoopProject project;
        project.trackName = "A \" ' ` B";
        project.bpm = 120; project.sampleRate = 44100;
        project.lengthFrames = 44100;
        project.mediaFilename = "loop-01-all.wav";
        std::string text, error;
        loadCheck(!aion::reaper::buildProject(project, text, error),
            "all three quote characters plus whitespace is refused");
        loadCheck(error.find("quote") != std::string::npos, "unrepresentable name error is specific");
    }
    // Complete-performance formatter: slot order, exact bytes, relative media,
    // Unicode/backslash/newline names and per-track length/Start phase.
    {
        aion::reaper::PerformanceProject project;
        project.bpm = 90; project.sampleRate = 44100;
        project.tracks.push_back({"Alpha \"One\" \\ X", 44100, 0,
            "loop-01-Alpha_One_X.wav"});
        project.tracks.push_back({"Bater\xC3\xAD" "a \xF0\x9F\x8E\xB5",
            22050, 551, "loop-03-Bater_a.wav", 0, 0, true});
        project.tracks.push_back({"line\nbreak", 8820, 8820, "loop-06-Slot_6.wav",
            3.5, 10, false, true});
        std::string text, error;
        loadCheck(aion::reaper::buildPerformanceProject(project, text, error),
            "performance RPP formatting");
        std::vector<ExpectedPerformanceTrack> expected{
            {"'Alpha \"One\" \\ X'", "1", "0", "\"loop-01-Alpha_One_X.wav\""},
            {"\"Bater\xC3\xAD" "a \xF0\x9F\x8E\xB5\"", "0.5", "0.012494331",
                "\"loop-03-Bater_a.wav\"", "0", "-1", "1"},
            {"\"line\\nbreak\"", "0.2", "0.2", "\"loop-06-Slot_6.wav\"", "2", "1", "0", "1"}};
        loadCheck(text == expectedPerformanceProjectText("90", "44100", expected),
            "performance RPP exact text and slot order");
        loadCheck(!hasRppTokenLine(text, "MUTE"),
            "performance project never emits a track-scope MUTE token");
        loadCheck(hasRppTokenLine(text, "MUTESOLO")
            && text.find("    MUTESOLO 1 0 0\n") != std::string::npos
            && text.find("    MUTESOLO 0 0 0\n") != std::string::npos
            && text.find("    MUTESOLO 0 1 0\n") != std::string::npos,
            "performance project uses track-scope MUTESOLO for mute and solo states");
        // Negative control: the detector really rejects the old token and does
        // not mistake MUTESOLO for its prefix.
        loadCheck(hasRppTokenLine("  <TRACK\n    MUTE 1\n", "MUTE"),
            "track-scope MUTE detector catches the old token");
        loadCheck(!hasRppTokenLine("  <TRACK\n    MUTESOLO 1 0 0\n", "MUTE"),
            "track-scope MUTE detector does not match MUTESOLO");
        // The pure formatter validates the whole project before emitting text.
        std::string refused;
        aion::reaper::PerformanceProject empty;
        empty.bpm = 90; empty.sampleRate = 44100;
        loadCheck(!aion::reaper::buildPerformanceProject(empty, refused, error)
            && error.find("no committed") != std::string::npos,
            "performance formatter refuses an empty session");
        auto duplicate = project;
        duplicate.tracks[1].mediaFilename = duplicate.tracks[0].mediaFilename;
        loadCheck(!aion::reaper::buildPerformanceProject(duplicate, refused, error)
            && error.find("duplicated") != std::string::npos,
            "performance formatter refuses duplicate media names");
        auto unsafe = project;
        unsafe.tracks[0].mediaFilename = "bad/name.wav";
        loadCheck(!aion::reaper::buildPerformanceProject(unsafe, refused, error),
            "performance formatter refuses unsafe media names");
        auto noAudio = project;
        noAudio.tracks[0].lengthFrames = 0;
        loadCheck(!aion::reaper::buildPerformanceProject(noAudio, refused, error),
            "performance formatter refuses an empty loop");
        auto badOffset = project;
        badOffset.tracks[0].startOffsetFrames = 44101;
        loadCheck(!aion::reaper::buildPerformanceProject(badOffset, refused, error),
            "performance formatter refuses an out-of-range Start phase");
        auto badVolume = project;
        badVolume.tracks[0].volume = std::nan("");
        loadCheck(!aion::reaper::buildPerformanceProject(badVolume, refused, error)
            && error.find("volume") != std::string::npos,
            "performance formatter refuses a non-finite volume");
        auto badPan = project;
        badPan.tracks[0].pan = std::nan("");
        loadCheck(!aion::reaper::buildPerformanceProject(badPan, refused, error)
            && error.find("pan") != std::string::npos,
            "performance formatter refuses a non-finite pan");
        auto allQuotes = project;
        allQuotes.tracks[0].trackName = "A \" ' ` B";
        loadCheck(!aion::reaper::buildPerformanceProject(allQuotes, refused, error)
            && error.find("quote") != std::string::npos,
            "performance formatter refuses an unrepresentable name");
    }
    // Complete-performance admission: unused slots are skipped, every other slot
    // must satisfy the exact committed/stopped contract.
    {
        std::string error;
        bool include = true;
        loadCheck(aion::reaper::performanceLoopExportable(0, 0, 0, false, false, false,
            0, include, error) && !include, "unused performance slot is skipped");
        for (int state = 1; state <= 10; ++state) {
            include = false;
            const bool accepted = aion::reaper::performanceLoopExportable(state, 48000, 7,
                false, false, false, 0.25, include, error);
            loadCheck(accepted == (state == 3) && include == true,
                "only stopped committed performance slots are included");
            if (!accepted) loadCheck(!error.empty(), "refused performance state has a reason");
        }
        include = false;
        loadCheck(!aion::reaper::performanceLoopExportable(0, 48000, 7, false, false, false,
            0, include, error), "empty-state slot with a clip is refused");
        include = false;
        loadCheck(!aion::reaper::performanceLoopExportable(3, 0, 0, false, false, false,
            0, include, error), "stopped uncommitted performance slot is refused");
        include = false;
        loadCheck(!aion::reaper::performanceLoopExportable(3, 48000, 7, true, false, false,
            0, include, error), "performance stopPending slot is refused");
        include = false;
        loadCheck(!aion::reaper::performanceLoopExportable(3, 48000, 7, false, true, false,
            0, include, error), "performance stuttering slot is refused");
        include = false;
        loadCheck(!aion::reaper::performanceLoopExportable(3, 48000, 7, false, false, true,
            0, include, error), "performance finalization failure is refused");
        include = false;
        loadCheck(!aion::reaper::performanceLoopExportable(3, 48000, 7, false, false, false,
            1.01, include, error), "performance invalid Start phase is refused");
    }
    // Every LoopState is covered without allocating real takes.
    for (int state = 0; state <= 10; ++state) {
        std::string error;
        const bool accepted = aion::reaper::loopExportable(state, 48000, 7, false, false, false, 0.25, error);
        loadCheck(accepted == (state == 3), "only stopped committed loops are exportable");
        if (!accepted) loadCheck(!error.empty(), "refused state has a reason");
    }
    {
        std::string error;
        loadCheck(!aion::reaper::loopExportable(3, 0, 7, false, false, false, 0, error), "empty loop refused");
        loadCheck(!aion::reaper::loopExportable(3, 48000, 0, false, false, false, 0, error), "uncommitted loop refused");
        loadCheck(!aion::reaper::loopExportable(3, 48000, 7, true, false, false, 0, error), "stopPending refused");
        loadCheck(!aion::reaper::loopExportable(3, 48000, 7, false, true, false, 0, error), "stutter refused");
        loadCheck(!aion::reaper::loopExportable(3, 48000, 7, false, false, true, 0, error), "finalization failure refused");
        loadCheck(!aion::reaper::loopExportable(3, 48000, 7, false, false, false, 1.01, error), "invalid start offset refused");
    }

    // 44.1 kHz integration: exact RPP text, exact committed PCM re-encoded by the
    // existing WAV encoder, nonzero Start phase and a name with quote/backslash.
    {
        ReaperProcessorFixture fixture(44100, block);
        const auto output = fixture.root.getChildFile("out-44100");
        loadCheck(output.createDirectory().wasOk(), "REAPER 44.1 output directory");
        const juce::File input = fixture.root.getChildFile("input-44100.wav");
        std::vector<std::int16_t> samples;
        for (int i = 0; i < 44100; ++i) {
            samples.push_back(static_cast<std::int16_t>((i * 37) % 20000 - 10000));
            samples.push_back(static_cast<std::int16_t>(-((i * 53) % 18000) + 9000));
        }
        const auto inputBytes = reaperWav(2, 44100, samples);
        writeFile(input, inputBytes);
        fixture.load(0, input, "REAPER 44.1 fixture load");
        fixture.rename(0, "Take \"A\" \\ C", "REAPER 44.1 rename");
        fixture.tempo(60, "REAPER 44.1 tempo");
        fixture.startDelay(0, 0.25, "REAPER 44.1 start phase");
        const auto before = fixture.snapshot();
        const auto reply = fixture.exportTo(0, output, "REAPER 44.1 export admission");
        loadCheck(reply["ok"] && reply["queued"], "REAPER 44.1 export queued");
        const auto state = fixture.waitExport(reply, "REAPER 44.1 export completion");
        if (state["reaperExportState"].toString() != "saved")
            std::cerr << "export state='" << state["reaperExportState"].toString().toRawUTF8()
                      << "' status='" << state["reaperExportStatus"].toString().toRawUTF8() << "'\n";
        loadCheck(state["reaperExportState"].toString() == "saved", "REAPER 44.1 export saved");
        const auto project = output.getChildFile("loop-01-Take_A_C.rpp");
        const auto media = output.getChildFile("loop-01-Take_A_C.wav");
        loadCheck(project.existsAsFile() && media.existsAsFile(), "REAPER 44.1 both files exist");
        loadCheck(reaperText(project) == expectedProjectText("60", "44100", "1", "0.25",
            "'Take \"A\" \\ C'", "\"loop-01-Take_A_C.wav\""),
            "REAPER 44.1 exact project text");
        aion::WavData decoded;
        loadCheck(aion::decodeWavPcm16({inputBytes.data(), inputBytes.size()}, 44100, 44100, decoded)
            == aion::WavDecodeStatus::ok, "REAPER 44.1 fixture decodes");
        const auto expected = aion::encodeWav(decoded.left, decoded.right, 44100, 2,
            aion::WavEncoding::pcm16);
        loadCheck(reaperFileBytes(media) == expected, "REAPER 44.1 media is the exact committed PCM16");
        const auto keep = juce::SystemStats::getEnvironmentVariable("AION_REAPER_EXPORT_KEEP", {});
        if (keep.isNotEmpty()) {
            juce::File directory(keep);
            loadCheck(directory.createDirectory().wasOk() || directory.isDirectory(),
                "REAPER keep directory");
            loadCheck(project.copyFileTo(directory.getChildFile(project.getFileName())),
                "REAPER keep project");
            loadCheck(media.copyFileTo(directory.getChildFile(media.getFileName())),
                "REAPER keep media");
        }
        const auto after = fixture.snapshot();
        loadCheck(after["tracks"][0]["waveformId"] == before["tracks"][0]["waveformId"],
            "REAPER export leaves clip identity unchanged");
        loadCheck(after["tracks"][0]["name"] == before["tracks"][0]["name"],
            "REAPER export leaves loop name unchanged");
        loadCheck(std::abs(static_cast<double>(after["tracks"][0]["startDelay"]) - 0.25) < 1e-9,
            "REAPER export leaves start offset unchanged");

        // A pre-existing destination is refused without overwriting or leftovers.
        const auto protectedProject = output.getChildFile("protected.rpp");
        protectedProject.replaceWithText("previous project");
        const auto protectedBefore = reaperFileBytes(protectedProject);
        auto refused = fixture.exportTo(0, protectedProject, "REAPER collision admission");
        loadCheck(!refused["ok"], "existing .rpp collision refused");
        loadCheck(reaperFileBytes(protectedProject) == protectedBefore,
            "collision preserves the existing .rpp");
        loadCheck(!output.getChildFile("protected.wav").existsAsFile(),
            "collision leaves no media file");
        // Existing directory form collision for the loop stem.
        const auto collision = output.getChildFile("loop-01-Take_A_C.wav");
        collision.replaceWithText("other media");
        const auto collisionBefore = reaperFileBytes(collision);
        refused = fixture.exportTo(0, output, "REAPER media collision admission");
        loadCheck(!refused["ok"], "existing media collision refused");
        loadCheck(reaperFileBytes(collision) == collisionBefore,
            "collision preserves the existing media");
        // Retained render fixture: the full committed cycle from Start phase 1.0.
        exportPhase(fixture, fixture.root.getChildFile("out-44100-full"),
            "Phase Full 44", 1.0, "1", inputBytes, 44100,
            "REAPER 44.1 full-phase export");
        // Empty/playing/unavailable loops and invalid paths are refused atomically.
        const auto emptyDir = fixture.root.getChildFile("empty-refusal");
        loadCheck(emptyDir.createDirectory().wasOk(), "REAPER empty refusal directory");
        refused = fixture.exportTo(1, emptyDir, "REAPER empty loop admission");
        loadCheck(!refused["ok"] && refused["error"].toString().containsIgnoreCase("empty"),
            "empty loop refused");
        loadCheck(emptyDir.findChildFiles(juce::File::findFiles, false).isEmpty(),
            "empty refusal leaves no files");
        loadCheck(fixture.send(object({{"operation", "setParameter"}, {"id", "syncMode"},
            {"value", 0}}))["ok"], "REAPER playing fixture sync off");
        const auto playReply = fixture.send(object({{"operation", "loop"}, {"track", 0},
            {"action", "play"}}));
        if (!playReply["ok"]) std::cerr << "play error='" << playReply["error"].toString().toRawUTF8() << "'\n";
        loadCheck(playReply["ok"], "REAPER playing fixture admission");
        {
            const auto playing = fixture.pump();
            if (playing["tracks"][0]["state"].toString() != "playing")
                std::cerr << "after play state='" << playing["tracks"][0]["state"].toString().toRawUTF8()
                          << "' stopPending='" << playing["tracks"][0]["stopPending"].toString().toRawUTF8()
                          << "' lastAppliedAction='" << playing["lastAppliedAction"].toString().toRawUTF8()
                          << "' rejected='" << playing["rejected"].toString().toRawUTF8() << "'\n";
        }
        fixture.waitFor([](const juce::var& s) {
            return s["tracks"][0]["state"].toString() == "playing";
        }, "REAPER playing fixture");
        refused = fixture.exportTo(0, emptyDir, "REAPER playing loop admission");
        loadCheck(!refused["ok"] && refused["error"].toString().containsIgnoreCase("playing"),
            "playing loop refused");
        loadCheck(emptyDir.findChildFiles(juce::File::findFiles, false).isEmpty(),
            "playing refusal leaves no files");
        loadCheck(fixture.send(object({{"operation", "loop"}, {"track", 0},
            {"action", "stopImmediate"}}))["ok"], "REAPER playing fixture stop");
        fixture.waitFor([](const juce::var& s) {
            return s["tracks"][0]["state"].toString() == "stopped";
        }, "REAPER playing fixture stopped");
        refused = fixture.send(object({{"operation", "reaperExport"}, {"track", 0},
            {"output", "relative-directory"}}));
        loadCheck(!refused["ok"] && refused["error"].toString().containsIgnoreCase("absolute"),
            "relative output refused");
        refused = fixture.exportTo(0, fixture.root.getChildFile("does-not-exist"),
            "REAPER missing output admission");
        loadCheck(!refused["ok"], "missing output directory refused");
        loadCheck(!static_cast<bool>(fixture.snapshot()["reaperExportBusy"]),
            "refusals leave the exporter idle");
    }

    // 48 kHz / 240 BPM / zero Start phase / Unicode name, through an explicit
    // .rpp destination. The media filename is derived from the chosen stem.
    {
        ReaperProcessorFixture fixture(48000, block);
        const auto output = fixture.root.getChildFile("out-48000");
        loadCheck(output.createDirectory().wasOk(), "REAPER 48 output directory");
        const juce::File input = fixture.root.getChildFile("input-48000.wav");
        std::vector<std::int16_t> samples;
        for (int i = 0; i < 48000; ++i) {
            samples.push_back(static_cast<std::int16_t>((i * 19) % 16000 - 8000));
            samples.push_back(static_cast<std::int16_t>((i * 23) % 14000 - 7000));
        }
        const auto inputBytes = reaperWav(2, 48000, samples);
        writeFile(input, inputBytes);
        fixture.load(0, input, "REAPER 48 fixture load");
        const auto unicode = juce::String::fromUTF8("Bater\xC3\xAD" "a \xF0\x9F\x8E\xB5 \\ take");
        fixture.rename(0, unicode, "REAPER 48 rename");
        fixture.tempo(240, "REAPER 48 tempo");
        const auto project = output.getChildFile("Custom Name.rpp");
        const auto reply = fixture.exportTo(0, project, "REAPER 48 export admission");
        loadCheck(reply["ok"] && reply["queued"], "REAPER 48 export queued");
        const auto state = fixture.waitExport(reply, "REAPER 48 export completion");
        if (state["reaperExportState"].toString() != "saved")
            std::cerr << "48 export state='" << state["reaperExportState"].toString().toRawUTF8()
                      << "' status='" << state["reaperExportStatus"].toString().toRawUTF8() << "'\n";
        loadCheck(state["reaperExportState"].toString() == "saved", "REAPER 48 export saved");
        const auto media = output.getChildFile("Custom Name.wav");
        loadCheck(project.existsAsFile() && media.existsAsFile(), "REAPER 48 both files exist");
        const auto text = reaperText(project);
        loadCheck(text.find("  TEMPO 240 4 4 0\n") != std::string::npos, "REAPER 48 tempo");
        loadCheck(text.find("  SAMPLERATE 48000 0 0\n") != std::string::npos, "REAPER 48 rate");
        loadCheck(text.find("      LENGTH 1\n") != std::string::npos, "REAPER 48 length");
        loadCheck(text.find("      SOFFS 0\n") != std::string::npos, "REAPER 48 zero offset");
        loadCheck(text.find("FILE \"Custom Name.wav\"") != std::string::npos,
            "REAPER 48 relative quoted media");
        loadCheck(text.find(unicode.toStdString()) != std::string::npos,
            "REAPER 48 Unicode name preserved");
        aion::WavData decoded;
        loadCheck(aion::decodeWavPcm16({inputBytes.data(), inputBytes.size()}, 48000, 48000, decoded)
            == aion::WavDecodeStatus::ok, "REAPER 48 fixture decodes");
        const auto expected = aion::encodeWav(decoded.left, decoded.right, 48000, 2,
            aion::WavEncoding::pcm16);
        loadCheck(reaperFileBytes(media) == expected, "REAPER 48 media is the exact committed PCM16");
        const auto keep = juce::SystemStats::getEnvironmentVariable("AION_REAPER_EXPORT_KEEP", {});
        if (keep.isNotEmpty()) {
            juce::File directory(keep);
            loadCheck(directory.createDirectory().wasOk() || directory.isDirectory(),
                "REAPER 48 keep directory");
            loadCheck(project.copyFileTo(directory.getChildFile(project.getFileName())),
                "REAPER 48 keep project");
            loadCheck(media.copyFileTo(directory.getChildFile(media.getFileName())),
                "REAPER 48 keep media");
        }
        // Retained render fixtures: quarter and full Start phase at 48 kHz.
        exportPhase(fixture, fixture.root.getChildFile("out-48000-q"),
            "Phase 48 Quarter", 0.25, "0.25", inputBytes, 48000,
            "REAPER 48 quarter-phase export");
        exportPhase(fixture, fixture.root.getChildFile("out-48000-full"),
            "Phase 48 Full", 1.0, "1", inputBytes, 48000,
            "REAPER 48 full-phase export");
    }

    // Track-index coverage across all 20 slots, including the two-digit prefix
    // and per-slot refusal of an already-exported destination.
    {
        ReaperProcessorFixture fixture(44100, block);
        const auto output = fixture.root.getChildFile("all-tracks");
        loadCheck(output.createDirectory().wasOk(), "REAPER all-tracks directory");
        const juce::File input = fixture.root.getChildFile("tiny.wav");
        const std::vector<std::int16_t> tiny{1, -1, 32767, -32768, 2, -2, 3, -3};
        writeFile(input, reaperWav(2, 44100, tiny));
        for (unsigned track = 0; track < aion::LoopBank::trackCount; ++track)
            fixture.load(track, input, "REAPER all-tracks fixture load");
        // Apply every explicit name only after all loads. A later load settles
        // the previous pending filename intent, so interleaving renames would let
        // that service overwrite an earlier explicit label.
        for (unsigned track = 0; track < aion::LoopBank::trackCount; ++track)
            fixture.rename(track, juce::String("Slot ") + juce::String(static_cast<int>(track) + 1),
                "REAPER all-tracks rename");
        for (unsigned track = 0; track < aion::LoopBank::trackCount; ++track) {
            const auto reply = fixture.exportTo(track, output, "REAPER all-tracks export admission");
            loadCheck(reply["ok"] && reply["queued"], "REAPER all-tracks export queued");
            const auto state = fixture.waitExport(reply, "REAPER all-tracks export completion");
            loadCheck(state["reaperExportState"].toString() == "saved", "REAPER all-tracks export saved");
            const auto stem = juce::String(aion::reaper::mediaStem(track, "Slot "
                + std::to_string(track + 1)));
            loadCheck(output.getChildFile(stem + ".rpp").existsAsFile(),
                "REAPER all-tracks project exists");
            loadCheck(output.getChildFile(stem + ".wav").existsAsFile(),
                "REAPER all-tracks media exists");
        }
        loadCheck(output.findChildFiles(juce::File::findFiles, false, "*.rpp").size()
            == static_cast<int>(aion::LoopBank::trackCount), "REAPER 20 projects");
        loadCheck(output.findChildFiles(juce::File::findFiles, false, "*.wav").size()
            == static_cast<int>(aion::LoopBank::trackCount), "REAPER 20 media files");
    }

    reaperExportStaleTests(block);
    reaperExportWriteFailureTests(block);
    reaperPerformanceExportTests(block);
    reaperPerformanceChooserTests(block);
    reaperPerformanceFailureTests(block);
    reaperPerformanceStaleTests(block);

    std::cout << "PASS REAPER export " << block
              << ": single-loop exact project text at 60/240 BPM and 44.1/48 kHz, "
              << "zero/quarter/full Start phase, exact committed PCM16 media, "
              << "UTF-8/quote/backslash names, derived relative media names, all 20 "
              << "track slots, atomic empty/playing/path/collision refusals with no "
              << "leftovers, completion stale generation/waveform/name/tempo/rate "
              << "refusals, injected write/publish/destination/cleanup paths, "
              << "complete-performance multi-track slot order/names/phases, per-track "
              << "relative media and exact bytes, per-track volume/pan/mute/solo mixer "
              << "state with stale mixer completion refusal, empty-slot skipping, stale "
              << "set/name completion refusal with temporary cleanup, native performance "
              << ".rpp chooser success/cancel/replacement/failure with exact media, and "
              << "unchanged session identity\n";
    return 0;
}
