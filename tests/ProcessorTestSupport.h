// SPDX-License-Identifier: AGPL-3.0-only
// Shared declarations and deterministic fixtures for the production processor
// test suites. The normal build embeds these suites in one translation unit for
// CMake compatibility; the opt-in development overlay compiles them separately
// against these shared declarations and fixtures.
#pragma once
#include "core/ReaperProject.h"
#include "core/Wav.h"
#include "plugin/LocalCommandServer.h"
#include "plugin/Processor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
inline thread_local bool watching=false;
// Deterministic post-commit gate: the caller arms this to prove a path performs
// no heap allocation. Any accidental new throws and fails the gate.
inline thread_local bool failAllocations=false;
inline unsigned operations=0;

inline void loadCheck(bool ok,const char* why){if(!ok){std::cerr<<"FAIL: "<<why<<'\n';std::exit(1);}}
inline void put16(std::vector<std::uint8_t>& bytes,std::uint16_t value){bytes.push_back(static_cast<std::uint8_t>(value));bytes.push_back(static_cast<std::uint8_t>(value>>8));}
inline void put24(std::vector<std::uint8_t>& bytes,std::int32_t value){
    const auto raw=static_cast<std::uint32_t>(value)&0xFFFFFFu;
    bytes.push_back(static_cast<std::uint8_t>(raw));bytes.push_back(static_cast<std::uint8_t>(raw>>8));bytes.push_back(static_cast<std::uint8_t>(raw>>16));
}
inline void put32(std::vector<std::uint8_t>& bytes,std::uint32_t value){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(value>>(i*8)));}
inline void tag(std::vector<std::uint8_t>& bytes,const char* text){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(text[i]));}
inline std::vector<std::uint8_t> wav(unsigned channels,std::uint32_t rate,const std::vector<std::int16_t>& samples){
    std::vector<std::uint8_t> body;tag(body,"fmt ");put32(body,16);put16(body,1);put16(body,static_cast<std::uint16_t>(channels));
    put32(body,rate);put32(body,rate*channels*2);put16(body,static_cast<std::uint16_t>(channels*2));put16(body,16);
    tag(body,"data");put32(body,static_cast<std::uint32_t>(samples.size()*2));
    for(const auto value:samples)put16(body,static_cast<std::uint16_t>(value));
    std::vector<std::uint8_t> bytes;tag(bytes,"RIFF");put32(bytes,static_cast<std::uint32_t>(4+body.size()));tag(bytes,"WAVE");
    bytes.insert(bytes.end(),body.begin(),body.end());return bytes;
}
inline std::vector<std::uint8_t> wav24(unsigned channels,std::uint32_t rate,const std::vector<std::int32_t>& samples){
    std::vector<std::uint8_t> body;tag(body,"fmt ");put32(body,16);put16(body,1);put16(body,static_cast<std::uint16_t>(channels));
    put32(body,rate);put32(body,rate*channels*3);put16(body,static_cast<std::uint16_t>(channels*3));put16(body,24);
    tag(body,"data");put32(body,static_cast<std::uint32_t>(samples.size()*3));
    for(const auto value:samples)put24(body,value);
    if((samples.size()*3u)&1u)body.push_back(0);
    std::vector<std::uint8_t> bytes;tag(bytes,"RIFF");put32(bytes,static_cast<std::uint32_t>(4+body.size()));tag(bytes,"WAVE");
    bytes.insert(bytes.end(),body.begin(),body.end());return bytes;
}
inline std::vector<std::uint8_t> wavFloat(unsigned channels,std::uint32_t rate,const std::vector<std::uint32_t>& bits){
    std::vector<std::uint8_t> body;tag(body,"fmt ");put32(body,16);put16(body,3);put16(body,static_cast<std::uint16_t>(channels));
    put32(body,rate);put32(body,rate*channels*4);put16(body,static_cast<std::uint16_t>(channels*4));put16(body,32);
    tag(body,"data");put32(body,static_cast<std::uint32_t>(bits.size()*4));
    for(const auto value:bits)put32(body,value);
    std::vector<std::uint8_t> bytes;tag(bytes,"RIFF");put32(bytes,static_cast<std::uint32_t>(4+body.size()));tag(bytes,"WAVE");
    bytes.insert(bytes.end(),body.begin(),body.end());return bytes;
}
inline void writeFile(const juce::File& file,const std::vector<std::uint8_t>& bytes){
    file.deleteFile();
    juce::FileOutputStream output(file);
    loadCheck(output.openedOk(),"fixture write");
    loadCheck(output.write(bytes.data(),bytes.size()),"fixture write");
    output.flush();
    loadCheck(!output.getStatus().failed(),"fixture write");
}
inline juce::var object(std::initializer_list<std::pair<const char*,juce::var>> fields){
    auto* value=new juce::DynamicObject();
    for(const auto& field:fields)value->setProperty(field.first,field.second);
    return juce::var(value);
}
inline void masterCheck(bool ok,const char* why){if(!ok){std::cerr<<"MASTER RECORD FAIL: "<<why<<'\n';std::exit(1);}}
inline std::vector<std::uint8_t> readMasterFile(const juce::File& file){
    juce::FileInputStream stream(file);
    masterCheck(stream.openedOk(),"master WAV opens");
    const auto size=stream.getTotalLength();
    masterCheck(size>56,"master WAV is nonempty");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    masterCheck(stream.read(bytes.data(),static_cast<int>(bytes.size()))==static_cast<int>(bytes.size()),"master WAV reads fully");
    return bytes;
}
struct MixerEngineRun {
    std::vector<float> monitorLeft,monitorRight,masterLeft,masterRight;
};
inline void feedEngineBlock(aion::Engine& engine,int block,float left,float right){
    std::vector<float> l(static_cast<std::size_t>(block),left),r(static_cast<std::size_t>(block),right);
    float* channels[2]{l.data(),r.data()};
    engine.process(channels,2,block);
}
inline void feedEngineConstant(aion::Engine& engine,int block,int frames,float left,float right){
    for(int n=0;n<frames;){
        const int count=std::min(block,frames-n);
        std::vector<float> l(static_cast<std::size_t>(count),left),r(static_cast<std::size_t>(count),right);
        float* channels[2]{l.data(),r.data()};
        engine.process(channels,2,count);
        n+=count;
    }
}
inline MixerEngineRun runEngine(aion::Engine& engine,int block,int frames,float left,float right,bool captureMaster){
    MixerEngineRun out;
    if(captureMaster)masterCheck(engine.startMasterRecord(1),"mixer engine master start");
    std::vector<float> l(static_cast<std::size_t>(block)),r(static_cast<std::size_t>(block));
    float* channels[2]{l.data(),r.data()};
    out.monitorLeft.reserve(static_cast<std::size_t>(frames));
    out.monitorRight.reserve(static_cast<std::size_t>(frames));
    for(int n=0;n<frames;n+=block){
        std::fill(l.begin(),l.end(),left);std::fill(r.begin(),r.end(),right);
        engine.process(channels,2,block);
        out.monitorLeft.insert(out.monitorLeft.end(),l.begin(),l.end());
        out.monitorRight.insert(out.monitorRight.end(),r.begin(),r.end());
    }
    if(captureMaster){
        masterCheck(engine.stopMasterRecord(1),"mixer engine master stop");
        engine.process(nullptr,0,0);
        std::vector<float> drainLeft(4096),drainRight(4096);
        while(engine.availableMasterRecord()!=0){
            unsigned got=0;
            masterCheck(engine.drainMasterRecord(drainLeft.data(),drainRight.data(),4096,got),
                "mixer engine master drain");
            if(!got)break;
            out.masterLeft.insert(out.masterLeft.end(),drainLeft.begin(),drainLeft.begin()+got);
            out.masterRight.insert(out.masterRight.end(),drainRight.begin(),drainRight.begin()+got);
        }
        masterCheck(out.masterLeft.size()==static_cast<std::size_t>(frames)
            &&out.masterRight.size()==static_cast<std::size_t>(frames),"mixer engine master exact frames");
    }
    return out;
}
inline void waitEngineLoopReady(aion::Engine& engine){
    aion::EngineView view{};
    for(unsigned n=0;n<20000;++n){
        while(engine.popView(view)){}
        const auto track=engine.inspectAudioThread(0).track;
        if(track.waveformId&&track.state!=aion::LoopState::finalizing&&track.state!=aion::LoopState::recording)
            return;
        engine.process(nullptr,0,0);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    masterCheck(false,"mixer engine loop finalization timeout");
}
inline std::pair<std::vector<float>,std::vector<float>> recordAndExportEngineLoop(aion::Engine& engine,int block,
        int frames,float left,float right,std::uint32_t baseRequest,
        const std::vector<float>* pcmLeft=nullptr,const std::vector<float>* pcmRight=nullptr){
    engine.enqueueLoop({aion::LoopAction::record,0,baseRequest,engine.generation(),0,0});
    if(pcmLeft&&pcmRight){
        masterCheck(pcmLeft->size()==static_cast<std::size_t>(frames)&&pcmRight->size()==pcmLeft->size(),"reference input PCM length");
        for(int offset=0;offset<frames;offset+=block){
            const auto count=std::min(block,frames-offset);
            std::vector<float> l(pcmLeft->begin()+offset,pcmLeft->begin()+offset+count);
            std::vector<float> r(pcmRight->begin()+offset,pcmRight->begin()+offset+count);
            float* channels[2]{l.data(),r.data()};engine.process(channels,2,count);
        }
    }else feedEngineConstant(engine,block,frames,left,right);
    engine.enqueueLoop({aion::LoopAction::finish,0,baseRequest+1,engine.generation(),0,0});
    feedEngineConstant(engine,block,1,0,0);
    waitEngineLoopReady(engine);
    const auto track=engine.inspectAudioThread(0).track;
    masterCheck(track.waveformId!=0,"mixer engine loop has waveform");
    masterCheck(engine.enqueueExport({0,engine.generation(),track.waveformId,true}),
        "mixer engine float export admitted");
    engine.process(nullptr,0,0);
    aion::WavExport exported;
    for(unsigned n=0;n<20000;++n){
        if(engine.popExport(exported))break;
        engine.process(nullptr,0,0);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    masterCheck(exported.floatLeft.size()==static_cast<std::size_t>(frames)
        &&exported.floatRight.size()==static_cast<std::size_t>(frames),"mixer engine raw captured length");
    return {exported.floatLeft,exported.floatRight};
}
struct MixerFixture {
    int block;
    juce::File historyRoot;
    std::unique_ptr<AionProcessor> p;
    juce::AudioBuffer<float> audio,flush;
    juce::MidiBuffer midi;
    explicit MixerFixture(int b):block(b),audio(2,b),flush(2,0){
        historyRoot=juce::File::getSpecialLocation(juce::File::tempDirectory)
            .getChildFile("aion-input-fx-test-"+juce::Uuid().toString());
        masterCheck(historyRoot.createDirectory().wasOk(),"isolated mixer history directory");
        p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,
            historyRoot.getChildFile("recent.json"),historyRoot);
        masterCheck(p->projectRecentPathForTest().isEmpty()
            &&juce::File(p->projectRecoveryPathForTest()).isAChildOf(historyRoot),"mixer history injection stays isolated");
        p->setPlayConfigDetails(2,2,48000,b);
        p->prepareToPlay(48000,b);
        pump(block,0,0);
        // Existing mixer fixtures model an explicit empty chain. The fresh
        // production default is separately exercised against a raw processor.
        auto* clear=new juce::DynamicObject();
        clear->setProperty("operation","mixer");clear->setProperty("action","chain");
        clear->setProperty("inputId",0);clear->setProperty("order","");
        clear->setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
        const auto cleared=p->request({juce::var(clear)});
        masterCheck(static_cast<bool>(cleared.getProperty("ok",{})),"fixture clear input FX chain");
        pump(block,0,0);
    }
    ~MixerFixture(){
        p.reset();
        if(historyRoot.getParentDirectory()==juce::File::getSpecialLocation(juce::File::tempDirectory)
            &&historyRoot.getFileName().startsWith("aion-input-fx-test-"))historyRoot.deleteRecursively();
    }
    juce::var mixerFx(const std::function<void(juce::DynamicObject&)>& build){
        return call([&](juce::DynamicObject& object){
            object.setProperty("operation","mixer");object.setProperty("action","fx");
            object.setProperty("inputId",0);object.setProperty("slot",0);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            build(object);
        });
    }
    void process(float left,float right){
        for(int i=0;i<block;++i){audio.setSample(0,i,left);audio.setSample(1,i,right);}
        p->processBlock(audio,midi);midi.clear();
    }
    void pump(int frames=2048,float left=0,float right=0){
        for(int n=0;n<frames;n+=block)process(left,right);
    }
    juce::var snapshot(){return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});}
    juce::var call(const std::function<void(juce::DynamicObject&)>& build){
        auto* object=new juce::DynamicObject();
        juce::var value(object);
        build(*object);
        return p->request({value});
    }
    void setParameter(const char* id,double value){
        const auto reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","setParameter");
            object.setProperty("id",id);
            object.setProperty("value",value);
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"mixer fixture parameter");
    }
    juce::var mixerSet(const std::function<void(juce::DynamicObject&)>& build){
        return call([&](juce::DynamicObject& object){
            object.setProperty("operation","mixer");
            object.setProperty("action","set");
            object.setProperty("inputId",0);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            build(object);
        });
    }
    juce::var mixerMonitor(double level){
        return call([&](juce::DynamicObject& object){
            object.setProperty("operation","mixer");
            object.setProperty("action","monitor");
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("monitorLevel",level);
        });
    }
};
struct ProcessorMasterRun {
    std::vector<float> monitorLeft,monitorRight,takeLeft,takeRight;
};
inline ProcessorMasterRun runProcessorMaster(MixerFixture& f,int frames,float left,float right,const juce::File& path,double sampleRate=48000.0){
    auto stateOf=[&](const juce::var& value){return value.getProperty("masterRecordState",{}).toString();};
    auto waitState=[&](const char* wanted,const char* why){
        juce::var observed;
        for(unsigned n=0;n<20000;++n){
            f.p->processBlock(f.flush,f.midi);f.midi.clear();
            observed=f.snapshot();
            if(stateOf(observed)==wanted)return observed;
            if(stateOf(observed)=="failed"&&juce::String(wanted)!="failed")masterCheck(false,(juce::String(why)+": ").toRawUTF8());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(false,why);
        return observed;
    };
    auto reply=f.call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",path.getFullPathName());
        object.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),reply.getProperty("error",{}).toString().toRawUTF8());
    waitState("recording","mixer take recording");
    ProcessorMasterRun out;
    out.monitorLeft.reserve(static_cast<std::size_t>(frames));
    out.monitorRight.reserve(static_cast<std::size_t>(frames));
    for(int n=0;n<frames;n+=f.block){
        f.process(left,right);
        for(int i=0;i<f.block;++i){
            out.monitorLeft.push_back(f.audio.getSample(0,i));
            out.monitorRight.push_back(f.audio.getSample(1,i));
        }
    }
    reply=f.call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"mixer take stop");
    f.p->processBlock(f.flush,f.midi);f.midi.clear();
    waitState("saved","mixer take saved");
    const auto bytes=readMasterFile(path);
    aion::WavData decoded;
    masterCheck(aion::decodeWavProjectFloat32(std::span<const std::uint8_t>(bytes.data(),bytes.size()),
        sampleRate,static_cast<std::uint32_t>(frames),decoded)==aion::WavDecodeStatus::ok,"mixer take WAV decode");
    out.takeLeft=decoded.left;out.takeRight=decoded.right;
    return out;
}
inline double mixerSnapshotNumber(const juce::var& value,const juce::String& name){
    return static_cast<double>(value.getProperty(name,{}));
}
inline void check(bool b, const char *why) {
    if (!b) {
        std::cerr << why << '\n';
        std::exit(1);
    }
}

// Public entry points of the separately compilable processor test suites.
int loadProcessorTests(int block);
int projectSaveProcessorTests(int block);
int masterRecordProcessorTests(int block);
int hostedInstrumentCoreTests(int block);
int hostedInstrumentProcessorTests(int block);
int hostedEffectProcessorTests(int block);
int hostedEffectChainProcessorTests(int block);
int samplerProcessorTests(int block);
int reaperExportProcessorTests(int block);
