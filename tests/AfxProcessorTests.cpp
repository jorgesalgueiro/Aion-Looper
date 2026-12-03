// SPDX-License-Identifier: AGPL-3.0-only
// AFX D1 processor contract: the shared native RPC and host-state owner. The
// same `afx` operation serves the GUI and the external CLI; no DSP is duplicated
// here. State restore must reinstate the identical supported native DSP, and a
// malformed document must preserve the complete previous state.
#include "plugin/Processor.h"
#include "plugin/LocalCommandServer.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
static thread_local bool watching = false;
static unsigned operations = 0;
void* operator new(std::size_t n) {
    if (watching) ++operations;
    if (auto* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { if (watching) ++operations; std::free(p); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }
static void check(bool ok, const char* why) {
    if (!ok) { std::cerr << "FAIL: " << why << '\n'; std::exit(1); }
}
namespace {
std::string document(std::string_view name, std::string_view code, double gain, double pan,
                     std::string_view processor = "AfxStereoGainProcessor",
                     std::string_view backend = "aion.afx.stereo-gain.v1") {
    const auto number = [](double value) {
        char buffer[32]{};
        std::snprintf(buffer, sizeof buffer, "%.6g", value);
        return std::string(buffer);
    };
    return "{\"name\":\"" + std::string(name) + "\",\"code\":\"" + std::string(code) +
           "\",\"nativeBackend\":\"" + std::string(backend) + "\",\"processorName\":\"" +
           std::string(processor) + "\",\"parameters\":[{\"name\":\"gain\",\"defaultValue\":" +
           number(gain) + ",\"min\":0,\"max\":2},{\"name\":\"pan\",\"defaultValue\":" + number(pan) +
           ",\"min\":-1,\"max\":1}]}";
}
}
int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    const int block = argc == 2 ? juce::String(argv[1]).getIntValue() : 64;
    check(block == 64 || block == 128, "64/128 only");
    auto p = std::make_unique<AionProcessor>();
    p->setPlayConfigDetails(2, 2, 48000, block);
    p->prepareToPlay(48000, block);
    juce::AudioBuffer<float> audio(2, block);
    juce::MidiBuffer midi;
    midi.ensureSize(1024);
    auto snapshot = [&] { return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")}); };
    auto process = [&] {
        audio.clear();
        const unsigned before = operations;
        watching = true;
        p->processBlock(audio, midi);
        watching = false;
        check(operations == before, "zero processor callback allocation/free");
        return snapshot();
    };
    auto state = process();
    check(state["ok"], "initial snapshot");
    const auto generation = static_cast<int>(state["generation"]);
    check(generation > 0, "prepared generation");
    auto send = [&](const juce::var& value) {
        auto copy = value;
        auto* object = copy.getDynamicObject();
        object->setProperty("generation", generation);
        object->setProperty("expiresAt", static_cast<double>(juce::Time::currentTimeMillis() + 4000));
        return p->request({copy});
    };
    auto request = [&](const char* json) {
        auto value = juce::JSON::parse(json);
        auto* object = value.getDynamicObject();
        object->setProperty("generation", generation);
        object->setProperty("expiresAt", static_cast<double>(juce::Time::currentTimeMillis() + 4000));
        return p->request({value});
    };
    auto settle = [&](const std::function<bool()>& done, const char* why) {
        for (unsigned n = 0; n < 600; ++n) {
            state = process();
            // Drive the message-side owners explicitly: this console fixture has
            // no running Timer, and the registry restore must be serviced before
            // the chain bank that names it can be submitted.
            p->serviceOwnersForTest();
            if (done()) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(false, why);
    };
    check(static_cast<int>(state["afxCount"]) == 0, "no file-defined effects before import");
    check(!static_cast<bool>(request(R"({"operation":"afx","action":"import"})")["ok"]),
          "import without document text is rejected");
    // Import through the shared native operation (the GUI and CLI both use it).
    auto import = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
    import.getDynamicObject()->setProperty("document", juce::String(document("Gain", "E", 0.8, -0.3)));
    import.getDynamicObject()->setProperty("letter", juce::String("E"));
    const auto queued = send(import);
    check(queued["ok"] && queued["afxStatus"].toString() == "queued", "import is queued through the shared operation");
    settle([&] { return static_cast<int>(state["afxCount"]) == 1; }, "import acknowledges");
    check(state["afx"][0]["id"].toString() == "Gain" && state["afx"][0]["letter"].toString() == "E",
          "committed registry publishes identity and letter");
    check(std::abs(static_cast<double>(state["afx"][0]["values"]["gain"]) - 0.8) < 1e-6,
          "committed values are the file defaults");
    check(p->inspectAfxAudioThread().count == 1, "audio owner holds the prepared effect");
    check(p->afxLetterMask() == aion::afx::letterBit('E'), "routing mask published to admission");
    // A chain that names the file-defined letter is the shared chain path.
    check(request(R"({"operation":"signalChain","action":"set","track":19,"order":"QE"})")["ok"],
          "chain naming the imported letter admitted");
    state = process();
    check(p->inspectAudioThread(19).track.signalChain.text() == "QE", "chain reaches the audio owner");
    check(state["tracks"][19]["signalChain"].toString() == "QE", "snapshot reports the routed chain");
    // Unknown and built-in letters stay out of the file-defined alphabet.
    check(request(R"({"operation":"signalChain","action":"set","track":18,"order":"E"})")["ok"], "single-letter chain");
    state = process();
    check(p->inspectAudioThread(18).track.signalChain.text() == "E", "single letter routes");
    // A value edit keeps identity and routing.
    auto edit = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
    edit.getDynamicObject()->setProperty("id", juce::String("Gain"));
    edit.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":1.4,"pan":0.2})"));
    check(send(edit)["ok"], "value edit acknowledged as queued");
    settle([&] { return std::abs(static_cast<double>(state["afx"][0]["values"]["gain"]) - 1.4) < 1e-6; },
           "value edit commits");
    // Out-of-range and unknown edits are refused before audio.
    auto bad = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
    bad.getDynamicObject()->setProperty("id", juce::String("Gain"));
    bad.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":9,"pan":0.2})"));
    check(!static_cast<bool>(send(bad)["ok"]), "out-of-range value refused");
    bad.getDynamicObject()->setProperty("id", juce::String("Missing"));
    check(!static_cast<bool>(send(bad)["ok"]), "unknown identity refused");
    check(std::abs(state["afx"][0]["values"]["gain"].toString().getDoubleValue() - 1.4) < 1e-6,
          "refused edits leave the committed value");
    // Host state: the registry and the chain that names it round-trip together.
    juce::MemoryBlock saved;
    p->getStateInformation(saved);
    const auto savedXml = p->getXmlFromBinary(saved.getData(), static_cast<int>(saved.getSize()));
    check(savedXml != nullptr, "state serializes");
    const auto* bank = savedXml->getChildByName("AfxRegistry");
    check(bank != nullptr && bank->getStringAttribute("version") == "1", "registry bank is versioned");
    const auto* effect = bank->getChildByName("Effect");
    check(effect != nullptr && effect->getStringAttribute("id") == "Gain" &&
              effect->getStringAttribute("letter") == "E" &&
              effect->getStringAttribute("backend") == "aion.afx.stereo-gain.v1" &&
              effect->getStringAttribute("processor") == "AfxStereoGainProcessor",
          "registry persists identity, letter, backend and processor");
    check(effect->getNumChildElements() == 2 &&
              effect->getChildElement(0)->getStringAttribute("name") == "gain" &&
              effect->getChildElement(1)->getStringAttribute("name") == "pan",
          "registry persists the canonical descriptors");
    // Mutate away from the saved state, then reload it.
    auto second = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
    second.getDynamicObject()->setProperty("document", juce::String(document("Other", "I", 0.5, 0.5)));
    check(send(second)["ok"], "second effect queued");
    settle([&] { return static_cast<int>(state["afxCount"]) == 2; }, "second effect commits");
    auto rename = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
    rename.getDynamicObject()->setProperty("id", juce::String("Gain"));
    rename.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":0.1,"pan":0})"));
    check(send(rename)["ok"], "mutating edit queued");
    settle([&] { return std::abs(static_cast<double>(state["afx"][0]["values"]["gain"]) - 0.1) < 1e-6; },
           "mutating edit commits");
    p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    settle([&] {
        return static_cast<int>(state["afxCount"]) == 1 &&
               std::abs(static_cast<double>(state["afx"][0]["values"]["gain"]) - 1.4) < 1e-6 &&
               state["tracks"][19]["signalChain"].toString() == "QE";
    }, "restored registry and chain settle");
    check(p->inspectAfxAudioThread().count == 1, "restore reinstates exactly one native effect");
    check(p->inspectAfxAudioThread().effects[0].value[0] == 1.4f, "restored native DSP holds the saved values");
    check(p->inspectAudioThread(19).track.signalChain.text() == "QE", "restored chain routes the effect again");
    // Corruptions must preserve the complete previous state.
    auto load = [&](juce::XmlElement& xml) {
        juce::MemoryBlock bytes;
        p->copyXmlToBinary(xml, bytes);
        p->setStateInformation(bytes.getData(), static_cast<int>(bytes.getSize()));
        for (unsigned n = 0; n < 4; ++n) state = process();
        return state;
    };
    for (unsigned corruption = 0; corruption < 17; ++corruption) {
        auto xml = p->getXmlFromBinary(saved.getData(), static_cast<int>(saved.getSize()));
        check(xml != nullptr, "saved XML");
        auto* node = xml->getChildByName("AfxRegistry");
        check(node != nullptr, "registry bank exists");
        auto* savedEffect = node->getChildByName("Effect");
        check(savedEffect != nullptr, "saved effect exists");
        if (corruption == 0) node->setAttribute("version", 999);
        if (corruption == 1) savedEffect->setAttribute("letter", "Q");
        if (corruption == 2) savedEffect->setAttribute("backend", "aion.afx.stereo-gain.v9");
        if (corruption == 3) savedEffect->setAttribute("processor", "OtherProcessor");
        if (corruption == 4) savedEffect->removeChildElement(savedEffect->getChildByName("Parameter"), true);
        if (corruption == 5) savedEffect->setAttribute("extra", 1);
        if (corruption == 6) node->addChildElement(new juce::XmlElement(*savedEffect));
        if (corruption == 7) savedEffect->setAttribute("id", "");
        if (corruption == 8) {
            auto* parameter = savedEffect->getChildElement(0);
            parameter->setAttribute("value", 9.0);
        }
        if (corruption == 9) savedEffect->getChildElement(0)->setAttribute("default", 9.0);
        if (corruption == 10) savedEffect->getChildElement(0)->setAttribute("step", -0.01);
        if (corruption == 11) savedEffect->getChildElement(0)->setAttribute("step", 0.0);
        if (corruption == 12) savedEffect->getChildElement(0)->setAttribute("step", 3.0);
        if (corruption == 13) {
            auto* duplicate = new juce::XmlElement(*savedEffect);
            duplicate->setAttribute("letter", "I");
            node->addChildElement(duplicate);
        }
        if (corruption == 14) savedEffect->setAttribute("id", "eq");
        if (corruption == 15) savedEffect->setAttribute("name", "delay");
        if (corruption == 16) savedEffect->setAttribute("name", "");
        state = load(*xml);
        check(static_cast<int>(state["afxCount"]) == 1 &&
                  std::abs(static_cast<double>(state["afx"][0]["values"]["gain"]) - 1.4) < 1e-6 &&
                  state["tracks"][19]["signalChain"].toString() == "QE",
              "malformed registry preserves the complete previous state");
        check(p->inspectAfxAudioThread().count == 1 && p->inspectAfxAudioThread().effects[0].value[0] == 1.4f,
              "malformed registry never reaches audio");
    }
    // Saving immediately after audio commit must retain even sub-nanounit
    // controls exactly; fixed decimal places silently round these to zero.
    auto tiny = juce::JSON::parse(R"({"operation":"afx","action":"set","id":"Gain","values":{"gain":0.0000000001,"pan":0.2}})");
    check(send(tiny)["ok"], "tiny control edit queued");
    audio.clear();
    p->processBlock(audio, midi); // Deliberately leave its receipt unread.
    juce::MemoryBlock tinySaved;
    p->getStateInformation(tinySaved);
    const auto tinyXml = p->getXmlFromBinary(tinySaved.getData(), static_cast<int>(tinySaved.getSize()));
    check(tinyXml != nullptr, "tiny state serializes");
    const auto tinyValue = tinyXml->getChildByName("AfxRegistry")->getChildByName("Effect")
        ->getChildElement(0)->getDoubleAttribute("value");
    check(static_cast<float>(tinyValue) == 1e-10f,
          "state preserves the exact float from an unread audio commit");
    p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    settle([&] { return p->inspectAfxAudioThread().effects[0].value[0] == 1.4f; }, "saved control restored after precision test");
    // A legacy session without the bank loads with no file-defined effects, and
    // its chains are the built-in alphabet only.
    auto legacy = p->getXmlFromBinary(saved.getData(), static_cast<int>(saved.getSize()));
    legacy->removeChildElement(legacy->getChildByName("AfxRegistry"), true);
    auto* chains = legacy->getChildByName("LoopSignalChains");
    for (int chain = 0; chain < chains->getNumChildElements(); ++chain)
        chains->getChildElement(chain)->setAttribute("order", "QCATFODBVKZG");
    state = load(*legacy);
    settle([&] { return static_cast<int>(state["afxCount"]) == 0; }, "legacy session clears the registry");
    check(p->inspectAfxAudioThread().count == 0, "legacy session leaves no native effect installed");
    check(state["tracks"][19]["signalChain"].toString() == "QCATFODBVKZG", "legacy chains restore");
    // Restore the AFX session for the CLI parity check.
    p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    settle([&] {
        return static_cast<int>(state["afxCount"]) == 1 && p->inspectAudioThread(19).track.signalChain.text() == "QE";
    }, "AFX session restored for CLI");
    const auto executable = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    const auto root = executable.getChildFile("afx-cli-" + juce::Uuid().toString());
    {
        aion::LocalCommandServer server([&](const juce::var& command) { return p->request({command}); }, root);
        check(server.ready(), "CLI mailbox");
        juce::ChildProcess child;
        juce::StringArray command{AION_CLI_PYTHON, AION_AFX_CLI_TEST, root.getFullPathName(), server.id()};
        check(child.start(command), "external CLI");
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 30000;
        struct Pump final : juce::Timer {
            std::function<void()> tick;
            void timerCallback() override { tick(); }
        } pump;
        pump.tick = [&] {
            process();
            if (!child.isRunning() || juce::Time::getMillisecondCounterHiRes() >= deadline)
                juce::MessageManager::getInstance()->stopDispatchLoop();
        };
        pump.startTimer(3);
        juce::MessageManager::getInstance()->runDispatchLoop();
        pump.stopTimer();
        if (child.isRunning()) {
            child.kill();
            check(false, "CLI timeout");
        }
        std::cout << child.readAllProcessOutput();
        check(child.getExitCode() == 0, "CLI results");
    }
    check(root.deleteFile(), "empty fixture mailbox removed");
    // D1.1: a scheduled edit through the shared operation. The saved value stays
    // the committed one until the exact audio receipt arrives.
    state = process();
    const double committedGain = state["afx"][0]["values"]["gain"];
    auto scheduled = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
    scheduled.getDynamicObject()->setProperty("id", juce::String("Gain"));
    scheduled.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":1.1,"pan":-0.15})"));
    scheduled.getDynamicObject()->setProperty("offset", 0);
    const auto scheduledReply = send(scheduled);
    check(scheduledReply["ok"] && scheduledReply["afxStatus"].toString() == "queued", "scheduled edit queued");
    check(scheduledReply["frame"].isInt() || scheduledReply["frame"].isInt64(), "scheduled reply names its sample");
    check(p->afxValuesPending(), "owner keeps the scheduled edit until its receipt");
    {
        juce::MemoryBlock pendingState;
        p->getStateInformation(pendingState);
        const auto pendingXml = p->getXmlFromBinary(pendingState.getData(), static_cast<int>(pendingState.getSize()));
        check(pendingXml != nullptr, "pending state serializes");
        const auto* pendingBank = pendingXml->getChildByName("AfxRegistry");
        const auto* pendingEffect = pendingBank ? pendingBank->getChildByName("Effect") : nullptr;
        check(pendingEffect != nullptr, "pending registry serializes");
        const auto savedGain = pendingEffect->getChildElement(0)->getStringAttribute("value").getDoubleValue();
        check(std::abs(savedGain - committedGain) < 1e-9, "state keeps the committed value until the audio receipt");
    }
    settle([&] { return std::abs(static_cast<double>(state["afx"][0]["values"]["gain"]) - 1.1) < 1e-6; },
           "scheduled edit commits after its receipt");
    check(std::abs(p->inspectAfxAudioThread().effects[0].value[0] - 1.1f) <= 1e-6f,
          "audio applied the scheduled value at its sample");
    check(!p->afxValuesPending(), "scheduled edit clears after its receipt");
    for (const char* badOffset : {R"(-1)", R"(40000)", R"(1.5)"}) {
        auto badEdit = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
        badEdit.getDynamicObject()->setProperty("id", juce::String("Gain"));
        badEdit.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":0.9,"pan":0.0})"));
        badEdit.getDynamicObject()->setProperty("offset", juce::JSON::parse(badOffset));
        check(!static_cast<bool>(send(badEdit)["ok"]), "an inadmissible sample offset is refused");
    }
    check(std::abs(static_cast<double>(state["afx"][0]["values"]["gain"]) - 1.1) < 1e-6,
          "refused offsets leave the committed value");
    scheduled.getDynamicObject()->setProperty("offset", 30000);
    scheduled.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":0.3,"pan":0.0})"));
    check(send(scheduled)["ok"], "far-future RPC edit queued");
    process();
    check(request(R"({"operation":"afx","action":"cancel"})")["ok"], "shared cancel accepted");
    state = process();
    check(!p->afxValuesPending() && p->inspectAfxAudioThread().effects[0].value[0] == 1.1f,
          "shared RPC cancellation promptly retires a peeked future edit");
    check(send(scheduled)["ok"], "fresh future edit after cancellation queued");
    p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    settle([&] { return !p->afxValuesPending() && p->inspectAfxAudioThread().effects[0].value[0] == 1.4f; },
           "host restore cancels future value work before restoring its registry");
    // Closed/slow editors can saturate lossy telemetry. Command time must still
    // come from the audio owner, never the old view at the front of that queue.
    for (unsigned n = 0; n < 128; ++n) { audio.clear(); p->processBlock(audio, midi); }
    scheduled.getDynamicObject()->setProperty("offset", 0);
    scheduled.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":0.65,"pan":0.25})"));
    check(send(scheduled)["ok"], "edit after saturated telemetry queued");
    state = process();
    check(!p->afxValuesPending() && p->inspectAfxAudioThread().effects[0].value[0] == 0.65f,
          "scheduled edits use a fresh audio anchor despite saturated telemetry");
    std::cout << "PASS AFX D1 processor RPC/state/legacy/CLI at " << block << " samples\n";
    return 0;
}
