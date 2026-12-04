// SPDX-License-Identifier: AGPL-3.0-only
// AFX D1 processor contract: the shared native RPC and host-state owner. The
// same `afx` operation serves the GUI and the external CLI; no DSP is duplicated
// here. State restore must reinstate the identical supported native DSP, and a
// malformed document must preserve the complete previous state.
#include "plugin/Processor.h"
#include "plugin/LocalCommandServer.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <chrono>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
static thread_local bool watching = false;
static unsigned operations = 0;
static std::atomic<long long> liveAllocations{0};
void* operator new(std::size_t n) {
    if (watching) ++operations;
    if (auto* p = std::malloc(n ? n : 1)) { ++liveAllocations; return p; }
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { if (watching) ++operations; if (p) --liveAllocations; std::free(p); }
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
    check(bank != nullptr && bank->getStringAttribute("version") == "2", "registry bank is versioned");
    const auto* effect = bank->getChildByName("Effect");
    check(effect != nullptr && effect->getStringAttribute("id") == "Gain" &&
              effect->getStringAttribute("letter") == "E" &&
              effect->getStringAttribute("backend") == "aion.afx.stereo-gain.v1" &&
              effect->getStringAttribute("processor") == "AfxStereoGainProcessor",
          "registry persists identity, letter, backend and processor");
    check(effect->getNumChildElements() == 3 &&
              effect->getChildElement(0)->getStringAttribute("name") == "gain" &&
              effect->getChildElement(1)->getStringAttribute("name") == "pan" &&
              effect->getChildElement(2)->hasTagName("Tracks"),
          "registry persists the canonical descriptors and per-track state");
    const auto* savedTracks = effect->getChildElement(2);
    check(savedTracks->getNumChildElements() == static_cast<int>(aion::afx::trackCapacity) &&
              savedTracks->getChildElement(0)->getStringAttribute("index") == "0" &&
              savedTracks->getChildElement(19)->getStringAttribute("index") == "19" &&
              savedTracks->getChildElement(0)->getChildElement(0)->getStringAttribute("name") == "gain",
          "per-track values persist in canonical order");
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
    check(p->inspectAfxAudioThread().effects[0].values[0][0] == 1.4f, "restored native DSP holds the saved values");
    check(p->inspectAudioThread(19).track.signalChain.text() == "QE", "restored chain routes the effect again");
    // Corruptions must preserve the complete previous state.
    auto load = [&](juce::XmlElement& xml) {
        juce::MemoryBlock bytes;
        p->copyXmlToBinary(xml, bytes);
        p->setStateInformation(bytes.getData(), static_cast<int>(bytes.getSize()));
        for (unsigned n = 0; n < 4; ++n) state = process();
        return state;
    };
    for (unsigned corruption = 0; corruption < 24; ++corruption) {
        auto xml = p->getXmlFromBinary(saved.getData(), static_cast<int>(saved.getSize()));
        check(xml != nullptr, "saved XML");
        auto* node = xml->getChildByName("AfxRegistry");
        check(node != nullptr, "registry bank exists");
        auto* savedEffect = node->getChildByName("Effect");
        check(savedEffect != nullptr, "saved effect exists");
        auto* savedTrackList = savedEffect->getChildElement(2);
        if (corruption == 0) node->setAttribute("version", 999);
        if (corruption == 1) savedEffect->setAttribute("letter", "Q");
        if (corruption == 2) savedEffect->setAttribute("backend", "aion.afx.stereo-gain.v9");
        if (corruption == 3) savedEffect->setAttribute("processor", "OtherProcessor");
        if (corruption == 4) savedEffect->removeChildElement(savedEffect->getChildByName("Parameter"), true);
        if (corruption == 5) savedEffect->setAttribute("extra", 1);
        if (corruption == 6) node->addChildElement(new juce::XmlElement(*savedEffect));
        if (corruption == 7) savedEffect->setAttribute("id", "");
        if (corruption == 8)
            savedTrackList->getChildElement(0)->getChildElement(0)->setAttribute("value", 9.0);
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
        if (corruption == 17) savedTrackList->getChildElement(3)->setAttribute("index", 2);
        if (corruption == 18) savedTrackList->getChildElement(4)->setAttribute("enabled", "yes");
        if (corruption == 19) savedEffect->removeChildElement(savedTrackList, true);
        if (corruption == 20) savedTrackList->removeChildElement(savedTrackList->getChildElement(5), true);
        if (corruption == 21)
            savedTrackList->getChildElement(6)->getChildElement(1)->setAttribute("name", "gain");
        if (corruption == 22) savedEffect->setAttribute("color", juce::String::repeatedString("a", 200));
        if (corruption == 23)
            savedTrackList->getChildElement(7)->addChildElement(new juce::XmlElement("Value"));
        state = load(*xml);
        check(static_cast<int>(state["afxCount"]) == 1 &&
                  std::abs(static_cast<double>(state["afx"][0]["values"]["gain"]) - 1.4) < 1e-6 &&
                  state["tracks"][19]["signalChain"].toString() == "QE",
              "malformed registry preserves the complete previous state");
        check(p->inspectAfxAudioThread().count == 1 && p->inspectAfxAudioThread().effects[0].values[0][0] == 1.4f,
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
        ->getChildElement(2)->getChildElement(0)->getChildElement(0)->getDoubleAttribute("value");
    check(static_cast<float>(tinyValue) == 1e-10f,
          "state preserves the exact float from an unread audio commit");
    p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    settle([&] { return p->inspectAfxAudioThread().effects[0].values[0][0] == 1.4f; }, "saved control restored after precision test");
    // D2: per-track ownership through the shared operation. Track 0 and track 19
    // keep independent values, enable state and native kernels; editing one never
    // rewrites the other.
    auto setTrack = [&](int track, const char* values, bool enabled) {
        auto edit = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
        edit.getDynamicObject()->setProperty("id", juce::String("Gain"));
        edit.getDynamicObject()->setProperty("track", track);
        edit.getDynamicObject()->setProperty("values", juce::JSON::parse(values));
        edit.getDynamicObject()->setProperty("enabled", enabled);
        return send(edit);
    };
    check(send([&] {
              auto edit = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
              edit.getDynamicObject()->setProperty("id", juce::String("Gain"));
              edit.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":1.4,"pan":0.1})"));
              return edit;
          }())["ok"],
          "reset baseline before per-track edits");
    settle([&] { return std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - 1.4) < 1e-6; },
           "baseline commits");
    check(setTrack(0, R"({"gain":0.2,"pan":-0.5})", true)["ok"], "track 0 edit queued");
    settle([&] { return std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - 0.2) < 1e-6; },
           "track 0 edit commits");
    check(setTrack(19, R"({"gain":1.7,"pan":0.6})", false)["ok"], "track 19 edit queued");
    settle([&] {
        return std::abs(static_cast<double>(state["afx"][0]["tracks"][19]["values"]["gain"]) - 1.7) < 1e-6 &&
               !static_cast<bool>(state["afx"][0]["tracks"][19]["enabled"]);
    }, "track 19 edit commits");
    check(std::abs(static_cast<double>(state["afx"][0]["tracks"][1]["values"]["gain"]) - 1.4) < 1e-6 &&
              static_cast<bool>(state["afx"][0]["tracks"][1]["enabled"]),
          "editing track 19 leaves every other track untouched");
    check(std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["pan"]) + 0.5) < 1e-6,
          "track 0 keeps its own pan");
    {
        const auto audioState = p->inspectAfxAudioThread();
        check(audioState.effects[0].values[0][0] == 0.2f && audioState.effects[0].values[0][1] == -0.5f,
              "audio holds track 0's accepted values");
        check(audioState.effects[0].values[19][0] == 1.7f && !audioState.effects[0].enabled[19],
              "audio holds track 19's accepted value and disabled state");
        check(audioState.effects[0].values[5][0] == 1.4f && audioState.effects[0].enabled[5],
              "audio leaves unrelated tracks on the previous state");
    }
    // Per-track edits are owned by the take they were prepared against. A clear
    // retires a queued future edit instead of letting it land on the cleared loop.
    check(setTrack(0, R"({"gain":0.9,"pan":0.0})", true)["ok"], "track 0 edit queued");
    settle([&] { return std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - 0.9) < 1e-6; },
           "track 0 edit commits before the clear");
    {
        auto scheduled = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
        scheduled.getDynamicObject()->setProperty("id", juce::String("Gain"));
        scheduled.getDynamicObject()->setProperty("track", 0);
        scheduled.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":0.35,"pan":0.0})"));
        scheduled.getDynamicObject()->setProperty("offset", 30000);
        check(send(scheduled)["ok"], "far-future per-track edit queued");
    }
    check(request(R"({"operation":"loop","action":"clear","track":0})")["ok"], "track 0 clear admitted");
    settle([&] { return !p->afxValuesPending(); }, "stale per-track edit retires");
    check(state["afxValueStatus"].toString() == "stale_track",
          "the cleared take retires its queued edit with stale_track");
    check(std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - 0.9) < 1e-6,
          "the rejected stale edit never rewrites the committed value");
    // Persist and reload the per-track state.
    juce::MemoryBlock trackSaved;
    p->getStateInformation(trackSaved);
    p->setStateInformation(trackSaved.getData(), static_cast<int>(trackSaved.getSize()));
    settle([&] {
        return std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - 0.9) < 1e-6 &&
               std::abs(static_cast<double>(state["afx"][0]["tracks"][19]["values"]["gain"]) - 1.7) < 1e-6 &&
               !static_cast<bool>(state["afx"][0]["tracks"][19]["enabled"]);
    }, "per-track values round-trip through host state");
    // Version-1 (D1) sessions stored one global value. Reading one seeds every
    // track with that accepted value and enable state instead of inventing a
    // per-track split; saving it again produces version 2.
    auto v1 = p->getXmlFromBinary(saved.getData(), static_cast<int>(saved.getSize()));
    check(v1 != nullptr, "v2 saved XML available for the v1 compatibility fixture");
    {
        auto* v1bank = v1->getChildByName("AfxRegistry");
        auto* v1effect = v1bank ? v1bank->getChildByName("Effect") : nullptr;
        check(v1bank && v1effect, "v1 fixture effect exists");
        v1bank->setAttribute("version", 1);
        v1effect->removeAttribute("color");
        v1effect->setAttribute("enabled", "0");
        v1effect->getChildElement(0)->setAttribute("value", 0.55);
        v1effect->getChildElement(1)->setAttribute("value", 0.25);
        v1effect->removeChildElement(v1effect->getChildByName("Tracks"), true);
    }
    state = load(*v1);
    settle([&] {
        return std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - 0.55) < 1e-6 &&
               std::abs(static_cast<double>(state["afx"][0]["tracks"][19]["values"]["pan"]) - 0.25) < 1e-6 &&
               !static_cast<bool>(state["afx"][0]["tracks"][19]["enabled"]);
    }, "a version-1 session seeds every track with its stored value");
    check(p->inspectAfxAudioThread().effects[0].values[19][0] == 0.55f,
          "v1 compatibility reaches every native track");
    {
        juce::MemoryBlock upgraded;
        p->getStateInformation(upgraded);
        const auto upgradedXml = p->getXmlFromBinary(upgraded.getData(), static_cast<int>(upgraded.getSize()));
        check(upgradedXml != nullptr &&
                  upgradedXml->getChildByName("AfxRegistry")->getStringAttribute("version") == "2",
              "a v1 session is rewritten as per-track version 2");
    }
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
        const auto savedGain = pendingEffect->getChildElement(2)->getChildElement(0)
                                   ->getChildElement(0)->getStringAttribute("value").getDoubleValue();
        check(std::abs(savedGain - committedGain) < 1e-9, "state keeps the committed value until the audio receipt");
    }
    settle([&] { return std::abs(static_cast<double>(state["afx"][0]["values"]["gain"]) - 1.1) < 1e-6; },
           "scheduled edit commits after its receipt");
    check(std::abs(p->inspectAfxAudioThread().effects[0].values[0][0] - 1.1f) <= 1e-6f,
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
    check(!p->afxValuesPending() && p->inspectAfxAudioThread().effects[0].values[0][0] == 1.1f,
          "shared RPC cancellation promptly retires a peeked future edit");
    check(send(scheduled)["ok"], "fresh future edit after cancellation queued");
    p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    settle([&] { return !p->afxValuesPending() && p->inspectAfxAudioThread().effects[0].values[0][0] == 1.4f; },
           "host restore cancels future value work before restoring its registry");
    // Closed/slow editors can saturate lossy telemetry. Command time must still
    // come from the audio owner, never the old view at the front of that queue.
    for (unsigned n = 0; n < 128; ++n) { audio.clear(); p->processBlock(audio, midi); }
    scheduled.getDynamicObject()->setProperty("offset", 0);
    scheduled.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":0.65,"pan":0.25})"));
    check(send(scheduled)["ok"], "edit after saturated telemetry queued");
    state = process();
    check(!p->afxValuesPending() && p->inspectAfxAudioThread().effects[0].values[0][0] == 0.65f,
          "scheduled edits use a fresh audio anchor despite saturated telemetry");
    // D2.1: lifecycle atomicity on the exact shared product operation. A refused
    // replacement, a full registry and a cancelled install must leave the
    // committed registry, its routing and the audio owner exactly as they were.
    settle([&] { return state["tracks"][19]["signalChain"].toString() == "QE"; },
           "restored routing is applied before the AFX lifecycle checks");
    const auto audioBefore = p->inspectAfxAudioThread();
    const auto revisionBefore = static_cast<juce::int64>(state["afxRevision"]);
    const auto instanceBefore = static_cast<int>(state["afx"][0]["instance"]);
    const auto gainBefore = static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]);
    {
        // Same identity, unusable schema: the previously working effect survives.
        auto replacement = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
        replacement.getDynamicObject()->setProperty(
            "document", juce::String(document("Gain", "E", 0.8, -0.3, "WrongProcessor")));
        const auto reply = send(replacement);
        check(!static_cast<bool>(reply["ok"]) && reply["afxStatus"].toString() == "unsupported",
              "a replacement with an unusable processor is refused before admission");
        state = process();
        check(static_cast<int>(state["afxCount"]) == 1 && state["afx"][0]["id"].toString() == "Gain" &&
                  state["afx"][0]["letter"].toString() == "E" &&
                  static_cast<int>(state["afx"][0]["instance"]) == instanceBefore &&
                  static_cast<juce::int64>(state["afxRevision"]) == revisionBefore &&
                  std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - gainBefore) < 1e-6,
              "a failed replacement retains the previously working effect");
        check(p->inspectAfxAudioThread().count == audioBefore.count &&
                  p->inspectAfxAudioThread().effects[0].values == audioBefore.effects[0].values &&
                  p->inspectAfxAudioThread().effects[0].instance == audioBefore.effects[0].instance,
              "a failed replacement never reaches the audible registry");
        check(state["tracks"][19]["signalChain"].toString() == "QE" &&
                  p->inspectAudioThread(19).track.signalChain.text() == "QE",
              "a failed replacement keeps the routed chain");
    }
    {
        // A valid replacement cancelled before the audio callback is never
        // installed, yet ownership must still settle its exact receipt.
        auto replacement = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
        replacement.getDynamicObject()->setProperty("document",
                                                    juce::String(document("Gain", "E", 0.31, 0.44)));
        const auto reply = send(replacement);
        check(reply["ok"] && reply["afxStatus"].toString() == "queued",
              "a valid replacement is queued before its cancellation");
        check(request(R"({"operation":"afx","action":"cancel"})")["ok"], "replacement cancellation accepted");
        state = process();
        check(!p->afxPending(), "the cancelled install drains its terminal receipt");
        check(state["afxLastStatus"].toString() == "cancelled", "the cancelled install reports cancelled");
        check(static_cast<int>(state["afxCount"]) == 1 &&
                  static_cast<int>(state["afx"][0]["instance"]) == instanceBefore &&
                  std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - gainBefore) < 1e-6,
              "a cancelled replacement never changes the committed registry");
        check(p->inspectAfxAudioThread().count == audioBefore.count &&
                  p->inspectAfxAudioThread().effects[0].values == audioBefore.effects[0].values,
              "a cancelled replacement never reaches audio");
        check(state["tracks"][19]["signalChain"].toString() == "QE", "a cancelled replacement keeps routing");
    }
    {
        // A host load can arrive while a scheduled edit still owns its receipt.
        // That transient owner state must wait for the receipt, not fail the load.
        auto futureEdit = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
        futureEdit.getDynamicObject()->setProperty("id", juce::String("Gain"));
        futureEdit.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":0.31,"pan":0.02})"));
        futureEdit.getDynamicObject()->setProperty("offset", 30000);
        check(send(futureEdit)["ok"], "a future edit owns its receipt before the host load");
        check(p->afxValuesPending(), "the scheduled edit is pending when the host load arrives");
        p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        auto duringRestore = snapshot(); // First message service point; no callback ran in between.
        check(!static_cast<bool>(duringRestore["afxRestoreFailed"]),
              "a pending value receipt is not a failed registry restore");
        check(static_cast<bool>(duringRestore["afxRestorePending"]),
              "the host load stays pending until the exact receipt retires the edit");
        settle([&] {
            return !p->afxValuesPending() && !static_cast<bool>(state["afxRestorePending"]) &&
                   !static_cast<bool>(state["afxRestoreFailed"]) &&
                   std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - 1.4) < 1e-6;
        }, "a host load waits for a pending value receipt and then restores");
        check(p->inspectAfxAudioThread().effects[0].values[0][0] == 1.4f,
              "the waiting host load reaches every audible track after the receipt");
    }
    {
        // The documented storage bound is a refusal, never a partial registry.
        unsigned expectedCount = 1;
        for (const char code : std::string_view("JLMNPRS")) {
            auto fill = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
            fill.getDynamicObject()->setProperty(
                "document", juce::String(document(std::string("Fill") + code, std::string(1, code), 1.0, 0.0)));
            const auto reply = send(fill);
            check(reply["ok"] && reply["afxStatus"].toString() == "queued", "a capacity fill effect is queued");
            ++expectedCount;
            settle([&] { return static_cast<int>(state["afxCount"]) == static_cast<int>(expectedCount); },
                   "a capacity fill effect commits");
        }
        check(static_cast<int>(state["afxCount"]) == static_cast<int>(aion::afx::effectCapacity),
              "the file-defined registry reaches its documented bound");
        auto overflow = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
        overflow.getDynamicObject()->setProperty("document",
                                                 juce::String(document("OneTooMany", "W", 1.0, 0.0)));
        const auto reply = send(overflow);
        check(!static_cast<bool>(reply["ok"]) && reply["afxStatus"].toString() == "invalid",
              "a ninth effect is refused");
        state = process();
        check(static_cast<int>(state["afxCount"]) == static_cast<int>(aion::afx::effectCapacity) &&
                  std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - 1.4) < 1e-6 &&
                  static_cast<int>(state["afx"][0]["instance"]) == instanceBefore,
              "a full registry keeps every committed effect");
        check(p->inspectAfxAudioThread().count == static_cast<unsigned>(aion::afx::effectCapacity) &&
                  p->inspectAfxAudioThread().effects[0].values[0][0] == 1.4f,
              "a full registry keeps the audible set unchanged");
        check(state["tracks"][19]["signalChain"].toString() == "QE" &&
                  p->inspectAudioThread(19).track.signalChain.text() == "QE",
              "a full registry keeps its routed chain");
    }
    {
        // Ownership must still accept ordinary work after every refusal.
        auto recovery = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
        recovery.getDynamicObject()->setProperty("id", juce::String("Gain"));
        recovery.getDynamicObject()->setProperty("track", 0);
        recovery.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":0.42,"pan":-0.1})"));
        check(send(recovery)["ok"], "a normal edit is accepted after every refusal");
        settle([&] {
            return std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - 0.42) < 1e-6;
        }, "a normal edit commits after every refusal");
        check(std::abs(p->inspectAfxAudioThread().effects[0].values[0][0] - 0.42f) < 1e-6f,
              "the recovered edit reaches its exact audible track");
    }
    {
        // A host reconfigure retires an unserviced scheduled edit as
        // stale_generation; it must never land on the new generation, and the
        // new generation must still accept a fresh edit.
        auto futureEdit = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
        futureEdit.getDynamicObject()->setProperty("id", juce::String("Gain"));
        futureEdit.getDynamicObject()->setProperty("track", 0);
        futureEdit.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":0.22,"pan":0.05})"));
        futureEdit.getDynamicObject()->setProperty("offset", 30000);
        check(send(futureEdit)["ok"] && p->afxValuesPending(),
              "a future edit owns its receipt before the reconfigure");
        p->prepareToPlay(48000, block);
        state = process();
        check(!p->afxValuesPending(), "a reconfigure retires the unserviced edit");
        check(state["afxValueStatus"].toString() == "stale_generation",
              "the retired edit reports stale_generation");
        check(std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - 0.42) < 1e-6,
              "a retired old-generation edit never revives its committed value");
        check(std::abs(p->inspectAfxAudioThread().effects[0].values[0][0] - 0.42f) < 1e-6f,
              "a retired old-generation edit never reaches the new callback");
        auto sendCurrent = [&](const juce::var& value) {
            auto copy = value;
            auto* object = copy.getDynamicObject();
            object->setProperty("generation", static_cast<int>(state["generation"]));
            object->setProperty("expiresAt", static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return p->request({copy});
        };
        auto freshEdit = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
        freshEdit.getDynamicObject()->setProperty("id", juce::String("Gain"));
        freshEdit.getDynamicObject()->setProperty("track", 0);
        freshEdit.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":0.5,"pan":0.0})"));
        check(sendCurrent(freshEdit)["ok"], "the new generation accepts a fresh edit");
        settle([&] {
            return std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - 0.5) < 1e-6;
        }, "the fresh edit commits on the new generation");
        check(std::abs(p->inspectAfxAudioThread().effects[0].values[0][0] - 0.5f) < 1e-6f,
              "the fresh edit reaches the new audio callback");
    }
    // D2.2: one asynchronous native picker intent. Its completion is valid only
    // for the exact token captured when it opened; cancel, a newer chooser, a
    // host state load and a reconfigure retire it without touching committed
    // effects, routing, values or the audible owner.
    {
        const auto tempRoot = juce::File::getSpecialLocation(juce::File::tempDirectory);
        const auto writeEffect = [&](const juce::String& tag, double gain) {
            const auto file = tempRoot.getNonexistentChildFile(
                "aion-afx-d22-" + tag + "-" + juce::Uuid().toString(), ".afx");
            check(file.replaceWithText(juce::String(document("Gain", "E", gain, 0.0))),
                  "D2.2 fixture document written");
            return file;
        };
        const auto lateFile = writeEffect("late", 0.91);
        const auto firstFile = writeEffect("first", 0.23);
        const auto secondFile = writeEffect("second", 0.41);
        const auto thirdFile = writeEffect("third", 0.52);
        const auto gainNow = [&] {
            return static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]);
        };
        const auto baselineCount = static_cast<int>(state["afxCount"]);
        const auto baselineGain = gainNow();
        const auto baselineMessage = state["afxPickerMessage"].toString();
        const auto baselineAudio = p->inspectAfxAudioThread();
        // A is cancelled, B owns the pending import, then A's valid completion
        // arrives while B waits. A must change nothing; B must import once.
        const auto tokenA = p->beginAfxChooserForTest(false);
        check(tokenA != 0 && p->afxChooserOpenForTest(), "chooser A owns a pending import");
        check(p->beginAfxChooserForTest(false) == 0, "a second chooser is refused while A is open");
        check(request(R"({"operation":"afx","action":"cancel"})")["ok"], "AFX cancel accepted");
        check(!p->afxChooserOpenForTest(), "AFX cancel retires the open chooser");
        const auto tokenB = p->beginAfxChooserForTest(false);
        check(tokenB != 0 && tokenB != tokenA && p->afxChooserOpenForTest(),
              "chooser B opens after A is cancelled");
        p->completeAfxChooserForTest(tokenA, lateFile.getFullPathName());
        check(p->afxChooserOpenForTest(), "A's late completion cannot release B's ownership");
        check(p->beginAfxChooserForTest(false) == 0, "B still owns the pending import");
        state = process();
        check(static_cast<int>(state["afxCount"]) == baselineCount &&
                  std::abs(gainNow() - baselineGain) < 1e-6,
              "A's late valid file never imports or rewrites a value");
        check(state["afxPickerMessage"].toString() == baselineMessage,
              "A's late completion publishes no status");
        check(p->inspectAfxAudioThread().effects[0].values == baselineAudio.effects[0].values,
              "A's late completion leaves the audible owner unchanged");
        p->completeAfxChooserForTest(tokenB, firstFile.getFullPathName());
        check(!p->afxChooserOpenForTest(), "B's completion releases its own ownership");
        p->completeAfxChooserForTest(tokenB, lateFile.getFullPathName());
        settle([&] { return std::abs(gainNow() - 0.23) < 1e-6; }, "B imports exactly one effect");
        check(state["afxPickerMessage"].toString() == "queued", "B publishes its accepted status");
        check(!static_cast<bool>(state["afx"][0]["tracks"][0]["enabled"]),
              "the chooser's original disabled default is honored");
        check(std::abs(p->inspectAfxAudioThread().effects[0].values[0][0] - 0.23f) < 1e-6f,
              "B reaches the audible registry exactly once");
        const auto* descriptors = state["afx"][0]["parameterList"].getArray();
        check(descriptors != nullptr && descriptors->size() == 2 &&
                  (*descriptors)[0]["name"].toString() == "gain" &&
                  std::abs(static_cast<double>((*descriptors)[0]["max"]) - 2.0) < 1e-6,
              "B's accepted descriptors drive the generated controls");
        // OS Cancel completes with no file: ownership is released, nothing imports.
        const auto tokenCancel = p->beginAfxChooserForTest(false);
        p->completeAfxChooserForTest(tokenCancel, juce::String());
        check(!p->afxChooserOpenForTest(), "an OS cancel releases the chooser");
        p->completeAfxChooserForTest(tokenCancel, lateFile.getFullPathName());
        state = process();
        check(std::abs(gainNow() - 0.23) < 1e-6 && state["afxPickerMessage"].toString() == "queued",
              "an OS cancel imports and publishes nothing");
        // A completed-but-unserviced selection is superseded by the next chooser.
        const auto tokenD = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenD, lateFile.getFullPathName());
        const auto tokenE = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenE, secondFile.getFullPathName());
        settle([&] { return std::abs(gainNow() - 0.41) < 1e-6; },
               "a superseding chooser owns the only import");
        check(!p->afxChooserOpenForTest(), "the superseding chooser completed");
        check(std::abs(p->inspectAfxAudioThread().effects[0].values[0][0] - 0.41f) < 1e-6f,
              "a completed-but-unserviced earlier selection never imports");
        // Cancelling a completed-but-unserviced selection retires it as well.
        const auto tokenPark = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenPark, lateFile.getFullPathName());
        check(request(R"({"operation":"afx","action":"cancel"})")["ok"],
              "cancel of a completed selection accepted");
        state = process();
        check(std::abs(gainNow() - 0.41) < 1e-6 && state["afxPickerMessage"].toString() == "queued",
              "a cancelled completed selection never imports or publishes status");
        check(!p->afxChooserOpenForTest(), "a cancelled completed selection releases its ownership");
        // A completed selection waits for an outstanding value receipt instead of
        // being dropped as a transient busy refusal.
        auto sendNow = [&](const juce::var& value) {
            auto copy = value;
            auto* object = copy.getDynamicObject();
            object->setProperty("generation", static_cast<int>(state["generation"]));
            object->setProperty("expiresAt", static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return p->request({copy});
        };
        const auto tokenWait = p->beginAfxChooserForTest(true);
        auto waitingEdit = juce::JSON::parse(
            R"({"operation":"afx","action":"set","id":"Gain","track":0,"values":{"gain":0.77,"pan":0.0}})");
        check(sendNow(waitingEdit)["ok"] && p->afxValuesPending(),
              "a value receipt owns the owner before the picker completion");
        p->completeAfxChooserForTest(tokenWait, thirdFile.getFullPathName());
        state = process();
        check(state["afxPickerMessage"].toString() != "busy",
              "a completed picker selection is not dropped as a transient busy refusal");
        settle([&] { return std::abs(gainNow() - 0.52) < 1e-6; },
               "the picker import follows the retired value receipt");
        check(std::abs(p->inspectAfxAudioThread().effects[0].values[0][0] - 0.52f) < 1e-6f,
              "the deferred picker import reaches audio once the owner is idle");
        // Read and parse refusals publish their exact reason without a mutation,
        // and a fresh chooser recovers afterwards.
        const auto emptyFile = tempRoot.getNonexistentChildFile(
            "aion-afx-d22-empty-" + juce::Uuid().toString(), ".afx");
        check(emptyFile.create(), "empty picker fixture created");
        const auto messageBeforeCancel = state["afxPickerMessage"].toString();
        const auto tokenCancelEmpty = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenCancelEmpty, emptyFile.getFullPathName());
        check(request(R"({"operation":"afx","action":"cancel"})")["ok"],
              "cancel completed invalid selection before ordinary request service");
        state = process();
        check(state["afxPickerMessage"].toString() == messageBeforeCancel,
              "cancel retires completed selection before any file read or status publication");
        const auto tokenEmpty = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenEmpty, emptyFile.getFullPathName());
        state = process();
        check(state["afxPickerMessage"].toString() == "empty_document",
              "a picker read refusal publishes its exact reason");
        check(std::abs(gainNow() - 0.52) < 1e-6, "a picker read refusal leaves the committed effect");
        const auto malformedFile = tempRoot.getNonexistentChildFile(
            "aion-afx-d22-malformed-" + juce::Uuid().toString(), ".afx");
        check(malformedFile.replaceWithText("{}"), "malformed picker fixture written");
        const auto tokenMalformed = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenMalformed, malformedFile.getFullPathName());
        state = process();
        check(state["afxPickerMessage"].toString() == "invalid",
              "a picker parse refusal publishes the shared admission status");
        check(std::abs(gainNow() - 0.52) < 1e-6 &&
                  std::abs(p->inspectAfxAudioThread().effects[0].values[0][0] - 0.52f) < 1e-6f,
              "a picker parse refusal leaves the committed and audible effect");
        const auto tokenFresh = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenFresh, firstFile.getFullPathName());
        settle([&] { return std::abs(gainNow() - 0.23) < 1e-6; },
               "a fresh chooser recovers after a refusal");
        check(std::abs(p->inspectAfxAudioThread().effects[0].values[0][0] - 0.23f) < 1e-6f,
              "the recovered chooser import reaches audio");
        // A host state load retires an open chooser; its later completion cannot
        // overwrite the restored registry or publish a stale status.
        const auto tokenHost = p->beginAfxChooserForTest(true);
        p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        state = process();
        check(!p->afxChooserOpenForTest(), "a host load retires the open chooser");
        p->completeAfxChooserForTest(tokenHost, lateFile.getFullPathName());
        settle([&] {
            return static_cast<int>(state["afxCount"]) == 1 &&
                   std::abs(gainNow() - 1.4) < 1e-6 &&
                   !static_cast<bool>(state["afxRestorePending"]);
        }, "a late selection cannot overwrite a restored host state");
        check(std::abs(p->inspectAfxAudioThread().effects[0].values[0][0] - 1.4f) < 1e-6f,
              "the restored host state keeps the audible value");
        check(state["afxPickerMessage"].toString() == "queued",
              "the host-retired selection publishes no status");
        // A reconfigure retires a completed-but-unserviced selection and its
        // generation; a chooser opened afterwards imports normally.
        const auto tokenGen = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenGen, lateFile.getFullPathName());
        p->prepareToPlay(48000, block);
        state = process();
        check(!p->afxChooserOpenForTest(), "a reconfigure retires the pending chooser");
        check(std::abs(gainNow() - 1.4) < 1e-6 &&
                  std::abs(p->inspectAfxAudioThread().effects[0].values[0][0] - 1.4f) < 1e-6f,
              "a late picker selection cannot cross a reconfigure");
        check(state["afxPickerMessage"].toString() == "queued",
              "the reconfigure-retired selection publishes no status");
        const auto tokenAfter = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenAfter, secondFile.getFullPathName());
        settle([&] { return std::abs(gainNow() - 0.41) < 1e-6; },
               "a chooser opened after a reconfigure imports");
        check(std::abs(p->inspectAfxAudioThread().effects[0].values[0][0] - 0.41f) < 1e-6f,
              "the post-reconfigure import reaches the new generation");
        for (const auto& file : {lateFile, firstFile, secondFile, thirdFile, emptyFile, malformedFile})
            check(file.deleteFile(), "D2.2 fixture removed");
    }
    for (unsigned n = 0; n < 8; ++n) (void)snapshot();
    const auto liveBefore = liveAllocations.load();
    for (unsigned n = 0; n < 200; ++n) (void)snapshot();
    const auto growth = liveAllocations.load() - liveBefore;
    std::cout << "AFX repeated snapshot live-allocation growth=" << growth << '\n';
    check(growth == 0, "repeated AFX snapshots retain no allocations after their replies are released");
    std::cout << "PASS AFX D1 processor RPC/state/legacy/CLI at " << block << " samples\n";
    return 0;
}
