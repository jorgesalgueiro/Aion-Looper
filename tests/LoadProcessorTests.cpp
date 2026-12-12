// SPDX-License-Identifier: AGPL-3.0-only
// D2b20/D2b22/D2b23 production-processor contract for loading a PCM16, PCM24 or
// format-3 IEEE float32 WAV
// into an empty loop. Preparation runs on the owned worker; the same native
// operation serves the GUI picker and the external CLI, and audio only adopts a
// validated immutable lease. This unit is compiled into an existing processor
// test target because the CMake test source list is protected for this repair.
#include "plugin/Processor.h"
#include "plugin/LocalCommandServer.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>
#ifndef AION_CLI_PYTHON
#define AION_CLI_PYTHON "python"
#endif
namespace {
thread_local bool watching=false;
// Deterministic post-commit gate: the caller arms this to prove a path performs
// no heap allocation. Any accidental new throws and fails the gate.
thread_local bool failAllocations=false;
unsigned operations=0;
}
void* operator new(std::size_t n){if(watching)++operations;if(failAllocations)throw std::bad_alloc();if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{if(watching)++operations;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}
void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}
void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
namespace {
void loadCheck(bool ok,const char* why){if(!ok){std::cerr<<"FAIL: "<<why<<'\n';std::exit(1);}}
void put16(std::vector<std::uint8_t>& bytes,std::uint16_t value){bytes.push_back(static_cast<std::uint8_t>(value));bytes.push_back(static_cast<std::uint8_t>(value>>8));}
void put24(std::vector<std::uint8_t>& bytes,std::int32_t value){
    const auto raw=static_cast<std::uint32_t>(value)&0xFFFFFFu;
    bytes.push_back(static_cast<std::uint8_t>(raw));bytes.push_back(static_cast<std::uint8_t>(raw>>8));bytes.push_back(static_cast<std::uint8_t>(raw>>16));
}
void put32(std::vector<std::uint8_t>& bytes,std::uint32_t value){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(value>>(i*8)));}
void tag(std::vector<std::uint8_t>& bytes,const char* text){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(text[i]));}
std::vector<std::uint8_t> wav(unsigned channels,std::uint32_t rate,const std::vector<std::int16_t>& samples){
    std::vector<std::uint8_t> body;tag(body,"fmt ");put32(body,16);put16(body,1);put16(body,static_cast<std::uint16_t>(channels));
    put32(body,rate);put32(body,rate*channels*2);put16(body,static_cast<std::uint16_t>(channels*2));put16(body,16);
    tag(body,"data");put32(body,static_cast<std::uint32_t>(samples.size()*2));
    for(const auto value:samples)put16(body,static_cast<std::uint16_t>(value));
    std::vector<std::uint8_t> bytes;tag(bytes,"RIFF");put32(bytes,static_cast<std::uint32_t>(4+body.size()));tag(bytes,"WAVE");
    bytes.insert(bytes.end(),body.begin(),body.end());return bytes;
}
std::vector<std::uint8_t> wav24(unsigned channels,std::uint32_t rate,const std::vector<std::int32_t>& samples){
    std::vector<std::uint8_t> body;tag(body,"fmt ");put32(body,16);put16(body,1);put16(body,static_cast<std::uint16_t>(channels));
    put32(body,rate);put32(body,rate*channels*3);put16(body,static_cast<std::uint16_t>(channels*3));put16(body,24);
    tag(body,"data");put32(body,static_cast<std::uint32_t>(samples.size()*3));
    for(const auto value:samples)put24(body,value);
    if((samples.size()*3u)&1u)body.push_back(0);
    std::vector<std::uint8_t> bytes;tag(bytes,"RIFF");put32(bytes,static_cast<std::uint32_t>(4+body.size()));tag(bytes,"WAVE");
    bytes.insert(bytes.end(),body.begin(),body.end());return bytes;
}
std::vector<std::uint8_t> wavFloat(unsigned channels,std::uint32_t rate,const std::vector<std::uint32_t>& bits){
    std::vector<std::uint8_t> body;tag(body,"fmt ");put32(body,16);put16(body,3);put16(body,static_cast<std::uint16_t>(channels));
    put32(body,rate);put32(body,rate*channels*4);put16(body,static_cast<std::uint16_t>(channels*4));put16(body,32);
    tag(body,"data");put32(body,static_cast<std::uint32_t>(bits.size()*4));
    for(const auto value:bits)put32(body,value);
    std::vector<std::uint8_t> bytes;tag(bytes,"RIFF");put32(bytes,static_cast<std::uint32_t>(4+body.size()));tag(bytes,"WAVE");
    bytes.insert(bytes.end(),body.begin(),body.end());return bytes;
}
void writeFile(const juce::File& file,const std::vector<std::uint8_t>& bytes){
    file.deleteFile();
    juce::FileOutputStream output(file);
    loadCheck(output.openedOk(),"fixture write");
    loadCheck(output.write(bytes.data(),bytes.size()),"fixture write");
    output.flush();
    loadCheck(!output.getStatus().failed(),"fixture write");
}
juce::var object(std::initializer_list<std::pair<const char*,juce::var>> fields){
    auto* value=new juce::DynamicObject();
    for(const auto& field:fields)value->setProperty(field.first,field.second);
    return juce::var(value);
}
juce::File loadCliScript(){
    auto source=juce::File(juce::String(__FILE__));
    if(!source.existsAsFile())source=juce::File::getCurrentWorkingDirectory().getChildFile(__FILE__);
    return source.getSiblingFile("LoadCliTests.py");
}
}
// Native test access for the accepted-name admission boundary. No RPC/UI surface
// and no product behavior beyond the same message-owner service methods.
struct AionLoadProcessorTestAccess {
    static void serviceLoadResult(AionProcessor& processor){processor.serviceLoadResult();}
    static void serviceLoadNaming(AionProcessor& processor){processor.serviceLoadNaming();}
    static bool pending(AionProcessor& processor){
        std::lock_guard<std::recursive_mutex> guard(processor.midiSettingsMutex);
        return processor.pendingLoadName.active;
    }
    static juce::String name(AionProcessor& processor,unsigned track){
        std::lock_guard<std::recursive_mutex> guard(processor.midiSettingsMutex);
        return processor.trackNames[track];
    }
    static std::uint64_t nameSerial(AionProcessor& processor,unsigned track){
        std::lock_guard<std::recursive_mutex> guard(processor.midiSettingsMutex);
        return processor.nameSerials[track];
    }
    static void rename(AionProcessor& processor,unsigned track,const juce::String& name){
        std::lock_guard<std::recursive_mutex> guard(processor.midiSettingsMutex);
        processor.trackNames[track]=name;++processor.nameSerials[track];
    }
    static void discardViews(AionProcessor& processor){
        std::lock_guard<std::recursive_mutex> guard(processor.midiSettingsMutex);
        aion::EngineView view{};
        while(processor.engine.popView(view)){}
    }
    static void installPending(AionProcessor& processor,unsigned track,std::uint32_t generation,
        std::uint64_t clearEpoch,std::uint64_t waveformId,std::uint32_t length,
        std::uint64_t nameSerial,const juce::String& name){
        std::lock_guard<std::recursive_mutex> guard(processor.midiSettingsMutex);
        auto& pending=processor.pendingLoadName;
        pending.active=true;pending.request=1;pending.generation=generation;pending.track=track;
        pending.length=length;pending.clearEpoch=clearEpoch;pending.waveformId=waveformId;
        pending.nameSerial=nameSerial;pending.name=name;
    }
};
int loadProcessorTests(int block){
    loadCheck(block==64||block==128,"64/128 only");
    auto exportDirectory=std::make_shared<juce::File>();
    // The external-CLI wait can outlive the 30 s autosave debounce. Keep this
    // long-lived processor away from the owner's real app-data recovery archive.
    const auto recoveryDirectory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-load-recovery-"+juce::Uuid().toString());
    auto p=std::make_unique<AionProcessor>([exportDirectory](const juce::String& filename,std::function<void(juce::File)> choose){
        choose(exportDirectory->getChildFile(filename));
    },AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},recoveryDirectory);
    p->setPlayConfigDetails(2,2,48000,block);p->prepareToPlay(48000,block);
    juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;midi.ensureSize(2048);
    auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto pump=[&]{
        audio.clear();const auto before=operations;watching=true;p->processBlock(audio,midi);watching=false;
        loadCheck(operations==before,"zero processor callback allocation/free");return snapshot();
    };
    auto send=[&](const juce::var& value){
        auto request=value;auto* object=request.getDynamicObject();loadCheck(object,"request object");
        if(!object->hasProperty("generation"))object->setProperty("generation",snapshot()["generation"]);
        object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({request});
    };
    auto state=pump();const auto generation=static_cast<int>(state["generation"]);
    loadCheck(generation>0&&state["audioReady"],"prepared audio");
    auto waitFor=[&](auto predicate,const char* why){
        for(unsigned n=0;n<4000;++n){auto view=pump();if(predicate(view))return view;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        const auto last=snapshot();
        std::cerr<<why<<" status='"<<last["loadStatus"].toString().toRawUTF8()
            <<"' busy="<<static_cast<bool>(last["loadBusy"])<<'\n';
        loadCheck(false,why);return last;
    };
    // Preserve non-default mixer and FX settings across the load.
    loadCheck(send(juce::JSON::parse(R"({"operation":"loop","action":"volume","track":0,"value":0.25})"))["ok"],"volume set");
    loadCheck(send(juce::JSON::parse(R"({"operation":"loop","action":"pan","track":0,"value":7})"))["ok"],"pan set");
    loadCheck(send(juce::JSON::parse(R"({"operation":"loop","action":"feedback","track":0,"value":0.4})"))["ok"],"feedback set");
    loadCheck(send(juce::JSON::parse(R"({"operation":"loop","action":"mute","track":0,"value":1})"))["ok"],"mute set");
    loadCheck(send(juce::JSON::parse(R"({"operation":"equalizer","track":0,"action":"set","values":{"p1Gain":3}})"))["ok"],"eq set");
    state=waitFor([](const juce::var& s){return std::abs(static_cast<double>(s["tracks"][0]["equalizer"]["values"]["p1Gain"])-3.0)<1e-6;},
        "EQ settings commit");
    const auto epoch=static_cast<double>(state["tracks"][0]["clearEpoch"]);
    const juce::File temp=juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("aion-load-"+juce::Uuid().toString());
    loadCheck(temp.createDirectory().wasOk(),"fixture directory");
    const std::vector<std::int16_t> stereo{-32768,-32767,-12345,12345,-1,0,1,32767,1111,-2222,3333,-4444,5555,-6666,7777,-8888};
    const auto stereoFile=temp.getChildFile("stereo.wav");writeFile(stereoFile,wav(2,48000,stereo));
    const auto monoFile=temp.getChildFile("mono.wav");writeFile(monoFile,wav(1,48000,{-32768,-1,0,1,32767}));
    const auto mono441File=temp.getChildFile("mono441.wav");writeFile(mono441File,wav(1,44100,{-32768,-1,0,1,32767}));
    const auto unicodeFile=temp.getChildFile(juce::String::fromUTF8("Música Ñandú.wav"));writeFile(unicodeFile,wav(2,48000,stereo));
    const auto rateFile=temp.getChildFile("rate.wav");writeFile(rateFile,wav(2,44100,stereo));
    const auto unsupportedRateFile=temp.getChildFile("rate32.wav");writeFile(unsupportedRateFile,wav(2,32000,stereo));
    const auto rate441File=temp.getChildFile("rate441.wav");
    std::vector<std::int32_t> stereo24;
    for(const auto value:stereo)stereo24.push_back(static_cast<std::int32_t>(value)*256);
    // The external CLI acceptance intentionally loads this PCM24 fixture.
    writeFile(rate441File,wav24(2,44100,stereo24));
    const auto bitFile=temp.getChildFile("bits.wav");
    {auto bytes=wav(2,48000,stereo);bytes[34]=8;writeFile(bitFile,bytes);}
    const auto truncatedFile=temp.getChildFile("truncated.wav");
    {auto bytes=wav(2,48000,stereo);bytes.resize(30);writeFile(truncatedFile,bytes);}
    // Format-3 IEEE binary32 fixtures: exact finite bits including signed zero
    // and headroom, plus whole-import rejection of nonfinite/out-of-range samples.
    const std::vector<std::uint32_t> adoptedFloatBits{
        0x00000000u,0x80000000u,0x3F800000u,0xBF800000u,
        0x3FC00000u,0xBFC00000u,0x40800000u,0xC0800000u,
        0x41800000u,0xC1800000u,0x00000001u,0x80000001u,
        0x00800000u,0x80800000u,0x3DCCCCCDu,0x40200000u};
    const auto floatFile=temp.getChildFile("float32.wav");writeFile(floatFile,wavFloat(2,48000,adoptedFloatBits));
    const auto float441File=temp.getChildFile("float441.wav");writeFile(float441File,wavFloat(2,44100,adoptedFloatBits));
    const auto floatNaNFile=temp.getChildFile("float-nan.wav");writeFile(floatNaNFile,wavFloat(2,48000,{0x7FC00000u,0x00000000u}));
    const auto floatRangeFile=temp.getChildFile("float-range.wav");writeFile(floatRangeFile,wavFloat(2,48000,{0x00000000u,0xC1840000u}));
    // GUI/CLI shared admission: async preparation then stopped, start0 install.
    auto reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(0)},
        {"path",juce::var(stereoFile.getFullPathName())},{"clearEpoch",juce::var(epoch)}}));
    loadCheck(reply["ok"]&&reply["queued"],"load admission receipt");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"])&&s["tracks"][0]["state"].toString()=="stopped";},"load completion");
    loadCheck(static_cast<int>(state["tracks"][0]["length"])==8,"loaded frame length");
    loadCheck(static_cast<int>(state["tracks"][0]["sourceChannels"])==2,"stereo stored channels");
    loadCheck(static_cast<double>(state["tracks"][0]["startDelay"])==0,"start0 install");
    loadCheck(static_cast<double>(state["tracks"][0]["volume"])==0.25,"mixer volume preserved");
    loadCheck(static_cast<double>(state["tracks"][0]["pan"])==7,"mixer pan preserved");
    loadCheck(static_cast<bool>(state["tracks"][0]["muted"]),"mute preserved");
    loadCheck(std::abs(static_cast<double>(state["tracks"][0]["feedback"])-0.4)<1e-6,"feedback preserved");
    loadCheck(std::abs(static_cast<double>(state["tracks"][0]["equalizer"]["values"]["p1Gain"])-3.0)<1e-6,"FX preserved");
    loadCheck(static_cast<juce::int64>(state["loadRequest"])==static_cast<juce::int64>(reply["requestId"]),"exact load receipt");
    loadCheck(state["loadStatus"].toString().startsWith("Loaded WAV"),"native loaded status");
    loadCheck(state["tracks"][0]["name"].toString()=="stereo","default label comes from the loaded WAV basename");
    loadCheck(p->exportClipFloatForTest(0),"loaded clip export admitted");
    aion::WavExport exact;
    for(unsigned n=0;n<4000&&exact.floatLeft.empty();++n){pump();if(p->takeClipFloatForTest(0,exact))break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(exact.floatLeft.size()==8&&exact.floatRight.size()==8,"exact export length");
    for(unsigned i=0;i<8;++i){
        loadCheck(exact.floatLeft[i]==static_cast<float>(stereo[i*2])/32768.0f,"exact decoded left");
        loadCheck(exact.floatRight[i]==static_cast<float>(stereo[i*2+1])/32768.0f,"exact decoded right");
    }
    // A 44.1 kHz file loads into this 48 kHz engine through the preparation-time
    // converter. The installed clip has the converted length at the current rate,
    // while its name, stereo identity and stopped start0 follow the normal path.
    {
        loadCheck(send(object({{"operation",juce::var("loop")},{"action",juce::var("volume")},{"track",juce::var(3)},{"value",juce::var(0.6)}}))["ok"],
            "converted fixture volume set");
        loadCheck(send(object({{"operation",juce::var("loop")},{"action",juce::var("pan")},{"track",juce::var(3)},{"value",juce::var(4)}}))["ok"],
            "converted fixture pan set");
        loadCheck(send(object({{"operation",juce::var("equalizer")},{"track",juce::var(3)},{"action",juce::var("set")},
            {"values",juce::var(juce::JSON::parse(R"({"p1Gain":2})"))}}))["ok"],"converted fixture EQ set");
        state=waitFor([](const juce::var& s){return std::abs(static_cast<double>(s["tracks"][3]["volume"])-0.6)<1e-6
            &&std::abs(static_cast<double>(s["tracks"][3]["pan"])-4.0)<1e-6
            &&std::abs(static_cast<double>(s["tracks"][3]["equalizer"]["values"]["p1Gain"])-2.0)<1e-6;},
            "converted fixture mixer/FX commit");
        const auto epoch3=static_cast<double>(snapshot()["tracks"][3]["clearEpoch"]);
        reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(3)},
            {"path",juce::var(rateFile.getFullPathName())},{"clearEpoch",juce::var(epoch3)}}));
        loadCheck(reply["ok"]&&reply["queued"],"44.1 kHz preparation admitted at 48 kHz");
        state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"])
            &&s["tracks"][3]["state"].toString()=="stopped"
            &&static_cast<int>(s["tracks"][3]["length"])==9;},"44.1 kHz converted load completes");
        loadCheck(static_cast<int>(state["tracks"][3]["length"])==9,"44.1 -> 48 converted duration");
        loadCheck(static_cast<int>(state["tracks"][3]["sourceChannels"])==2,"44.1 -> 48 stereo identity");
        loadCheck(static_cast<double>(state["tracks"][3]["startDelay"])==0,"44.1 -> 48 stopped start0");
        loadCheck(state["tracks"][3]["name"].toString()=="rate","44.1 -> 48 naming");
        loadCheck(state["loadStatus"].toString().startsWith("Loaded WAV"),"44.1 -> 48 loaded status");
        loadCheck(static_cast<juce::int64>(state["tracks"][3]["waveformId"])>0,"44.1 -> 48 waveform identity");
        loadCheck(std::abs(static_cast<double>(state["tracks"][3]["volume"])-0.6)<1e-6
            &&std::abs(static_cast<double>(state["tracks"][3]["pan"])-4.0)<1e-6
            &&std::abs(static_cast<double>(state["tracks"][3]["equalizer"]["values"]["p1Gain"])-2.0)<1e-6,
            "44.1 -> 48 preserves mixer/FX");
        const auto epochAfter=static_cast<juce::int64>(state["tracks"][3]["clearEpoch"]);
        reply=send(object({{"operation",juce::var("loop")},{"action",juce::var("clear")},{"track",juce::var(3)}}));
        loadCheck(reply["ok"],"converted target clear accepted");
        state=waitFor([&](const juce::var& s){return static_cast<juce::int64>(s["tracks"][3]["clearEpoch"])!=epochAfter
            &&s["tracks"][3]["state"].toString()=="empty";},"converted target clear settles");
    }
    // The same native naming rule handles GUI and CLI labels: strip only the
    // final extension, keep Unicode, and leave the label alone when unsuitable.
    loadCheck(AionProcessor::loadedLoopNameForTest(juce::String::fromUTF8("Música Ñandú.wav"))
        ==juce::String::fromUTF8("Música Ñandú"),"Unicode basename label");
    loadCheck(AionProcessor::loadedLoopNameForTest("drums.WAV")=="drums","case-insensitive final WAV suffix");
    loadCheck(AionProcessor::loadedLoopNameForTest("session.v1.take.wav")=="session.v1.take","inner dots are preserved");
    loadCheck(AionProcessor::loadedLoopNameForTest("session.v1.take")=="session.v1.take","non-WAV suffix is preserved");
    loadCheck(AionProcessor::loadedLoopNameForTest("session.wav.txt")=="session.wav.txt","only a final WAV suffix is removed");
    loadCheck(AionProcessor::loadedLoopNameForTest("folder/Drums.wav")=="Drums","forward-separator path leaf");
    loadCheck(AionProcessor::loadedLoopNameForTest("C:\\folder\\Drums.wav")=="Drums","backslash path leaf");
    loadCheck(AionProcessor::loadedLoopNameForTest("").isEmpty(),"empty filename leaves the label alone");
    juce::String overlong;for(int i=0;i<4097;++i)overlong+="a";
    loadCheck(AionProcessor::loadedLoopNameForTest(overlong).isEmpty(),"overlong basename leaves the label alone");
    state=pump();
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(14)},
        {"path",juce::var(unicodeFile.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][14]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"Unicode filename load admitted");
    for(unsigned n=0;n<4000;++n){state=pump();
        if(!static_cast<bool>(state["loadBusy"])&&state["tracks"][14]["name"].toString()==juce::String::fromUTF8("Música Ñandú"))break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    if(state["tracks"][14]["name"].toString()!=juce::String::fromUTF8("Música Ñandú"))
        std::cerr<<"unicode name='"<<state["tracks"][14]["name"].toString().toRawUTF8()
            <<"' file='"<<unicodeFile.getFullPathName().toRawUTF8()<<"' status='"<<state["loadStatus"].toString().toRawUTF8()<<'\n';
    loadCheck(state["tracks"][14]["name"].toString()==juce::String::fromUTF8("Música Ñandú"),"Unicode basename names the stopped loop");
    loadCheck(static_cast<int>(state["tracks"][14]["length"])==8,"Unicode-named load keeps exact PCM length");
    // Nonempty target still rejects synchronously; decoder-format failures are
    // terminal asynchronous preparation statuses and leave the target empty.
    const auto priorWave=static_cast<juce::int64>(state["tracks"][0]["waveformId"]);
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(0)},
        {"path",juce::var(monoFile.getFullPathName())},{"clearEpoch",juce::var(epoch)}}));
    loadCheck(!reply["ok"]&&reply["error"].toString().contains("not empty"),"nonempty target rejected");
    loadCheck(send(juce::JSON::parse(R"({"operation":"loop","action":"volume","track":1,"value":0.5})"))["ok"],"failure-target volume set");
    loadCheck(send(juce::JSON::parse(R"({"operation":"loop","action":"pan","track":1,"value":3})"))["ok"],"failure-target pan set");
    const std::pair<juce::File,const char*> badFiles[]={{unsupportedRateFile,"44.1/48 kHz"},{bitFile,"16- or 24-bit"},
        {floatNaNFile,"finite and within"},{floatRangeFile,"finite and within"},{truncatedFile,"WAV load rejected"}};
    for(const auto& bad:badFiles){
        const auto epoch1=static_cast<double>(snapshot()["tracks"][1]["clearEpoch"]);
        reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(1)},
            {"path",juce::var(bad.first.getFullPathName())},{"clearEpoch",juce::var(epoch1)}}));
        loadCheck(reply["ok"]&&reply["queued"],"asynchronous preparation admitted");
        state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"]);},"failed preparation settles");
        loadCheck(state["loadStatus"].toString().contains(bad.second),"exact asynchronous failure status");
        loadCheck(state["tracks"][1]["state"].toString()=="empty","rejected file leaves target empty");
    }
    loadCheck(state["tracks"][1]["name"].toString().isEmpty(),"failed preparation leaves the default label unchanged");
    loadCheck(std::abs(static_cast<double>(state["tracks"][1]["volume"])-0.5)<1e-6
        &&std::abs(static_cast<double>(state["tracks"][1]["pan"])-3.0)<1e-6,
        "whole-import float rejection preserves target mixer settings");
    loadCheck(static_cast<juce::int64>(state["tracks"][0]["waveformId"])==priorWave,"rejected load keeps committed PCM");
    // Valid format-3 float uses the same worker/prepared lease and exact stored
    // samples. Track 1 is still the empty failure target and is free until the
    // later obsolete-picker case, which never loads it.
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(1)},
        {"path",juce::var(floatFile.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][1]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"float32 preparation admitted");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"])
        &&s["tracks"][1]["state"].toString()=="stopped";},"float32 load completes");
    loadCheck(static_cast<int>(state["tracks"][1]["length"])==8,"float32 exact length");
    loadCheck(static_cast<int>(state["tracks"][1]["sourceChannels"])==2,"float32 stereo identity");
    loadCheck(state["tracks"][1]["name"].toString()=="float32","float32 basename labels the loop");
    loadCheck(std::abs(static_cast<double>(state["tracks"][1]["volume"])-0.5)<1e-6
        &&std::abs(static_cast<double>(state["tracks"][1]["pan"])-3.0)<1e-6,
        "float32 load preserves target mixer settings");
    loadCheck(p->exportClipFloatForTest(1),"float32 export admitted");
    aion::WavExport floatExact;
    for(unsigned n=0;n<4000&&floatExact.floatLeft.empty();++n){pump();if(p->takeClipFloatForTest(1,floatExact))break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(floatExact.floatLeft.size()==8&&floatExact.floatRight.size()==8,"float32 exported length");
    for(unsigned i=0;i<8;++i){
        loadCheck(std::bit_cast<std::uint32_t>(floatExact.floatLeft[i])==adoptedFloatBits[i*2],"float32 exact stored left bits");
        loadCheck(std::bit_cast<std::uint32_t>(floatExact.floatRight[i])==adoptedFloatBits[i*2+1],"float32 exact stored right bits");
    }
    // DEL then LOAD is a normal workflow. The clear advances the authoritative
    // epoch; a request using the newly published epoch must install its own
    // source and label. Track 1 was deliberately left un-cleared above so this
    // exercises the clear path instead of avoiding it.
    const auto floatWave=static_cast<juce::int64>(state["tracks"][1]["waveformId"]);
    const auto floatEpoch=static_cast<juce::int64>(state["tracks"][1]["clearEpoch"]);
    reply=send(object({{"operation",juce::var("loop")},{"action",juce::var("clear")},{"track",juce::var(1)}}));
    loadCheck(reply["ok"],"loaded float target clear accepted");
    state=waitFor([&](const juce::var& s){return static_cast<juce::int64>(s["tracks"][1]["clearEpoch"])!=floatEpoch
        &&s["tracks"][1]["state"].toString()=="empty"&&static_cast<int>(s["tracks"][1]["length"])==0
        &&s["tracks"][1]["name"].toString().isEmpty();},"loaded float target clear settles");
    loadCheck(static_cast<juce::int64>(state["tracks"][1]["clearEpoch"])==floatEpoch+1,"clear publishes the next epoch");
    loadCheck(static_cast<juce::int64>(state["tracks"][1]["waveformId"])==0,"clear removes the waveform identity");
    // DEL clears the strip's live mixer/FX; reconfigure them on the empty target
    // and prove the fresh reload preserves that state.
    loadCheck(send(juce::JSON::parse(R"({"operation":"loop","action":"volume","track":1,"value":0.5})"))["ok"],"reload fixture volume set");
    loadCheck(send(juce::JSON::parse(R"({"operation":"loop","action":"pan","track":1,"value":3})"))["ok"],"reload fixture pan set");
    loadCheck(send(juce::JSON::parse(R"({"operation":"equalizer","track":1,"action":"set","values":{"p1Gain":2}})"))["ok"],"reload fixture EQ set");
    state=waitFor([](const juce::var& s){return std::abs(static_cast<double>(s["tracks"][1]["volume"])-0.5)<1e-6
        &&std::abs(static_cast<double>(s["tracks"][1]["pan"])-3.0)<1e-6
        &&std::abs(static_cast<double>(s["tracks"][1]["equalizer"]["values"]["p1Gain"])-2.0)<1e-6;},"reload fixture mixer/FX commit");
    // A pre-DEL epoch is rejected at admission; it is never recaptured.
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(1)},
        {"path",juce::var(floatFile.getFullPathName())},{"clearEpoch",juce::var(floatEpoch)}}));
    loadCheck(!reply["ok"]&&reply["error"].toString().contains("not empty or changed"),"pre-DEL epoch rejected at admission");
    state=pump();
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(1)},
        {"path",juce::var(floatFile.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][1]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"clear-then-reload admitted with the published epoch");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"])
        &&s["tracks"][1]["state"].toString()=="stopped";},"clear-then-reload completes");
    loadCheck(static_cast<juce::int64>(state["tracks"][1]["waveformId"])!=floatWave,"clear-then-reload installs a new waveform");
    loadCheck(static_cast<int>(state["tracks"][1]["length"])==8,"clear-then-reload exact length");
    loadCheck(static_cast<int>(state["tracks"][1]["sourceChannels"])==2,"clear-then-reload stereo identity");
    loadCheck(static_cast<double>(state["tracks"][1]["startDelay"])==0,"clear-then-reload stopped start0");
    loadCheck(state["tracks"][1]["name"].toString()=="float32","clear-then-reload owns its new basename");
    loadCheck(std::abs(static_cast<double>(state["tracks"][1]["volume"])-0.5)<1e-6
        &&std::abs(static_cast<double>(state["tracks"][1]["pan"])-3.0)<1e-6
        &&std::abs(static_cast<double>(state["tracks"][1]["equalizer"]["values"]["p1Gain"])-2.0)<1e-6,
        "clear-then-reload preserves mixer/FX settings");
    loadCheck(p->exportClipFloatForTest(1),"clear-then-reload export admitted");
    aion::WavExport reloadExact;
    for(unsigned n=0;n<4000&&reloadExact.floatLeft.empty();++n){pump();if(p->takeClipFloatForTest(1,reloadExact))break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(reloadExact.floatLeft.size()==8&&reloadExact.floatRight.size()==8,"clear-then-reload exported length");
    for(unsigned i=0;i<8;++i){
        loadCheck(std::bit_cast<std::uint32_t>(reloadExact.floatLeft[i])==adoptedFloatBits[i*2],"clear-then-reload exact left bits");
        loadCheck(std::bit_cast<std::uint32_t>(reloadExact.floatRight[i])==adoptedFloatBits[i*2+1],"clear-then-reload exact right bits");
    }
    // Repeated clear/reload installs its own distinct source and name.
    const auto reloadEpoch=static_cast<juce::int64>(state["tracks"][1]["clearEpoch"]);
    reply=send(object({{"operation",juce::var("loop")},{"action",juce::var("clear")},{"track",juce::var(1)}}));
    loadCheck(reply["ok"],"second clear accepted");
    state=waitFor([&](const juce::var& s){return static_cast<juce::int64>(s["tracks"][1]["clearEpoch"])!=reloadEpoch
        &&s["tracks"][1]["state"].toString()=="empty";},"second clear settles");
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(1)},
        {"path",juce::var(monoFile.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][1]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"repeated clear/reload admitted");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"])
        &&s["tracks"][1]["state"].toString()=="stopped"&&static_cast<int>(s["tracks"][1]["length"])==5;},"repeated clear/reload completes");
    loadCheck(state["tracks"][1]["name"].toString()=="mono","repeated reload owns its new basename");
    loadCheck(static_cast<int>(state["tracks"][1]["sourceChannels"])==1,"repeated reload mono identity");
    // A load admitted before a later DEL must not install from its prepared
    // worker lease even after the worker resumes.
    const auto admittedEpoch=static_cast<juce::int64>(state["tracks"][1]["clearEpoch"]);
    reply=send(object({{"operation",juce::var("loop")},{"action",juce::var("clear")},{"track",juce::var(1)}}));
    loadCheck(reply["ok"],"supersede fixture clear accepted");
    state=waitFor([&](const juce::var& s){return static_cast<juce::int64>(s["tracks"][1]["clearEpoch"])!=admittedEpoch
        &&s["tracks"][1]["state"].toString()=="empty";},"supersede fixture clear settles");
    p->pauseLoadPreparationForTest(true);
    const auto supersededEpoch=static_cast<juce::int64>(state["tracks"][1]["clearEpoch"]);
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(1)},
        {"path",juce::var(stereoFile.getFullPathName())},{"clearEpoch",juce::var(supersededEpoch)}}));
    loadCheck(reply["ok"]&&reply["queued"],"superseded preparation admitted");
    for(unsigned n=0;n<2000&&!p->loadPreparationPausedForTest();++n)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    loadCheck(p->loadPreparationPausedForTest(),"superseded preparation paused");
    reply=send(object({{"operation",juce::var("loop")},{"action",juce::var("clear")},{"track",juce::var(1)}}));
    loadCheck(reply["ok"],"DEL during prepared load accepted");
    state=waitFor([&](const juce::var& s){return static_cast<juce::int64>(s["tracks"][1]["clearEpoch"])!=supersededEpoch
        &&s["tracks"][1]["state"].toString()=="empty";},"DEL during prepared load settles");
    loadCheck(state["tracks"][1]["name"].toString().isEmpty(),"DEL during prepared load clears the label");
    p->pauseLoadPreparationForTest(false);
    state=waitFor([&](const juce::var& s){return !static_cast<bool>(s["loadBusy"])
        &&p->loadPreparationIdleForTest();},"superseded preparation settles");
    loadCheck(state["loadStatus"].toString().contains("loop changed"),"superseded preparation rejects before admission");
    loadCheck(state["tracks"][1]["state"].toString()=="empty"&&static_cast<int>(state["tracks"][1]["length"])==0,
        "superseded prepared load installs nothing");
    loadCheck(state["tracks"][1]["name"].toString().isEmpty(),"superseded prepared load never names the loop");
    // Paused preparation proves message service and cancellation, then a
    // same-rate and a different-rate reconfigure must retire the admitted work.
    auto epochOf=[&](unsigned track){return static_cast<double>(snapshot()["tracks"][track]["clearEpoch"]);};
    p->pauseLoadPreparationForTest(true);
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(4)},
        {"path",juce::var(stereoFile.getFullPathName())},{"clearEpoch",juce::var(epochOf(4))}}));
    loadCheck(reply["ok"]&&reply["queued"],"paused preparation admitted");
    for(unsigned n=0;n<2000&&!p->loadPreparationPausedForTest();++n)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    loadCheck(p->loadPreparationPausedForTest(),"preparation reached the pause point");
    state=snapshot();
    loadCheck(state["loadBusy"]&&state["loadStatus"].toString().startsWith("Loading WAV"),"preparation is visible while paused");
    const auto serviceStart=juce::Time::getMillisecondCounterHiRes();
    state=snapshot();
    loadCheck(juce::Time::getMillisecondCounterHiRes()-serviceStart<250.0,"message service continues during preparation");
    p->prepareToPlay(48000,block);
    p->pauseLoadPreparationForTest(false);
    state=waitFor([&](const juce::var& s){return !static_cast<bool>(s["loadBusy"])&&p->loadPreparationIdleForTest();},"same-rate reset settles");
    loadCheck(state["loadStatus"].toString().contains("configuration changed"),"same-rate reset retires preparation");
    loadCheck(state["tracks"][4]["state"].toString()=="empty","same-rate reset installs nothing");
    loadCheck(state["tracks"][4]["name"].toString().isEmpty(),"same-rate reset leaves the default label unchanged");
    pump();
    p->pauseLoadPreparationForTest(true);
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(5)},
        {"path",juce::var(stereoFile.getFullPathName())},{"clearEpoch",juce::var(epochOf(5))}}));
    loadCheck(reply["ok"]&&reply["queued"],"different-rate preparation admitted");
    for(unsigned n=0;n<2000&&!p->loadPreparationPausedForTest();++n)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    loadCheck(p->loadPreparationPausedForTest(),"different-rate preparation paused");
    p->prepareToPlay(44100,block);
    p->pauseLoadPreparationForTest(false);
    state=waitFor([&](const juce::var& s){return !static_cast<bool>(s["loadBusy"])&&p->loadPreparationIdleForTest();},"different-rate reset settles");
    loadCheck(state["loadStatus"].toString().contains("configuration changed"),"different-rate reset retires old-rate PCM");
    loadCheck(state["tracks"][5]["state"].toString()=="empty","different-rate reset installs nothing");
    loadCheck(state["tracks"][5]["name"].toString().isEmpty(),"different-rate reset leaves the default label unchanged");
    state=pump();
    // PCM24 import uses the same worker/prepared float lease and exact /8388608
    // normalization; exported float identity proves the installed PCM values.
    const std::vector<std::int32_t> adopted24{-8388608,8388607,-1,1,0,123457,-123457,4194304};
    const auto pcm24File=temp.getChildFile("pcm24.wav");writeFile(pcm24File,wav24(2,44100,adopted24));
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(5)},
        {"path",juce::var(pcm24File.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][5]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"PCM24 preparation admitted");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"])
        &&s["tracks"][5]["state"].toString()=="stopped";},"PCM24 load completes");
    loadCheck(static_cast<int>(state["tracks"][5]["length"])==4,"PCM24 exact length");
    loadCheck(static_cast<int>(state["tracks"][5]["sourceChannels"])==2,"PCM24 stereo identity");
    loadCheck(p->exportClipFloatForTest(5),"PCM24 export admitted");
    aion::WavExport adopted;
    for(unsigned n=0;n<4000&&adopted.floatLeft.empty();++n){pump();if(p->takeClipFloatForTest(5,adopted))break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(adopted.floatLeft.size()==4&&adopted.floatRight.size()==4,"PCM24 exported length");
    for(unsigned i=0;i<4;++i){
        loadCheck(adopted.floatLeft[i]==static_cast<float>(adopted24[i*2])/8388608.0f,"PCM24 exact decoded left");
        loadCheck(adopted.floatRight[i]==static_cast<float>(adopted24[i*2+1])/8388608.0f,"PCM24 exact decoded right");
    }
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(6)},
        {"path",juce::var(rate441File.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][6]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"fresh 44.1k preparation admitted");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"])&&s["tracks"][6]["state"].toString()=="stopped";},"fresh 44.1k load completes");
    loadCheck(static_cast<int>(state["sampleRate"])==44100,"engine is at the fresh rate");
    loadCheck(static_cast<int>(state["tracks"][6]["length"])==8,"fresh 44.1k exact length");
    // Cancellation while paused must never install and a fresh load recovers.
    p->pauseLoadPreparationForTest(true);
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(7)},
        {"path",juce::var(stereoFile.getFullPathName())},{"clearEpoch",juce::var(epochOf(7))}}));
    loadCheck(reply["ok"]&&reply["queued"],"cancellable preparation admitted");
    for(unsigned n=0;n<2000&&!p->loadPreparationPausedForTest();++n)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    loadCheck(p->loadPreparationPausedForTest(),"cancellable preparation paused");
    reply=send(juce::JSON::parse(R"({"operation":"cancelLoad"})"));
    loadCheck(reply["ok"]&&!static_cast<bool>(reply["loadBusy"])&&reply["loadStatus"].toString().contains("cancelled"),"cancel retires preparation");
    p->pauseLoadPreparationForTest(false);
    state=waitFor([&](const juce::var& s){return !static_cast<bool>(s["loadBusy"])&&p->loadPreparationIdleForTest();},"cancelled preparation reaped");
    p->processBlock(audio,midi);
    state=snapshot();
    loadCheck(state["tracks"][7]["state"].toString()=="empty","cancelled preparation installs nothing");
    loadCheck(state["tracks"][7]["name"].toString().isEmpty(),"cancelled preparation never names the loop");
    state=pump();
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(7)},
        {"path",juce::var(mono441File.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][7]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"post-cancel preparation admitted");
    for(unsigned n=0;n<4000;++n){state=pump();
        if(!static_cast<bool>(state["loadBusy"])&&state["tracks"][7]["state"].toString()=="stopped")break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    if(static_cast<bool>(state["loadBusy"])||state["tracks"][7]["state"].toString()!="stopped")
        std::cerr<<"post-cancel busy="<<static_cast<bool>(state["loadBusy"])
            <<" status="<<state["loadStatus"].toString().toRawUTF8()
            <<" state="<<state["tracks"][7]["state"].toString().toRawUTF8()
            <<" length="<<static_cast<int>(state["tracks"][7]["length"])<<'\n';
    loadCheck(!static_cast<bool>(state["loadBusy"])&&state["tracks"][7]["state"].toString()=="stopped","post-cancel load completes");
    loadCheck(static_cast<int>(state["tracks"][7]["length"])==5,"post-cancel fresh load exact length");
    loadCheck(state["tracks"][7]["name"].toString()=="mono441","fresh load after cancellation uses its own basename");
    // A held worker proves ordinary admission never joins a live read: cancel
    // and the next request stay prompt, snapshot/STOP remain served, and a fresh
    // load only proceeds after the terminal reap. The watchdog releases the
    // explicit gate; returning before it does is the liveness assertion.
    p->holdLoadPreparationForTest(true);
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(8)},
        {"path",juce::var(rate441File.getFullPathName())},{"clearEpoch",juce::var(epochOf(8))}}));
    loadCheck(reply["ok"]&&reply["queued"],"held preparation admitted");
    for(unsigned n=0;n<2000&&!p->loadPreparationHeldForTest();++n)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    loadCheck(p->loadPreparationHeldForTest(),"preparation reached the hold gate");
    reply=send(juce::JSON::parse(R"({"operation":"cancelLoad"})"));
    loadCheck(reply["ok"]&&!static_cast<bool>(reply["loadBusy"]),"cancel while held retires intent");
    const auto heldServiceStart=juce::Time::getMillisecondCounterHiRes();
    state=snapshot();
    loadCheck(juce::Time::getMillisecondCounterHiRes()-heldServiceStart<250.0,"snapshot service while held");
    auto heldStop=send(object({{"operation",juce::var("loop")},{"action",juce::var("stopAll")},{"track",juce::var(0)}}));
    loadCheck(heldStop["ok"],"STOP service while held");
    std::atomic<bool> holdReleased{false},watchdogExpired{false};
    std::thread watchdog([&]{
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        if(!holdReleased.load(std::memory_order_acquire)){
            watchdogExpired.store(true,std::memory_order_release);
            p->holdLoadPreparationForTest(false);
        }
    });
    const auto admissionStart=juce::Time::getMillisecondCounterHiRes();
    const auto heldReply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(9)},
        {"path",juce::var(mono441File.getFullPathName())},{"clearEpoch",juce::var(epochOf(9))}}));
    const auto admissionMs=juce::Time::getMillisecondCounterHiRes()-admissionStart;
    holdReleased.store(true,std::memory_order_release);
    p->holdLoadPreparationForTest(false);
    watchdog.join();
    if(watchdogExpired.load(std::memory_order_acquire)||admissionMs>=250.0)
        std::cerr<<"held admission ms="<<admissionMs<<" watchdog="<<watchdogExpired.load()<<'\n';
    loadCheck(!watchdogExpired.load(std::memory_order_acquire)&&admissionMs<250.0,"new admission does not wait for the held preparation");
    loadCheck(!heldReply["ok"]&&heldReply["error"].toString().contains("still finishing"),"held admission rejects promptly as busy");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"])&&s["loadStatus"].toString()=="WAV load cancelled";},"held preparation terminal");
    loadCheck(state["tracks"][8]["state"].toString()=="empty","held preparation installs nothing");
    loadCheck(state["tracks"][8]["name"].toString().isEmpty(),"held cancellation leaves the default label unchanged");
    loadCheck(state["tracks"][9]["state"].toString()=="empty","busy-rejected target stays empty");
    state=pump();
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(9)},
        {"path",juce::var(mono441File.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][9]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"fresh load admitted after held terminal");
    for(unsigned n=0;n<4000;++n){state=pump();
        if(state["tracks"][9]["state"].toString()=="stopped"&&static_cast<int>(state["tracks"][9]["length"])==5)break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    if(state["tracks"][9]["state"].toString()!="stopped"||static_cast<int>(state["tracks"][9]["length"])!=5)
        std::cerr<<"fresh after held busy="<<static_cast<bool>(state["loadBusy"])
            <<" status="<<state["loadStatus"].toString().toRawUTF8()
            <<" state="<<state["tracks"][9]["state"].toString().toRawUTF8()
            <<" length="<<static_cast<int>(state["tracks"][9]["length"])<<'\n';
    loadCheck(state["tracks"][9]["state"].toString()=="stopped"&&static_cast<int>(state["tracks"][9]["length"])==5,"fresh load after held terminal");
    // Existence/size/read failures are worker terminal statuses, never UI probes.
    state=pump();
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(10)},
        {"path",juce::var(temp.getChildFile("missing.wav").getFullPathName())},{"clearEpoch",juce::var(state["tracks"][10]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"missing file admitted for worker validation");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"]);},"missing file settles");
    loadCheck(state["loadStatus"].toString().contains("file not found"),"missing file terminal status");
    loadCheck(state["tracks"][10]["state"].toString()=="empty","missing file installs nothing");
    loadCheck(state["tracks"][10]["name"].toString().isEmpty(),"missing file leaves the default label unchanged");
    state=pump();
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(13)},
        {"path",juce::var(temp.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][13]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"unreadable path admitted for worker validation");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"]);},"unreadable path settles");
    loadCheck(state["loadStatus"].toString().contains("could not read the file"),"unreadable path terminal status");
    loadCheck(state["tracks"][13]["state"].toString()=="empty","unreadable path installs nothing");
    loadCheck(state["tracks"][13]["name"].toString().isEmpty(),"unreadable path leaves the default label unchanged");
    state=pump();
    p->failNextLoadAllocationForTest();
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(11)},
        {"path",juce::var(rate441File.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][11]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"allocation-failure preparation admitted");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"]);},"allocation failure settles");
    loadCheck(state["loadStatus"].toString().contains("not enough memory"),"exact allocation failure status");
    loadCheck(state["tracks"][11]["state"].toString()=="empty","allocation failure installs nothing");
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(11)},
        {"path",juce::var(mono441File.getFullPathName())},{"clearEpoch",juce::var(epochOf(11))}}));
    loadCheck(reply["ok"]&&reply["queued"],"fresh load recovers after allocation failure");
    state=waitFor([](const juce::var& s){return s["tracks"][11]["state"].toString()=="stopped"&&static_cast<int>(s["tracks"][11]["length"])==5;},"fresh load after allocation failure");
    // A file that grows past the cap after admission is rejected from worker
    // feedback without a message-thread stat or an unbounded read.
    const auto growFile=temp.getChildFile("grow.wav");writeFile(growFile,wav(2,44100,stereo));
    p->holdLoadPreparationForTest(true);
    state=pump();
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(12)},
        {"path",juce::var(growFile.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][12]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"growable preparation admitted");
    for(unsigned n=0;n<2000&&!p->loadPreparationHeldForTest();++n)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    loadCheck(p->loadPreparationHeldForTest(),"growable preparation reached the hold gate");
    {
        std::ofstream output(growFile.getFullPathName().toRawUTF8(),std::ios::binary|std::ios::in|std::ios::out);
        output.seekp(static_cast<std::streamoff>(64ll*1024*1024));output.put('\0');
        loadCheck(output.good(),"grow fixture past the admitted cap");
    }
    p->holdLoadPreparationForTest(false);
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"]);},"grown file settles");
    loadCheck(state["loadStatus"].toString().contains("too large"),"grown file terminal size status");
    loadCheck(state["tracks"][12]["state"].toString()=="empty","grown file installs nothing");
    loadCheck(state["tracks"][12]["name"].toString().isEmpty(),"grown file leaves the default label unchanged");
    // STOP ALL must cancel an import even before its prepared PCM reaches the
    // audio-owner load queue. A bank-only cancellation misses this worker phase.
    p->pauseLoadPreparationForTest(true);
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(15)},
        {"path",juce::var(mono441File.getFullPathName())},{"clearEpoch",juce::var(epochOf(15))}}));
    loadCheck(reply["ok"],"pre-admission STOP fixture accepted");
    for(unsigned n=0;n<2000&&!p->loadPreparationPausedForTest();++n)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    loadCheck(p->loadPreparationPausedForTest(),"pre-admission STOP fixture paused");
    reply=send(object({{"operation",juce::var("loop")},{"action",juce::var("stopAll")},{"track",juce::var(0)}}));
    loadCheck(reply["ok"],"STOP ALL accepted during WAV preparation");
    for(unsigned n=0;n<4;++n)pump();
    p->pauseLoadPreparationForTest(false);
    state=waitFor([&](const juce::var& s){return !static_cast<bool>(s["loadBusy"])&&p->loadPreparationIdleForTest();},"pre-admission STOP settles");
    loadCheck(state["tracks"][15]["state"].toString()=="empty"&&static_cast<int>(state["tracks"][15]["length"])==0,
        "STOP ALL prevents late WAV installation from a paused preparation");
    loadCheck(state["tracks"][15]["name"].toString().isEmpty(),"STOP ALL cancellation leaves the default label unchanged");
    // The acknowledged barrier is not a permanent lock: a load admitted after
    // it is a fresh request with the new revision and recovers normally.
    state=pump();
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(15)},
        {"path",juce::var(mono441File.getFullPathName())},{"clearEpoch",juce::var(epochOf(15))}}));
    loadCheck(reply["ok"]&&reply["queued"],"fresh load after STOP barrier admitted");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"])
        &&s["tracks"][15]["state"].toString()=="stopped"&&static_cast<int>(s["tracks"][15]["length"])==5;},"fresh load after STOP barrier completes");
    loadCheck(static_cast<int>(state["tracks"][15]["length"])==5,"fresh load after STOP barrier installs exact length");
    loadCheck(state["tracks"][15]["name"].toString()=="mono441","fresh load after STOP barrier uses its own basename");
    // Native MIDI Stop (0xFC) shares the same cancellation authority.
    state=pump();
    reply=send(object({{"operation",juce::var("midiConfig")},{"action",juce::var("enable")},{"enabled",juce::var(true)}}));
    loadCheck(reply["ok"],"MIDI enabled for the load barrier");
    p->pauseLoadPreparationForTest(true);
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(16)},
        {"path",juce::var(monoFile.getFullPathName())},{"clearEpoch",juce::var(epochOf(16))}}));
    loadCheck(reply["ok"]&&reply["queued"],"MIDI Stop fixture admitted");
    for(unsigned n=0;n<2000&&!p->loadPreparationPausedForTest();++n)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    loadCheck(p->loadPreparationPausedForTest(),"MIDI Stop fixture paused");
    midi.clear();midi.addEvent(juce::MidiMessage::midiStop(),0);
    pump();
    midi.clear();
    p->pauseLoadPreparationForTest(false);
    state=waitFor([&](const juce::var& s){return !static_cast<bool>(s["loadBusy"])&&p->loadPreparationIdleForTest();},"MIDI Stop barrier settles");
    loadCheck(state["tracks"][16]["state"].toString()=="empty"&&static_cast<int>(state["tracks"][16]["length"])==0,
        "MIDI Stop prevents late WAV installation from a paused preparation");
    loadCheck(state["tracks"][16]["name"].toString().isEmpty(),"MIDI Stop cancellation leaves the default label unchanged");
    // Native CC120/123 panic publishes the same barrier.
    p->pauseLoadPreparationForTest(true);
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(18)},
        {"path",juce::var(monoFile.getFullPathName())},{"clearEpoch",juce::var(epochOf(18))}}));
    loadCheck(reply["ok"]&&reply["queued"],"MIDI panic fixture admitted");
    for(unsigned n=0;n<2000&&!p->loadPreparationPausedForTest();++n)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    loadCheck(p->loadPreparationPausedForTest(),"MIDI panic fixture paused");
    midi.clear();midi.addEvent(juce::MidiMessage::controllerEvent(1,120,0),0);
    pump();
    midi.clear();
    p->pauseLoadPreparationForTest(false);
    state=waitFor([&](const juce::var& s){return !static_cast<bool>(s["loadBusy"])&&p->loadPreparationIdleForTest();},"MIDI panic barrier settles");
    loadCheck(state["tracks"][18]["state"].toString()=="empty"&&static_cast<int>(state["tracks"][18]["length"])==0,
        "MIDI panic prevents late WAV installation from a paused preparation");
    loadCheck(state["tracks"][18]["name"].toString().isEmpty(),"MIDI panic cancellation leaves the default label unchanged");
    // The same preparation-time converter also supports 48 kHz content on a
    // 44.1 kHz engine. The installed clip is rounded to 7 frames, stays stereo
    // and carries finite nonzero converted PCM through the normal export lease.
    state=pump();
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(18)},
        {"path",juce::var(stereoFile.getFullPathName())},{"clearEpoch",juce::var(epochOf(18))}}));
    loadCheck(reply["ok"]&&reply["queued"],"48 kHz preparation admitted at 44.1 kHz");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"])
        &&s["tracks"][18]["state"].toString()=="stopped"
        &&static_cast<int>(s["tracks"][18]["length"])==7;},"48 kHz converted load completes");
    loadCheck(static_cast<int>(state["tracks"][18]["length"])==7,"48 -> 44.1 converted duration");
    loadCheck(static_cast<int>(state["tracks"][18]["sourceChannels"])==2,"48 -> 44.1 stereo identity");
    loadCheck(static_cast<double>(state["tracks"][18]["startDelay"])==0,"48 -> 44.1 stopped start0");
    loadCheck(state["tracks"][18]["name"].toString()=="stereo","48 -> 44.1 naming");
    loadCheck(p->exportClipFloatForTest(18),"48 -> 44.1 export admitted");
    aion::WavExport convertedDown;
    for(unsigned n=0;n<4000&&convertedDown.floatLeft.empty();++n){
        pump();if(p->takeClipFloatForTest(18,convertedDown))break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(convertedDown.floatLeft.size()==7&&convertedDown.floatRight.size()==7,"48 -> 44.1 exported length");
    bool convertedNonzero=false;
    for(unsigned i=0;i<7;++i){
        loadCheck(std::isfinite(convertedDown.floatLeft[i])&&std::isfinite(convertedDown.floatRight[i]),
            "48 -> 44.1 converted PCM is finite");
        if(std::fabs(convertedDown.floatLeft[i])>1e-6f||std::fabs(convertedDown.floatRight[i])>1e-6f)convertedNonzero=true;
    }
    loadCheck(convertedNonzero,"48 -> 44.1 converted PCM is nonzero");
    // An open chooser intent pins the barrier too. Its pre-barrier completion
    // must not start a fresh load from the state that exists after STOP.
    state=pump();
    const auto pickerTrackEpoch=static_cast<std::uint64_t>(static_cast<double>(state["tracks"][17]["clearEpoch"]));
    const auto barrierPickerGeneration=static_cast<std::uint32_t>(static_cast<int>(state["generation"]));
    const auto tokenStale=p->beginLoadChooserForTest(17,pickerTrackEpoch,barrierPickerGeneration);
    loadCheck(tokenStale&&p->loadChooserOpenForTest(),"barrier picker opens");
    reply=send(object({{"operation",juce::var("loop")},{"action",juce::var("stopAll")},{"track",juce::var(0)}}));
    loadCheck(reply["ok"],"STOP ALL during picker accepted");
    for(unsigned n=0;n<4;++n)pump();
    p->completeLoadChooserForTest(tokenStale,stereoFile.getFullPathName());
    state=pump();
    loadCheck(state["tracks"][17]["state"].toString()=="empty","stale picker completion after STOP installs nothing");
    loadCheck(state["tracks"][17]["name"].toString().isEmpty(),"stale picker completion after STOP never names the loop");
    loadCheck(!static_cast<bool>(state["loadBusy"]),"stale picker completion clears busy");
    const auto tokenFresh=p->beginLoadChooserForTest(17,static_cast<std::uint64_t>(static_cast<double>(state["tracks"][17]["clearEpoch"])),
        static_cast<std::uint32_t>(static_cast<int>(state["generation"])));
    loadCheck(tokenFresh&&p->loadChooserOpenForTest(),"post-barrier picker opens");
    p->completeLoadChooserForTest(tokenFresh,mono441File.getFullPathName());
    state=waitFor([](const juce::var& s){return s["tracks"][17]["state"].toString()=="stopped"
        &&static_cast<int>(s["tracks"][17]["length"])==5;},"post-barrier picker load completes");
    loadCheck(static_cast<int>(state["tracks"][17]["sourceChannels"])==1,"post-barrier picker preserves mono identity");
    loadCheck(state["tracks"][17]["name"].toString()=="mono441","post-barrier picker names from its filename");
    // Native picker lifecycle: an obsolete completion cannot land after a newer
    // chooser is opened; the current completion uses the same admission path.
    // Track 1 is empty after the clear/reload regressions; clear it again so the
    // obsolete-picker target owns a fresh published epoch but no source.
    state=pump();
    const auto pickerClearEpoch=static_cast<juce::int64>(state["tracks"][1]["clearEpoch"]);
    reply=send(object({{"operation",juce::var("loop")},{"action",juce::var("clear")},{"track",juce::var(1)}}));
    loadCheck(reply["ok"],"obsolete picker target clear accepted");
    state=waitFor([&](const juce::var& s){return static_cast<juce::int64>(s["tracks"][1]["clearEpoch"])!=pickerClearEpoch
        &&s["tracks"][1]["state"].toString()=="empty"&&s["tracks"][1]["name"].toString().isEmpty();},
        "obsolete picker target clear applied");
    const auto epoch1=static_cast<std::uint64_t>(static_cast<double>(state["tracks"][1]["clearEpoch"]));
    const auto epoch2=static_cast<std::uint64_t>(static_cast<double>(state["tracks"][2]["clearEpoch"]));
    const auto pickerGeneration=static_cast<std::uint32_t>(static_cast<int>(state["generation"]));
    const auto tokenA=p->beginLoadChooserForTest(1,epoch1,pickerGeneration);
    loadCheck(tokenA&&p->loadChooserOpenForTest(),"picker A opens");
    p->cancelLoadChooser();loadCheck(!p->loadChooserOpenForTest(),"picker cancellation closes");
    const auto tokenB=p->beginLoadChooserForTest(2,epoch2,pickerGeneration);
    loadCheck(tokenB&&tokenB!=tokenA,"picker B opens with new token");
    p->completeLoadChooserForTest(tokenA,stereoFile.getFullPathName());
    state=pump();loadCheck(state["tracks"][1]["state"].toString()=="empty","obsolete picker completion ignored");
    loadCheck(state["tracks"][1]["name"].toString().isEmpty(),"obsolete picker completion never names the loop");
    loadCheck(state["tracks"][2]["state"].toString()=="empty","new picker not consumed by obsolete token");
    p->completeLoadChooserForTest(tokenB,mono441File.getFullPathName());
    state=waitFor([](const juce::var& s){return s["tracks"][2]["state"].toString()=="stopped"&&static_cast<int>(s["tracks"][2]["length"])==5;},"current picker completion loads");
    loadCheck(static_cast<int>(state["tracks"][2]["sourceChannels"])==1,"mono stored channel count");
    loadCheck(state["tracks"][2]["name"].toString()=="mono441","current picker completion names from its filename");
    loadCheck(p->exportClipFloatForTest(2),"mono export admitted");
    aion::WavExport mono;for(unsigned n=0;n<4000&&mono.floatLeft.empty();++n){pump();if(p->takeClipFloatForTest(2,mono))break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(mono.floatLeft.size()==5&&mono.floatRight==mono.floatLeft,"mono dual-mono playback values");
    // Actual external CLI: a real LocalCommandServer + tools/aion.py load.
    const auto cliRoot=temp.getChildFile("cli");loadCheck(cliRoot.createDirectory().wasOk(),"CLI root");*exportDirectory=cliRoot;
    const auto cliScript=loadCliScript();loadCheck(cliScript.existsAsFile(),"LoadCliTests.py present");
    {
        aion::LocalCommandServer server([&](const juce::var& value){return p->request({value});},cliRoot);
        loadCheck(server.ready(),"CLI server");
        juce::ChildProcess child;
        loadCheck(child.start(juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),cliRoot.getFullPathName(),server.id(),
            rate441File.getFullPathName(),float441File.getFullPathName(),stereoFile.getFullPathName()}),"external load CLI start");
        const auto deadline=juce::Time::getMillisecondCounterHiRes()+40000;
        struct Pump final:juce::Timer{std::function<void()> tick;void timerCallback()override{tick();}} timer;
        timer.tick=[&]{pump();if(!child.isRunning()||juce::Time::getMillisecondCounterHiRes()>deadline)juce::MessageManager::getInstance()->stopDispatchLoop();};
        timer.startTimer(3);juce::MessageManager::getInstance()->runDispatchLoop();timer.stopTimer();
        if(child.isRunning())child.kill();std::cout<<child.readAllProcessOutput();
        loadCheck(child.getExitCode()==0,"external load CLI acceptance");
    }
    state=pump();
    {
        const auto waveform=static_cast<double>(state["tracks"][4]["waveformId"]);
        const auto invalid=send(object({{"operation",juce::var("exportLoop")},{"track",juce::var(4)},
            {"waveformId",juce::var(waveform)},{"filename",juce::var("Bad.wav")},{"format",juce::var("pcm24")}}));
        loadCheck(!invalid["ok"]&&invalid["error"].toString().contains("format"),"invalid WAV export format rejected");
        loadCheck(!static_cast<bool>(snapshot()["exportBusy"]),"invalid WAV format starts no export");
    }
    state=pump();
    loadCheck(state["tracks"][3]["state"].toString()=="stopped"&&static_cast<int>(state["tracks"][3]["length"])==8,"actual CLI loaded target");
    loadCheck(static_cast<int>(state["tracks"][3]["sourceChannels"])==2,"actual CLI stereo identity");
    loadCheck(state["tracks"][3]["name"].toString()=="rate441","actual CLI load uses the shared filename label");
    loadCheck(state["tracks"][4]["state"].toString()=="stopped"&&static_cast<int>(state["tracks"][4]["length"])==8,"actual CLI float target");
    loadCheck(static_cast<int>(state["tracks"][4]["sourceChannels"])==2,"actual CLI float stereo identity");
    loadCheck(state["tracks"][4]["name"].toString()=="float441","actual CLI float uses the shared filename label");
    loadCheck(p->exportClipFloatForTest(4),"actual CLI float export admitted");
    aion::WavExport cliFloat;
    for(unsigned n=0;n<4000&&cliFloat.floatLeft.empty();++n){pump();if(p->takeClipFloatForTest(4,cliFloat))break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(cliFloat.floatLeft.size()==8&&cliFloat.floatRight.size()==8,"actual CLI float exported length");
    for(unsigned i=0;i<8;++i){
        loadCheck(std::bit_cast<std::uint32_t>(cliFloat.floatLeft[i])==adoptedFloatBits[i*2],"actual CLI float exact stored left bits");
        loadCheck(std::bit_cast<std::uint32_t>(cliFloat.floatRight[i])==adoptedFloatBits[i*2+1],"actual CLI float exact stored right bits");
    }
    // An explicit custom label set before admission is never replaced, while a
    // newer rename during preparation owns the label for the matched completion.
    state=pump();
    reply=send(object({{"operation",juce::var("renameLoop")},{"track",juce::var(19)},{"name",juce::var("Custom Before Load")}}));
    loadCheck(reply["ok"],"custom label before load accepted");
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(19)},
        {"path",juce::var(mono441File.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][19]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"custom-named load admitted");
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"])
        &&s["tracks"][19]["state"].toString()=="stopped"&&static_cast<int>(s["tracks"][19]["length"])==5;},"custom-named load completes");
    loadCheck(state["tracks"][19]["name"].toString()=="Custom Before Load","custom label survives a successful load");
    p->pauseLoadPreparationForTest(true);
    state=pump();
    reply=send(object({{"operation",juce::var("loadLoop")},{"track",juce::var(10)},
        {"path",juce::var(mono441File.getFullPathName())},{"clearEpoch",juce::var(state["tracks"][10]["clearEpoch"])}}));
    loadCheck(reply["ok"]&&reply["queued"],"rename-during-preparation load admitted");
    for(unsigned n=0;n<2000&&!p->loadPreparationPausedForTest();++n)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    loadCheck(p->loadPreparationPausedForTest(),"rename-during-preparation fixture paused");
    reply=send(object({{"operation",juce::var("renameLoop")},{"track",juce::var(10)},{"name",juce::var("Typed During Load")}}));
    loadCheck(reply["ok"],"newer rename during preparation accepted");
    p->pauseLoadPreparationForTest(false);
    state=waitFor([](const juce::var& s){return !static_cast<bool>(s["loadBusy"])
        &&s["tracks"][10]["state"].toString()=="stopped"&&static_cast<int>(s["tracks"][10]["length"])==5;},"rename-during-preparation load completes");
    loadCheck(state["tracks"][10]["name"].toString()=="Typed During Load","newer rename during preparation survives completion");
    // Accepted-receipt naming waits for the coherent view that proves the exact
    // still-current source. A receipt alone never renames, the intent is consumed
    // once, and clear/reconfigure/newer-name retire it instead of recapturing.
    {
        auto naming=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},
            recoveryDirectory.getChildFile("recovery-naming"));
        const auto namingRecovery=juce::File(naming->projectRecoveryPathForTest());
        loadCheck(namingRecovery.isAChildOf(recoveryDirectory.getChildFile("recovery-naming")),
            "naming processor recovery archive is isolated under the fixture root");
        loadCheck(namingRecovery!=juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Aion-Looper").getChildFile("Recovery").getChildFile("recovery.aionp"),
            "naming processor recovery archive is not the owner app-data archive");
        naming->setPlayConfigDetails(2,2,48000,block);naming->prepareToPlay(48000,block);
        audio.clear();naming->processBlock(audio,midi);midi.clear();
        auto nSnap=[&]{return naming->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
        auto nState=nSnap();
        loadCheck(nState["audioReady"],"naming processor prepared");
        const auto namingGeneration=static_cast<std::uint32_t>(static_cast<int>(nState["generation"]));
        auto nSend=[&](const juce::var& value){
            auto request=value;auto* fields=request.getDynamicObject();
            fields->setProperty("generation",static_cast<int>(namingGeneration));
            fields->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return naming->request({request});
        };
        auto waitForPending=[&](const char* why){
            for(unsigned n=0;n<4000&&!AionLoadProcessorTestAccess::pending(*naming);++n){
                audio.clear();naming->processBlock(audio,midi);midi.clear();
                AionLoadProcessorTestAccess::discardViews(*naming);
                AionLoadProcessorTestAccess::serviceLoadResult(*naming);
                if(!AionLoadProcessorTestAccess::pending(*naming))std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(AionLoadProcessorTestAccess::pending(*naming),why);
        };
        auto nReply=nSend(object({{"operation",juce::var("loadLoop")},{"track",juce::var(0)},
            {"path",juce::var(stereoFile.getFullPathName())},{"clearEpoch",juce::var(nState["tracks"][0]["clearEpoch"])}}));
        loadCheck(nReply["ok"]&&nReply["queued"],"deferred-name load admitted");
        waitForPending("accepted receipt retains one pending name");
        loadCheck(AionLoadProcessorTestAccess::name(*naming,0).isEmpty(),"accepted receipt alone does not rename the loop");
        // The matching view applies the filename exactly once.
        audio.clear();naming->processBlock(audio,midi);midi.clear();
        AionLoadProcessorTestAccess::serviceLoadNaming(*naming);
        loadCheck(AionLoadProcessorTestAccess::name(*naming,0)=="stereo","matching telemetry applies the filename label");
        loadCheck(!AionLoadProcessorTestAccess::pending(*naming),"matching label intent is consumed");
        AionLoadProcessorTestAccess::serviceLoadNaming(*naming);
        loadCheck(AionLoadProcessorTestAccess::name(*naming,0)=="stereo","consumed label intent never reapplies");
        nState=nSnap();
        const auto namingEpoch=static_cast<std::uint64_t>(static_cast<double>(nState["tracks"][0]["clearEpoch"]));
        const auto namingWave=static_cast<std::uint64_t>(static_cast<juce::int64>(nState["tracks"][0]["waveformId"]));
        const auto namingLength=static_cast<std::uint32_t>(static_cast<int>(nState["tracks"][0]["length"]));
        const auto namingSerial=AionLoadProcessorTestAccess::nameSerial(*naming,0);
        AionLoadProcessorTestAccess::installPending(*naming,0,namingGeneration,namingEpoch,namingWave+1,namingLength,namingSerial,"Wrong Source");
        AionLoadProcessorTestAccess::serviceLoadNaming(*naming);
        loadCheck(AionLoadProcessorTestAccess::name(*naming,0)=="stereo","different waveform source keeps its label");
        AionLoadProcessorTestAccess::installPending(*naming,0,namingGeneration,namingEpoch-1,namingWave,namingLength,namingSerial,"Wrong Epoch");
        AionLoadProcessorTestAccess::serviceLoadNaming(*naming);
        loadCheck(AionLoadProcessorTestAccess::name(*naming,0)=="stereo","stale clear epoch keeps the current label");
        AionLoadProcessorTestAccess::installPending(*naming,0,namingGeneration,namingEpoch,namingWave,namingLength,namingSerial,"Late Filename");
        AionLoadProcessorTestAccess::rename(*naming,0,"User Take");
        AionLoadProcessorTestAccess::serviceLoadNaming(*naming);
        loadCheck(AionLoadProcessorTestAccess::name(*naming,0)=="User Take","newer user name retires the pending filename");
        // A clear arriving before the matching telemetry must never name the loop.
        nState=nSnap();
        nReply=nSend(object({{"operation",juce::var("loadLoop")},{"track",juce::var(1)},
            {"path",juce::var(monoFile.getFullPathName())},{"clearEpoch",juce::var(nState["tracks"][1]["clearEpoch"])}}));
        loadCheck(nReply["ok"]&&nReply["queued"],"clear-race load admitted");
        waitForPending("clear-race receipt retains one pending name");
        nReply=nSend(object({{"operation",juce::var("loop")},{"action",juce::var("clear")},{"track",juce::var(1)}}));
        loadCheck(nReply["ok"],"clear after accepted receipt accepted");
        audio.clear();naming->processBlock(audio,midi);midi.clear();
        nState=nSnap();
        loadCheck(!AionLoadProcessorTestAccess::pending(*naming),"clear retires the pending name");
        loadCheck(AionLoadProcessorTestAccess::name(*naming,1).isEmpty(),"cleared loop never inherits the loaded label");
        // A reconfigure arriving before the matching telemetry retires it too.
        const auto secondEpoch=static_cast<std::uint64_t>(static_cast<double>(nState["tracks"][2]["clearEpoch"]));
        nReply=nSend(object({{"operation",juce::var("loadLoop")},{"track",juce::var(2)},
            {"path",juce::var(stereoFile.getFullPathName())},{"clearEpoch",juce::var(static_cast<juce::int64>(secondEpoch))}}));
        loadCheck(nReply["ok"]&&nReply["queued"],"reconfigure-race load admitted");
        waitForPending("reconfigure-race receipt retains one pending name");
        naming->prepareToPlay(48000,block);
        audio.clear();naming->processBlock(audio,midi);midi.clear();
        nState=nSnap();
        loadCheck(!AionLoadProcessorTestAccess::pending(*naming),"reconfigure retires the pending name");
        loadCheck(AionLoadProcessorTestAccess::name(*naming,2).isEmpty(),"reconfigured loop never inherits the loaded label");
    }
    // Destruction while preparation is paused must cancel and join promptly,
    // matching editor-close cleanup rather than blocking on the message owner.
    {
        auto closing=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},
            recoveryDirectory.getChildFile("recovery-closing"));
        const auto closingRecovery=juce::File(closing->projectRecoveryPathForTest());
        loadCheck(closingRecovery.isAChildOf(recoveryDirectory.getChildFile("recovery-closing")),
            "closing processor recovery archive is isolated under the fixture root");
        loadCheck(closingRecovery!=juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Aion-Looper").getChildFile("Recovery").getChildFile("recovery.aionp"),
            "closing processor recovery archive is not the owner app-data archive");
        closing->setPlayConfigDetails(2,2,48000,block);
        closing->prepareToPlay(48000,block);juce::AudioBuffer<float> closeAudio(2,block);closing->processBlock(closeAudio,midi);
        auto closeState=closing->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
        closing->pauseLoadPreparationForTest(true);
        auto closeReply=closing->request({object({{"operation",juce::var("loadLoop")},{"track",juce::var(0)},
            {"path",juce::var(stereoFile.getFullPathName())},
            {"clearEpoch",juce::var(closeState["tracks"][0]["clearEpoch"])},
            {"generation",closeState["generation"]},
            {"expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000)}}) });
        loadCheck(closeReply["ok"]&&closeReply["queued"],"closing preparation admitted");
        for(unsigned n=0;n<2000&&!closing->loadPreparationPausedForTest();++n)std::this_thread::sleep_for(std::chrono::milliseconds(1));
        loadCheck(closing->loadPreparationPausedForTest(),"closing preparation paused");
        const auto closeStart=juce::Time::getMillisecondCounterHiRes();
        closing.reset();
        loadCheck(juce::Time::getMillisecondCounterHiRes()-closeStart<2000.0,"destruction cancels and joins preparation");
    }
    temp.deleteRecursively();
    recoveryDirectory.deleteRecursively();
    std::cout<<"PASS load processor "<<block<<": async worker admission, exact PCM16/PCM24/float32 PCM/length/channels, stopped start0, preserved mixer/FX, whole-import nonfinite/out-of-range float rejection without target mutation, held cancel/busy admission/no-join, missing/allocation/over-limit/grown-file terminal statuses with fresh recovery, STOP/MIDI Stop/CC panic/picker cancellation barrier, malformed/rate/nonempty, actual PCM24/float32 CLI and zero callback allocation\n";
    return 0;
}
#ifndef AION_LOAD_PROCESSOR_EMBEDDED
int main(int argc,char** argv){
    juce::ScopedJuceInitialiser_GUI gui;
    const int block=argc==2?juce::String(argv[1]).getIntValue():64;
    return loadProcessorTests(block);
}
#endif
