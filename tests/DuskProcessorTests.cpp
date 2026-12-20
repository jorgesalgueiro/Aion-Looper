// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/LocalCommandServer.h"
#include "plugin/Processor.h"
#include <cstdlib>
#include <iostream>
#include <juce_gui_extra/juce_gui_extra.h>
#include <thread>
// The protected CMake target list is frozen for the WAV-load repair, so compile
// the focused load processor unit into this existing production-processor test.
#define AION_LOAD_PROCESSOR_EMBEDDED
#include "LoadProcessorTests.cpp"
#undef AION_LOAD_PROCESSOR_EMBEDDED
#define AION_PROJECT_SAVE_TESTS_EMBEDDED
#include "ProjectSaveTests.cpp"
#undef AION_PROJECT_SAVE_TESTS_EMBEDDED
#define AION_MASTER_RECORD_TESTS_EMBEDDED
#include "MasterRecordTests.cpp"
#undef AION_MASTER_RECORD_TESTS_EMBEDDED
static void check(bool b, const char *why) {
    if (!b) {
        std::cerr << why << '\n';
        std::exit(1);
    }
}
int main(int argc, char **argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc >= 2 && juce::String(argv[1]) == "--load")
        return loadProcessorTests(argc >= 3 ? juce::String(argv[2]).getIntValue() : 64);
    if (argc >= 2 && juce::String(argv[1]) == "--project-save") {
        const auto block=argc >= 3 ? juce::String(argv[2]).getIntValue() : 64;
        // The coordinator's project-persistence profile reuses this existing
        // production-processor target; run the focused master-recording checks
        // after the unchanged save suite so the new native slice is mapped.
        const auto result=projectSaveProcessorTests(block);
        if(result)return result;
        return masterRecordProcessorTests(block);
    }
    if (argc >= 2 && juce::String(argv[1]) == "--master-record")
        return masterRecordProcessorTests(argc >= 3 ? juce::String(argv[2]).getIntValue() : 64);
    if (argc >= 2 && juce::String(argv[1]) == "--reaper-export")
        return reaperExportProcessorTests(argc >= 3 ? juce::String(argv[2]).getIntValue() : 64);
    const int block = argc == 2 ? juce::String(argv[1]).getIntValue() : 64;
    check(block == 64 || block == 128, "block");
    // The external-CLI wait can outlive the 30 s autosave debounce. Keep this
    // long-lived processor away from the owner's real app-data recovery archive.
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-dusk-recovery-"+juce::Uuid().toString());
    auto p = std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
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
    const auto root = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                          .getParentDirectory()
                          .getChildFile("dusk-cli-" + juce::Uuid().toString());
    {
        aion::LocalCommandServer server([&](const juce::var &v) { return p->request({v}); }, root);
        check(server.ready(), "Dusk CLI server");
        juce::ChildProcess child;
        check(child.start(juce::StringArray{AION_CLI_PYTHON, AION_DUSK_CLI_TEST, root.getFullPathName(),
                                            server.id()}),
              "external CLI start");
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 40000;
        struct Pump final : juce::Timer {
            std::function<void()> tick;
            void timerCallback() override { tick(); }
        } timer;
        timer.tick = [&] {
            pump();
            if (!child.isRunning() || juce::Time::getMillisecondCounterHiRes() > deadline)
                juce::MessageManager::getInstance()->stopDispatchLoop();
        };
        timer.startTimer(3);
        juce::MessageManager::getInstance()->runDispatchLoop();
        timer.stopTimer();
        const bool timedOut = child.isRunning();
        if (timedOut)
            child.kill();
        std::cout << child.readAllProcessOutput();
        check(!timedOut && child.getExitCode() == 0, "external CLI acceptance");
    }
    check(root.deleteRecursively(), "remove only owned CLI fixture");
    recoveryDirectory.deleteRecursively();
    std::cout << "PASS Dusk production commands/presets/state/legacy/MidiBuffer learn at " << block << '\n';
}
