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
std::string lowpassDocument(std::string_view name, std::string_view code, double cutoff, double cutoffMin,
                            double cutoffMax, double resonance, double resonanceMin,
                            double resonanceMax) {
    const auto number = [](double value) {
        char buffer[32]{};
        std::snprintf(buffer, sizeof buffer, "%.6g", value);
        return std::string(buffer);
    };
    return "{\"name\":\"" + std::string(name) + "\",\"code\":\"" + std::string(code) +
           "\",\"nativeBackend\":\"aion.afx.stereo-lowpass.v1\",\"processorName\":\"AfxStereoLowpassProcessor\"" +
           ",\"parameters\":[{\"name\":\"cutoff\",\"defaultValue\":" + number(cutoff) + ",\"min\":" +
           number(cutoffMin) + ",\"max\":" + number(cutoffMax) + "},{\"name\":\"resonance\",\"defaultValue\":" +
           number(resonance) + ",\"min\":" + number(resonanceMin) + ",\"max\":" + number(resonanceMax) + "}]}";
}
}
// Message-owned float evidence must release the shared export slot even when
// prepare invalidates the queued request. A later real WAV export must recover.
static void floatExportRegression(int block) {
    auto p=std::make_unique<AionProcessor>();
    p->setPlayConfigDetails(2,2,48000,block);p->prepareToPlay(48000,block);
    juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;midi.ensureSize(1024);
    auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto tick=[&]{
        for(int i=0;i<block;++i){audio.setSample(0,i,.2f*std::sin(i*.11f));audio.setSample(1,i,.3f*std::cos(i*.09f));}
        const auto before=operations;watching=true;p->processBlock(audio,midi);watching=false;
        check(operations==before,"float export regression zero callback allocation/free");
        return snapshot();
    };
    auto send=[&](const char* json){auto request=juce::JSON::parse(json);auto now=snapshot();
        request.getDynamicObject()->setProperty("generation",now["generation"]);
        request.getDynamicObject()->setProperty("expiresAt",double(juce::Time::currentTimeMillis()+4000));
        return p->request({request});};
    auto record=[&]{
        check(send(R"({"operation":"setParameter","id":"syncMode","value":0})")["ok"],"float export sync-off");
        check(send(R"({"operation":"loop","action":"record","track":0})")["ok"],"float export record");
        for(int n=0;n<12;++n)tick();
        check(send(R"({"operation":"loop","action":"finish","track":0})")["ok"],"float export finish");
        for(unsigned n=0;n<1000;++n){const auto state=tick();if(static_cast<int>(state["tracks"][0]["length"])>0&&
            (state["tracks"][0]["state"].toString()=="playing"||state["tracks"][0]["state"].toString()=="stopped"))return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        check(false,"float export clip commits");
    };
    auto take=[&](aion::WavExport& out){for(unsigned n=0;n<1000;++n){tick();
        if(p->takeClipFloatForTest(0,out))return;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        check(false,"float export terminates even when stale/failed");};
    tick();record();
    check(p->exportClipFloatForTest(0),"float request admitted before prepare");
    check(!p->exportClipFloatForTest(0),"float request is single-owner");
    p->prepareToPlay(48000,block);
    aion::WavExport stale;take(stale);
    check(stale.floatLeft.empty()&&stale.bytes.empty(),"stale float result is terminal and empty");
    record();
    check(p->exportClipFloatForTest(0),"fresh float request recovers after stale generation");
    aion::WavExport fresh;take(fresh);
    check(!fresh.floatLeft.empty()&&fresh.floatLeft.size()==fresh.floatRight.size(),"fresh exact stereo float result");
    check(fresh.generation==static_cast<unsigned>(static_cast<int>(snapshot()["generation"])),"fresh float generation");
    auto state=snapshot();auto wav=juce::JSON::parse(R"({"operation":"exportLoop","track":0,"filename":"float_recovery.wav"})");
    wav.getDynamicObject()->setProperty("generation",state["generation"]);
    wav.getDynamicObject()->setProperty("waveformId",state["tracks"][0]["waveformId"]);
    check(p->request({wav})["ok"],"product WAV admission recovers after stale and successful float exports");
    check(!p->exportClipFloatForTest(0),"float evidence cannot take an active product WAV owner");
    p->cancelExport();
    std::cout<<"PASS float evidence stale-generation drain, fresh stereo export and product WAV recovery at "<<block<<'\n';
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
    // D2.3: bounded, sequence-owned GUI import feedback for the native file
    // route. Every case uses the same production ownership path as the real
    // FileChooser callback and the message service; no production bypass RPC.
    {
        const auto tempRoot = juce::File::getSpecialLocation(juce::File::tempDirectory);
        juce::Array<juce::File> fixtures;
        const auto writeDoc = [&](const juce::String& tag, std::string_view name,
                                  std::string_view code, double gain) {
            auto file = tempRoot.getNonexistentChildFile("aion-afx-d23-" + tag + "-" + juce::Uuid().toString(), ".afx");
            check(file.replaceWithText(juce::String(document(std::string(name), std::string(code), gain, 0.0))),
                  "D2.3 fixture document written");
            fixtures.add(file);
            return file;
        };
        const auto stage = [&] { return state["afxImportStage"].toString(); };
        const auto serial = [&] { return static_cast<juce::int64>(state["afxImportSerial"]); };
        const auto requestNow = [&] { return static_cast<juce::int64>(state["afxImportRequest"]); };
        const auto reason = [&] { return state["afxImportReason"].toString(); };
        const auto gainNow = [&] { return static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]); };
        // Earlier reconfigure cases changed the audio generation; re-read the
        // current one for every D2.3 request instead of using the startup value.
        const auto sendNow = [&](const juce::var& value) {
            auto copy = value;
            auto* object = copy.getDynamicObject();
            object->setProperty("generation", static_cast<int>(state["generation"]));
            object->setProperty("expiresAt", static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return p->request({copy});
        };
        state = process();
        const auto countBefore = static_cast<int>(state["afxCount"]);
        const auto baselineGain = gainNow();
        const auto baselineAudio = p->inspectAfxAudioThread();
        const auto unchanged = [&] {
            return static_cast<int>(state["afxCount"]) == countBefore &&
                   std::abs(gainNow() - baselineGain) < 1e-6 &&
                   p->inspectAfxAudioThread().effects[0].values == baselineAudio.effects[0].values;
        };
        // Opening the chooser publishes its own stage; an OS Cancel is terminal
        // and imports nothing, never a queued or ready claim.
        const auto tokenChoosing = p->beginAfxChooserForTest(false);
        state = snapshot();
        const auto serialChoosing = serial();
        check(stage() == "choosing" && reason().isEmpty(), "the open chooser publishes the choosing stage");
        check(static_cast<int>(state["afxImportGeneration"]) == static_cast<int>(state["generation"]),
              "the choosing stage names the audio generation it was opened under");
        p->completeAfxChooserForTest(tokenChoosing, juce::String());
        state = snapshot();
        check(stage() == "cancelled" && serial() > serialChoosing, "an OS Cancel publishes the cancelled stage");
        check(unchanged(), "an OS Cancel imports nothing");
        // Read/parse/owner refusals publish their exact native reason and leave
        // the committed registry and audible owner untouched.
        const auto emptyFile = tempRoot.getNonexistentChildFile(
            "aion-afx-d23-empty-" + juce::Uuid().toString(), ".afx");
        check(emptyFile.create(), "D2.3 empty fixture created");
        fixtures.add(emptyFile);
        const auto tokenEmpty = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenEmpty, emptyFile.getFullPathName());
        state = snapshot();
        check(stage() == "refused" && reason() == "empty_document",
              "an empty file publishes its exact refusal");
        check(unchanged(), "an empty-file refusal leaves the committed effect");
        const auto legacyFile = tempRoot.getNonexistentChildFile(
            "aion-afx-d23-legacy-" + juce::Uuid().toString(), ".afx");
        check(legacyFile.replaceWithText(juce::String(
                  "{\"name\":\"Legacy\",\"code\":\"J\",\"processorName\":\"LegacyProcessor\",\"parameters\":"
                  "[{\"name\":\"gain\",\"min\":0,\"max\":2,\"defaultValue\":0.5},"
                  "{\"name\":\"pan\",\"min\":-1,\"max\":1,\"defaultValue\":0}]}")),
              "D2.3 unsupported fixture written");
        fixtures.add(legacyFile);
        const auto tokenLegacy = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenLegacy, legacyFile.getFullPathName());
        state = snapshot();
        check(stage() == "refused" && reason().contains("no_executable_payload"),
              "an unsupported native payload publishes its exact refusal");
        check(unchanged(), "an unsupported refusal leaves the committed effect");
        const auto malformedFile = tempRoot.getNonexistentChildFile(
            "aion-afx-d23-malformed-" + juce::Uuid().toString(), ".afx");
        check(malformedFile.replaceWithText("{}"), "D2.3 malformed fixture written");
        fixtures.add(malformedFile);
        const auto tokenMalformed = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenMalformed, malformedFile.getFullPathName());
        state = snapshot();
        check(stage() == "refused" && reason().isNotEmpty(),
              "a malformed document publishes its native reason");
        check(unchanged(), "a malformed document leaves the committed effect");
        // Admission is not success: the exact install receipt is what publishes
        // ready, and it must name this import's own request and identity.
        const auto goodFile = writeDoc("good", "Gain", "E", 0.62);
        const auto tokenGood = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenGood, goodFile.getFullPathName());
        state = snapshot();
        const auto serialQueued = serial();
        const auto goodRequest = requestNow();
        check(stage() == "queued" && reason() == "queued", "a selected file is queued, not applied");
        check(state["afxImportEffect"].toString() == "Gain", "the queued caption names the import identity");
        check(goodRequest > 0 && static_cast<juce::int64>(state["afxLastRequest"]) != goodRequest,
              "the queued caption owns a new install request");
        check(std::abs(gainNow() - baselineGain) < 1e-6, "admission does not claim the audio value");
        state = process();
        check(stage() == "ready" && serial() > serialQueued, "the exact audio receipt publishes ready");
        check(requestNow() == static_cast<juce::int64>(state["afxLastRequest"]),
              "the ready caption names its own install request");
        check(reason() == "ready" && state["afxImportEffect"].toString() == "Gain" &&
                  state["afxImportLetter"].toString() == "E",
              "the ready caption carries the accepted identity and letter");
        check(std::abs(gainNow() - 0.62) < 1e-6, "the ready import is the committed effect");
        // A busy/deferred owner keeps the selection pending. It is not a refusal
        // and it never borrows the value receipt that currently owns the owner.
        auto deferredEdit = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
        deferredEdit.getDynamicObject()->setProperty("id", juce::String("Gain"));
        deferredEdit.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"gain":0.33,"pan":0.0})"));
        deferredEdit.getDynamicObject()->setProperty("offset", 30000);
        check(sendNow(deferredEdit)["ok"] && p->afxValuesPending(), "a value receipt owns the owner before the picker");
        const auto deferredFile = writeDoc("deferred", "Gain", "E", 0.67);
        const auto tokenDeferred = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenDeferred, deferredFile.getFullPathName());
        state = snapshot();
        check(stage() == "choosing" && p->afxValuesPending() && reason().isEmpty(),
              "a busy owner keeps the import pending rather than refused");
        bool deferredReady = false;
        for (unsigned n = 0; n < 1200 && !deferredReady; ++n) {
            state = process();
            deferredReady = stage() == "ready";
        }
        check(deferredReady, "the deferred picker import settles after its owned receipt");
        check(requestNow() == static_cast<juce::int64>(state["afxLastRequest"]) &&
                  std::abs(gainNow() - 0.67) < 1e-6,
              "the deferred import reports its own exact receipt and value");
        // A newer chooser replaces A's pending caption. A's own receipt can never
        // turn B's caption ready, and B reports only its own request.
        const auto fileA = writeDoc("a", "Gain", "E", 0.71);
        const auto fileB = writeDoc("b", "Gain", "E", 0.78);
        const auto tokenA = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenA, fileA.getFullPathName());
        state = snapshot();
        check(stage() == "queued", "import A is queued");
        const auto requestA = requestNow();
        const auto serialA = serial();
        const auto tokenB = p->beginAfxChooserForTest(true);
        state = snapshot();
        check(stage() == "choosing" && serial() > serialA && requestNow() == 0,
              "a newer chooser supersedes A's pending caption");
        state = process();
        check(stage() == "choosing" && requestNow() == 0,
              "A's exact receipt never revives B's caption as ready");
        p->completeAfxChooserForTest(tokenB, fileB.getFullPathName());
        state = snapshot();
        check(stage() == "queued" && requestNow() > 0 && requestNow() != requestA,
              "B is queued under its own install request");
        const auto requestB = requestNow();
        state = process();
        check(stage() == "ready" && requestNow() == requestB &&
                  static_cast<juce::int64>(state["afxLastRequest"]) == requestB,
              "B's ready caption matches B's exact install receipt");
        check(std::abs(gainNow() - 0.78) < 1e-6, "B's accepted import is the committed effect");
        // A host state load is the new authority: the old caption is retired and
        // a late receipt cannot revive it over the restored registry.
        const auto hostFile = writeDoc("host", "Gain", "E", 0.83);
        const auto tokenHost = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenHost, hostFile.getFullPathName());
        state = snapshot();
        check(stage() == "queued", "the pre-load import is queued");
        p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        state = snapshot();
        check(stage() == "none", "a host load retires the import caption immediately");
        settle([&] {
            return static_cast<int>(state["afxCount"]) == 1 &&
                   !static_cast<bool>(state["afxRestorePending"]) &&
                   std::abs(gainNow() - 1.4) < 1e-6;
        }, "the host restore settles after the retired caption");
        check(stage() == "none", "a late import receipt never revives a host-retired caption");
        // A reconfigure retires the pending generation's caption. The accepted
        // registry intent is still republished into the new generation by the
        // owner's documented reconfigure contract, but that new install owns a
        // different request and must never revive the retired caption.
        const auto genFile = writeDoc("gen", "Gain", "E", 0.91);
        const auto tokenGen = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenGen, genFile.getFullPathName());
        state = snapshot();
        check(stage() == "queued", "the pre-reconfigure import is queued");
        p->prepareToPlay(48000, block);
        state = snapshot();
        check(stage() == "none", "a reconfigure retires its pending import caption");
        settle([&] { return !p->afxPending() && std::abs(gainNow() - 0.91) < 1e-6; },
               "the republished post-reconfigure intent settles");
        check(stage() == "none", "the republished install never revives the retired caption");
        // Editor close/reload uses the lifecycle cancellation: any caption is
        // retired so the next document cannot inherit it.
        const auto reloadFile = writeDoc("reload", "Gain", "E", 0.95);
        const auto tokenReload = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenReload, reloadFile.getFullPathName());
        state = snapshot();
        check(stage() == "queued", "the pre-reload import is queued");
        p->cancelAfxChooser();
        state = snapshot();
        check(stage() == "none", "a lifecycle cancellation retires the import caption");
        state = process();
        check(stage() == "none", "a closed document's import never revives its caption");
        // An explicit user cancel names the cancelled import request and leaves
        // the previously committed effect untouched.
        const auto committedBeforeCancel = gainNow();
        const auto cancelFile = writeDoc("cancel", "Gain", "E", 0.98);
        const auto tokenUser = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenUser, cancelFile.getFullPathName());
        state = snapshot();
        const auto userRequest = requestNow();
        check(stage() == "queued", "the pre-cancel import is queued");
        check(request(R"({"operation":"afx","action":"cancel"})")["ok"], "explicit AFX cancel accepted");
        state = snapshot();
        check(stage() == "queued" && requestNow() == userRequest,
              "cancellation intent waits for its own exact terminal receipt");
        const auto serialCancelled = serial();
        state = process();
        check(stage() == "cancelled" && serial() > serialCancelled && requestNow() == userRequest,
              "the exact cancelled receipt publishes the terminal caption");
        check(std::abs(gainNow() - committedBeforeCancel) < 1e-6,
              "a cancelled import leaves the committed effect");
        // Audio can install before the message owner consumes its receipt. A
        // later cancel must report that audible fact, not fabricate cancellation.
        const auto appliedFile = writeDoc("applied", "Gain", "E", 0.68);
        const auto tokenApplied = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenApplied, appliedFile.getFullPathName());
        state = snapshot();
        const auto appliedRequest = requestNow();
        check(stage() == "queued", "applied-before-cancel fixture is admitted");
        audio.clear();
        const unsigned beforeApplied = operations;
        watching = true;
        p->processBlock(audio, midi); // Deliberately leave its receipt unread.
        watching = false;
        check(operations == beforeApplied, "zero callback allocation in unread import fixture");
        check(p->inspectAfxAudioThread().effects[0].values[0][0] == 0.68f,
              "the import is audible before cancel reaches the message owner");
        check(request(R"({"operation":"afx","action":"cancel"})")["ok"], "late cancel accepted");
        state = snapshot();
        check(stage() == "ready" && requestNow() == appliedRequest &&
                  std::abs(gainNow() - 0.68) < 1e-6,
              "late cancel reports the exact ready receipt for an already installed import");
        // The documented storage bound is a refusal with its native reason, not a
        // partial registry or a ready claim.
        int expectedCount = static_cast<int>(state["afxCount"]);
        for (const char code : std::string_view("JLMNPRS")) {
            auto fill = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
            fill.getDynamicObject()->setProperty(
                "document", juce::String(document(std::string("Fill") + code, std::string(1, code), 1.0, 0.0)));
            check(sendNow(fill)["ok"], "a D2.3 capacity fill is queued");
            ++expectedCount;
            settle([&] { return static_cast<int>(state["afxCount"]) == expectedCount; },
                   "a D2.3 capacity fill commits");
        }
        check(static_cast<int>(state["afxCount"]) == static_cast<int>(aion::afx::effectCapacity),
              "the registry reaches its documented bound");
        const auto fullCount = static_cast<int>(state["afxCount"]);
        const auto fullAudio = p->inspectAfxAudioThread();
        const auto overflowFile = writeDoc("overflow", "OneTooMany", "W", 1.0);
        const auto tokenOverflow = p->beginAfxChooserForTest(true);
        p->completeAfxChooserForTest(tokenOverflow, overflowFile.getFullPathName());
        state = snapshot();
        check(stage() == "refused" && reason().contains("capacity"),
              "a picker import at capacity publishes the exact refusal");
        check(static_cast<int>(state["afxCount"]) == fullCount &&
                  p->inspectAfxAudioThread().count == fullAudio.count,
              "a capacity refusal never publishes a partial registry");
        for (int i = 0; i < fixtures.size(); ++i) check(fixtures[i].deleteFile(), "D2.3 fixture removed");
    }
    // D2.4: explicit single-effect chain-letter conflict resolution. The picker
    // creates one token/generation/epoch-owned decision; nothing is admitted
    // until the user confirms a free letter, and that confirmation revalidates
    // the current registry. Bundles and unsupported files never get a decision.
    {
        const auto tempRoot = juce::File::getSpecialLocation(juce::File::tempDirectory);
        juce::Array<juce::File> fixtures;
        const auto writeDoc = [&](const juce::String& tag, std::string_view name,
                                  std::string_view code, double gain) {
            auto file = tempRoot.getNonexistentChildFile("aion-afx-d24-" + tag + "-" + juce::Uuid().toString(), ".afx");
            check(file.replaceWithText(juce::String(document(std::string(name), std::string(code), gain, 0.0))),
                  "D2.4 fixture document written");
            fixtures.add(file);
            return file;
        };
        p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        settle([&] {
            return static_cast<int>(state["afxCount"]) == 1 &&
                   !static_cast<bool>(state["afxRestorePending"]) &&
                   std::abs(static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]) - 1.4) < 1e-6;
        }, "D2.4 baseline restored");
        const auto stage = [&] { return state["afxImportStage"].toString(); };
        const auto decisionSerial = [&] { return static_cast<juce::int64>(state["afxDecisionSerial"]); };
        const auto gainNow = [&] { return static_cast<double>(state["afx"][0]["tracks"][0]["values"]["gain"]); };
        const auto countNow = [&] { return static_cast<int>(state["afxCount"]); };
        const auto sendNow = [&](const juce::var& value) {
            auto copy = value;
            auto* object = copy.getDynamicObject();
            object->setProperty("generation", static_cast<int>(state["generation"]));
            object->setProperty("expiresAt", static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return p->request({copy});
        };
        const auto seed = [&](const juce::File& file) {
            const auto token = p->beginAfxChooserForTest(false);
            p->completeAfxChooserForTest(token, file.getFullPathName());
            state = snapshot();
        };
        const auto confirm = [&](char letter, juce::int64 serialValue) {
            auto value = juce::JSON::parse(R"({"operation":"afx","action":"confirmLetter"})");
            value.getDynamicObject()->setProperty("letter", juce::String::charToString(letter));
            value.getDynamicObject()->setProperty("decision", serialValue);
            return sendNow(value);
        };
        const auto effectById = [&](const char* id) -> juce::var {
            const auto* list = state["afx"].getArray();
            if (!list) return {};
            for (const auto& item : *list)
                if (item["id"].toString() == id) return item;
            return {};
        };
        const auto baselineCount = countNow();
        const auto baselineGain = gainNow();
        const auto baselineAudio = p->inspectAfxAudioThread();
        const auto unchanged = [&] {
            return countNow() == baselineCount && std::abs(gainNow() - baselineGain) < 1e-6 &&
                   p->inspectAfxAudioThread().effects[0].values == baselineAudio.effects[0].values;
        };
        // An occupied requested letter creates a live decision and imports nothing.
        const auto conflictFile = writeDoc("conflict", "Conflict", "E", 0.55);
        seed(conflictFile);
        const auto firstSerial = decisionSerial();
        const auto offered = state["afxDecisionLetters"].toString();
        check(stage() == "needs_decision" && state["afxImportReason"].toString() == "letter_in_use",
              "an occupied letter publishes the decision stage");
        check(static_cast<bool>(state["afxDecisionActive"]) && firstSerial > 0,
              "the decision is active and serial-owned");
        check(state["afxDecisionEffect"].toString() == "Conflict" &&
                  state["afxDecisionRequested"].toString() == "E",
              "the decision names the identity and the occupied letter");
        check(offered.isNotEmpty() && !offered.containsChar('E') && !offered.containsChar('Q'),
              "the decision offers only free custom letters");
        check(state["afxDecisionSuggested"].toString().length() == 1 &&
                  offered.contains(state["afxDecisionSuggested"].toString()),
              "the planner suggestion is one of the free letters");
        check(static_cast<int>(state["afxDecisionGeneration"]) == static_cast<int>(state["generation"]) &&
                  p->afxLetterMask() == aion::afx::letterBit('E'),
              "the decision is owned by the current generation and keeps routing");
        check(unchanged() && !p->afxPending() && !p->afxValuesPending(),
              "an occupied letter imports nothing");
        // A Unicode code point with a free ASCII low byte is still NOT an ASCII
        // chain letter. Validate before narrowing to char or it can import.
        auto unicodeConfirm = juce::JSON::parse(R"({"operation":"afx","action":"confirmLetter"})");
        unicodeConfirm.getDynamicObject()->setProperty("letter", juce::String::charToString(
            static_cast<juce::juce_wchar>(0x100 + offered[0])));
        unicodeConfirm.getDynamicObject()->setProperty("decision", firstSerial);
        check(!static_cast<bool>(sendNow(unicodeConfirm)["ok"]),
              "non-ASCII confirmation cannot alias a free ASCII chain letter");
        state = snapshot();
        check(unchanged() && static_cast<bool>(state["afxDecisionActive"]) && decisionSerial() == firstSerial,
              "invalid Unicode confirmation preserves the decision and registry");
        // Explicitly choose a different free letter and confirm. The commit waits
        // for its own audio receipt and uses the original disabled default.
        const auto chosen = static_cast<char>(offered[offered.length() - 1]);
        check(!state["afxDecisionSuggested"].toString().containsChar(chosen),
              "the test chooses a non-suggested free letter");
        const auto confirmReply = confirm(chosen, firstSerial);
        check(confirmReply["ok"] && confirmReply["afxStatus"].toString() == "queued" &&
                  confirmReply["letter"].toString() == juce::String::charToString(chosen) &&
                  confirmReply["effectId"].toString() == "Conflict",
              "explicit confirmation queues exactly the chosen letter");
        state = snapshot();
        check(!static_cast<bool>(state["afxDecisionActive"]) && stage() == "queued",
              "confirmation retires the decision and publishes admission");
        check(unchanged(), "confirmation does not mutate before its audio receipt");
        state = process();
        check(stage() == "ready", "the confirmed import's exact receipt publishes ready");
        check(countNow() == baselineCount + 1, "the confirmed import adds exactly one effect");
        const auto confirmed = effectById("Conflict");
        check(!confirmed.isVoid() && confirmed["letter"].toString() == juce::String::charToString(chosen) &&
                  !static_cast<bool>(confirmed["enabled"]),
              "the confirmed effect uses the chosen letter and the disabled default");
        const auto* generated = confirmed["parameterList"].getArray();
        check(generated != nullptr && generated->size() == 2,
              "the confirmed effect publishes its generated controls");
        check(p->afxLetterMask() == (aion::afx::letterBit('E') | aion::afx::letterBit(chosen)),
              "admission publishes the chosen letter to routing");
        const auto routed = juce::String("Q") + juce::String::charToString(chosen);
        const auto chainJson = std::string("{\"operation\":\"signalChain\",\"action\":\"set\",\"track\":19,\"order\":\"") +
                               routed.toStdString() + "\"}";
        check(sendNow(juce::JSON::parse(chainJson.c_str()))["ok"], "a chain can route the confirmed letter");
        state = process();
        check(state["tracks"][19]["signalChain"].toString() == routed &&
                  std::string(p->inspectAudioThread(19).track.signalChain.text()) == routed.toStdString(),
              "the confirmed letter reaches the audited chain route");
        check(sendNow(juce::JSON::parse(R"({"operation":"signalChain","action":"set","track":19,"order":"QE"})"))["ok"],
              "the baseline route is restored");
        state = process();
        // The retained validated document is authoritative: editing the selected
        // file after the picker completed cannot change what is confirmed.
        const auto mutateFile = writeDoc("mutate", "Mutate", "E", 0.44);
        seed(mutateFile);
        check(static_cast<bool>(state["afxDecisionActive"]), "the mutable-file decision is active");
        const auto mutateOffered = state["afxDecisionLetters"].toString();
        check(mutateFile.replaceWithText(juce::String(document("Mutate", "E", 1.8, 0.0))),
              "the selected file is replaced before confirmation");
        const auto mutateSerial = decisionSerial();
        const auto mutateChoice = static_cast<char>(mutateOffered[mutateOffered.length() - 1]);
        check(confirm(mutateChoice, mutateSerial)["ok"],
              "the retained decision still confirms after the file changed");
        state = process();
        const auto mutated = effectById("Mutate");
        check(!mutated.isVoid() && mutated["letter"].toString() == juce::String::charToString(mutateChoice) &&
                  std::abs(static_cast<double>(mutated["tracks"][0]["values"]["gain"]) - 0.44) < 1e-6,
              "confirmation imports the validated bytes, never a reread file");
        // Same-identity replacement keeps its stable letter and needs no decision.
        const auto countBeforeReplacement = countNow();
        const auto replaceFile = writeDoc("replace", "Gain", "E", 0.61);
        seed(replaceFile);
        check(stage() == "queued" && !static_cast<bool>(state["afxDecisionActive"]),
              "a same-identity replacement needs no letter decision");
        state = process();
        const auto replaced = effectById("Gain");
        check(stage() == "ready" && replaced["letter"].toString() == "E" &&
                  std::abs(static_cast<double>(replaced["tracks"][0]["values"]["gain"]) - 0.61) < 1e-6 &&
                  countNow() == countBeforeReplacement,
              "the replacement keeps its stable letter and does not add an effect");
        // Cancel retires the decision without importing.
        const auto cancelFile = writeDoc("cancel", "CancelMe", "E", 0.42);
        seed(cancelFile);
        check(static_cast<bool>(state["afxDecisionActive"]), "the cancel fixture owns a decision");
        const auto cancelCount = countNow();
        check(request(R"({"operation":"afx","action":"cancel"})")["ok"], "decision cancel accepted");
        state = snapshot();
        check(!static_cast<bool>(state["afxDecisionActive"]) && stage() == "cancelled" &&
                  countNow() == cancelCount && effectById("CancelMe").isVoid(),
              "cancel retires the decision without importing or mutating");
        // A new chooser retires the decision; its old serial cannot confirm.
        const auto staleFile = writeDoc("stale", "Stale", "E", 0.43);
        seed(staleFile);
        const auto staleSerial = decisionSerial();
        const auto nextToken = p->beginAfxChooserForTest(false);
        state = snapshot();
        check(!static_cast<bool>(state["afxDecisionActive"]) && stage() == "choosing",
              "a new chooser retires the pending decision");
        const auto staleReply = confirm('D', staleSerial);
        check(!static_cast<bool>(staleReply["ok"]) && countNow() == cancelCount &&
                  effectById("Stale").isVoid(),
              "an obsolete decision confirmation is rejected without importing");
        p->completeAfxChooserForTest(nextToken, juce::String());
        state = snapshot();
        // Another import taking a letter refreshes the availability atomically;
        // stale and taken-letter confirmations are refused, a new letter works.
        const auto raceFile = writeDoc("race", "Race", "E", 0.47);
        seed(raceFile);
        const auto raceSerial = decisionSerial();
        const auto raceOffered = state["afxDecisionLetters"].toString();
        const auto taken = static_cast<char>(raceOffered[0]);
        auto taker = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
        taker.getDynamicObject()->setProperty(
            "document", juce::String(document("Taker", std::string(1, taken), 0.5, 0.0)));
        check(sendNow(taker)["ok"], "another import takes the first free letter");
        state = process();
        const auto refreshedSerial = decisionSerial();
        const auto refreshedOffered = state["afxDecisionLetters"].toString();
        check(stage() == "needs_decision" && refreshedSerial != raceSerial &&
                  !refreshedOffered.containsChar(taken),
              "the decision refreshes its letters when another import takes one");
        const auto staleTaken = confirm(taken, raceSerial);
        check(!static_cast<bool>(staleTaken["ok"]) && countNow() == cancelCount + 1,
              "the pre-refresh serial cannot confirm the decision");
        const auto takenNow = confirm(taken, refreshedSerial);
        check(!static_cast<bool>(takenNow["ok"]) && effectById("Race").isVoid(),
              "the taken letter cannot be confirmed and imports nothing");
        state = snapshot();
        const auto secondSerial = decisionSerial();
        const auto secondOffered = state["afxDecisionLetters"].toString();
        check(secondSerial != refreshedSerial && secondOffered.isNotEmpty(),
              "the availability refusal fences the decision serial");
        const auto secondChoice = static_cast<char>(secondOffered[secondOffered.length() - 1]);
        const auto raceReply = confirm(secondChoice, secondSerial);
        check(raceReply["ok"] && raceReply["afxStatus"].toString() == "queued",
              "a still-free letter is accepted after the refresh");
        state = process();
        const auto race = effectById("Race");
        check(stage() == "ready" && race["letter"].toString() == juce::String::charToString(secondChoice),
              "the refreshed decision imports its chosen letter exactly once");
        // The identity appearing while the decision waits retires it; a chosen
        // letter is never used to silently replace the new effect.
        const auto appearFile = writeDoc("appear", "Appear", "E", 0.49);
        seed(appearFile);
        const auto appearOffered = state["afxDecisionLetters"].toString();
        const auto appearLetter = static_cast<char>(appearOffered[0]);
        auto appearance = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
        appearance.getDynamicObject()->setProperty(
            "document", juce::String(document("Appear", std::string(1, appearLetter), 0.5, 0.0)));
        check(sendNow(appearance)["ok"], "the decision identity appears through another import");
        state = process();
        check(!static_cast<bool>(state["afxDecisionActive"]) && stage() == "refused" &&
                  state["afxImportReason"].toString() == "identity_exists",
              "an appeared identity retires the stale decision");
        // Host load retires the decision and a late confirmation cannot revive it.
        const auto hostFile = writeDoc("host", "Host", "E", 0.51);
        seed(hostFile);
        const auto hostSerial = decisionSerial();
        p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        state = snapshot();
        check(!static_cast<bool>(state["afxDecisionActive"]) && stage() == "none",
              "a host load retires the pending letter decision");
        check(!static_cast<bool>(confirm('D', hostSerial)["ok"]),
              "a host-retired decision cannot be confirmed");
        settle([&] {
            return static_cast<int>(state["afxCount"]) == 1 &&
                   !static_cast<bool>(state["afxRestorePending"]);
        }, "the host restore settles after the decision was retired");
        // A reconfigure retires the decision through its captured generation.
        const auto genFile = writeDoc("gen", "Gen", "E", 0.53);
        seed(genFile);
        const auto genSerial = decisionSerial();
        p->prepareToPlay(48000, block);
        state = snapshot();
        check(!static_cast<bool>(state["afxDecisionActive"]) && stage() == "none",
              "a reconfigure retires the pending letter decision");
        check(!static_cast<bool>(confirm('D', genSerial)["ok"]) && effectById("Gen").isVoid(),
              "a reconfigure-retired decision cannot import");
        // Editor close/navigation uses the lifecycle cancellation.
        const auto lifeFile = writeDoc("life", "Life", "E", 0.57);
        seed(lifeFile);
        const auto lifeSerial = decisionSerial();
        p->cancelAfxChooser();
        state = snapshot();
        check(!static_cast<bool>(state["afxDecisionActive"]) && stage() == "none",
              "a lifecycle cancellation retires the pending decision");
        check(!static_cast<bool>(confirm('D', lifeSerial)["ok"]) && effectById("Life").isVoid(),
              "a lifecycle-retired decision cannot import");
        // A decision that loses the last capacity slot is retired with the exact
        // refusal, never a partial registry.
        p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        settle([&] {
            return static_cast<int>(state["afxCount"]) == 1 &&
                   !static_cast<bool>(state["afxRestorePending"]);
        }, "baseline restored before the capacity decision");
        for (const char code : std::string_view("JLMNPR")) {
            auto fill = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
            fill.getDynamicObject()->setProperty(
                "document", juce::String(document(std::string("DFill") + code, std::string(1, code), 1.0, 0.0)));
            check(sendNow(fill)["ok"], "a decision-capacity fill is queued");
            state = process();
        }
        check(countNow() == 7, "the registry is one slot short of its bound");
        const auto fullFile = writeDoc("full", "Full", "E", 0.59);
        seed(fullFile);
        const auto fullSerial = decisionSerial();
        const auto fullOffered = state["afxDecisionLetters"].toString();
        const auto fullLetter = static_cast<char>(fullOffered[0]);
        auto lastSlot = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
        lastSlot.getDynamicObject()->setProperty(
            "document", juce::String(document("LastSlot", std::string(1, fullLetter), 1.0, 0.0)));
        check(sendNow(lastSlot)["ok"], "the last capacity slot is taken");
        state = process();
        check(!static_cast<bool>(state["afxDecisionActive"]) && stage() == "refused" &&
                  state["afxImportReason"].toString() == "capacity" && effectById("Full").isVoid(),
              "a capacity-lost decision is retired without importing");
        check(!static_cast<bool>(confirm(fullLetter, fullSerial)["ok"]),
              "the capacity-retired decision cannot be confirmed");
        // A multi-effect bundle never opens a letter decision. With insufficient
        // remaining capacity it stays an explicit atomic refusal.
        p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        settle([&] {
            return static_cast<int>(state["afxCount"]) == 1 &&
                   !static_cast<bool>(state["afxRestorePending"]);
        }, "baseline restored before the bundle decision");
        std::string bundle = "{\"type\":\"ascii_looper_bundle\",\"customEffects\":{";
        for (unsigned i = 0; i < 8; ++i) {
            if (i) bundle += ",";
            bundle += "\"member" + std::to_string(i) + "\":" +
                      document("Bundle" + std::to_string(i), "E", 0.5, 0.0);
        }
        bundle += "}}";
        const auto bundleFile = tempRoot.getNonexistentChildFile(
            "aion-afx-d24-bundle-" + juce::Uuid().toString(), ".afx");
        check(bundleFile.replaceWithText(juce::String(bundle)), "D2.4 bundle fixture written");
        fixtures.add(bundleFile);
        const auto bundleCount = countNow();
        const auto bundleToken = p->beginAfxChooserForTest(false);
        p->completeAfxChooserForTest(bundleToken, bundleFile.getFullPathName());
        state = snapshot();
        check(!static_cast<bool>(state["afxDecisionActive"]) && stage() == "refused" &&
                  state["afxImportReason"].toString().contains("capacity") &&
                  countNow() == bundleCount && effectById("Bundle0").isVoid(),
              "an unresolved bundle conflict is an atomic refusal without a decision");
        for (int i = 0; i < fixtures.size(); ++i) check(fixtures[i].deleteFile(), "D2.4 fixture removed");
    }
    // D2.5: decision-specific confirm/cancel gestures are owned by the exact
    // serial/token/generation they were rendered for. A delayed gesture for an
    // older decision can never act on a newer one, while the legacy no-serial
    // afx cancel remains a global CLI operation.
    {
        const auto tempRoot = juce::File::getSpecialLocation(juce::File::tempDirectory);
        juce::Array<juce::File> fixtures;
        const auto writeDoc = [&](const juce::String& tag, std::string_view name,
                                  std::string_view code, double gain) {
            auto file = tempRoot.getNonexistentChildFile("aion-afx-d25-" + tag + "-" + juce::Uuid().toString(), ".afx");
            check(file.replaceWithText(juce::String(document(std::string(name), std::string(code), gain, 0.0))),
                  "D2.5 fixture document written");
            fixtures.add(file);
            return file;
        };
        const auto stage = [&] { return state["afxImportStage"].toString(); };
        const auto decisionSerial = [&] { return static_cast<juce::int64>(state["afxDecisionSerial"]); };
        const auto decisionToken = [&] { return static_cast<juce::int64>(state["afxDecisionToken"]); };
        const auto generationNow = [&] { return static_cast<juce::int64>(state["generation"]); };
        const auto effectById = [&](const char* id) -> juce::var {
            const auto* list = state["afx"].getArray();
            if (!list) return {};
            for (const auto& item : *list)
                if (item["id"].toString() == id) return item;
            return {};
        };
        const auto seed = [&](const juce::File& file) {
            const auto token = p->beginAfxChooserForTest(false);
            p->completeAfxChooserForTest(token, file.getFullPathName());
            state = snapshot();
        };
        const auto confirm = [&](char letter, juce::int64 serialValue, juce::int64 tokenValue) {
            auto value = juce::JSON::parse(R"({"operation":"afx","action":"confirmLetter"})");
            value.getDynamicObject()->setProperty("letter", juce::String::charToString(letter));
            value.getDynamicObject()->setProperty("decision", serialValue);
            value.getDynamicObject()->setProperty("token", tokenValue);
            value.getDynamicObject()->setProperty("generation", static_cast<int>(generationNow()));
            value.getDynamicObject()->setProperty("expiresAt",
                                                  static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return p->request({value});
        };
        const auto scopedCancel = [&](juce::int64 serialValue, juce::int64 tokenValue,
                                      juce::int64 generationValue) {
            auto value = juce::JSON::parse(R"({"operation":"afx","action":"cancel"})");
            value.getDynamicObject()->setProperty("decision", serialValue);
            value.getDynamicObject()->setProperty("token", tokenValue);
            value.getDynamicObject()->setProperty("generation", generationValue);
            value.getDynamicObject()->setProperty("expiresAt",
                                                  static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return p->request({value});
        };
        auto globalCancel = [&] {
            return p->request({juce::JSON::parse(R"({"operation":"afx","action":"cancel"})")});
        };
        p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        settle([&] {
            return static_cast<int>(state["afxCount"]) == 1 &&
                   !static_cast<bool>(state["afxRestorePending"]);
        }, "D2.5 baseline restored");
        const auto baselineCount = static_cast<int>(state["afxCount"]);
        // A owns a decision; a new chooser replaces it with B. Delayed A confirm
        // and scoped cancel must both be refused, leaving B's ownership intact.
        const auto fileA = writeDoc("a", "DelayA", "E", 0.51);
        const auto fileB = writeDoc("b", "DelayB", "E", 0.52);
        seed(fileA);
        check(stage() == "needs_decision" && static_cast<bool>(state["afxDecisionActive"]),
              "D2.5 decision A is active");
        const auto serialA = decisionSerial();
        const auto tokenA = decisionToken();
        const auto generationA = generationNow();
        const auto tokenBChooser = p->beginAfxChooserForTest(false);
        p->completeAfxChooserForTest(tokenBChooser, fileB.getFullPathName());
        state = snapshot();
        check(stage() == "needs_decision" && static_cast<bool>(state["afxDecisionActive"]) &&
                  state["afxDecisionEffect"].toString() == "DelayB",
              "decision B replaces A after the new chooser");
        const auto serialB = decisionSerial();
        const auto tokenB = decisionToken();
        check(serialB != serialA && tokenB != tokenA && tokenB != 0,
              "B owns a new serial and chooser token");
        const auto lettersB = state["afxDecisionLetters"].toString();
        const auto staleConfirmA = confirm(static_cast<char>(lettersB[0]), serialA, tokenA);
        check(!static_cast<bool>(staleConfirmA["ok"]) && effectById("DelayA").isVoid(),
              "a delayed confirm for A is refused without importing");
        state = snapshot();
        check(static_cast<bool>(state["afxDecisionActive"]) && decisionSerial() == serialB &&
                  decisionToken() == tokenB && state["afxDecisionEffect"].toString() == "DelayB",
              "A's delayed confirm leaves B's ownership, serial and token intact");
        const auto staleCancelA = scopedCancel(serialA, tokenA, generationA);
        check(!static_cast<bool>(staleCancelA["ok"]) && effectById("DelayA").isVoid(),
              "a delayed scoped cancel for A is refused");
        state = snapshot();
        check(static_cast<bool>(state["afxDecisionActive"]) && decisionSerial() == serialB &&
                  state["afxDecisionEffect"].toString() == "DelayB",
              "A's delayed cancel never retires B");
        // Malformed scoped cancels never fall back to the global operation.
        auto missingDecision = juce::JSON::parse(R"({"operation":"afx","action":"cancel"})");
        missingDecision.getDynamicObject()->setProperty("token", tokenB);
        missingDecision.getDynamicObject()->setProperty("generation", static_cast<int>(generationNow()));
        check(!static_cast<bool>(p->request({missingDecision})["ok"]),
              "a token-only scoped cancel is refused rather than becoming global");
        state = snapshot();
        check(static_cast<bool>(state["afxDecisionActive"]) && decisionSerial() == serialB,
              "a token-only malformed cancel preserves B");
        auto missingToken = juce::JSON::parse(R"({"operation":"afx","action":"cancel"})");
        missingToken.getDynamicObject()->setProperty("decision", serialB);
        missingToken.getDynamicObject()->setProperty("generation", static_cast<int>(generationNow()));
        check(!static_cast<bool>(p->request({missingToken})["ok"]), "a scoped cancel without a token is refused");
        check(!static_cast<bool>(scopedCancel(0, tokenB, generationNow())["ok"]),
              "a zero decision serial is refused");
        check(!static_cast<bool>(scopedCancel(serialB, tokenB, generationNow() + 1)["ok"]),
              "a wrong rendered generation is refused");
        state = snapshot();
        check(static_cast<bool>(state["afxDecisionActive"]) && decisionSerial() == serialB,
              "malformed scoped cancels leave B untouched");
        // B's own fresh confirm still works exactly once and stays disabled/off.
        const auto chosenB = static_cast<char>(lettersB[lettersB.length() - 1]);
        check(confirm(chosenB, serialB, tokenB)["ok"], "B's own confirmation is accepted");
        state = process();
        const auto delayB = effectById("DelayB");
        check(stage() == "ready" && !delayB.isVoid() &&
                  delayB["letter"].toString() == juce::String::charToString(chosenB) &&
                  !static_cast<bool>(delayB["enabled"]) && static_cast<int>(state["afxCount"]) == baselineCount + 1,
              "B's fresh confirmation imports exactly one disabled effect");
        // A matching scoped cancel retires only the named decision.
        const auto fileC = writeDoc("c", "DelayC", "E", 0.53);
        seed(fileC);
        const auto serialC = decisionSerial();
        const auto tokenC = decisionToken();
        const auto cancelledC = scopedCancel(serialC, tokenC, generationNow());
        check(static_cast<bool>(cancelledC["ok"]) && static_cast<bool>(cancelledC["cancelled"]),
              "a matching scoped cancel is accepted");
        state = snapshot();
        check(!static_cast<bool>(state["afxDecisionActive"]) && stage() == "cancelled" &&
                  effectById("DelayC").isVoid(),
              "a matching scoped cancel retires only its decision and imports nothing");
        // The legacy no-serial cancel remains global for CLI compatibility.
        const auto fileD = writeDoc("d", "DelayD", "E", 0.54);
        seed(fileD);
        check(static_cast<bool>(globalCancel()["ok"]), "legacy global cancel accepted");
        state = snapshot();
        check(!static_cast<bool>(state["afxDecisionActive"]) && stage() == "cancelled" &&
                  effectById("DelayD").isVoid(),
              "legacy global cancel retires the current decision without importing");
        // A token mismatch is a stale gesture, not a fresh confirmation.
        const auto fileE = writeDoc("e", "DelayE", "E", 0.55);
        seed(fileE);
        const auto serialE = decisionSerial();
        const auto tokenE = decisionToken();
        const auto lettersE = state["afxDecisionLetters"].toString();
        check(!static_cast<bool>(confirm(static_cast<char>(lettersE[0]), serialE, tokenE + 1)["ok"]),
              "a confirm with the wrong decision token is refused");
        state = snapshot();
        check(static_cast<bool>(state["afxDecisionActive"]) && decisionSerial() == serialE,
              "a token-mismatched confirm leaves the decision unchanged");
        check(static_cast<bool>(scopedCancel(serialE, tokenE, generationNow())["ok"]),
              "the same decision can then be cancelled");
        // A stale scoped cancel is validated before ordinary service can consume
        // a newer pending selection; B's path is then serviced normally.
        const auto fileF = writeDoc("f", "DelayF", "E", 0.56);
        const auto fileG = writeDoc("g", "DelayG", "E", 0.57);
        seed(fileF);
        const auto serialF = decisionSerial();
        const auto tokenF = decisionToken();
        const auto generationF = generationNow();
        const auto tokenGChooser = p->beginAfxChooserForTest(false);
        p->completeAfxChooserForTest(tokenGChooser, fileG.getFullPathName());
        check(!static_cast<bool>(scopedCancel(serialF, tokenF, generationF)["ok"]),
              "the old decision's scoped cancel is refused while a new selection waits");
        state = snapshot();
        check(stage() == "needs_decision" && static_cast<bool>(state["afxDecisionActive"]) &&
                  state["afxDecisionEffect"].toString() == "DelayG",
              "the pending newer selection is serviced after the stale scoped cancel");
        const auto serialG = decisionSerial();
        const auto tokenG = decisionToken();
        check(static_cast<bool>(scopedCancel(serialG, tokenG, generationNow())["ok"]),
              "the newer decision can then be cancelled");
        // Host load and reconfigure retire the decision; its scoped cancel is stale.
        const auto fileH = writeDoc("h", "DelayH", "E", 0.58);
        seed(fileH);
        const auto serialH = decisionSerial();
        const auto tokenH = decisionToken();
        const auto generationH = generationNow();
        p->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        check(!static_cast<bool>(scopedCancel(serialH, tokenH, generationH)["ok"]),
              "a host load makes the old scoped cancel stale");
        settle([&] {
            return static_cast<int>(state["afxCount"]) == 1 &&
                   !static_cast<bool>(state["afxRestorePending"]);
        }, "D2.5 host load settles");
        const auto fileI = writeDoc("i", "DelayI", "E", 0.59);
        seed(fileI);
        const auto serialI = decisionSerial();
        const auto tokenI = decisionToken();
        const auto generationI = generationNow();
        p->prepareToPlay(48000, block);
        state = process();
        check(!static_cast<bool>(state["afxDecisionActive"]), "a reconfigure retires the decision");
        check(!static_cast<bool>(scopedCancel(serialI, tokenI, generationI)["ok"]),
              "a reconfigured decision's scoped cancel is stale");
        check(effectById("DelayI").isVoid(), "a stale scoped cancel never imports");
        // The rendered generation is checked exactly; the correct one still cancels.
        const auto fileJ = writeDoc("j", "DelayJ", "E", 0.6);
        seed(fileJ);
        const auto serialJ = decisionSerial();
        const auto tokenJ = decisionToken();
        const auto generationJ = static_cast<juce::int64>(state["afxDecisionGeneration"]);
        check(!static_cast<bool>(scopedCancel(serialJ, tokenJ, generationJ + 1)["ok"]),
              "a wrong generation scoped cancel is refused");
        state = snapshot();
        check(static_cast<bool>(state["afxDecisionActive"]) && decisionSerial() == serialJ,
              "the wrong-generation cancel leaves the decision active");
        check(static_cast<bool>(scopedCancel(serialJ, tokenJ, generationJ)["ok"]),
              "the exact rendered generation cancels the decision");
        for (int i = 0; i < fixtures.size(); ++i) check(fixtures[i].deleteFile(), "D2.5 fixture removed");
    }
    // D3: the second compiled backend through the same shared owner/state/CLI
    // path. A file-defined low-pass is not a renamed gain slot: its canonical
    // cutoff/resonance descriptors, backend identity and native values persist.
    {
        state = process();
        const auto generationNow = [&] { return static_cast<int>(snapshot()["generation"]); };
        auto sendNow = [&](juce::var value) {
            auto copy = value;
            auto* object = copy.getDynamicObject();
            object->setProperty("generation", generationNow());
            object->setProperty("expiresAt", static_cast<double>(juce::Time::currentTimeMillis() + 4000));
            return p->request({copy});
        };
        const auto countBefore = static_cast<int>(state["afxCount"]);
        auto importLowpass = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
        importLowpass.getDynamicObject()->setProperty(
            "document", juce::String(lowpassDocument("Lowpass", "X", 1200, 20, 12000, 0.8, 0.6, 2.0)));
        importLowpass.getDynamicObject()->setProperty("letter", juce::String("X"));
        const auto queued = sendNow(importLowpass);
        check(queued["ok"] && queued["afxStatus"].toString() == "queued",
              "low-pass import is queued through the shared operation");
        settle([&] { return static_cast<int>(state["afxCount"]) == countBefore + 1; },
               "low-pass import acknowledges");
        const auto findEffect = [&](std::string_view id) {
            if (!state["afx"].isArray()) return juce::var();
            for (const auto& effect : *state["afx"].getArray())
                if (effect["id"].toString().toStdString() == id) return effect;
            return juce::var();
        };
        auto lowpass = findEffect("Lowpass");
        check(!lowpass.isVoid() && lowpass["letter"].toString() == "X", "low-pass identity and letter committed");
        check(lowpass["backend"].toString() == "aion.afx.stereo-lowpass.v1" &&
                  lowpass["processor"].toString() == "AfxStereoLowpassProcessor",
              "the low-pass backend identity is not reported as stereo gain");
        check(lowpass["parameters"]["cutoff"]["min"].toString().getDoubleValue() == 20.0 &&
                  lowpass["parameters"]["cutoff"]["max"].toString().getDoubleValue() == 12000.0 &&
                  std::abs(lowpass["parameters"]["cutoff"]["default"].toString().getDoubleValue() - 1200.0) < 1e-9,
              "low-pass cutoff descriptor round-trips");
        check(std::abs(lowpass["parameters"]["resonance"]["min"].toString().getDoubleValue() - 0.6) < 1e-6 &&
                  std::abs(lowpass["parameters"]["resonance"]["default"].toString().getDoubleValue() - 0.8) < 1e-6,
              "low-pass resonance descriptor round-trips");
        check(std::abs(lowpass["tracks"][0]["values"]["cutoff"].toString().getDoubleValue() - 1200.0) < 1e-6 &&
                  std::abs(lowpass["tracks"][0]["values"]["resonance"].toString().getDoubleValue() - 0.8) < 1e-6,
              "low-pass file defaults seed the native per-track state");
        check(p->inspectAfxAudioThread().count == countBefore + 1,
              "audio owner holds the prepared low-pass instance");
        // Per-track value edit through the same `set` operation.
        auto edit = juce::JSON::parse(R"({"operation":"afx","action":"set"})");
        edit.getDynamicObject()->setProperty("id", juce::String("Lowpass"));
        edit.getDynamicObject()->setProperty("track", 3);
        edit.getDynamicObject()->setProperty("values", juce::JSON::parse(R"({"cutoff":2500,"resonance":1.4})"));
        check(sendNow(edit)["ok"], "low-pass cutoff/resonance edit queued");
        settle([&] {
            return std::abs(findEffect("Lowpass")["tracks"][3]["values"]["cutoff"].toString().getDoubleValue() - 2500.0) < 1e-9;
        }, "low-pass edit commits");
        check(std::abs(static_cast<double>(p->inspectAfxAudioThread().effects[1].values[3][0]) - 2500.0f) < 1e-3f &&
                  std::abs(static_cast<double>(p->inspectAfxAudioThread().effects[1].values[3][1]) - 1.4f) < 1e-5f,
              "native low-pass kernel holds the accepted per-track values");
        check(std::abs(findEffect("Lowpass")["tracks"][2]["values"]["cutoff"].toString().getDoubleValue() - 1200.0) < 1e-9,
              "editing one track leaves another loop's cutoff untouched");
        // Route the letter through the ordinary chain path.
        check(sendNow(juce::JSON::parse(
                  R"({"operation":"signalChain","action":"set","track":18,"order":"XQ"})"))["ok"],
              "chain naming the low-pass letter admitted");
        settle([&] { return state["tracks"][18]["signalChain"].toString() == "XQ"; },
               "low-pass chain reaches the audio owner");
        check(p->inspectAudioThread(18).track.signalChain.text() == "XQ", "audio chain routes the low-pass letter");
        // Host state persists backend, processor, canonical control order and
        // per-track values.
        juce::MemoryBlock lowpassSaved;
        p->getStateInformation(lowpassSaved);
        const auto savedXml = p->getXmlFromBinary(lowpassSaved.getData(),
                                                  static_cast<int>(lowpassSaved.getSize()));
        check(savedXml != nullptr, "low-pass state serializes");
        const auto* bank = savedXml->getChildByName("AfxRegistry");
        const juce::XmlElement* savedLowpass = nullptr;
        for (int i = 0; bank && i < bank->getNumChildElements(); ++i)
            if (bank->getChildElement(i)->getStringAttribute("id") == "Lowpass")
                savedLowpass = bank->getChildElement(i);
        check(savedLowpass != nullptr, "low-pass effect persists in host state");
        check(savedLowpass->getStringAttribute("backend") == "aion.afx.stereo-lowpass.v1" &&
                  savedLowpass->getStringAttribute("processor") == "AfxStereoLowpassProcessor",
              "saved low-pass state keeps the compiled backend identity");
        check(savedLowpass->getChildElement(0)->getStringAttribute("name") == "cutoff" &&
                  savedLowpass->getChildElement(1)->getStringAttribute("name") == "resonance",
              "saved low-pass controls use canonical backend order");
        // Reconfigure and restore: the exact prepared backend comes back.
        p->prepareToPlay(48000, block);
        state = process();
        p->setStateInformation(lowpassSaved.getData(), static_cast<int>(lowpassSaved.getSize()));
        settle([&] {
            const auto restored = findEffect("Lowpass");
            return !restored.isVoid() &&
                   std::abs(restored["tracks"][3]["values"]["cutoff"].toString().getDoubleValue() - 2500.0) < 1e-6;
        }, "low-pass state restores through a reconfigure");
        check(p->inspectAfxAudioThread().count == countBefore + 1 &&
                  std::abs(static_cast<double>(p->inspectAfxAudioThread().effects[1].values[3][0]) - 2500.0f) < 1e-3f,
              "restored native low-pass holds its saved cutoff");
        // Invalid schemas are refused without disturbing the committed effect.
        const auto reference = findEffect("Lowpass");
        for (const auto& bad : {lowpassDocument("Lowpass", "X", 1200, 20, 30000, 0.8, 0.6, 2.0),
                                lowpassDocument("Lowpass", "X", 1200, 20, 12000, 0.8, 0.0, 2.0)}) {
            auto replacement = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
            replacement.getDynamicObject()->setProperty("document", juce::String(bad));
            replacement.getDynamicObject()->setProperty("letter", juce::String("X"));
            const auto reply = sendNow(replacement);
            check(!static_cast<bool>(reply["ok"]) && reply["afxStatus"].toString() == "unsupported",
                  "an out-of-domain low-pass replacement is refused");
            state = process();
            check(static_cast<int>(state["afxCount"]) == countBefore + 1, "a refused low-pass replacement keeps the registry");
            check(findEffect("Lowpass")["instance"].toString() == reference["instance"].toString(),
                  "a refused low-pass replacement keeps its instance");
        }
        // Same-identity replacement bumps the instance and starts from the
        // replacement's declared defaults, still as the same backend type.
        const auto oldInstance = static_cast<int>(findEffect("Lowpass")["instance"]);
        auto replacement = juce::JSON::parse(R"({"operation":"afx","action":"import"})");
        replacement.getDynamicObject()->setProperty(
            "document", juce::String(lowpassDocument("Lowpass", "X", 900, 20, 8000, 1.2, 0.5, 4.0)));
        replacement.getDynamicObject()->setProperty("letter", juce::String("X"));
        replacement.getDynamicObject()->setProperty("enabled", false);
        check(sendNow(replacement)["ok"], "low-pass same-identity replacement queued");
        settle([&] {
            const auto current = findEffect("Lowpass");
            return !current.isVoid() && static_cast<int>(current["instance"]) > oldInstance;
        }, "low-pass replacement commits");
        auto replaced = findEffect("Lowpass");
        check(replaced["backend"].toString() == "aion.afx.stereo-lowpass.v1" &&
                  replaced["letter"].toString() == "X",
              "replacement keeps backend and stable letter");
        check(std::abs(replaced["tracks"][0]["values"]["cutoff"].toString().getDoubleValue() - 900.0) < 1e-6 &&
                  std::abs(replaced["tracks"][0]["values"]["resonance"].toString().getDoubleValue() - 1.2) < 1e-6 &&
                  !static_cast<bool>(replaced["tracks"][0]["enabled"]),
              "replacement starts from its declared disabled defaults");
        check(static_cast<int>(state["afxCount"]) == countBefore + 1, "replacement does not add a second slot");
    }
    for (unsigned n = 0; n < 8; ++n) (void)snapshot();
    const auto liveBefore = liveAllocations.load();
    for (unsigned n = 0; n < 200; ++n) (void)snapshot();
    const auto growth = liveAllocations.load() - liveBefore;
    std::cout << "AFX repeated snapshot live-allocation growth=" << growth << '\n';
    check(growth == 0, "repeated AFX snapshots retain no allocations after their replies are released");
    floatExportRegression(block);
    std::cout << "PASS AFX D1 processor RPC/state/legacy/CLI at " << block << " samples\n";
    return 0;
}
