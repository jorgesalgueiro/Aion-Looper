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
    juce::var exportTo(unsigned track, const juce::File& output, const char* why) {
        return send(object({{"operation", "reaperExport"}, {"track", static_cast<int>(track)},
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

    std::cout << "PASS REAPER single-loop export " << block
              << ": exact project text at 60/240 BPM and 44.1/48 kHz, zero/quarter/"
              << "full Start phase, exact committed PCM16 media, UTF-8/quote/"
              << "backslash names, derived relative media names, all 20 track "
              << "slots, atomic empty/playing/path/collision refusals with no "
              << "leftovers, completion stale generation/waveform/name/tempo/rate "
              << "refusals, injected write/publish/destination/cleanup paths, "
              << "and unchanged session identity\n";
    return 0;
}
