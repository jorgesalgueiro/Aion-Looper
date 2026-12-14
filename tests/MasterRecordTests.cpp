// SPDX-License-Identifier: AGPL-3.0-only
// Explicit RECORD MASTER through the production processor. The CMake source
// list is owner-protected, so this focused unit is embedded in an existing
// production-processor test target (see DuskProcessorTests.cpp).
#ifndef AION_MASTER_RECORD_TESTS_EMBEDDED
#include "core/Wav.h"
#include "plugin/Processor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <thread>
#include <vector>
#endif
namespace {
void masterCheck(bool ok,const char* why){if(!ok){std::cerr<<"MASTER RECORD FAIL: "<<why<<'\n';std::exit(1);}}
std::vector<std::uint8_t> readMasterFile(const juce::File& file){
    juce::FileInputStream stream(file);
    masterCheck(stream.openedOk(),"master WAV opens");
    const auto size=stream.getTotalLength();
    masterCheck(size>56,"master WAV is nonempty");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    masterCheck(stream.read(bytes.data(),static_cast<int>(bytes.size()))==static_cast<int>(bytes.size()),"master WAV reads fully");
    return bytes;
}
}
int masterRecordProcessorTests(int block){
    using namespace aion;
    masterCheck(block==64||block==128,"master block");
    // R3: the per-take cap is the shorter of 30 minutes and the exact float32
    // WAV frame ceiling. No take-sized allocation is needed to validate it.
    masterCheck(wavFloat32MaxFrames==(std::uint64_t{0xffffffffu}-48u)/8u,"master WAV frame ceiling");
    masterCheck(Engine::masterRecordMaxFramesForRate(44100.0)==79380000ull,"master 44.1k cap");
    masterCheck(Engine::masterRecordMaxFramesForRate(48000.0)==86400000ull,"master 48k cap");
    masterCheck(Engine::masterRecordMaxFramesForRate(96000.0)==172800000ull,"master 96k cap");
    masterCheck(Engine::masterRecordMaxFramesForRate(192000.0)==345600000ull,"master 192k cap");
    masterCheck(Engine::masterRecordMaxFramesForRate(352800.0)==wavFloat32MaxFrames,"master 352.8k WAV cap");
    masterCheck(Engine::masterRecordMaxFramesForRate(384000.0)==wavFloat32MaxFrames,"master 384k WAV cap");
    masterCheck(Engine::masterRecordMaxFramesForRate(384000.0)<static_cast<std::uint64_t>(384000.0*1800.0),
        "master 384k does not inherit the unrepresentable 30-minute frame count");
    masterCheck(Engine::masterRecordMaxFramesForRate(0.0)==0,"master invalid rate cap");
    MasterRecorder bounded;
    bounded.prepare(384000.0,4096,Engine::masterRecordMaxFramesForRate(384000.0));
    masterCheck(bounded.maxFrames()==wavFloat32MaxFrames,"master recorder keeps the rate-aware WAV cap");
    bounded.prepare(48000.0,4096,Engine::masterRecordMaxFramesForRate(48000.0));
    masterCheck(bounded.maxFrames()==86400000ull,"master recorder keeps the 48k time cap");
    const auto rateRoot=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-master-rate-"+juce::Uuid().toString());
    masterCheck(rateRoot.createDirectory().wasOk(),"master rate temp directory");
    const auto rateFile=rateRoot.getChildFile("master-384k-format.wav");
    {
        WavFloat32StreamWriter writer;
        masterCheck(writer.open(rateFile.getFullPathName().toStdString(),384000.0),
            "master WAV writer opens at 384 kHz");
        const float left[2]{0.25f,-0.5f},right[2]{-0.125f,1.5f};
        masterCheck(writer.append(left,right,2),"master WAV writer appends at 384 kHz");
        masterCheck(writer.finalize(),"master WAV writer finalizes at 384 kHz");
    }
    const auto rateBytes=readMasterFile(rateFile);
    WavData rateDecoded;
    masterCheck(decodeWavProjectFloat32(std::span<const std::uint8_t>(rateBytes.data(),rateBytes.size()),
        384000.0,2,rateDecoded)==WavDecodeStatus::ok,"master 384 kHz WAV decodes as float32");
    masterCheck(rateDecoded.left==std::vector<float>({0.25f,-0.5f}),"master 384 kHz exact left bits");
    masterCheck(rateDecoded.right==std::vector<float>({-0.125f,1.5f}),"master 384 kHz exact right bits");
    rateRoot.deleteRecursively();
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-master-record-"+juce::Uuid().toString());
    masterCheck(root.createDirectory().wasOk(),"master temp directory");
    auto cleanup=[&]{root.deleteRecursively();};
    auto p=std::make_unique<AionProcessor>();
    p->setPlayConfigDetails(2,2,48000,block);
    p->prepareToPlay(48000,block);
    juce::AudioBuffer<float> audio(2,block);
    juce::AudioBuffer<float> flush(2,0);
    juce::MidiBuffer midi;
    auto pump=[&]{
        audio.clear();
        p->processBlock(audio,midi);
        midi.clear();
    };
    auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto call=[&](const std::function<void(juce::DynamicObject&)>& build){
        auto* object=new juce::DynamicObject();
        juce::var value(object);
        build(*object);
        return p->request({value});
    };
    auto setParameter=[&](const char* id,double value){
        auto reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","setParameter");
            object.setProperty("id",id);
            object.setProperty("value",value);
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master parameter");
    };
    auto stateOf=[&](const juce::var& value){return value.getProperty("masterRecordState",{}).toString();};
    auto waitState=[&](const char* wanted,const char* why,bool audioFlush=false){
        juce::var observed;
        for(unsigned n=0;n<20000;++n){
            if(audioFlush){p->processBlock(flush,midi);midi.clear();}
            observed=snapshot();
            const auto state=stateOf(observed);
            if(state==wanted)return observed;
            if(state=="failed"&&juce::String(wanted)!="failed")
                masterCheck(false,(juce::String(why)+": ").toRawUTF8());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(false,why);
        return observed;
    };
    setParameter("inputMonitor",1.0);
    setParameter("masterGain",1.0);
    for(int n=0;n<2048;n+=block)pump();
    // Direct path: explicit destination, sample-accurate start/stop and a
    // finalized unmastered float32 file containing the performed input+loop mix.
    const auto first=root.getChildFile("master-first.wav");
    auto reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",first.getFullPathName());
        object.setProperty("generation",static_cast<int>(p->request({juce::JSON::parse(R"({"operation":"snapshot"})")}).getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),reply.getProperty("error",{}).toString().toRawUTF8());
    waitState("recording","master reaches recording",true);
    constexpr int blocks=2;
    for(int n=0;n<blocks*block;n+=block){
        for(int i=0;i<block;++i){
            const auto index=static_cast<float>(n+i);
            audio.setSample(0,i,0.1f+0.001f*index);
            audio.setSample(1,i,-0.2f-0.001f*index);
        }
        p->processBlock(audio,midi);
        midi.clear();
    }
    reply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),reply.getProperty("error",{}).toString().toRawUTF8());
    p->processBlock(flush,midi);midi.clear(); // Apply the queued stop at the next sample boundary.
    auto saved=waitState("saved","master finalizes");
    masterCheck(first.existsAsFile(),"master destination published only after finalize");
    masterCheck(static_cast<juce::int64>(saved.getProperty("masterRecordFrames",0))==blocks*block,"master exact frame count");
    masterCheck(saved.getProperty("masterRecordPath",{}).toString()==first.getFullPathName(),"master path identity");
    const auto bytes=readMasterFile(first);
    WavData decoded;
    const auto decodeStatus=decodeWavProjectFloat32(std::span<const std::uint8_t>(bytes.data(),bytes.size()),
        48000,static_cast<std::uint32_t>(blocks*block),decoded);
    masterCheck(decodeStatus==WavDecodeStatus::ok,"master WAV decodes as float32");
    masterCheck(decoded.channels==2&&decoded.left.size()==static_cast<std::size_t>(blocks*block),"master stereo length");
    for(int i=0;i<blocks*block;++i){
        const auto index=static_cast<float>(i);
        masterCheck(decoded.left[static_cast<std::size_t>(i)]==0.1f+0.001f*index,"master exact left performed mix");
        masterCheck(decoded.right[static_cast<std::size_t>(i)]==-0.2f-0.001f*index,"master exact right performed mix");
    }
    // The same tap captures a playing loop, not just live input. Compare the
    // decoded take with the actual stereo output rendered in the same frames.
    setParameter("autoPlayAfterRecord",1.0);
    setParameter("syncMode",0.0);
    auto loopReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","loop");
        object.setProperty("action","record");
        object.setProperty("track",0);
        object.setProperty("value",0);
        object.setProperty("generation",static_cast<int>(p->request({juce::JSON::parse(R"({"operation":"snapshot"})")}).getProperty("generation",{})));
        object.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
    });
    masterCheck(static_cast<bool>(loopReply.getProperty("ok",{})),loopReply.getProperty("error",{}).toString().toRawUTF8());
    for(int n=0;n<blocks*block;n+=block){
        for(int i=0;i<block;++i){
            const auto phase=static_cast<float>(n+i)*0.05f;
            audio.setSample(0,i,0.1f*std::sin(phase));
            audio.setSample(1,i,0.08f*std::cos(phase));
        }
        p->processBlock(audio,midi);midi.clear();
    }
    loopReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","loop");
        object.setProperty("action","finish");
        object.setProperty("track",0);
        object.setProperty("value",0);
        object.setProperty("generation",static_cast<int>(p->request({juce::JSON::parse(R"({"operation":"snapshot"})")}).getProperty("generation",{})));
        object.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
    });
    masterCheck(static_cast<bool>(loopReply.getProperty("ok",{})),"master loop fixture finishes");
    juce::String fixtureState;
    for(unsigned n=0;n<20000;++n){
        pump();
        auto stateSnapshot=snapshot();
        auto* list=stateSnapshot.getProperty("tracks",{}).getArray();
        fixtureState=list&&list->size()?list->getUnchecked(0).getProperty("state",{}).toString():juce::String{};
        if(fixtureState=="stopped"||fixtureState=="playing")break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    masterCheck(fixtureState=="stopped"||fixtureState=="playing","master loop fixture commits");
    if(fixtureState!="playing"){
        loopReply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","loop");
            object.setProperty("action","play");
            object.setProperty("track",0);
            object.setProperty("value",0);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        });
        masterCheck(static_cast<bool>(loopReply.getProperty("ok",{})),"master loop fixture plays");
        for(unsigned n=0;n<20000;++n){
            pump();
            auto stateSnapshot=snapshot();
            auto* list=stateSnapshot.getProperty("tracks",{}).getArray();
            fixtureState=list&&list->size()?list->getUnchecked(0).getProperty("state",{}).toString():juce::String{};
            if(fixtureState=="playing")break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(fixtureState=="playing","master loop fixture reaches playing");
    }
    const auto loopPath=root.getChildFile("master-loop.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",loopPath.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master loop take admitted");
    waitState("recording","master loop take records",true);
    std::vector<float> renderedLeft(static_cast<std::size_t>(blocks*block)),renderedRight(static_cast<std::size_t>(blocks*block));
    for(int n=0;n<blocks*block;n+=block){
        audio.clear();
        p->processBlock(audio,midi);midi.clear();
        for(int i=0;i<block;++i){
            renderedLeft[static_cast<std::size_t>(n+i)]=audio.getSample(0,i);
            renderedRight[static_cast<std::size_t>(n+i)]=audio.getSample(1,i);
        }
    }
    reply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master loop take stops");
    p->processBlock(flush,midi);midi.clear();
    waitState("saved","master loop take finalizes");
    const auto loopBytes=readMasterFile(loopPath);
    WavData loopDecoded;
    masterCheck(decodeWavProjectFloat32(std::span<const std::uint8_t>(loopBytes.data(),loopBytes.size()),
        48000,static_cast<std::uint32_t>(blocks*block),loopDecoded)==WavDecodeStatus::ok,"master loop WAV decodes");
    for(int i=0;i<blocks*block;++i){
        masterCheck(loopDecoded.left[static_cast<std::size_t>(i)]==renderedLeft[static_cast<std::size_t>(i)],"master includes exact left loop output");
        masterCheck(loopDecoded.right[static_cast<std::size_t>(i)]==renderedRight[static_cast<std::size_t>(i)],"master includes exact right loop output");
    }
    // Disk failure is terminal and never publishes a partial destination.
    const auto failed=root.getChildFile("master-disk-failure.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",failed.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master failure take admitted");
    waitState("recording","master failure take records",true);
    for(int i=0;i<block;++i){audio.setSample(0,i,0.1f);audio.setSample(1,i,0.1f);}
    p->processBlock(audio,midi);midi.clear();
    reply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master failure take stops");
    p->processBlock(flush,midi);midi.clear();
    p->injectMasterRecordFailureForTest(1);
    auto failedState=waitState("failed","master disk failure is reported",true);
    masterCheck(!failed.existsAsFile(),"master disk failure never publishes a partial file");
    masterCheck(failedState.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("could not write"),
        "master disk failure status");
    for(unsigned n=0;n<20;++n){(void)snapshot();}
    masterCheck(stateOf(snapshot())=="failed","master disk failure is not relabelled as cancellation");
    // Explicit cancel discards the temporary take and never publishes it.
    const auto cancelledFile=root.getChildFile("master-cancelled.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",cancelledFile.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master cancel take admitted");
    waitState("recording","master cancel take records",true);
    for(int i=0;i<block;++i){audio.setSample(0,i,0.1f);audio.setSample(1,i,-0.1f);}
    p->processBlock(audio,midi);midi.clear();
    reply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","cancel");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master cancel accepted");
    p->processBlock(flush,midi);midi.clear();
    waitState("cancelled","master cancel is terminal",true);
    masterCheck(!cancelledFile.existsAsFile(),"master cancel never publishes a file");
    // Native chooser path, cancellation and stale completion fencing.
    const auto chosen=root.getChildFile("master-chooser.wav");
    auto chooser=std::make_shared<std::function<void(juce::File)>>();
    p->setMasterRecordDestinationForTest([chooser](const juce::String&,std::function<void(juce::File)> complete){
        *chooser=std::move(complete);
    });
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("choose",true);
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master chooser opens");
    masterCheck(stateOf(snapshot())=="choosing","master chooser reports choosing");
    masterCheck(chooser&&*chooser,"master chooser callback captured");
    auto stale=*chooser;
    p->cancelMasterRecordChooser();
    masterCheck(stateOf(snapshot())=="cancelled","master chooser cancels without a take");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("choose",true);
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master chooser reopens");
    auto fresh=*chooser;
    stale(chosen); // A retired dialog completion must not start a take.
    masterCheck(stateOf(snapshot())=="choosing"&&!chosen.existsAsFile(),"stale master chooser completion is ignored");
    fresh(juce::File{});
    masterCheck(stateOf(snapshot())=="cancelled","master chooser empty selection cancels");
    masterCheck(!chosen.existsAsFile(),"master cancelled chooser writes nothing");
    // R2: device release must retire an open chooser or active take on the
    // message owner, reject late completions and remove the temporary file.
    const auto releaseDir=root.getChildFile("release");
    masterCheck(releaseDir.createDirectory().wasOk(),"master release temp directory");
    auto prepare=[&]{
        p->prepareToPlay(48000,block);
        for(int n=0;n<2048;n+=block)pump();
    };
    const auto releaseChooseFile=releaseDir.getChildFile("chooser.wav");
    auto releaseChoose=std::make_shared<std::function<void(juce::File)>>();
    p->setMasterRecordDestinationForTest([releaseChoose](const juce::String&,std::function<void(juce::File)> complete){
        *releaseChoose=std::move(complete);
    });
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("choose",true);
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"release chooser opens");
    masterCheck(stateOf(snapshot())=="choosing","release chooser reports choosing");
    masterCheck(releaseChoose&&*releaseChoose,"release chooser callback captured");
    auto staleReleaseChoose=*releaseChoose;
    p->releaseResources();
    staleReleaseChoose(releaseChooseFile);
    auto chooserReleased=snapshot();
    masterCheck(stateOf(chooserReleased)=="cancelled","release cancels an open chooser");
    masterCheck(!releaseChooseFile.existsAsFile(),"release chooser never starts a take");
    masterCheck(releaseDir.getNumberOfChildFiles(juce::File::findFiles)==0,
        "release chooser leaves no temporary file");
    prepare();
    const auto startingFile=releaseDir.getChildFile("starting.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",startingFile.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"release starting take admitted");
    masterCheck(stateOf(snapshot())=="starting","release starting take is queued");
    p->releaseResources();
    auto startingReleased=snapshot();
    masterCheck(stateOf(startingReleased)=="cancelled","release cancels a starting take");
    masterCheck(!startingFile.existsAsFile(),"release starting take never publishes");
    masterCheck(releaseDir.getNumberOfChildFiles(juce::File::findFiles)==0,
        "release starting take cleans its temporary file");
    prepare();
    const auto recordingFile=releaseDir.getChildFile("recording.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",recordingFile.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"release recording take admitted");
    waitState("recording","release recording take starts",true);
    for(int i=0;i<block;++i){audio.setSample(0,i,0.3f);audio.setSample(1,i,-0.3f);}
    p->processBlock(audio,midi);midi.clear();
    p->releaseResources();
    auto recordingReleased=snapshot();
    masterCheck(stateOf(recordingReleased)=="cancelled","release cancels an active take");
    masterCheck(!recordingFile.existsAsFile(),"release active take never publishes a partial file");
    masterCheck(releaseDir.getNumberOfChildFiles(juce::File::findFiles)==0,
        "release active take cleans its temporary file");
    masterCheck(!static_cast<bool>(recordingReleased.getProperty("masterRecordBusy",true)),
        "release does not leave the recorder busy");
    prepare();
    const auto stoppingFile=releaseDir.getChildFile("stopping.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",stoppingFile.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"release stopping take admitted");
    waitState("recording","release stopping take starts",true);
    for(int i=0;i<block;++i){audio.setSample(0,i,0.2f);audio.setSample(1,i,0.2f);}
    p->processBlock(audio,midi);midi.clear();
    reply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"release stopping take stops");
    p->releaseResources();
    auto stoppingReleased=snapshot();
    masterCheck(stateOf(stoppingReleased)=="cancelled","release cancels a stopping take");
    masterCheck(!stoppingFile.existsAsFile(),"release stopping take never publishes");
    masterCheck(releaseDir.getNumberOfChildFiles(juce::File::findFiles)==0,
        "release stopping take cleans its temporary file");
    // A subsequent prepare/start/stop cycle must record normally.
    prepare();
    const auto recoveredFile=root.getChildFile("master-recovered.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",recoveredFile.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),reply.getProperty("error",{}).toString().toRawUTF8());
    waitState("recording","release recovery records",true);
    for(int i=0;i<block;++i){audio.setSample(0,i,0.25f);audio.setSample(1,i,-0.25f);}
    p->processBlock(audio,midi);midi.clear();
    reply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"release recovery stops");
    p->processBlock(flush,midi);midi.clear();
    auto recovered=waitState("saved","release recovery finalizes");
    masterCheck(recoveredFile.existsAsFile(),"release recovery publishes its take");
    masterCheck(static_cast<juce::int64>(recovered.getProperty("masterRecordFrames",0))==block,
        "release recovery exact frame count");
    p->setMasterRecordDestinationForTest({});
    cleanup();
    std::cout<<"PASS: RECORD MASTER production processor at "<<block<<" frames: exact start/stop performed input+loop mix,"
        " finalize-only publication, disk failure, explicit cancel, chooser cancel/stale fencing,"
        " device release during chooser/start/record/stop with temporary cleanup and recovery,"
        " and the rate-aware 384 kHz WAV take cap\n";
    return 0;
}
