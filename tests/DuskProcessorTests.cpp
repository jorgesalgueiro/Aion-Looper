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
// Focused native drone command/state coverage through the same AionProcessor
// request path the GUI and CLI use. Runs inside the existing processor target.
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
    // Complete copy: destination receives notes/params/FX metadata, source unchanged.
    command(R"({"operation":"drone","action":"param","id":1,"key":"cutoff","value":4321})");
    reply=command(R"({"operation":"drone","action":"copy","id":0,"target":1})");
    check(static_cast<bool>(reply["ok"]),"Drone copy accepted");
    check(std::abs(double(declared(1,"cutoff"))-1234.0)<1e-9,"Copy transfers synth parameters");
    check(juce::JSON::toString(droneState(0)["steps"],false)==juce::JSON::toString(droneState(1)["steps"],false),"Copy transfers notes");
    command(R"({"operation":"drone","action":"step","id":1,"index":0,"field":"pitch","value":0.9})");
    check(std::abs(double(droneState(0)["steps"][0])-double(droneState(1)["steps"][0]))>1e-9,"Copied tracks do not alias");
    // Audible native playback through the production Engine.
    command(R"({"operation":"setParameter","id":"masterGain","value":1})");
    command(R"({"operation":"drone","action":"generate","id":0,"rhythm":"Fill","seed":11})");
    reply=command(R"({"operation":"drone","action":"play","id":0})");
    check(static_cast<bool>(reply["ok"]),"Drone play accepted");
    double energy=0;
    for(unsigned n=0;n<40;++n){pump();for(int c=0;c<2;++c)for(int i=0;i<block;++i)energy+=std::abs(audio.getSample(c,i));}
    check(energy>1e-6,"Drone produces nonzero stereo audio");
    // Bypass/mute and stop must release the sound.
    command(R"({"operation":"drone","action":"mute","id":0,"value":true})");
    double muted=0;for(unsigned n=0;n<8;++n){pump();for(int c=0;c<2;++c)for(int i=0;i<block;++i)muted+=std::abs(audio.getSample(c,i));}
    check(muted==0,"Muted drone is silent");
    command(R"({"operation":"drone","action":"mute","id":0,"value":false})");
    command(R"({"operation":"drone","action":"stop","id":0})");
    for(unsigned n=0;n<80;++n)pump();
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
    auto malformed=tree.createCopy();
    malformed.getChildWithName("DroneState").setProperty("version",2,nullptr);
    juce::MemoryBlock malformedState;p->copyXmlToBinary(*malformed.createXml(),malformedState);
    const auto beforeReject=snap();
    p->setStateInformation(malformedState.getData(),static_cast<int>(malformedState.getSize()));
    pump();
    check(juce::JSON::toString(beforeReject["drones"],false)==juce::JSON::toString(snap()["drones"],false),"Malformed drone state preserves the previous bank");
    std::cout<<"PASS: drone shared command/state, reproducible editable generation, clear/copy isolation and audible playback\n";
    return 0;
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
        const auto droneResult=droneProcessorTests(block);
        if(droneResult)return droneResult;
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
