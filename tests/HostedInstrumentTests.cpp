// SPDX-License-Identifier: AGPL-3.0-only
// InputId 0 native VST3/LV2 hosted-instrument foundation. Embedded in the
// existing production processor test target because the CMake source list is
// owner-protected. Deterministic tests inject a JUCE AudioPluginInstance through
// the same host/state/audio owner path; external plugin binaries, audio devices
// and listening remain honest separate validation.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include "ProcessorTestSupport.h"
#include "core/PluginLibrary.h"
#include "plugin/HostedInstrumentHost.h"
// Private native test access declared by AionProcessor for hosted-instrument
// ownership checks; never exposed through IPC or saved state.
struct AionHostedInstrumentTestAccess {
    static bool publishPendingRuntime(AionProcessor& processor,
            const aion::HostedPluginIdentity& identity,std::uint64_t epoch){
        if(!processor.hostedEffect)return false;
        juce::String error;
        auto runtime=processor.hostedEffect->createRuntime(identity,{},false,48000.0,nullptr,error);
        if(!runtime)return false;
        processor.hostedEffect->publishSlotRuntime(0,std::move(runtime),false,epoch);
        processor.hostedEffect->commitSlotStaged(0,epoch);
        return processor.hostedEffect->slotHasPendingEpoch(0,epoch);
    }
    static void setHostedChainEpochCounter(AionProcessor& processor,std::uint64_t value){
        processor.hostedChainEpochCounter=value;
    }
    static bool slotHasPendingEpoch(const AionProcessor& processor,std::size_t slot,std::uint64_t epoch){
        return processor.hostedEffect&&processor.hostedEffect->slotHasPendingEpoch(slot,epoch);
    }
};
namespace hosted_fixture {
struct ToneState { float left=0.25f,right=-0.125f; };
std::atomic<int> toneCreated{0},toneDestroyed{0},toneLive{0},toneMaxLive{0};
std::atomic<bool> toneFailProcess{false};
std::atomic<int> toneNoteOns{0},toneResets{0},toneLatency{0};
std::atomic<int> toneCaptureMode{0}; // 0 normal, 1 throw, 2 empty, 3 oversized
std::atomic<bool> toneCaptureBlock{false};
std::atomic<const void*> toneCaptureBlockInstance{nullptr};
std::atomic<bool> toneCaptureActive{false};
std::atomic<bool> toneCaptureEntered{false};
std::atomic<bool> toneProcessActive{false};
std::atomic<int> toneCaptureCalls{0};
std::atomic<int> toneCaptureOverlap{0};
void resetToneCounters(){
    toneCreated=0;toneDestroyed=0;toneLive=0;toneMaxLive=0;
    toneFailProcess=false;toneNoteOns=0;toneResets=0;toneLatency=0;
    toneCaptureMode=0;toneCaptureBlock=false;toneCaptureBlockInstance=nullptr;
    toneCaptureActive=false;toneCaptureEntered=false;toneProcessActive=false;
    toneCaptureCalls=0;toneCaptureOverlap=0;
}
class HostedTonePlugin final : public juce::AudioPluginInstance {
public:
    HostedTonePlugin()
        : juce::AudioPluginInstance(juce::AudioProcessor::BusesProperties()
              .withOutput("Output",juce::AudioChannelSet::stereo(),true)){
        ++toneCreated;
        const int live=++toneLive;
        int previous=toneMaxLive.load();
        while(live>previous&&!toneMaxLive.compare_exchange_weak(previous,live)){}
    }
    ~HostedTonePlugin() override {++toneDestroyed;--toneLive;}
    const juce::String getName() const override {return "Aion Test Tone";}
    void prepareToPlay(double,int) override {
        pluginLatency=std::clamp(toneLatency.load(std::memory_order_relaxed),0,
            aion::hostedInputMaxLatencySamples);
        setLatencySamples(pluginLatency);
        delayLeft.assign(static_cast<std::size_t>(pluginLatency),0.0f);
        delayRight.assign(static_cast<std::size_t>(pluginLatency),0.0f);
        delayPosition=0;
    }
    void releaseResources() override {}
    void reset() override {
        ++toneResets;
        std::fill(delayLeft.begin(),delayLeft.end(),0.0f);
        std::fill(delayRight.begin(),delayRight.end(),0.0f);
        delayPosition=0;
    }
    void processBlock(juce::AudioBuffer<float>& buffer,juce::MidiBuffer& midi) override {
        toneProcessActive.store(true,std::memory_order_release);
        struct ActiveGuard {
            ~ActiveGuard(){toneProcessActive.store(false,std::memory_order_release);}
        } activeGuard;
        if(toneFailProcess.load(std::memory_order_relaxed))
            throw std::runtime_error("simulated hosted plugin failure");
        for(const auto metadata:midi)
            if(metadata.numBytes>=1&&metadata.data[0]==0x90&&metadata.numBytes>=3&&metadata.data[2]>0)
                ++toneNoteOns;
        const int channels=buffer.getNumChannels(),frames=buffer.getNumSamples();
        if(pluginLatency<=0){
            for(int c=0;c<channels;++c){
                auto* data=buffer.getWritePointer(c);
                const float value=c==0?state.left:(c==1?state.right:0.0f);
                for(int i=0;i<frames;++i)data[i]=value;
            }
            return;
        }
        for(int i=0;i<frames;++i){
            const auto position=static_cast<std::size_t>(delayPosition);
            for(int c=0;c<channels;++c){
                auto* data=buffer.getWritePointer(c);
                const float value=c==0?state.left:(c==1?state.right:0.0f);
                float& slot=(c==0?delayLeft:delayRight)[position];
                data[i]=slot;slot=value;
            }
            if(++delayPosition>=pluginLatency)delayPosition=0;
        }
    }
    bool acceptsMidi() const override {return true;}
    bool producesMidi() const override {return false;}
    double getTailLengthSeconds() const override {return 0.0;}
    int getNumPrograms() override {return 1;}
    int getCurrentProgram() override {return 0;}
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override {return {};}
    void changeProgramName(int,const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& dest) override {
        ++toneCaptureCalls;
        if(toneProcessActive.load(std::memory_order_acquire))
            ++toneCaptureOverlap;
        toneCaptureActive.store(true,std::memory_order_release);
        struct CaptureGuard {
            ~CaptureGuard(){toneCaptureActive.store(false,std::memory_order_release);}
        } captureGuard;
        if(toneCaptureBlock.load(std::memory_order_acquire)
            &&toneCaptureBlockInstance.load(std::memory_order_acquire)==this){
            toneCaptureEntered.store(true,std::memory_order_release);
            while(toneCaptureBlock.load(std::memory_order_acquire))
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const int mode=toneCaptureMode.load(std::memory_order_acquire);
        if(mode==1)throw std::runtime_error("simulated hosted state capture failure");
        if(mode==2){dest.setSize(0);return;}
        if(mode==3){
            std::vector<std::uint8_t> oversized(aion::hostedInstrumentStateMaxBytes+1,0);
            dest.replaceAll(oversized.data(),oversized.size());
            return;
        }
        dest.replaceAll(&state,sizeof(state));
    }
    void setStateInformation(const void* data,int size) override {
        if(size==0){state=ToneState{};return;}
        if(size!=static_cast<int>(sizeof(ToneState)))
            throw std::runtime_error("invalid hosted tone state size");
        ToneState next{};
        std::memcpy(&next,data,sizeof(next));
        if(!std::isfinite(next.left)||!std::isfinite(next.right)
            ||std::abs(next.left)>4.0f||std::abs(next.right)>4.0f)
            throw std::runtime_error("invalid hosted tone state value");
        state=next;
    }
    void fillInPluginDescription(juce::PluginDescription& description) const override {
        description.name="Aion Test Tone";
        description.pluginFormatName="VST3";
        description.fileOrIdentifier=identity.identifier.c_str();
        description.manufacturerName="Aion Test";
        description.version="1.0";
        description.uniqueId=identity.uniqueId;
        description.isInstrument=true;
    }
    juce::AudioProcessorEditor* createEditor() override {return nullptr;}
    bool hasEditor() const override {return false;}
    static const aion::HostedPluginIdentity identity;
    ToneState state{};
    int pluginLatency=0,delayPosition=0;
    std::vector<float> delayLeft,delayRight;
};
const aion::HostedPluginIdentity HostedTonePlugin::identity{
    "VST3","synthetic:aion-tone.vst3","Aion Test Tone","Aion Test","1.0",0x41494f4e};
std::string toneBytes(float left,float right){
    ToneState state{left,right};
    std::vector<std::uint8_t> bytes(sizeof(state));
    std::memcpy(bytes.data(),&state,bytes.size());
    return aion::encodeHostedStateBase64(bytes);
}
struct GainState { float left=0.5f,right=0.5f; };
std::atomic<int> gainCreated{0},gainDestroyed{0},gainLive{0},gainMaxLive{0};
std::atomic<bool> gainFailProcess{false};
std::atomic<int> gainLatency{32},gainResets{0};
std::atomic<int> delayEffectLatency{17};
std::atomic<int> delayEffectCreated{0},delayEffectDestroyed{0},delayEffectLive{0};
void resetGainCounters(){
    gainCreated=0;gainDestroyed=0;gainLive=0;gainMaxLive=0;
    gainFailProcess=false;gainLatency=32;gainResets=0;
    delayEffectLatency=17;delayEffectCreated=0;delayEffectDestroyed=0;delayEffectLive=0;
}
class HostedGainEffectPlugin final : public juce::AudioPluginInstance {
public:
    HostedGainEffectPlugin()
        : juce::AudioPluginInstance(juce::AudioProcessor::BusesProperties()
              .withInput("Input",juce::AudioChannelSet::stereo(),true)
              .withOutput("Output",juce::AudioChannelSet::stereo(),true)){
        ++gainCreated;
        const int live=++gainLive;
        int previous=gainMaxLive.load();
        while(live>previous&&!gainMaxLive.compare_exchange_weak(previous,live)){}
    }
    ~HostedGainEffectPlugin() override {++gainDestroyed;--gainLive;}
    const juce::String getName() const override {return "Aion Test Gain Effect";}
    void prepareToPlay(double,int) override {setLatencySamples(gainLatency.load());}
    void releaseResources() override {}
    void reset() override {++gainResets;}
    void processBlock(juce::AudioBuffer<float>& buffer,juce::MidiBuffer&) override {
        if(gainFailProcess.load(std::memory_order_relaxed))
            throw std::runtime_error("simulated hosted effect failure");
        const int channels=buffer.getNumChannels(),frames=buffer.getNumSamples();
        for(int c=0;c<channels;++c){
            auto* data=buffer.getWritePointer(c);
            const float gain=c==0?state.left:(c==1?state.right:0.0f);
            for(int i=0;i<frames;++i)data[i]*=gain;
        }
    }
    bool acceptsMidi() const override {return false;}
    bool producesMidi() const override {return false;}
    double getTailLengthSeconds() const override {return 0.0;}
    int getNumPrograms() override {return 1;}
    int getCurrentProgram() override {return 0;}
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override {return {};}
    void changeProgramName(int,const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& dest) override {
        dest.replaceAll(&state,sizeof(state));
    }
    void setStateInformation(const void* data,int size) override {
        if(size==0){state=GainState{};return;}
        if(size!=static_cast<int>(sizeof(GainState)))
            throw std::runtime_error("invalid hosted gain state size");
        GainState next{};
        std::memcpy(&next,data,sizeof(next));
        if(!std::isfinite(next.left)||!std::isfinite(next.right)
            ||std::abs(next.left)>4.0f||std::abs(next.right)>4.0f)
            throw std::runtime_error("invalid hosted gain state value");
        state=next;
    }
    void fillInPluginDescription(juce::PluginDescription& description) const override {
        description.name="Aion Test Gain Effect";
        description.pluginFormatName="VST3";
        description.fileOrIdentifier=identity.identifier.c_str();
        description.manufacturerName="Aion Test";
        description.version="1.0";
        description.uniqueId=identity.uniqueId;
        description.isInstrument=false;
    }
    juce::AudioProcessorEditor* createEditor() override {return nullptr;}
    bool hasEditor() const override {return false;}
    static const aion::HostedPluginIdentity identity;
    GainState state{};
};
const aion::HostedPluginIdentity HostedGainEffectPlugin::identity{
    "VST3","synthetic:aion-gain-effect.vst3","Aion Test Gain Effect","Aion Test","1.0",0x41494f47};
// Latency-reporting effect that actually delays its stereo output by the
// prepared reported latency and applies opaque stereo gain state.
class HostedDelayEffectPlugin final : public juce::AudioPluginInstance {
public:
    HostedDelayEffectPlugin()
        : juce::AudioPluginInstance(juce::AudioProcessor::BusesProperties()
              .withInput("Input",juce::AudioChannelSet::stereo(),true)
              .withOutput("Output",juce::AudioChannelSet::stereo(),true)){
        ++delayEffectCreated;++delayEffectLive;
    }
    ~HostedDelayEffectPlugin() override {++delayEffectDestroyed;--delayEffectLive;}
    const juce::String getName() const override {return "Aion Test Delay Effect";}
    void prepareToPlay(double,int) override {
        pluginLatency=std::max(0,delayEffectLatency.load(std::memory_order_relaxed));
        setLatencySamples(pluginLatency);
        ringLeft.assign(static_cast<std::size_t>(pluginLatency),0.0f);
        ringRight.assign(static_cast<std::size_t>(pluginLatency),0.0f);
        ringPosition=0;
    }
    void releaseResources() override {}
    void reset() override {
        std::fill(ringLeft.begin(),ringLeft.end(),0.0f);
        std::fill(ringRight.begin(),ringRight.end(),0.0f);
        ringPosition=0;
    }
    void processBlock(juce::AudioBuffer<float>& buffer,juce::MidiBuffer&) override {
        const int channels=buffer.getNumChannels(),frames=buffer.getNumSamples();
        for(int i=0;i<frames;++i){
            if(pluginLatency<=0){
                for(int c=0;c<channels;++c){
                    const float gain=c==0?state.left:state.right;
                    buffer.getWritePointer(c)[i]*=gain;
                }
                continue;
            }
            const auto position=static_cast<std::size_t>(ringPosition);
            for(int c=0;c<channels;++c){
                auto* data=buffer.getWritePointer(c);
                const float gain=c==0?state.left:state.right;
                const float input=data[i]*gain;
                float& slot=(c==0?ringLeft:ringRight)[position];
                const float output=slot;
                slot=input;
                data[i]=output;
            }
            if(++ringPosition>=pluginLatency)ringPosition=0;
        }
    }
    bool acceptsMidi() const override {return false;}
    bool producesMidi() const override {return false;}
    double getTailLengthSeconds() const override {return 0.0;}
    int getNumPrograms() override {return 1;}
    int getCurrentProgram() override {return 0;}
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override {return {};}
    void changeProgramName(int,const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& dest) override {
        dest.replaceAll(&state,sizeof(state));
    }
    void setStateInformation(const void* data,int size) override {
        if(size==0){state=GainState{1.0f,1.0f};return;}
        if(size!=static_cast<int>(sizeof(GainState)))
            throw std::runtime_error("invalid hosted delay gain state size");
        GainState next{};
        std::memcpy(&next,data,sizeof(next));
        if(!std::isfinite(next.left)||!std::isfinite(next.right)
            ||std::abs(next.left)>4.0f||std::abs(next.right)>4.0f)
            throw std::runtime_error("invalid hosted delay gain state value");
        state=next;
    }
    void fillInPluginDescription(juce::PluginDescription& description) const override {
        description.name="Aion Test Delay Effect";
        description.pluginFormatName="VST3";
        description.fileOrIdentifier=identity.identifier.c_str();
        description.manufacturerName="Aion Test";
        description.version="1.0";
        description.uniqueId=identity.uniqueId;
        description.isInstrument=false;
    }
    juce::AudioProcessorEditor* createEditor() override {return nullptr;}
    bool hasEditor() const override {return false;}
    static const aion::HostedPluginIdentity identity;
    GainState state{1.0f,1.0f};
    int pluginLatency=0,ringPosition=0;
    std::vector<float> ringLeft,ringRight;
};
const aion::HostedPluginIdentity HostedDelayEffectPlugin::identity{
    "VST3","synthetic:aion-delay-effect.vst3","Aion Test Delay Effect","Aion Test","1.0",0x41494c44};
const aion::HostedPluginIdentity HostedBadEffectIdentity{
    "VST3","synthetic:aion-bad-effect.vst3","Aion Test Bad Effect","Aion Test","1.0",0x42414446};
std::string gainBytes(float left,float right){
    GainState state{left,right};
    std::vector<std::uint8_t> bytes(sizeof(state));
    std::memcpy(bytes.data(),&state,bytes.size());
    return aion::encodeHostedStateBase64(bytes);
}
juce::String gainBase64(float left,float right){
    const auto text=gainBytes(left,right);
    return juce::String::fromUTF8(text.data(),static_cast<int>(text.size()));
}
void installGainFactory(AionProcessor& processor){
    processor.setHostedEffectTestFactoryForTest(
        [](const aion::HostedPluginIdentity& identity,juce::String& error)
            ->std::unique_ptr<juce::AudioPluginInstance>{
            if(aion::sameHostedPluginIdentity(identity,HostedGainEffectPlugin::identity))
                return std::make_unique<HostedGainEffectPlugin>();
            if(aion::sameHostedPluginIdentity(identity,HostedDelayEffectPlugin::identity))
                return std::make_unique<HostedDelayEffectPlugin>();
            if(aion::sameHostedPluginIdentity(identity,HostedBadEffectIdentity)){
                error="simulated hosted effect load failure";return {};
            }
            error="Hosted effect unavailable";return {};
        },{HostedGainEffectPlugin::identity,HostedDelayEffectPlugin::identity,HostedBadEffectIdentity});
}
juce::String toneBase64(float left,float right){
    const auto text=toneBytes(left,right);
    return juce::String::fromUTF8(text.data(),static_cast<int>(text.size()));
}
void installFactory(AionProcessor& processor,std::atomic<HostedTonePlugin*>* created=nullptr){
    processor.setHostedInstrumentTestFactoryForTest(
        [created](const aion::HostedPluginIdentity& identity,juce::String& error)
            ->std::unique_ptr<juce::AudioPluginInstance>{
            if(!aion::sameHostedPluginIdentity(identity,HostedTonePlugin::identity)){
                error="Hosted instrument unavailable";return {};
            }
            auto instance=std::make_unique<HostedTonePlugin>();
            if(created)created->store(instance.get(),std::memory_order_release);
            return instance;
        },{HostedTonePlugin::identity});
}
void hostedCheck(bool ok,const char* why){if(!ok){std::cerr<<"HOSTED FAIL: "<<why<<'\n';std::exit(1);}}
constexpr float rawLeft=0.25f,rawRight=-0.125f;
struct ConstantHostedSource final : aion::HostedInstrumentSource {
    float left=rawLeft,right=rawRight;
    bool available=true;
    int begins=0,renders=0,ends=0;
    void beginBlock() noexcept override {++begins;}
    bool render(float* outLeft,float* outRight,int frames,const aion::MidiEvent*,
                std::size_t,std::uint32_t) noexcept override {
        ++renders;
        if(!available)return false;
        for(int i=0;i<frames;++i){outLeft[i]=left;outRight[i]=right;}
        return true;
    }
    void endBlock() noexcept override {++ends;}
};
void writeHostedLv2Fixture(const juce::File& bundle,const juce::String& uri,const juce::String& name,
                           bool instrument=true){
    hostedCheck(bundle.createDirectory().wasOk(),"hosted LV2 discovery fixture directory");
    const auto manifest=bundle.getChildFile("manifest.ttl");
    const auto plugin=bundle.getChildFile("plugin.ttl");
    hostedCheck(manifest.replaceWithText(
        "@prefix lv2: <http://lv2plug.in/ns/lv2core#> .\n"
        "@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .\n\n"
        "<"+uri+">\n"
        "    a lv2:Plugin ;\n"
        "    lv2:binary <aion-test.so> ;\n"
        "    rdfs:seeAlso <plugin.ttl> .\n"),"hosted LV2 discovery manifest");
    hostedCheck(plugin.replaceWithText(
        "@prefix lv2: <http://lv2plug.in/ns/lv2core#> .\n"
        "@prefix doap: <http://usefulinc.com/ns/doap#> .\n\n"
        "<"+uri+">\n"
        "    a lv2:Plugin"+(instrument?juce::String(", lv2:GeneratorPlugin"):juce::String())+" ;\n"
        "    doap:name \""+name+"\" ;\n"
        "    lv2:port [\n"
        "        a lv2:AudioPort, lv2:OutputPort ;\n"
        "        lv2:index 0 ;\n"
        "        lv2:symbol \"out_l\" ;\n"
        "        lv2:name \"Out L\" ;\n"
        "    ], [\n"
        "        a lv2:AudioPort, lv2:OutputPort ;\n"
        "        lv2:index 1 ;\n"
        "        lv2:symbol \"out_r\" ;\n"
        "        lv2:name \"Out R\" ;\n"
        "    ] .\n"),"hosted LV2 discovery plugin");
}
void feedEngine(aion::Engine& engine,int block,std::uint32_t frames,float left,float right){
    std::vector<float> l(static_cast<std::size_t>(block)),r(static_cast<std::size_t>(block));
    for(std::uint32_t offset=0;offset<frames;){
        std::fill(l.begin(),l.end(),left);std::fill(r.begin(),r.end(),right);
        const int count=static_cast<int>(std::min<std::uint32_t>(static_cast<std::uint32_t>(block),frames-offset));
        float* channels[2]{l.data(),r.data()};
        engine.process(channels,2,count);
        offset+=static_cast<std::uint32_t>(count);
    }
}
std::pair<std::vector<float>,std::vector<float>> exportEngineLoop(aion::Engine& engine,
        int block,std::uint32_t frames,float hardwareLeft,float hardwareRight){
    engine.enqueueLoop({aion::LoopAction::record,0,1,engine.generation(),0,0});
    feedEngine(engine,block,frames,hardwareLeft,hardwareRight);
    engine.enqueueLoop({aion::LoopAction::finish,0,2,engine.generation(),0,0});
    feedEngine(engine,block,1,0,0);
    aion::EngineView view{};
    for(unsigned n=0;n<20000;++n){
        while(engine.popView(view)){}
        const auto track=engine.inspectAudioThread(0).track;
        if(track.waveformId&&track.state!=aion::LoopState::finalizing&&track.state!=aion::LoopState::recording)break;
        engine.process(nullptr,0,0);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const auto track=engine.inspectAudioThread(0).track;
    hostedCheck(track.waveformId!=0,"hosted armed loop finalized");
    hostedCheck(engine.enqueueExport({0,engine.generation(),track.waveformId,true}),
        "hosted armed loop float export admitted");
    engine.process(nullptr,0,0);
    aion::WavExport exported;
    for(unsigned n=0;n<20000;++n){
        if(engine.popExport(exported))break;
        engine.process(nullptr,0,0);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    hostedCheck(exported.floatLeft.size()==frames&&exported.floatRight.size()==frames,
        "hosted armed loop exact frame count");
    return {exported.floatLeft,exported.floatRight};
}
} // namespace hosted_fixture
int hostedEffectProcessorTests(int block){
    using namespace hosted_fixture;
    hostedCheck(block==64||block==128,"hosted effect block size 64/128");
    resetGainCounters();
    MixerFixture f(block);
    installGainFactory(*f.p);
    auto setStrip=[&](MixerFixture& target){
        target.setParameter("masterGain",1.0);
        target.setParameter("inputMonitor",1.0);
        const auto reply=target.mixerSet([](juce::DynamicObject& o){
            o.setProperty("trim",0.5);o.setProperty("fader",0.5);o.setProperty("pan",5.0);
            o.setProperty("mute",false);o.setProperty("solo",false);
        });
        hostedCheck(static_cast<bool>(reply.getProperty("ok",{})),"hosted effect strip settings");
    };
    auto pluginLibraryAction=[&](MixerFixture& target,const char* action,
            const std::function<void(juce::DynamicObject&)>& build,bool envelope=true){
        int generation=0;
        if(envelope)generation=static_cast<int>(target.snapshot().getProperty("generation",{}));
        return target.call([&](juce::DynamicObject& o){
            o.setProperty("operation","pluginLibrary");
            o.setProperty("action",action);
            if(envelope){
                o.setProperty("generation",generation);
                o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            }
            if(build)build(o);
        });
    };
    auto hostedEffectAction=[&](MixerFixture& target,const char* action,
            const std::function<void(juce::DynamicObject&)>& build,bool envelope=true){
        int generation=0;
        if(envelope)generation=static_cast<int>(target.snapshot().getProperty("generation",{}));
        return target.call([&](juce::DynamicObject& o){
            o.setProperty("operation","hostedEffect");
            o.setProperty("action",action);
            if(envelope){
                o.setProperty("generation",generation);
                o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            }
            if(build)build(o);
        });
    };
    const auto entriesOf=[](const juce::var& reply)->const juce::Array<juce::var>*{
        return reply.getProperty("pluginLibrary",{}).getProperty("entries",{}).getArray();
    };
    const auto entryFor=[&](const juce::var& reply,const juce::String& reference){
        if(const auto* entries=entriesOf(reply))
            for(const auto& entry:*entries)
                if(entry.getProperty("reference",{}).toString()==reference)return entry;
        return juce::var{};
    };
    auto addEffect=[&](const aion::HostedPluginIdentity& identity,const char* reference){
        return pluginLibraryAction(f,"add",[&](juce::DynamicObject& o){
            o.setProperty("reference",juce::String(reference));
            o.setProperty("format",juce::String(identity.format));
            o.setProperty("identifier",juce::String(identity.identifier));
            o.setProperty("uniqueId",static_cast<juce::int64>(identity.uniqueId));
        });
    };
    setStrip(f);
    f.pump(4096,0.8f,-0.4f);
    const auto initial=f.snapshot();
    hostedCheck(!static_cast<bool>(initial.getProperty("hostedEffect",{}).getProperty("selected",true))
        &&initial.getProperty("hostedEffect",{}).getProperty("status",{}).toString()=="empty",
        "hosted effect initially empty");
    const auto goodAdd=addEffect(HostedGainEffectPlugin::identity,"G1");
    hostedCheck(static_cast<bool>(goodAdd.getProperty("ok",{})),
        goodAdd.getProperty("error",{}).toString().toRawUTF8());
    const auto goodEntry=entryFor(goodAdd,"G1");
    hostedCheck(!goodEntry.isVoid()&&goodEntry.getProperty("type",{}).toString()=="effect"
        &&goodEntry.getProperty("status",{}).toString()=="ready",
        "verified hosted effect added with effect type");
    const auto goodKey=static_cast<std::uint64_t>(static_cast<juce::int64>(goodAdd.getProperty("key",{})));
    const auto badAdd=addEffect(HostedBadEffectIdentity,"BAD1");
    hostedCheck(static_cast<bool>(badAdd.getProperty("ok",{})),
        badAdd.getProperty("error",{}).toString().toRawUTF8());
    const auto badKey=static_cast<std::uint64_t>(static_cast<juce::int64>(badAdd.getProperty("key",{})));
    hostedCheck(gainCreated.load()==0&&gainLive.load()==0,"adding effects creates no plugin instance");
    // Expired/stale/read-only paths do not load plugins.
    const auto expiredOpen=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","pluginLibrary");o.setProperty("action","open");
        o.setProperty("key",static_cast<juce::int64>(goodKey));
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()-1000));
    });
    hostedCheck(!static_cast<bool>(expiredOpen.getProperty("ok",true))
        &&expiredOpen.getProperty("error",{}).toString().contains("expired"),
        "expired effect open rejected");
    const auto staleOpen=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","pluginLibrary");o.setProperty("action","open");
        o.setProperty("key",static_cast<juce::int64>(goodKey));
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{}))+77);
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
    });
    hostedCheck(!static_cast<bool>(staleOpen.getProperty("ok",true))
        &&staleOpen.getProperty("error",{}).toString().contains("generation"),
        "stale-generation effect open rejected");
    hostedCheck(gainCreated.load()==0,"rejected effect open creates no instance");
    const auto readOnly=hostedEffectAction(f,"get",{},false);
    hostedCheck(static_cast<bool>(readOnly.getProperty("ok",{}))
        &&!static_cast<bool>(readOnly.getProperty("hostedEffect",{}).getProperty("selected",true))
        &&gainCreated.load()==0,
        "hostedEffect get is read-only and loads nothing");
    // Failed open with no prior insert preserves empty state/audio.
    const auto openBadCold=pluginLibraryAction(f,"open",[&](juce::DynamicObject& o){
        o.setProperty("key",static_cast<juce::int64>(badKey));
    });
    hostedCheck(!static_cast<bool>(openBadCold.getProperty("ok",true))
        &&openBadCold.getProperty("error",{}).toString().contains("simulated hosted effect load failure"),
        "failed cold effect open reported honestly");
    hostedCheck(gainCreated.load()==0&&!static_cast<bool>(f.snapshot()
            .getProperty("hostedEffect",{}).getProperty("selected",true)),
        "failed cold effect open leaves insert empty");
    const auto openGood=pluginLibraryAction(f,"open",[&](juce::DynamicObject& o){
        o.setProperty("key",static_cast<juce::int64>(goodKey));
    });
    hostedCheck(static_cast<bool>(openGood.getProperty("ok",{})),
        openGood.getProperty("error",{}).toString().toRawUTF8());
    hostedCheck(gainCreated.load()==1&&gainLive.load()==1,"effect open creates one instance");
    auto effectState=f.snapshot().getProperty("hostedEffect",{});
    hostedCheck(static_cast<bool>(effectState.getProperty("selected",false))
        &&effectState.getProperty("status",{}).toString()=="ready"
        &&!static_cast<bool>(effectState.getProperty("bypass",true))
        &&static_cast<int>(effectState.getProperty("latencySamples",{}))==32
        &&!static_cast<bool>(f.snapshot().getProperty("hostedInstrument",{}).getProperty("selected",true)),
        "effect open reports ready identity, bypass false and honest plugin latency");
    const auto libraryAfterOpen=f.snapshot();
    hostedCheck(static_cast<bool>(entryFor(libraryAfterOpen,"G1").getProperty("activeEffect",{}))
        &&!static_cast<bool>(entryFor(libraryAfterOpen,"BAD1").getProperty("activeEffect",true)),
        "plugin library marks only loaded effect active");
    for(unsigned n=0;n<10;++n)(void)f.snapshot();
    hostedCheck(gainCreated.load()==1,"polling snapshots never loads plugins");
    {
        const auto before=operations;watching=true;
        f.process(0.8f,-0.4f);
        watching=false;
        hostedCheck(operations==before,"hosted effect audio callback zero allocation/free");
    }
    f.pump(4096,0.8f,-0.4f);
    hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.1f)<1e-5f
        &&std::abs(f.audio.getSample(1,block-1)+0.05f)<1e-5f,
        "hosted effect processes WET after trim before fader in monitor path");
    auto decodeStem=[&](const juce::File& file){
        const auto bytes=readMasterFile(file);
        aion::WavData data;
        masterCheck(aion::decodeWavProjectFloat32(
            std::span<const std::uint8_t>(bytes.data(),bytes.size()),
            48000.0,512u,data)==aion::WavDecodeStatus::ok,"hosted effect stem WAV decode");
        return data;
    };
    int takeIndex=0;
    auto runTake=[&](float rawL,float rawR,float wetL,float wetR,float perfL,float perfR,const char* why){
        const auto path=f.historyRoot.getChildFile("hosted-effect-take-"+juce::String(++takeIndex)+".wav");
        const auto run=runProcessorMaster(f,512,rawL,rawR,path);
        hostedCheck(run.takeLeft.size()==512&&run.monitorLeft.size()==512,why);
        const auto dry=decodeStem(path.getParentDirectory().getChildFile(
            path.getFileNameWithoutExtension()+".input0-dry.wav"));
        const auto wet=decodeStem(path.getParentDirectory().getChildFile(
            path.getFileNameWithoutExtension()+".input0-wet.wav"));
        if(dry.left.size()!=512||wet.left.size()!=512)hostedCheck(false,why);
        for(int i=0;i<512;++i){
            hostedCheck(std::abs(dry.left[static_cast<std::size_t>(i)]-rawL)<1e-6f
                &&std::abs(dry.right[static_cast<std::size_t>(i)]-rawR)<1e-6f,
                "hosted effect DRY stem stays unprocessed source");
            hostedCheck(std::abs(wet.left[static_cast<std::size_t>(i)]-wetL)<1e-6f
                &&std::abs(wet.right[static_cast<std::size_t>(i)]-wetR)<1e-6f,
                "hosted effect WET stem carries processed master-level signal");
            hostedCheck(std::abs(run.takeLeft[static_cast<std::size_t>(i)]-perfL)<1e-6f
                &&std::abs(run.takeRight[static_cast<std::size_t>(i)]-perfR)<1e-6f
                &&std::abs(run.monitorLeft[static_cast<std::size_t>(i)]-perfL)<1e-6f
                &&std::abs(run.monitorRight[static_cast<std::size_t>(i)]-perfR)<1e-6f,
                why);
        }
    };
    runTake(0.8f,-0.4f,0.2f,-0.1f,0.1f,-0.05f,
        "hosted effect default gain changes WET/take while DRY stays raw");
    // Opaque state apply/reject and atomic rollback.
    const auto setState=hostedEffectAction(f,"setState",[&](juce::DynamicObject& o){
        o.setProperty("state",gainBase64(0.25f,-0.5f));
    });
    hostedCheck(static_cast<bool>(setState.getProperty("ok",{})),"hosted effect setState ok");
    f.pump(4096,0.8f,-0.4f);
    const auto afterSet=f.snapshot().getProperty("hostedEffect",{});
    const auto stateAfterSet=hostedEffectAction(f,"get",{},false)
        .getProperty("hostedEffect",{}).getProperty("state",{}).toString();
    hostedCheck(stateAfterSet==gainBase64(0.25f,-0.5f),"hosted effect captures exact opaque state");
    hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.05f)<1e-5f
        &&std::abs(f.audio.getSample(1,block-1)-0.05f)<1e-5f,
        "hosted effect setState changes processed audio");
    const auto invalidState=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","hostedEffect");o.setProperty("action","setState");
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        std::vector<std::uint8_t> bytes(3,0x11);
        const auto encoded=aion::encodeHostedStateBase64(bytes);
        o.setProperty("state",juce::String::fromUTF8(encoded.data(),static_cast<int>(encoded.size())));
    });
    hostedCheck(!static_cast<bool>(invalidState.getProperty("ok",true)),
        "invalid hosted effect state rejected");
    f.pump(4096,0.8f,-0.4f);
    hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.05f)<1e-5f
        &&std::abs(f.audio.getSample(1,block-1)-0.05f)<1e-5f
        &&hostedEffectAction(f,"get",{},false).getProperty("hostedEffect",{}).getProperty("state",{}).toString()==stateAfterSet,
        "invalid hosted effect state leaves active instance/audio/state unchanged");
    const int effectCreatedBefore= gainCreated.load(), effectLiveBefore=gainLive.load();
    const auto previousStateJson=juce::JSON::toString(f.snapshot().getProperty("hostedEffect",{}));
    const auto failedOpen=pluginLibraryAction(f,"open",[&](juce::DynamicObject& o){
        o.setProperty("key",static_cast<juce::int64>(badKey));
    });
    hostedCheck(!static_cast<bool>(failedOpen.getProperty("ok",true))
        &&failedOpen.getProperty("error",{}).toString().contains("simulated hosted effect load failure"),
        "failed effect open rolls back atomically");
    hostedCheck(gainCreated.load()==effectCreatedBefore&&gainLive.load()==effectLiveBefore,
        "failed effect open leaves active instance untouched");
    hostedCheck(juce::JSON::toString(f.snapshot().getProperty("hostedEffect",{}))==previousStateJson,
        "failed effect open leaves saved identity/state/bypass unchanged");
    f.pump(4096,0.8f,-0.4f);
    hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.05f)<1e-5f
        &&std::abs(f.audio.getSample(1,block-1)-0.05f)<1e-5f,
        "failed effect open preserves active processed audio");
    runTake(0.8f,-0.4f,0.1f,0.1f,0.05f,0.05f,
        "hosted effect WET/take use applied state after rollback");
    // Bypass preserves instance state, bypasses cleanly and unbypasses.
    const auto bypassOn=pluginLibraryAction(f,"bypass",[&](juce::DynamicObject& o){
        o.setProperty("key",static_cast<juce::int64>(goodKey));o.setProperty("bypass",true);
    });
    hostedCheck(static_cast<bool>(bypassOn.getProperty("ok",{})),
        bypassOn.getProperty("error",{}).toString().toRawUTF8());
    hostedCheck(gainCreated.load()==effectCreatedBefore&&gainLive.load()==effectLiveBefore,
        "bypass does not recreate the plugin instance");
    f.pump(4096,0.8f,-0.4f);
    hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.2f)<1e-5f
        &&std::abs(f.audio.getSample(1,block-1)+0.1f)<1e-5f,
        "hosted effect bypass outputs unprocessed WET at fader");
    hostedCheck(hostedEffectAction(f,"get",{},false).getProperty("hostedEffect",{})
            .getProperty("state",{}).toString()==stateAfterSet
        &&static_cast<bool>(hostedEffectAction(f,"get",{},false).getProperty("hostedEffect",{})
            .getProperty("bypass",{})),
        "bypass preserves opaque plugin state and persisted flag");
    runTake(0.8f,-0.4f,0.4f,-0.2f,0.2f,-0.1f,
        "hosted effect bypass WET/take are unprocessed DRY-path input");
    const auto bypassOff=pluginLibraryAction(f,"bypass",[&](juce::DynamicObject& o){
        o.setProperty("key",static_cast<juce::int64>(goodKey));o.setProperty("bypass",false);
    });
    hostedCheck(static_cast<bool>(bypassOff.getProperty("ok",{})),"hosted effect unbypass ok");
    f.pump(4096,0.8f,-0.4f);
    hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.05f)<1e-5f
        &&std::abs(f.audio.getSample(1,block-1)-0.05f)<1e-5f,
        "hosted effect unbypass resumes processed state");
    // Runtime exception fails closed to dry WET, reports failed, then reload recovers.
    gainFailProcess=true;
    f.pump(block,0.8f,-0.4f);
    hostedCheck(f.snapshot().getProperty("hostedEffect",{}).getProperty("status",{}).toString()=="failed",
        "hosted effect process failure reported failed");
    f.pump(block,0.8f,-0.4f);
    hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.2f)<1e-5f
        &&std::abs(f.audio.getSample(1,block-1)+0.1f)<1e-5f,
        "failed hosted effect falls back to dry WET without cutting input");
    gainFailProcess=false;
    const auto recover=hostedEffectAction(f,"setState",[&](juce::DynamicObject& o){
        o.setProperty("state",stateAfterSet);
    });
    hostedCheck(static_cast<bool>(recover.getProperty("ok",{})),
        recover.getProperty("error",{}).toString().toRawUTF8());
    const auto recoverSnapshot=recover.getProperty("hostedEffect",{});
    hostedCheck(static_cast<bool>(recoverSnapshot.getProperty("selected",{}))
        &&recoverSnapshot.getProperty("status",{}).toString()=="ready"
        &&static_cast<bool>(recoverSnapshot.getProperty("available",{}))
        &&static_cast<int>(recoverSnapshot.getProperty("stateBytes",{}))
            ==static_cast<int>(sizeof(GainState))
        &&hostedEffectAction(f,"get",{},false).getProperty("hostedEffect",{})
            .getProperty("state",{}).toString()==stateAfterSet,
        "immediate failed hosted effect recovery snapshot reports ready pending state");
    f.pump(4096,0.8f,-0.4f);
    (void)f.snapshot();
    hostedCheck(gainLive.load()==1,"failed effect reload leaves one live instance");
    hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.05f)<1e-5f
        &&std::abs(f.audio.getSample(1,block-1)-0.05f)<1e-5f,
        "reloaded hosted effect renders processed audio again");
    // Exact host state persistence and legacy compatibility.
    juce::MemoryBlock savedUnbypassed;
    f.p->getStateInformation(savedUnbypassed);
    auto savedUnbypassedXml=f.p->getXmlFromBinary(savedUnbypassed.getData(),static_cast<int>(savedUnbypassed.getSize()));
    masterCheck(savedUnbypassedXml!=nullptr,"hosted effect saved XML");
    auto* mixerXml=savedUnbypassedXml?savedUnbypassedXml->getChildByName("MixerState"):nullptr;
    auto* effectXml=savedUnbypassedXml?savedUnbypassedXml->getChildByName("HostedEffectState"):nullptr;
    masterCheck(mixerXml!=nullptr&&mixerXml->getIntAttribute("version")==3,
        "hosted effect integration keeps MixerState v3");
    masterCheck(effectXml!=nullptr&&effectXml->getIntAttribute("version")==1
        &&effectXml->getStringAttribute("format")=="VST3"
        &&effectXml->getStringAttribute("identifier")==juce::String(HostedGainEffectPlugin::identity.identifier)
        &&effectXml->getStringAttribute("name")=="Aion Test Gain Effect"
        &&effectXml->getStringAttribute("uniqueId")==juce::String(static_cast<juce::int64>(HostedGainEffectPlugin::identity.uniqueId))
        &&effectXml->getStringAttribute("state")==stateAfterSet
        &&effectXml->getStringAttribute("bypass")=="0",
        "hosted effect identity, opaque state, bypass and version persisted exactly");
    // Save bypass=true variant for exact bypass restore.
    hostedCheck(static_cast<bool>(pluginLibraryAction(f,"bypass",[&](juce::DynamicObject& o){
        o.setProperty("key",static_cast<juce::int64>(goodKey));o.setProperty("bypass",true);
    }).getProperty("ok",{})),"hosted effect saved bypass flag");
    juce::MemoryBlock savedBypassed;
    f.p->getStateInformation(savedBypassed);
    auto savedBypassedXml=f.p->getXmlFromBinary(savedBypassed.getData(),static_cast<int>(savedBypassed.getSize()));
    masterCheck(savedBypassedXml!=nullptr&&savedBypassedXml->getChildByName("HostedEffectState")->getStringAttribute("bypass")=="1",
        "hosted effect bypass persisted");
    {
        MixerFixture restored(block);
        installGainFactory(*restored.p);
        restored.p->setStateInformation(savedBypassed.getData(),static_cast<int>(savedBypassed.getSize()));
        restored.pump(4096,0.8f,-0.4f);
        const auto state=restored.snapshot().getProperty("hostedEffect",{});
        hostedCheck(static_cast<bool>(state.getProperty("selected",false))
            &&state.getProperty("status",{}).toString()=="ready"
            &&static_cast<bool>(state.getProperty("bypass",{}))
            &&static_cast<int>(state.getProperty("latencySamples",{}))==32
            &&hostedEffectAction(restored,"get",{},false).getProperty("hostedEffect",{})
                .getProperty("state",{}).toString()==stateAfterSet,
            "hosted state restore recreates identity/opaque state/bypass/latency");
        hostedCheck(std::abs(restored.audio.getSample(0,block-1)-0.2f)<1e-5f
            &&std::abs(restored.audio.getSample(1,block-1)+0.1f)<1e-5f,
            "restored bypassed hosted effect renders unprocessed WET");
        hostedCheck(static_cast<bool>(hostedEffectAction(restored,"bypass",[&](juce::DynamicObject& o){
            o.setProperty("bypass",false);
        }).getProperty("ok",{})),"restored hosted effect unbypass ok");
        restored.pump(4096,0.8f,-0.4f);
        hostedCheck(std::abs(restored.audio.getSample(0,block-1)-0.05f)<1e-5f
            &&std::abs(restored.audio.getSample(1,block-1)-0.05f)<1e-5f,
            "restored hosted effect applies saved opaque state to audio");
        // Malformed/future effect state rejects atomically.
        const auto current=restored.snapshot().getProperty("hostedEffect",{});
        auto badVersion=std::make_unique<juce::XmlElement>(*savedUnbypassedXml);
        badVersion->getChildByName("HostedEffectState")->setAttribute("version",2);
        juce::MemoryBlock badBlock;
        AionProcessor::copyXmlToBinary(*badVersion,badBlock);
        restored.p->setStateInformation(badBlock.getData(),static_cast<int>(badBlock.getSize()));
        restored.pump(block,0.8f,-0.4f);
        hostedCheck(juce::JSON::toString(restored.snapshot().getProperty("hostedEffect",{}))
            ==juce::JSON::toString(current),"future hosted effect state version rejected atomically");
        auto badState=std::make_unique<juce::XmlElement>(*savedUnbypassedXml);
        badState->getChildByName("HostedEffectState")->setAttribute("state","@@@");
        AionProcessor::copyXmlToBinary(*badState,badBlock);
        restored.p->setStateInformation(badBlock.getData(),static_cast<int>(badBlock.getSize()));
        restored.pump(block,0.8f,-0.4f);
        hostedCheck(std::abs(restored.audio.getSample(0,block-1)-0.05f)<1e-5f
            &&std::abs(restored.audio.getSample(1,block-1)-0.05f)<1e-5f,
            "malformed hosted effect state rejected atomically");
        // Legacy state without HostedEffectState loads cleanly with no effect.
        auto legacy=std::make_unique<juce::XmlElement>(*savedUnbypassedXml);
        legacy->removeChildElement(legacy->getChildByName("HostedEffectState"),true);
        juce::MemoryBlock legacyBlock;
        AionProcessor::copyXmlToBinary(*legacy,legacyBlock);
        restored.p->setStateInformation(legacyBlock.getData(),static_cast<int>(legacyBlock.getSize()));
        restored.pump(4096,0.8f,-0.4f);
        hostedCheck(!static_cast<bool>(restored.snapshot().getProperty("hostedEffect",{})
                .getProperty("selected",true)),
            "legacy state without hosted effect loads empty effect insert");
        hostedCheck(std::abs(restored.audio.getSample(0,block-1)-0.2f)<1e-5f
            &&std::abs(restored.audio.getSample(1,block-1)+0.1f)<1e-5f,
            "legacy state restores direct unprocessed WET path");
    }
    // Missing plugin retention on host state restore.
    {
        MixerFixture missing(block);
        missing.p->setStateInformation(savedUnbypassed.getData(),
            static_cast<int>(savedUnbypassed.getSize()));
        missing.pump(4096,0.8f,-0.4f);
        const auto state=missing.snapshot().getProperty("hostedEffect",{});
        hostedCheck(static_cast<bool>(state.getProperty("selected",false))
            &&state.getProperty("status",{}).toString()=="missing"
            &&!static_cast<bool>(state.getProperty("available",true))
            &&static_cast<int>(state.getProperty("latencySamples",{}))==0
            &&hostedEffectAction(missing,"get",{},false).getProperty("hostedEffect",{})
                .getProperty("state",{}).toString()==stateAfterSet,
            "missing hosted effect retains identity/state with honest missing status");
        const auto path=missing.historyRoot.getChildFile("hosted-effect-missing.wav");
        const auto run=runProcessorMaster(missing,512,0.8f,-0.4f,path);
        for(int i=0;i<512;++i)
            hostedCheck(std::abs(run.monitorLeft[static_cast<std::size_t>(i)]-0.2f)<1e-6f
                &&std::abs(run.monitorRight[static_cast<std::size_t>(i)]+0.1f)<1e-6f,
                "missing hosted effect leaves unprocessed WET path");
        juce::MemoryBlock retained;
        missing.p->getStateInformation(retained);
        auto retainedXml=missing.p->getXmlFromBinary(retained.getData(),static_cast<int>(retained.getSize()));
        masterCheck(retainedXml!=nullptr,"missing hosted effect saved XML");
        auto* retainedEffect=retainedXml?retainedXml->getChildByName("HostedEffectState"):nullptr;
        masterCheck(retainedEffect!=nullptr
            &&retainedEffect->getStringAttribute("identifier")==juce::String(HostedGainEffectPlugin::identity.identifier)
            &&retainedEffect->getStringAttribute("state")==stateAfterSet
            &&retainedEffect->getStringAttribute("bypass")=="0",
            "missing hosted effect state is retained on re-save");
        installGainFactory(*missing.p);
        missing.p->setStateInformation(savedUnbypassed.getData(),
            static_cast<int>(savedUnbypassed.getSize()));
        missing.pump(4096,0.8f,-0.4f);
        hostedCheck(missing.snapshot().getProperty("hostedEffect",{}).getProperty("status",{}).toString()=="ready"
            &&std::abs(missing.audio.getSample(0,block-1)-0.05f)<1e-5f
            &&std::abs(missing.audio.getSample(1,block-1)-0.05f)<1e-5f,
            "missing hosted effect recovers when identity becomes available");
    }
    // Project archive save/open exact restore, missing retention and recovery.
    {
        hostedCheck(static_cast<bool>(pluginLibraryAction(f,"bypass",[&](juce::DynamicObject& o){
            o.setProperty("key",static_cast<juce::int64>(goodKey));o.setProperty("bypass",false);
        }).getProperty("ok",{})),"hosted effect project unbypass");
        f.pump(4096,0.8f,-0.4f);
        const auto projectRoot=f.historyRoot.getChildFile("hosted-effect-project");
        masterCheck(projectRoot.createDirectory().wasOk(),"hosted effect project dir");
        const auto archive=projectRoot.getChildFile("hosted-effect.aionp");
        auto save=f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","project");o.setProperty("action","save");
            o.setProperty("path",archive.getFullPathName());
            o.setProperty("overwrite",false);o.setProperty("projectName","Hosted Effect Project");
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        });
        masterCheck(static_cast<bool>(save.getProperty("ok",{})),
            save.getProperty("error",{}).toString().toRawUTF8());
        const auto saveWanted=static_cast<int>(save.getProperty("requestId",{}));
        auto snapshot=f.snapshot();
        for(unsigned n=0;n<20000;++n){
            f.p->processBlock(f.flush,f.midi);f.midi.clear();
            snapshot=f.snapshot();
            if(static_cast<int>(snapshot.getProperty("projectSaveRequest",{}))==saveWanted
                &&!static_cast<bool>(snapshot.getProperty("projectSaveBusy",true)))break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(snapshot.getProperty("projectSaveState",{}).toString()=="saved",
            "hosted effect project archive saved");
        auto makeRestored=[&](bool withFactory){
            auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{},nullptr,nullptr,
                projectRoot.getChildFile(withFactory?"restore-ready-recent.json":"restore-missing-recent.json"),
                projectRoot.getChildFile(withFactory?"restore-ready-recovery":"restore-missing-recovery"));
            p->setPlayConfigDetails(2,2,48000,block);
            p->prepareToPlay(48000,block);
            if(withFactory)installGainFactory(*p);
            return p;
        };
        auto pumpProcessor=[&](AionProcessor& processor,float left,float right){
            juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
            for(int i=0;i<block;++i){audio.setSample(0,i,left);audio.setSample(1,i,right);}
            processor.processBlock(audio,midi);
        };
        auto openArchive=[&](AionProcessor& processor,const char* why){
            auto request=juce::JSON::parse(R"({"operation":"project","action":"open"})");
            request.getDynamicObject()->setProperty("path",archive.getFullPathName());
            const auto reply=processor.request({request});
            // Processor request is message-thread; tests call it directly like the existing fixture.
            const int wanted=static_cast<int>(reply.getProperty("requestId",{}));
            juce::var state;
            for(unsigned n=0;n<20000;++n){
                pumpProcessor(processor,0.8f,-0.4f);
                state=processor.request({juce::JSON::parse(R"({"operation":"snapshot"})")});
                if(static_cast<int>(state.getProperty("projectOpenRequest",{}))==wanted
                    &&!static_cast<bool>(state.getProperty("projectOpenBusy",true)))return state;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            masterCheck(false,why);return state;
        };
        auto missing=makeRestored(false);
        pumpProcessor(*missing,0.8f,-0.4f);
        const auto missingState=openArchive(*missing,"missing effect project open terminal");
        hostedCheck(missingState.getProperty("projectOpenState",{}).toString()=="opened",
            (juce::String("missing hosted effect project open should retain: ")
                +missingState.getProperty("projectOpenStatus",{}).toString()).toRawUTF8());
        hostedCheck(static_cast<bool>(missingState.getProperty("hostedEffect",{}).getProperty("selected",false))
            &&missingState.getProperty("hostedEffect",{}).getProperty("status",{}).toString()=="missing",
            "project open retains missing hosted effect identity/status");
        for(unsigned n=0;n<80;++n)pumpProcessor(*missing,0.8f,-0.4f);
        hostedCheck(missingState.hasProperty("projectOpenState"),"missing effect project state observed");
        auto ready=makeRestored(true);
        pumpProcessor(*ready,0.8f,-0.4f);
        const auto readyState=openArchive(*ready,"ready effect project open terminal");
        hostedCheck(readyState.getProperty("projectOpenState",{}).toString()=="opened",
            (juce::String("ready hosted effect project open: ")
                +readyState.getProperty("projectOpenStatus",{}).toString()).toRawUTF8());
        hostedCheck(static_cast<bool>(readyState.getProperty("hostedEffect",{}).getProperty("selected",false))
            &&readyState.getProperty("hostedEffect",{}).getProperty("status",{}).toString()=="ready"
            &&static_cast<int>(readyState.getProperty("hostedEffect",{}).getProperty("latencySamples",{}))==32,
            "project open restores ready hosted effect identity/latency");
        for(unsigned n=0;n<80;++n)pumpProcessor(*ready,0.8f,-0.4f);
        juce::AudioBuffer<float> checkAudio(2,block);juce::MidiBuffer checkMidi;
        for(int i=0;i<block;++i){checkAudio.setSample(0,i,0.8f);checkAudio.setSample(1,i,-0.4f);}
        ready->processBlock(checkAudio,checkMidi);
        hostedCheck(std::abs(checkAudio.getSample(0,block-1)-0.05f)<1e-5f
            &&std::abs(checkAudio.getSample(1,block-1)-0.05f)<1e-5f,
            "project open renders restored hosted effect opaque state audio");
        juce::MemoryBlock afterProject;
        ready->getStateInformation(afterProject);
        auto afterProjectXml=ready->getXmlFromBinary(afterProject.getData(),static_cast<int>(afterProject.getSize()));
        masterCheck(afterProjectXml!=nullptr,"ready project re-save XML");
        auto* afterEffect=afterProjectXml?afterProjectXml->getChildByName("HostedEffectState"):nullptr;
        masterCheck(afterEffect!=nullptr&&afterEffect->getStringAttribute("state")==stateAfterSet,
            "project restore preserves exact hosted effect opaque state");
    }
    // Stale/expired unload/bypass fencing and final unload.
    const auto expiredBypass=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","pluginLibrary");o.setProperty("action","bypass");
        o.setProperty("key",static_cast<juce::int64>(goodKey));o.setProperty("bypass",true);
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()-1000));
    });
    hostedCheck(!static_cast<bool>(expiredBypass.getProperty("ok",true))
        &&expiredBypass.getProperty("error",{}).toString().contains("expired"),
        "expired hosted effect bypass rejected");
    const auto expiredUnload=hostedEffectAction(f,"unload",{},false);
    hostedCheck(!static_cast<bool>(expiredUnload.getProperty("ok",true))
        &&expiredUnload.getProperty("error",{}).toString().contains("expir"),
        "un-enveloped hosted effect unload rejected");
    gainLatency=17;
    const auto replace=hostedEffectAction(f,"setState",[&](juce::DynamicObject& o){
        o.setProperty("state",stateAfterSet);
    });
    const auto replaceSnapshot=replace.getProperty("hostedEffect",{});
    hostedCheck(static_cast<bool>(replace.getProperty("ok",{}))
        &&replaceSnapshot.getProperty("status",{}).toString()=="ready"
        &&static_cast<bool>(replaceSnapshot.getProperty("available",{}))
        &&static_cast<int>(replaceSnapshot.getProperty("latencySamples",{}))==17
        &&static_cast<int>(replaceSnapshot.getProperty("stateBytes",{}))
            ==static_cast<int>(sizeof(GainState)),
        "immediate active hosted effect replacement reports pending runtime latency");
    gainLatency=32;
    const auto unload=pluginLibraryAction(f,"unload",[&](juce::DynamicObject& o){
        o.setProperty("key",static_cast<juce::int64>(goodKey));
    });
    hostedCheck(static_cast<bool>(unload.getProperty("ok",{})),
        unload.getProperty("error",{}).toString().toRawUTF8());
    const auto unloadSnapshot=unload.getProperty("hostedEffect",{});
    hostedCheck(!static_cast<bool>(unloadSnapshot.getProperty("selected",true))
        &&unloadSnapshot.getProperty("status",{}).toString()=="empty"
        &&!static_cast<bool>(unloadSnapshot.getProperty("available",true))
        &&static_cast<int>(unloadSnapshot.getProperty("latencySamples",-1))==0,
        "immediate hosted effect unload reports empty selected=false and zero latency");
    f.pump(block,0.8f,-0.4f);
    (void)f.snapshot();
    hostedCheck(!static_cast<bool>(f.snapshot().getProperty("hostedEffect",{}).getProperty("selected",true))
        &&gainLive.load()==0,
        "hosted effect unload clears insert and destroys instance off audio");
    hostedCheck(entryFor(f.snapshot(),"G1").isVoid()==false,
        "hosted effect unload keeps plugin library entry");
    runTake(0.8f,-0.4f,0.4f,-0.2f,0.2f,-0.1f,
        "hosted effect unloaded path restores direct unprocessed WET");
    hostedCheck(gainMaxLive.load()<=2,"bounded hosted effect runtime handoff count");
    // Hosted instrument source combined with an active hosted effect insert:
    // exercises the Engine chunked hosted-input branch and aligned stems.
    {
        MixerFixture g(block);
        installFactory(*g.p);
        installGainFactory(*g.p);
        g.setParameter("masterGain",1.0);
        g.setParameter("inputMonitor",1.0);
        auto envelopeCall=[&](const char* operation,const char* action,
                const std::function<void(juce::DynamicObject&)>& build){
            return g.call([&](juce::DynamicObject& o){
                o.setProperty("operation",operation);o.setProperty("action",action);
                o.setProperty("generation",static_cast<int>(g.snapshot().getProperty("generation",{})));
                o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
                if(build)build(o);
            });
        };
        const auto loadInstrument=envelopeCall("hostedInstrument","load",
            [](juce::DynamicObject& o){
                o.setProperty("format","VST3");
                o.setProperty("identifier",juce::String(HostedTonePlugin::identity.identifier));
                o.setProperty("uniqueId",static_cast<juce::int64>(HostedTonePlugin::identity.uniqueId));
            });
        hostedCheck(static_cast<bool>(loadInstrument.getProperty("ok",{})),
            loadInstrument.getProperty("error",{}).toString().toRawUTF8());
        const auto addEffect=envelopeCall("pluginLibrary","add",[](juce::DynamicObject& o){
            o.setProperty("reference","G1");
            o.setProperty("format","VST3");
            o.setProperty("identifier",juce::String(HostedGainEffectPlugin::identity.identifier));
            o.setProperty("uniqueId",static_cast<juce::int64>(HostedGainEffectPlugin::identity.uniqueId));
        });
        hostedCheck(static_cast<bool>(addEffect.getProperty("ok",{})),
            addEffect.getProperty("error",{}).toString().toRawUTF8());
        const auto effectKey=static_cast<juce::int64>(addEffect.getProperty("key",{}));
        const auto openEffect=envelopeCall("pluginLibrary","open",[&](juce::DynamicObject& o){
            o.setProperty("key",effectKey);
        });
        hostedCheck(static_cast<bool>(openEffect.getProperty("ok",{})),
            openEffect.getProperty("error",{}).toString().toRawUTF8());
        const auto strip=g.mixerSet([](juce::DynamicObject& o){
            o.setProperty("trim",0.5);o.setProperty("fader",0.5);o.setProperty("pan",5.0);
            o.setProperty("mute",false);o.setProperty("solo",false);
        });
        hostedCheck(static_cast<bool>(strip.getProperty("ok",{})),"combined hosted strip settings");
        g.pump(4096,0.8f,-0.4f);
        const auto combined=g.snapshot();
        hostedCheck(combined.getProperty("mixer",{}).getProperty("inputs",{})[0]
                .getProperty("sourceMode",{}).toString()=="hosted-instrument"
            &&combined.getProperty("hostedInstrument",{}).getProperty("status",{}).toString()=="ready"
            &&combined.getProperty("hostedEffect",{}).getProperty("status",{}).toString()=="ready"
            &&static_cast<bool>(combined.getProperty("hostedEffect",{}).getProperty("available",{})),
            "combined hosted instrument source and active effect insert are ready");
        const auto path=g.historyRoot.getChildFile("hosted-combined.wav");
        const int frames=512;
        const auto run=runProcessorMaster(g,frames,0.8f,-0.4f,path);
        hostedCheck(run.takeLeft.size()==static_cast<std::size_t>(frames)
            &&run.monitorLeft.size()==static_cast<std::size_t>(frames),
            "combined hosted source/effect take frame count");
        const auto dry=decodeStem(path.getParentDirectory().getChildFile(
            path.getFileNameWithoutExtension()+".input0-dry.wav"));
        const auto wet=decodeStem(path.getParentDirectory().getChildFile(
            path.getFileNameWithoutExtension()+".input0-wet.wav"));
        if(dry.left.size()!=512||wet.left.size()!=512)
            hostedCheck(false,"combined hosted source/effect stem decode");
        const float expectedWetL=rawLeft*0.5f*0.5f;
        const float expectedWetR=rawRight*0.5f*0.5f;
        const float expectedOutL=expectedWetL*0.5f;
        const float expectedOutR=expectedWetR*0.5f;
        double outputEnergy=0;
        for(int i=0;i<frames;++i){
            const std::size_t index=static_cast<std::size_t>(i);
            hostedCheck(std::abs(dry.left[index]-rawLeft)<1e-6f
                &&std::abs(dry.right[index]-rawRight)<1e-6f,
                "combined hosted DRY stem stays raw instrument source");
            hostedCheck(std::abs(wet.left[index]-expectedWetL)<1e-6f
                &&std::abs(wet.right[index]-expectedWetR)<1e-6f,
                "combined hosted WET stem carries instrument audio through effect");
            hostedCheck(std::abs(run.takeLeft[index]-expectedOutL)<1e-6f
                &&std::abs(run.takeRight[index]-expectedOutR)<1e-6f
                &&std::abs(run.monitorLeft[index]-expectedOutL)<1e-6f
                &&std::abs(run.monitorRight[index]-expectedOutR)<1e-6f,
                "combined hosted instrument/effect performed and monitor PCM");
            for(const float value:{run.takeLeft[index],run.takeRight[index],
                    run.monitorLeft[index],run.monitorRight[index]}){
                hostedCheck(std::isfinite(value)&&std::abs(value)<=1.0f,
                    "combined hosted output finite and bounded");
                outputEnergy+=std::abs(static_cast<double>(value));
            }
        }
        hostedCheck(outputEnergy>1e-3,"combined hosted effect output nonzero");
    }
    std::cout<<"PASS: hosted InputId 0 effect insert, real WET/DRY PCM, bypass, state/project restore, missing retention and unload at "<<block<<'\n';
    return 0;
}
int hostedEffectChainProcessorTests(int block){
    using namespace hosted_fixture;
    hostedCheck(block==64||block==128,"hosted chain block 64/128");
    resetGainCounters();
    MixerFixture f(block);
    installGainFactory(*f.p);
    f.setParameter("masterGain",1.0);
    f.setParameter("inputMonitor",1.0);
    auto setStrip=[&](MixerFixture& t){
        const auto reply=t.mixerSet([](juce::DynamicObject& o){
            o.setProperty("trim",0.5);o.setProperty("fader",0.5);o.setProperty("pan",5.0);
            o.setProperty("mute",false);o.setProperty("solo",false);
        });
        hostedCheck(static_cast<bool>(reply.getProperty("ok",{})),"chain strip settings");
    };
    setStrip(f);
    f.pump(8192,0.8f,-0.4f);
    auto libAction=[&](MixerFixture& t,const char* action,
            const std::function<void(juce::DynamicObject&)>& build,bool envelope=true){
        int gen=0;
        if(envelope)gen=static_cast<int>(t.snapshot().getProperty("generation",{}));
        return t.call([&](juce::DynamicObject& o){
            o.setProperty("operation","pluginLibrary");o.setProperty("action",action);
            if(envelope){o.setProperty("generation",gen);
                o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));}
            if(build)build(o);
        });
    };
    auto hostedAction=[&](MixerFixture& t,const char* action,
            const std::function<void(juce::DynamicObject&)>& build,bool envelope=true){
        int gen=0;
        if(envelope)gen=static_cast<int>(t.snapshot().getProperty("generation",{}));
        return t.call([&](juce::DynamicObject& o){
            o.setProperty("operation","hostedEffect");o.setProperty("action",action);
            if(envelope){o.setProperty("generation",gen);
                o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));}
            if(build)build(o);
        });
    };
    auto chainEdit=[&](MixerFixture& t,const juce::String& order,int mode){
        const int gen=static_cast<int>(t.snapshot().getProperty("generation",{}));
        return t.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action","chain");o.setProperty("inputId",0);
            o.setProperty("order",order);
            o.setProperty("generation",mode==3?gen+77:gen);
            if(mode==0||mode==3)o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            else if(mode==2)o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()-1000));
        });
    };
    auto addC1=[&](MixerFixture& t,const char* reference){
        return libAction(t,"add",[&](juce::DynamicObject& o){
            o.setProperty("reference",juce::String(reference));
            o.setProperty("format","VST3");
            o.setProperty("identifier",juce::String(HostedGainEffectPlugin::identity.identifier));
            o.setProperty("uniqueId",static_cast<juce::int64>(HostedGainEffectPlugin::identity.uniqueId));
        });
    };
    auto chainOf=[&](MixerFixture& t){return t.snapshot().getProperty("hostedEffectChain",{});};
    auto placements=[&](MixerFixture& t){
        juce::Array<juce::var> result;
        const auto chain=chainOf(t);
        if(const auto* array=chain.getProperty("placements",{}).getArray())result=*array;
        return result;
    };
    auto setState=[&](MixerFixture& t,std::int64_t id,float left,float right){
        return hostedAction(t,"setState",[&](juce::DynamicObject& o){
            o.setProperty("placementId",static_cast<juce::int64>(id));
            o.setProperty("state",gainBase64(left,right));
        });
    };
    auto stateOf=[&](MixerFixture& t,std::int64_t id){
        const auto reply=hostedAction(t,"get",[&](juce::DynamicObject& o){
            o.setProperty("placementId",static_cast<juce::int64>(id));
        },false);
        return reply.getProperty("hostedEffect",{}).getProperty("state",{}).toString();
    };
    auto configureCompressor=[&](MixerFixture& t,int slot){
        return t.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action","fx");o.setProperty("inputId",0);
            o.setProperty("slot",slot);
            o.setProperty("generation",static_cast<int>(t.snapshot().getProperty("generation",{})));
            o.setProperty("backend","native:compressor");
            o.setProperty("enabled",true);
            auto* values=new juce::DynamicObject();
            values->setProperty("threshold",-10.0);values->setProperty("ratio",20.0);
            values->setProperty("knee",0.0);
            o.setProperty("parameters",juce::var(values));
        });
    };
    auto addEffectResult=addC1(f,"C1");
    hostedCheck(static_cast<bool>(addEffectResult.getProperty("ok",{})),
        addEffectResult.getProperty("error",{}).toString().toRawUTF8());
    const auto libraryKey=static_cast<std::uint64_t>(static_cast<juce::int64>(addEffectResult.getProperty("key",{})));
    hostedCheck(gainCreated.load()==0&&gainLive.load()==0,"chain library add creates no instance");
    const auto mixerBefore= juce::JSON::toString(f.snapshot().getProperty("mixer",{}));
    const auto chainBefore= juce::JSON::toString(chainOf(f));
    auto rejectChain=[&](const juce::String& order,int mode,const char* needle,const char* why){
        const auto reply=chainEdit(f,order,mode);
        hostedCheck(!static_cast<bool>(reply.getProperty("ok",true))
            &&reply.getProperty("error",{}).toString().containsIgnoreCase(needle),why);
        hostedCheck(gainCreated.load()==0&&gainLive.load()==0,
            "rejected chain edit loads no hosted effect");
        hostedCheck(juce::JSON::toString(f.snapshot().getProperty("mixer",{}))==mixerBefore
            &&juce::JSON::toString(chainOf(f))==chainBefore,
            "rejected chain edit leaves native and hosted chains unchanged");
    };
    rejectChain("Q[C1",0,"unclosed","malformed bracket chain rejected");
    rejectChain("[NOPE]",0,"Unknown","unknown bracket alias rejected");
    rejectChain("[C1]",1,"expiration","hosted bracket chain requires expiry envelope");
    rejectChain("[C1]",2,"expired","expired bracket chain rejected");
    rejectChain("[C1]",3,"generation","stale-generation bracket chain rejected");
    rejectChain("Q[C1]QQQQQQQQQQQ",0,"eleven","over-capacity bracket native chain rejected");
    auto okChain=chainEdit(f,"Q[C1]C[C1]",0);
    hostedCheck(static_cast<bool>(okChain.getProperty("ok",{})),
        okChain.getProperty("error",{}).toString().toRawUTF8());
    hostedCheck(gainCreated.load()==2&&gainLive.load()==2,
        "duplicate occurrences create independent hosted instances");
    auto chain=chainOf(f);
    hostedCheck(static_cast<int>(chain.getProperty("count",{}))==2
        &&chain.getProperty("order",{}).toString()=="Q[C1]C[C1]",
        "duplicate chain order and placement count persisted");
    auto hostList=placements(f);
    hostedCheck(hostList.size()==2,
        "duplicate chain exposes two placements");
    const std::int64_t idA=static_cast<juce::int64>(hostList[0].getProperty("placementId",{}));
    const std::int64_t idB=static_cast<juce::int64>(hostList[1].getProperty("placementId",{}));
    hostedCheck(idA>0&&idB>0&&idA!=idB,"duplicate occurrences have distinct durable placement IDs");
    hostedCheck(hostList[0].getProperty("status",{}).toString()=="ready"
        &&hostList[1].getProperty("status",{}).toString()=="ready"
        &&!static_cast<bool>(hostList[0].getProperty("bypass",true))
        &&!static_cast<bool>(hostList[1].getProperty("bypass",true)),
        "duplicate hosted placements start independent and ready");
    auto driveReply=configureCompressor(f,1);
    hostedCheck(static_cast<bool>(driveReply.getProperty("ok",{})),
        driveReply.getProperty("error",{}).toString().toRawUTF8());
    auto setA=setState(f,idA,2.0f,2.0f);
    auto setB=setState(f,idB,0.25f,0.25f);
    hostedCheck(static_cast<bool>(setA.getProperty("ok",{}))&&static_cast<bool>(setB.getProperty("ok",{})),
        "per-placement opaque states accepted");
    f.pump(8192,0.8f,-0.4f);
    hostedCheck(stateOf(f,idA)==gainBase64(2.0f,2.0f)
        &&stateOf(f,idB)==gainBase64(0.25f,0.25f),
        "duplicate placements retain independent opaque state");
    const float orderedLeft=f.audio.getSample(0,block-1),orderedRight=f.audio.getSample(1,block-1);
    hostedCheck(std::isfinite(orderedLeft)&&std::isfinite(orderedRight)
        &&(std::abs(orderedLeft)>1e-5f||std::abs(orderedRight)>1e-5f),
        "duplicate hosted chain produces nonzero PCM");
    // Bypass preserves state and is independently per placement.
    const auto bypassA=hostedAction(f,"bypass",[&](juce::DynamicObject& o){
        o.setProperty("placementId",static_cast<juce::int64>(idA));o.setProperty("bypass",true);
    });
    hostedCheck(static_cast<bool>(bypassA.getProperty("ok",{})),"per-placement bypass accepted");
    f.pump(8192,0.8f,-0.4f);
    hostedCheck(stateOf(f,idA)==gainBase64(2.0f,2.0f)
        &&stateOf(f,idB)==gainBase64(0.25f,0.25f),
        "bypass preserves per-placement opaque state");
    auto bypassState=placements(f);
    hostedCheck(bypassState.size()==2
        &&static_cast<bool>(bypassState[0].getProperty("bypass",{}))
        &&!static_cast<bool>(bypassState[1].getProperty("bypass",{})),
        "bypass targets one duplicate independently");
    const float bypassedLeft=f.audio.getSample(0,block-1);
    hostedCheck(std::abs(bypassedLeft-orderedLeft)>1e-5f,
        "bypass changes processed PCM of only the targeted duplicate");
    hostedCheck(static_cast<bool>(hostedAction(f,"bypass",[&](juce::DynamicObject& o){
        o.setProperty("placementId",static_cast<juce::int64>(idA));o.setProperty("bypass",false);
    }).getProperty("ok",{})),"per-placement unbypass accepted");
    f.pump(8192,0.8f,-0.4f);
    hostedCheck(std::abs(f.audio.getSample(0,block-1)-orderedLeft)<1e-5f
        &&std::abs(f.audio.getSample(1,block-1)-orderedRight)<1e-5f,
        "unbypass resumes state-preserving processed audio");
    // Reorder preserves both durable IDs and their independent state.
    auto reorder=chainEdit(f,"C[C1][C1]",0);
    hostedCheck(static_cast<bool>(reorder.getProperty("ok",{})),
        reorder.getProperty("error",{}).toString().toRawUTF8());
    f.pump(8192,0.8f,-0.4f);
    chain=chainOf(f);
    hostedCheck(chain.getProperty("order",{}).toString()=="C[C1][C1]"
        &&stateOf(f,idA)==gainBase64(2.0f,2.0f)
        &&stateOf(f,idB)==gainBase64(0.25f,0.25f),
        "reordering duplicate placements keeps IDs and independent state");
    auto reordered=placements(f);
    hostedCheck(reordered.size()==2
        &&static_cast<juce::int64>(reordered[0].getProperty("placementId",{}))==idA
        &&static_cast<juce::int64>(reordered[1].getProperty("placementId",{}))==idB,
        "duplicate placement order and IDs preserved across reorder");
    const float reorderedLeft=f.audio.getSample(0,block-1);
    hostedCheck(std::abs(reorderedLeft-orderedLeft)>1e-5f,
        "native/hosted placement order changes actual processed WET PCM");
    // Duplicate removal retires only the removed instance and preserves the retained ID.
    const int destroyedBeforeRemoval=gainDestroyed.load();
    auto removeOne=chainEdit(f,"C[C1]",0);
    hostedCheck(static_cast<bool>(removeOne.getProperty("ok",{})),
        removeOne.getProperty("error",{}).toString().toRawUTF8());
    f.pump(8192,0.8f,-0.4f);
    (void)f.snapshot();
    auto remaining=placements(f);
    hostedCheck(remaining.size()==1
        &&static_cast<juce::int64>(remaining[0].getProperty("placementId",{}))==idA
        &&stateOf(f,idA)==gainBase64(2.0f,2.0f),
        "removing one duplicate keeps the retained placement ID/state");
    hostedCheck(gainLive.load()==1&&gainDestroyed.load()>destroyedBeforeRemoval,
        "removed duplicate instance is retired off audio");
    auto readd=chainEdit(f,"C[C1][C1]",0);
    hostedCheck(static_cast<bool>(readd.getProperty("ok",{})),
        readd.getProperty("error",{}).toString().toRawUTF8());
    f.pump(8192,0.8f,-0.4f);
    auto readded=placements(f);
    hostedCheck(readded.size()==2
        &&static_cast<juce::int64>(readded[0].getProperty("placementId",{}))==idA,
        "retained duplicate keeps its ID after reinsertion");
    const std::int64_t idC=static_cast<juce::int64>(readded[1].getProperty("placementId",{}));
    hostedCheck(idC>idB&&idC!=idA&&idC!=idB,"new duplicate placement allocates a fresh durable ID");
    hostedCheck(stateOf(f,idA)==gainBase64(2.0f,2.0f),
        "reinserted chain preserves retained state and new instance independence");
    // Save presets with order, bindings and opaque state.
    auto saveFull=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","mixer");o.setProperty("action","savePreset");o.setProperty("inputId",0);
        o.setProperty("name","Hosted Full");o.setProperty("generation",
            static_cast<int>(f.snapshot().getProperty("generation",{})));
    });
    hostedCheck(static_cast<bool>(saveFull.getProperty("ok",{})),"hosted full preset saved");
    const int fullPresetId=static_cast<int>(saveFull.getProperty("preset",{}).getProperty("id",{}));
    hostedCheck(static_cast<bool>(saveFull.getProperty("preset",{}).getProperty("hosted",{}))
        &&static_cast<int>(saveFull.getProperty("preset",{}).getProperty("hostedCount",{}))==2,
        "full preset records hosted chain metadata");
    auto saveChain=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","mixer");o.setProperty("action","saveChainPreset");
        o.setProperty("target","input");o.setProperty("inputId",0);o.setProperty("name","Hosted Order");
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
    });
    hostedCheck(static_cast<bool>(saveChain.getProperty("ok",{})),"hosted chain preset saved");
    hostedCheck(saveChain.getProperty("chainPreset",{}).getProperty("order",{}).toString()=="C[C1][C1]"
        &&static_cast<bool>(saveChain.getProperty("chainPreset",{}).getProperty("hosted",{})),
        "chain preset stores bracket order and bindings");
    const int chainPresetId=static_cast<int>(saveChain.getProperty("chainPreset",{}).getProperty("id",{}));
    // Rename keeps existing bindings, IDs and opaque state.
    auto rename=libAction(f,"rename",[&](juce::DynamicObject& o){
        o.setProperty("key",static_cast<juce::int64>(libraryKey));o.setProperty("reference","K1");
    });
    hostedCheck(static_cast<bool>(rename.getProperty("ok",{})),"rename hosted library reference");
    chain=chainOf(f);
    hostedCheck(chain.getProperty("order",{}).toString()=="C[K1][K1]"
        &&stateOf(f,idA)==gainBase64(2.0f,2.0f)
        &&stateOf(f,idC)==gainBase64(0.5f,0.5f),
        "rename updates display alias while preserving bindings and opaque state");
    // Removing hosted placements then recalling chain/full presets restores order/bindings/state.
    hostedCheck(static_cast<bool>(chainEdit(f,"C",0).getProperty("ok",{})),
        "native-only chain edit clears hosted placements");
    f.pump(8192,0.8f,-0.4f);
    hostedCheck(static_cast<int>(chainOf(f).getProperty("count",{}))==0,
        "native-only chain has no hosted placements");
    const auto applyChainNoEnvelope=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","mixer");o.setProperty("action","applyUserChainPreset");
        o.setProperty("inputId",0);o.setProperty("presetId",chainPresetId);
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
    });
    hostedCheck(!static_cast<bool>(applyChainNoEnvelope.getProperty("ok",true)),
        "hosted chain preset recall requires expiry envelope");
    const auto applyChain=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","mixer");o.setProperty("action","applyUserChainPreset");
        o.setProperty("inputId",0);o.setProperty("presetId",chainPresetId);
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
    });
    hostedCheck(static_cast<bool>(applyChain.getProperty("ok",{})),
        applyChain.getProperty("error",{}).toString().toRawUTF8());
    f.pump(8192,0.8f,-0.4f);
    hostedCheck(chainOf(f).getProperty("order",{}).toString()=="C[K1][K1]"
        &&static_cast<int>(chainOf(f).getProperty("count",{}))==2,
        "chain preset recall restores order and library-key bindings after rename");
    const auto chainPlacements=placements(f);
    hostedCheck(chainPlacements.size()==2,"chain preset recall creates two placements");
    const std::int64_t chainIdA=static_cast<juce::int64>(chainPlacements[0].getProperty("placementId",{}));
    const std::int64_t chainIdB=static_cast<juce::int64>(chainPlacements[1].getProperty("placementId",{}));
    hostedCheck(chainIdA>idC&&chainIdB>idC&&chainIdA!=chainIdB,
        "chain preset recall allocates fresh durable placement IDs");
    hostedCheck(stateOf(f,chainIdA)==gainBase64(0.5f,0.5f)
        &&stateOf(f,chainIdB)==gainBase64(0.5f,0.5f),
        "order-only chain preset recall keeps default independent instances");
    // Curated/factory input Chain Presets change native order only: every
    // existing hosted placement keeps its durable ID, reference, opaque state
    // and relative order instead of being cleared as a manual native chain.
    {
        auto applyCuratedChain=[&](const char* name){
            const auto order=aion::musicalPresetOrder(name,aion::MusicalPresetTarget::input);
            const auto orderText=order.text();
            const juce::String text(orderText.data(),static_cast<int>(orderText.size()));
            const auto reply=chainEdit(f,text,0);
            hostedCheck(static_cast<bool>(reply.getProperty("ok",{})),
                (juce::String("curated input chain preset ")+name+": "+reply.getProperty("error",{}).toString()).toRawUTF8());
            const auto snap=chainOf(f);
            const auto appliedOrder=snap.getProperty("order",{}).toString();
            hostedCheck(appliedOrder.startsWith(text)&&appliedOrder.endsWith("[K1][K1]")
                &&static_cast<int>(snap.getProperty("count",{}))==2,
                (juce::String("curated input chain preset ")+name+" preserves hosted order").toRawUTF8());
            const auto list=placements(f);
            hostedCheck(list.size()==2
                &&static_cast<juce::int64>(list[0].getProperty("placementId",{}))==chainIdA
                &&static_cast<juce::int64>(list[1].getProperty("placementId",{}))==chainIdB
                &&list[0].getProperty("reference",{}).toString()=="K1"
                &&list[1].getProperty("reference",{}).toString()=="K1"
                &&stateOf(f,chainIdA)==gainBase64(0.5f,0.5f)
                &&stateOf(f,chainIdB)==gainBase64(0.5f,0.5f),
                (juce::String("curated input chain preset ")+name+" preserves hosted IDs/reference/state").toRawUTF8());
        };
        for(const char* name:{"Vocal Air","Guitar Crunch","Bass Heavy","Dub Echo","Arp Cascade","Ethereal",
                "Drone Void","Drone Grit","Lo-Fi Tape","Industrial Drums","Master Glue"}){
            applyCuratedChain(name);
            f.pump(8192,0.8f,-0.4f);
        }
        hostedCheck(std::abs(f.audio.getSample(0,block-1))>1e-5f||std::abs(f.audio.getSample(1,block-1))>1e-5f,
            "curated input chain preset keeps hosted processing active");
    }
    auto applyFullMissingEnvelope=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","mixer");o.setProperty("action","applyPreset");o.setProperty("inputId",0);
        o.setProperty("presetId",fullPresetId);
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
    });
    hostedCheck(!static_cast<bool>(applyFullMissingEnvelope.getProperty("ok",true)),
        "hosted full preset recall requires expiry envelope");
    auto applyFull=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","mixer");o.setProperty("action","applyPreset");o.setProperty("inputId",0);
        o.setProperty("presetId",fullPresetId);
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
    });
    hostedCheck(static_cast<bool>(applyFull.getProperty("ok",{})),
        applyFull.getProperty("error",{}).toString().toRawUTF8());
    f.pump(8192,0.8f,-0.4f);
    hostedCheck(chainOf(f).getProperty("order",{}).toString()=="C[K1][K1]"
        &&static_cast<int>(chainOf(f).getProperty("count",{}))==2,
        "full preset recall restores hosted order and library-key bindings");
    {
        const auto restored=placements(f);
        hostedCheck(restored.size()==2,"full preset recall restores two hosted placements");
        const std::int64_t fullIdA=static_cast<juce::int64>(restored[0].getProperty("placementId",{}));
        const std::int64_t fullIdB=static_cast<juce::int64>(restored[1].getProperty("placementId",{}));
        hostedCheck(fullIdA>chainIdB&&fullIdB>fullIdA,
            "full preset recall allocates fresh durable IDs");
        hostedCheck(stateOf(f,fullIdA)==gainBase64(2.0f,2.0f)
            &&stateOf(f,fullIdB)==gainBase64(0.5f,0.5f),
            "full preset recall restores per-placement opaque state");
        const auto fullSnapshot=f.snapshot();
        hostedCheck(fullSnapshot.getProperty("hostedEffectChain",{}).getProperty("count",{}).isInt()
            &&static_cast<int>(fullSnapshot.getProperty("hostedEffectChain",{}).getProperty("count",{}))==2,
            "hosted chain snapshot reports restored placements");
    }
    f.pump(8192,0.8f,-0.4f);
    const float fullPcmLeft=f.audio.getSample(0,block-1);
    const float fullPcmRight=f.audio.getSample(1,block-1);
    // DRY/WET taps and fader/pan ordering with multiple hosted placements.
    {
        const auto path=f.historyRoot.getChildFile("hosted-chain-take.wav");
        const auto run=runProcessorMaster(f,512,0.8f,-0.4f,path);
        hostedCheck(run.takeLeft.size()==512&&run.monitorLeft.size()==512,
            "multi hosted chain master take captured");
        auto decodeStem=[&](const juce::File& file){
            const auto bytes=readMasterFile(file);
            aion::WavData data;
            masterCheck(aion::decodeWavProjectFloat32(
                std::span<const std::uint8_t>(bytes.data(),bytes.size()),
                48000.0,512u,data)==aion::WavDecodeStatus::ok,"multi hosted chain stem decode");
            return data;
        };
        const auto dry=decodeStem(path.getParentDirectory().getChildFile(
            path.getFileNameWithoutExtension()+".input0-dry.wav"));
        const auto wet=decodeStem(path.getParentDirectory().getChildFile(
            path.getFileNameWithoutExtension()+".input0-wet.wav"));
        hostedCheck(dry.left.size()==512&&wet.left.size()==512,"multi hosted chain stems sized");
        double energy=0;
        for(int i=0;i<512;++i){
            const auto index=static_cast<std::size_t>(i);
            hostedCheck(std::abs(dry.left[index]-0.8f)<1e-6f
                &&std::abs(dry.right[index]+0.4f)<1e-6f,
                "multi hosted chain DRY stays unprocessed raw input");
            hostedCheck(std::abs(wet.left[index]*0.5f-run.takeLeft[index])<1e-5f
                &&std::abs(wet.right[index]*0.5f-run.takeRight[index])<1e-5f,
                "multi hosted chain WET applies before fader/pan/master");
            energy+=std::abs(static_cast<double>(wet.left[index]))
                +std::abs(static_cast<double>(wet.right[index]));
        }
        hostedCheck(energy>1e-3,"multi hosted chain WET contains processed signal");
    }
    // Exact native/hosted order proof at 64/128 using a nonlinear native stage.
    {
        auto makeOrderFixture=[&](const juce::String& order,float fader,float inputL,float inputR,bool addHosted){
            auto fixture=std::make_unique<MixerFixture>(block);
            installGainFactory(*fixture->p);
            fixture->setParameter("masterGain",1.0);
            fixture->setParameter("inputMonitor",1.0);
            const auto strip=fixture->mixerSet([&](juce::DynamicObject& o){
                o.setProperty("trim",0.5);o.setProperty("fader",fader);o.setProperty("pan",5.0);
                o.setProperty("mute",false);o.setProperty("solo",false);
            });
            hostedCheck(static_cast<bool>(strip.getProperty("ok",{})),"order fixture strip");
            fixture->pump(block,0,0);
            if(addHosted){
                const auto added=addC1(*fixture,"C1");
                hostedCheck(static_cast<bool>(added.getProperty("ok",{})),
                    added.getProperty("error",{}).toString().toRawUTF8());
            }
            const auto chained=chainEdit(*fixture,order,0);
            hostedCheck(static_cast<bool>(chained.getProperty("ok",{})),
                chained.getProperty("error",{}).toString().toRawUTF8());
            hostedCheck(static_cast<bool>(configureCompressor(*fixture,0).getProperty("ok",{})),
                "order fixture compressor admitted");
            if(addHosted){
                const auto list=placements(*fixture);
                hostedCheck(list.size()==1,"order fixture one hosted placement");
                const std::int64_t id=static_cast<juce::int64>(list[0].getProperty("placementId",{}));
                hostedCheck(static_cast<bool>(setState(*fixture,id,2.0f,2.0f).getProperty("ok",{})),
                    "order fixture hosted gain state admitted");
            }
            fixture->pump(8192,inputL,inputR);
            return fixture;
        };
        // Hosted gain before native compressor equals native-only compression of 2x input.
        auto before=makeOrderFixture("[C1]C",0.5f,0.8f,-0.4f,true);
        auto beforeRef=makeOrderFixture("C",0.5f,1.6f,-0.8f,false);
        hostedCheck(std::abs(before->audio.getSample(0,block-1)-beforeRef->audio.getSample(0,block-1))<1e-5f
            &&std::abs(before->audio.getSample(1,block-1)-beforeRef->audio.getSample(1,block-1))<1e-5f,
            "hosted placement before native effect matches pre-gained native reference");
        // Hosted gain after native compressor equals native-only compression then fader x2.
        auto after=makeOrderFixture("C[C1]",0.5f,0.8f,-0.4f,true);
        auto afterRef=makeOrderFixture("C",1.0f,0.8f,-0.4f,false);
        hostedCheck(std::abs(after->audio.getSample(0,block-1)-afterRef->audio.getSample(0,block-1))<1e-5f
            &&std::abs(after->audio.getSample(1,block-1)-afterRef->audio.getSample(1,block-1))<1e-5f,
            "hosted placement after native effect matches post-native reference");
        hostedCheck(std::abs(before->audio.getSample(0,block-1)-after->audio.getSample(0,block-1))>1e-4f,
            "hosted placement position around the native effect is audible in PCM");
    }
    // Callback ownership: active multi-placement chain allocates/frees nothing.
    {
        const auto before=operations;watching=true;
        f.process(0.8f,-0.4f);
        watching=false;
        hostedCheck(operations==before,"multi hosted chain callback zero allocation/free");
    }
    // Exact host-state persistence, missing-plugin retention and recovery.
    juce::MemoryBlock savedState;
    f.p->getStateInformation(savedState);
    auto savedXml=f.p->getXmlFromBinary(savedState.getData(),static_cast<int>(savedState.getSize()));
    masterCheck(savedXml!=nullptr,"hosted chain saved XML");
    auto* savedChainXml=savedXml?savedXml->getChildByName("HostedEffectChain"):nullptr;
    auto* savedMixerXml=savedXml?savedXml->getChildByName("MixerState"):nullptr;
    auto* savedLibraryXml=savedMixerXml?savedMixerXml->getChildByName("InputFxLibrary"):nullptr;
    masterCheck(savedChainXml!=nullptr&&savedChainXml->getIntAttribute("version")==1
        &&savedMixerXml->getIntAttribute("version")==3
        &&savedLibraryXml!=nullptr&&savedLibraryXml->getStringAttribute("version")=="3",
        "hosted chain persists ordered state with legacy mixer/library versions upgraded");
    auto savedPlacements=placements(f);
    const std::int64_t savedFirstId=static_cast<juce::int64>(savedPlacements[0].getProperty("placementId",{}));
    const std::int64_t savedSecondId=static_cast<juce::int64>(savedPlacements[1].getProperty("placementId",{}));
    {
        MixerFixture missing(block);
        missing.p->setStateInformation(savedState.getData(),static_cast<int>(savedState.getSize()));
        missing.pump(8192,0.8f,-0.4f);
        const auto missingChain=chainOf(missing);
        hostedCheck(missingChain.getProperty("order",{}).toString()=="C[K1][K1]"
            &&static_cast<int>(missingChain.getProperty("count",{}))==2,
            "missing-plugin restore retains chain order/count");
        const auto missingList=placements(missing);
        hostedCheck(missingList.size()==2
            &&static_cast<juce::int64>(missingList[0].getProperty("placementId",{}))==savedFirstId
            &&static_cast<juce::int64>(missingList[1].getProperty("placementId",{}))==savedSecondId
            &&missingList[0].getProperty("status",{}).toString()=="missing"
            &&missingList[1].getProperty("status",{}).toString()=="missing"
            &&stateOf(missing,savedFirstId)==gainBase64(2.0f,2.0f)
            &&stateOf(missing,savedSecondId)==gainBase64(0.5f,0.5f),
            "missing-plugin restore retains durable IDs, order and opaque state");
        // Native-only reference: missing hosted slots are transparent on WET.
        MixerFixture nativeOnly(block);
        installGainFactory(*nativeOnly.p);
        nativeOnly.setParameter("masterGain",1.0);
        nativeOnly.setParameter("inputMonitor",1.0);
        setStrip(nativeOnly);
        hostedCheck(static_cast<bool>(chainEdit(nativeOnly,"C",0).getProperty("ok",{})),
            "native-only reference chain admitted");
        hostedCheck(static_cast<bool>(configureCompressor(nativeOnly,0).getProperty("ok",{})),
            "native-only reference compressor admitted");
        nativeOnly.pump(8192,0.8f,-0.4f);
        hostedCheck(std::abs(missing.audio.getSample(0,block-1)-nativeOnly.audio.getSample(0,block-1))<1e-5f
            &&std::abs(missing.audio.getSample(1,block-1)-nativeOnly.audio.getSample(1,block-1))<1e-5f,
            "missing hosted placements leave the native/DRY-direct WET path unchanged");
        installGainFactory(*missing.p);
        missing.p->setStateInformation(savedState.getData(),static_cast<int>(savedState.getSize()));
        missing.pump(8192,0.8f,-0.4f);
        const auto readyList=placements(missing);
        hostedCheck(readyList.size()==2
            &&readyList[0].getProperty("status",{}).toString()=="ready"
            &&readyList[1].getProperty("status",{}).toString()=="ready"
            &&std::abs(missing.audio.getSample(0,block-1)-fullPcmLeft)<1e-5f
            &&std::abs(missing.audio.getSample(1,block-1)-fullPcmRight)<1e-5f,
            "missing hosted placements recover with exact state/audio when available");
    }
    // Project archive open restores durable IDs, order, bindings and opaque state.
    const auto chainProjectRoot=f.historyRoot.getChildFile("hosted-chain-project");
    masterCheck(chainProjectRoot.createDirectory().wasOk(),"hosted chain project dir");
    const auto chainArchive=chainProjectRoot.getChildFile("hosted-chain.aionp");
    {
        const auto& projectRoot=chainProjectRoot;
        const auto& archive=chainArchive;
        auto save=f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","project");o.setProperty("action","save");
            o.setProperty("path",archive.getFullPathName());
            o.setProperty("overwrite",false);o.setProperty("projectName","Hosted Chain Project");
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        });
        masterCheck(static_cast<bool>(save.getProperty("ok",{})),
            save.getProperty("error",{}).toString().toRawUTF8());
        const auto saveWanted=static_cast<int>(save.getProperty("requestId",{}));
        auto snapshot=f.snapshot();
        for(unsigned n=0;n<20000;++n){
            f.p->processBlock(f.flush,f.midi);f.midi.clear();
            snapshot=f.snapshot();
            if(static_cast<int>(snapshot.getProperty("projectSaveRequest",{}))==saveWanted
                &&!static_cast<bool>(snapshot.getProperty("projectSaveBusy",true)))break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(snapshot.getProperty("projectSaveState",{}).toString()=="saved",
            "hosted chain project archive saved");
        auto restored=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,
            projectRoot.getChildFile("chain-restore-recent.json"),
            projectRoot.getChildFile("chain-restore-recovery"));
        restored->setPlayConfigDetails(2,2,48000,block);
        restored->prepareToPlay(48000,block);
        installGainFactory(*restored);
        juce::AudioBuffer<float> pcm(2,block);juce::MidiBuffer midi;
        auto pumpProcessor=[&](float left,float right){
            for(int i=0;i<block;++i){pcm.setSample(0,i,left);pcm.setSample(1,i,right);}
            restored->processBlock(pcm,midi);midi.clear();
        };
        for(int n=0;n<80;++n)pumpProcessor(0.8f,-0.4f);
        auto openRequest=juce::JSON::parse(R"({"operation":"project","action":"open"})");
        openRequest.getDynamicObject()->setProperty("path",archive.getFullPathName());
        const auto reply=restored->request({openRequest});
        const int wanted=static_cast<int>(reply.getProperty("requestId",{}));
        juce::var opened;
        for(unsigned n=0;n<20000;++n){
            pumpProcessor(0.8f,-0.4f);
            opened=restored->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
            if(static_cast<int>(opened.getProperty("projectOpenRequest",{}))==wanted
                &&!static_cast<bool>(opened.getProperty("projectOpenBusy",true)))break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(opened.getProperty("projectOpenState",{}).toString()=="opened",
            (juce::String("hosted chain project open: ")
                +opened.getProperty("projectOpenStatus",{}).toString()).toRawUTF8());
        const auto openedChain=opened.getProperty("hostedEffectChain",{});
        hostedCheck(openedChain.getProperty("order",{}).toString()=="C[K1][K1]"
            &&static_cast<int>(openedChain.getProperty("count",{}))==2,
            "project open restores hosted chain order/count");
        const auto openedPlacements=openedChain.getProperty("placements",{}).getArray();
        hostedCheck(openedPlacements&&openedPlacements->size()==2
            &&openedPlacements->getUnchecked(0).getProperty("status",{}).toString()=="ready"
            &&openedPlacements->getUnchecked(1).getProperty("status",{}).toString()=="ready"
            &&static_cast<juce::int64>(openedPlacements->getUnchecked(0).getProperty("placementId",{}))==savedFirstId
            &&static_cast<juce::int64>(openedPlacements->getUnchecked(1).getProperty("placementId",{}))==savedSecondId,
            "project open preserves durable placement IDs and ready status");
        for(int n=0;n<16384/block;++n)pumpProcessor(0.8f,-0.4f);
        hostedCheck(std::abs(pcm.getSample(0,block-1)-fullPcmLeft)<1e-4f
            &&std::abs(pcm.getSample(1,block-1)-fullPcmRight)<1e-4f,
            "project open restores hosted chain opaque state audio");
        restored.reset();
    }
    // Failed configureMixer rollback keeps an earlier accepted, not-yet-adopted
    // pending runtime instead of deleting it with the refused newer epoch.
    {
        MixerFixture rollback(block);
        installGainFactory(*rollback.p);
        rollback.setParameter("masterGain",1.0);
        rollback.setParameter("inputMonitor",1.0);
        setStrip(rollback);
        rollback.pump(8192,0.0f,0.0f);
        const auto added=addC1(rollback,"R1");
        hostedCheck(static_cast<bool>(added.getProperty("ok",{})),
            added.getProperty("error",{}).toString().toRawUTF8());
        const auto committed=chainEdit(rollback,"[R1]",0);
        hostedCheck(static_cast<bool>(committed.getProperty("ok",{})),
            committed.getProperty("error",{}).toString().toRawUTF8());
        rollback.p->injectNextHostedChainConfigureFailureForTest();
        const auto refused=chainEdit(rollback,"C",0);
        hostedCheck(!static_cast<bool>(refused.getProperty("ok",true))
            &&refused.getProperty("error",{}).toString().containsIgnoreCase("configuration"),
            "injected configureMixer refusal rejects the newer hosted chain epoch");
        hostedCheck(chainOf(rollback).getProperty("order",{}).toString()=="[R1]"
            &&static_cast<int>(chainOf(rollback).getProperty("count",{}))==1,
            "failed configure rollback preserves the accepted hosted chain metadata");
        rollback.pump(8192,0.8f,-0.4f);
        const float left=rollback.audio.getSample(0,block-1);
        const float right=rollback.audio.getSample(1,block-1);
        hostedCheck(std::abs(left-0.1f)<1e-4f&&std::abs(right+0.05f)<1e-4f,
            "failed configure rollback preserves the earlier accepted pending hosted runtime audio");
    }
    // Project-open abort after effect publication rolls back only the staged
    // publication and keeps the earlier accepted pending runtime alive.
    {
        MixerFixture aborted(block);
        installGainFactory(*aborted.p);
        aborted.setParameter("masterGain",1.0);
        aborted.setParameter("inputMonitor",1.0);
        setStrip(aborted);
        aborted.pump(8192,0.0f,0.0f);
        AionHostedInstrumentTestAccess::setHostedChainEpochCounter(*aborted.p,50);
        hostedCheck(AionHostedInstrumentTestAccess::publishPendingRuntime(*aborted.p,
            HostedGainEffectPlugin::identity,50),
            "project abort fixture has an earlier accepted pending runtime");
        aborted.p->injectProjectOpenFailureForTest(
            AionProcessor::ProjectOpenInjectedFailure::publication);
        auto openRequest=juce::JSON::parse(R"({"operation":"project","action":"open"})");
        openRequest.getDynamicObject()->setProperty("path",chainArchive.getFullPathName());
        const auto reply=aborted.p->request({openRequest});
        const int wanted=static_cast<int>(reply.getProperty("requestId",{}));
        juce::var opened;
        for(unsigned n=0;n<20000;++n){
            aborted.p->processBlock(aborted.flush,aborted.midi);aborted.midi.clear();
            opened=aborted.snapshot();
            if(static_cast<int>(opened.getProperty("projectOpenRequest",{}))==wanted
                &&!static_cast<bool>(opened.getProperty("projectOpenBusy",true)))break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        hostedCheck(opened.getProperty("projectOpenState",{}).toString()=="failed"
            &&opened.getProperty("projectOpenStatus",{}).toString().containsIgnoreCase("publication"),
            "project abort fixture reaches the injected post-publication failure");
        hostedCheck(AionHostedInstrumentTestAccess::slotHasPendingEpoch(*aborted.p,0,50),
            "project abort rollback preserves the earlier accepted pending runtime");
    }
    // Hosted-state publication failure rolls back staged restorations without
    // discarding the earlier accepted pending runtime.
    {
        MixerFixture stateRollback(block);
        installGainFactory(*stateRollback.p);
        stateRollback.pump(block,0.0f,0.0f);
        AionHostedInstrumentTestAccess::setHostedChainEpochCounter(*stateRollback.p,60);
        hostedCheck(AionHostedInstrumentTestAccess::publishPendingRuntime(*stateRollback.p,
            HostedGainEffectPlugin::identity,60),
            "state rollback fixture has an earlier accepted pending runtime");
        stateRollback.p->injectNextHostedStatePublicationFailureForTest();
        stateRollback.p->setStateInformation(savedState.getData(),static_cast<int>(savedState.getSize()));
        hostedCheck(AionHostedInstrumentTestAccess::slotHasPendingEpoch(*stateRollback.p,0,60),
            "failed hosted state publication preserves the earlier accepted pending runtime");
        hostedCheck(chainOf(stateRollback).getProperty("order",{}).toString().isEmpty()
            &&static_cast<int>(chainOf(stateRollback).getProperty("count",{}))==0,
            "failed hosted state publication leaves live hosted chain metadata unchanged");
    }
    // Clearing a native slot while a hosted chain remains ordered keeps draining
    // the native tail instead of freezing its runtime state.
    {
        MixerFixture tailFixture(block);
        installGainFactory(*tailFixture.p);
        tailFixture.setParameter("masterGain",1.0);
        tailFixture.setParameter("inputMonitor",1.0);
        const auto stripReply=tailFixture.mixerSet([](juce::DynamicObject& o){
            o.setProperty("trim",1.0);o.setProperty("fader",1.0);o.setProperty("pan",5.0);
            o.setProperty("mute",false);o.setProperty("solo",false);
        });
        hostedCheck(static_cast<bool>(stripReply.getProperty("ok",{})),"tail fixture strip settings");
        tailFixture.pump(block,0.0f,0.0f);
        const auto delayReply=tailFixture.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action","fx");o.setProperty("inputId",0);
            o.setProperty("slot",0);
            o.setProperty("generation",static_cast<int>(tailFixture.snapshot().getProperty("generation",{})));
            o.setProperty("backend","native:delay");o.setProperty("enabled",true);
            auto* values=new juce::DynamicObject();
            values->setProperty("time",0.01);values->setProperty("repetitions",4);
            values->setProperty("damp",20000.0);values->setProperty("mix",1.0);
            values->setProperty("panSpeed",0.0);values->setProperty("panDepth",0.0);
            values->setProperty("sync",0.0);
            o.setProperty("parameters",juce::var(values));
        });
        hostedCheck(static_cast<bool>(delayReply.getProperty("ok",{})),
            delayReply.getProperty("error",{}).toString().toRawUTF8());
        const auto addTail=addC1(tailFixture,"T1");
        hostedCheck(static_cast<bool>(addTail.getProperty("ok",{})),
            addTail.getProperty("error",{}).toString().toRawUTF8());
        const auto tailChain=chainEdit(tailFixture,"D[T1]",0);
        hostedCheck(static_cast<bool>(tailChain.getProperty("ok",{})),
            tailChain.getProperty("error",{}).toString().toRawUTF8());
        tailFixture.pump(8192,0.0f,0.0f);
        const auto tailPlacements=placements(tailFixture);
        hostedCheck(tailPlacements.size()==1,"tail fixture hosted placement created");
        const std::int64_t tailId=static_cast<juce::int64>(tailPlacements[0].getProperty("placementId",{}));
        hostedCheck(static_cast<bool>(setState(tailFixture,tailId,1.0f,1.0f).getProperty("ok",{})),
            "tail fixture hosted gain state admitted");
        tailFixture.pump(8192,0.0f,0.0f);
        tailFixture.process(1.0f,1.0f);
        const auto clearDelay=tailFixture.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action","fx");o.setProperty("inputId",0);
            o.setProperty("slot",0);
            o.setProperty("generation",static_cast<int>(tailFixture.snapshot().getProperty("generation",{})));
            o.setProperty("backend","empty");
        });
        hostedCheck(static_cast<bool>(clearDelay.getProperty("ok",{})),
            clearDelay.getProperty("error",{}).toString().toRawUTF8());
        float maxTail=0.0f,lastTail=0.0f;
        bool sawTail=false;
        const int totalFrames=8192;
        for(int n=0;n<totalFrames;n+=block){
            tailFixture.process(0.0f,0.0f);
            for(int i=0;i<block;++i){
                const float value=std::abs(tailFixture.audio.getSample(0,i));
                if(value>1e-5f)sawTail=true;
                maxTail=std::max(maxTail,value);
                if(n>=totalFrames-block*2)lastTail=std::max(lastTail,value);
            }
        }
        hostedCheck(sawTail&&maxTail>1e-4f,
            "clearing a native delay while hosted chain stays ordered keeps its tail audible");
        hostedCheck(lastTail<1e-4f&&std::isfinite(maxTail),
            "cleared native delay tail settles instead of freezing or leaking");
        tailFixture.pump(4096,0.0f,0.0f);
        const auto reverbReply=tailFixture.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action","fx");o.setProperty("inputId",0);
            o.setProperty("slot",0);
            o.setProperty("generation",static_cast<int>(tailFixture.snapshot().getProperty("generation",{})));
            o.setProperty("backend","native:reverb");o.setProperty("enabled",true);
            auto* values=new juce::DynamicObject();
            values->setProperty("volume",1.0);values->setProperty("mix",1.0);
            values->setProperty("duration",0.1);values->setProperty("decay",0.1);
            values->setProperty("damp",20000.0);values->setProperty("predelay",0.0);
            o.setProperty("parameters",juce::var(values));
        });
        hostedCheck(static_cast<bool>(reverbReply.getProperty("ok",{})),
            reverbReply.getProperty("error",{}).toString().toRawUTF8());
        tailFixture.pump(2048,0.0f,0.0f);
        tailFixture.process(1.0f,1.0f);
        const auto clearReverb=tailFixture.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action","fx");o.setProperty("inputId",0);
            o.setProperty("slot",0);
            o.setProperty("generation",static_cast<int>(tailFixture.snapshot().getProperty("generation",{})));
            o.setProperty("backend","empty");
        });
        hostedCheck(static_cast<bool>(clearReverb.getProperty("ok",{})),
            clearReverb.getProperty("error",{}).toString().toRawUTF8());
        float reverbTail=0.0f;
        for(int n=0;n<8192;n+=block){
            tailFixture.process(0.0f,0.0f);
            for(int i=0;i<block;++i)
                reverbTail=std::max(reverbTail,std::abs(tailFixture.audio.getSample(0,i)));
        }
        hostedCheck(reverbTail>1e-5f&&std::isfinite(reverbTail),
            "clearing a native reverb while hosted chain stays ordered drains its tail");
    }
    // Hosted effect panic: audio callback detaches both active runtimes and
    // fails closed; the message owner performs the plugin reset off-audio and
    // republishes the same placements with IDs/references/state intact.
    {
        MixerFixture panicFixture(block);
        installGainFactory(*panicFixture.p);
        panicFixture.setParameter("masterGain",1.0);
        panicFixture.setParameter("inputMonitor",1.0);
        const auto strip=panicFixture.mixerSet([](juce::DynamicObject& o){
            o.setProperty("trim",0.5);o.setProperty("fader",0.5);o.setProperty("pan",5.0);
            o.setProperty("mute",false);o.setProperty("solo",false);
        });
        hostedCheck(static_cast<bool>(strip.getProperty("ok",{})),"hosted panic strip settings");
        panicFixture.pump(block,0.8f,-0.4f);
        const auto added=addC1(panicFixture,"P1");
        hostedCheck(static_cast<bool>(added.getProperty("ok",{})),
            added.getProperty("error",{}).toString().toRawUTF8());
        const auto chainReply=chainEdit(panicFixture,"[P1][P1]",0);
        hostedCheck(static_cast<bool>(chainReply.getProperty("ok",{})),
            chainReply.getProperty("error",{}).toString().toRawUTF8());
        panicFixture.pump(8192,0.8f,-0.4f);
        const auto panicPlacements=placements(panicFixture);
        hostedCheck(panicPlacements.size()==2,"hosted panic fixture has two placements");
        const auto panicIdA=static_cast<juce::int64>(panicPlacements[0].getProperty("placementId",{}));
        const auto panicIdB=static_cast<juce::int64>(panicPlacements[1].getProperty("placementId",{}));
        hostedCheck(static_cast<bool>(setState(panicFixture,panicIdA,1.5f,1.5f).getProperty("ok",{}))
            &&static_cast<bool>(setState(panicFixture,panicIdB,0.25f,0.25f).getProperty("ok",{})),
            "hosted panic fixture states admitted");
        panicFixture.pump(8192,0.8f,-0.4f);
        const int resetsBefore=gainResets.load();
        const auto panicReply=panicFixture.call([](juce::DynamicObject& o){
            o.setProperty("operation","panic");
        });
        hostedCheck(static_cast<bool>(panicReply.getProperty("ok",{}))
            &&static_cast<bool>(panicReply.getProperty("panic",{})),
            "hosted effect panic admitted");
        panicFixture.process(0.8f,-0.4f);
        hostedCheck(gainResets.load()==resetsBefore,
            "hosted effect panic does not call plugin reset on the audio callback");
        const auto afterPanic=panicFixture.snapshot();
        hostedCheck(gainResets.load()==resetsBefore+2,
            "hosted effect panic resets both active plugin instances on the message owner");
        const auto afterChain=afterPanic.getProperty("hostedEffectChain",{});
        const auto afterPlacements=placements(panicFixture);
        hostedCheck(afterChain.getProperty("order",{}).toString()=="[P1][P1]"
            &&static_cast<int>(afterChain.getProperty("count",{}))==2
            &&afterPlacements.size()==2
            &&static_cast<juce::int64>(afterPlacements[0].getProperty("placementId",{}))==panicIdA
            &&static_cast<juce::int64>(afterPlacements[1].getProperty("placementId",{}))==panicIdB
            &&afterPlacements[0].getProperty("reference",{}).toString()=="P1"
            &&afterPlacements[1].getProperty("reference",{}).toString()=="P1"
            &&stateOf(panicFixture,panicIdA)==gainBase64(1.5f,1.5f)
            &&stateOf(panicFixture,panicIdB)==gainBase64(0.25f,0.25f),
            "hosted effect panic preserves placement IDs/references/state/order");
        panicFixture.pump(16384,0.8f,-0.4f);
        hostedCheck(std::abs(panicFixture.audio.getSample(0,block-1))>1e-5f
            &&std::isfinite(panicFixture.audio.getSample(1,block-1)),
            "hosted effect chain resumes processing after panic reset");
    }
    std::cout<<"PASS: InputId 0 ordered multi-placement hosted chain, durable IDs, presets, missing retention and project restore at "<<block<<'\n';
    return 0;
}
namespace hosted_fixture {
struct HostedImpulseTake {
    std::vector<float> monitorLeft,monitorRight,takeLeft,takeRight,dryLeft,dryRight,wetLeft,wetRight;
};
HostedImpulseTake runHostedImpulseMaster(MixerFixture& f,int frames,const std::vector<float>& stimulusLeft,
        const std::vector<float>& stimulusRight,const juce::File& path,double sampleRate=48000.0){
    hostedCheck(stimulusLeft.size()==static_cast<std::size_t>(frames)
        &&stimulusRight.size()==static_cast<std::size_t>(frames),"hosted impulse stimulus sized");
    auto stateOf=[&](const juce::var& value){return value.getProperty("masterRecordState",{}).toString();};
    auto waitState=[&](const char* wanted,const char* why){
        juce::var observed;
        for(unsigned n=0;n<20000;++n){
            f.p->processBlock(f.flush,f.midi);f.midi.clear();
            observed=f.snapshot();
            if(stateOf(observed)==wanted)return observed;
            if(stateOf(observed)=="failed"&&juce::String(wanted)!="failed")
                hostedCheck(false,(juce::String(why)+": ").toRawUTF8());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        hostedCheck(false,why);return observed;
    };
    auto reply=f.call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",path.getFullPathName());
        object.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
    });
    hostedCheck(static_cast<bool>(reply.getProperty("ok",{})),
        reply.getProperty("error",{}).toString().toRawUTF8());
    waitState("recording","hosted impulse take recording");
    HostedImpulseTake out;
    out.monitorLeft.reserve(static_cast<std::size_t>(frames));
    out.monitorRight.reserve(static_cast<std::size_t>(frames));
    for(int offset=0;offset<frames;offset+=f.block){
        for(int i=0;i<f.block;++i){
            f.audio.setSample(0,i,stimulusLeft[static_cast<std::size_t>(offset+i)]);
            f.audio.setSample(1,i,stimulusRight[static_cast<std::size_t>(offset+i)]);
        }
        f.p->processBlock(f.audio,f.midi);f.midi.clear();
        for(int i=0;i<f.block;++i){
            out.monitorLeft.push_back(f.audio.getSample(0,i));
            out.monitorRight.push_back(f.audio.getSample(1,i));
        }
    }
    reply=f.call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    hostedCheck(static_cast<bool>(reply.getProperty("ok",{})),"hosted impulse take stop");
    f.p->processBlock(f.flush,f.midi);f.midi.clear();
    waitState("saved","hosted impulse take saved");
    aion::WavData master,dry,wet;
    auto decode=[&](const juce::File& file,aion::WavData& data){
        const auto bytes=readMasterFile(file);
        hostedCheck(aion::decodeWavProjectFloat32(
            std::span<const std::uint8_t>(bytes.data(),bytes.size()),
            sampleRate,static_cast<std::uint32_t>(frames),data)==aion::WavDecodeStatus::ok,
            "hosted impulse WAV decode");
    };
    decode(path,master);
    const auto base=path.getParentDirectory();
    decode(base.getChildFile(path.getFileNameWithoutExtension()+".input0-dry.wav"),dry);
    decode(base.getChildFile(path.getFileNameWithoutExtension()+".input0-wet.wav"),wet);
    hostedCheck(master.left.size()==static_cast<std::size_t>(frames)
        &&static_cast<int>(master.right.size())==frames
        &&static_cast<int>(dry.left.size())==frames
        &&static_cast<int>(wet.left.size())==frames,"hosted impulse take exact frames");
    out.takeLeft=std::move(master.left);out.takeRight=std::move(master.right);
    out.dryLeft=std::move(dry.left);out.dryRight=std::move(dry.right);
    out.wetLeft=std::move(wet.left);out.wetRight=std::move(wet.right);
    return out;
}
void hostedCheckImpulseTake(const HostedImpulseTake& run,int frames,int impulseLeft,int impulseRight,
        float dryL,float dryR,float wetL,float wetR,float masterL,float masterR,const char* why){
    hostedCheck(static_cast<int>(run.takeLeft.size())==frames
        &&static_cast<int>(run.monitorLeft.size())==frames,why);
    for(int i=0;i<frames;++i){
        const auto index=static_cast<std::size_t>(i);
        const float expectedDryL=i==impulseLeft?dryL:0.0f;
        const float expectedDryR=i==impulseRight?dryR:0.0f;
        const float expectedWetL=i==impulseLeft?wetL:0.0f;
        const float expectedWetR=i==impulseRight?wetR:0.0f;
        const float expectedMasterL=i==impulseLeft?masterL:0.0f;
        const float expectedMasterR=i==impulseRight?masterR:0.0f;
        hostedCheck(std::abs(run.dryLeft[index]-expectedDryL)<1e-6f
            &&std::abs(run.dryRight[index]-expectedDryR)<1e-6f
            &&std::abs(run.wetLeft[index]-expectedWetL)<1e-6f
            &&std::abs(run.wetRight[index]-expectedWetR)<1e-6f
            &&std::abs(run.takeLeft[index]-expectedMasterL)<1e-6f
            &&std::abs(run.takeRight[index]-expectedMasterR)<1e-6f
            &&std::abs(run.monitorLeft[index]-expectedMasterL)<1e-6f
            &&std::abs(run.monitorRight[index]-expectedMasterR)<1e-6f,
            why);
    }
}
} // namespace hosted_fixture

int hostedD6LatencyProcessorTests(int block){
    using namespace hosted_fixture;
    hostedCheck(block==64||block==128,"hosted D6 latency block 64/128");
    resetGainCounters();resetToneCounters();
    auto setStrip=[&](MixerFixture& target){
        target.setParameter("masterGain",1.0);
        target.setParameter("inputMonitor",1.0);
        target.setParameter("syncMode",0.0);
        target.setParameter("autoPlayAfterRecord",0.0);
        const auto reply=target.mixerSet([](juce::DynamicObject& o){
            o.setProperty("trim",0.5);o.setProperty("fader",0.5);o.setProperty("pan",5.0);
            o.setProperty("mute",false);o.setProperty("solo",false);
        });
        hostedCheck(static_cast<bool>(reply.getProperty("ok",{})),"hosted D6 strip settings");
    };
    auto hostedEffectAction=[&](MixerFixture& target,const char* action,
            const std::function<void(juce::DynamicObject&)>& build)->juce::var{
        return target.call([&](juce::DynamicObject& o){
            o.setProperty("operation","hostedEffect");o.setProperty("action",action);
            o.setProperty("generation",static_cast<int>(target.snapshot().getProperty("generation",{})));
            o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            if(build)build(o);
        });
    };
    auto loadDelay=[&](MixerFixture& target){
        return hostedEffectAction(target,"load",[](juce::DynamicObject& o){
            o.setProperty("format","VST3");
            o.setProperty("identifier",juce::String(HostedDelayEffectPlugin::identity.identifier));
            o.setProperty("uniqueId",static_cast<juce::int64>(HostedDelayEffectPlugin::identity.uniqueId));
        });
    };
    auto setDelayState=[&](MixerFixture& target,float left,float right){
        return hostedEffectAction(target,"setState",[&](juce::DynamicObject& o){
            o.setProperty("state",gainBase64(left,right));
        });
    };
    const int frames=256,impulse=37;
    std::vector<float> stimulusLeft(static_cast<std::size_t>(frames),0.0f);
    std::vector<float> stimulusRight(static_cast<std::size_t>(frames),0.0f);
    stimulusLeft[static_cast<std::size_t>(impulse)]=0.8f;
    stimulusRight[static_cast<std::size_t>(impulse)]=-0.4f;
    const int latency=17;
    // Unchanged zero-latency native path: no compensation delay anywhere.
    {
        MixerFixture f(block);
        installGainFactory(*f.p);
        setStrip(f);
        f.pump(2048,0.0f,0.0f);
        const auto path=f.historyRoot.getChildFile("d6-native.wav");
        const auto run=runHostedImpulseMaster(f,frames,stimulusLeft,stimulusRight,path);
        hostedCheckImpulseTake(run,frames,impulse,impulse,0.8f,-0.4f,0.4f,-0.2f,0.2f,-0.1f,
            "unchanged zero-latency native master/monitor/DRY/WET alignment");
    }
    // Nonzero prepared plugin latency: DRY, WET, performed master, monitor and
    // both EXP INPUT stems share the same L-shifted timeline.
    {
        MixerFixture f(block);
        installGainFactory(*f.p);
        setStrip(f);
        const auto loaded=loadDelay(f);
        hostedCheck(static_cast<bool>(loaded.getProperty("ok",{})),
            loaded.getProperty("error",{}).toString().toRawUTF8());
        const auto stateReply=setDelayState(f,0.5f,0.5f);
        hostedCheck(static_cast<bool>(stateReply.getProperty("ok",{})),
            stateReply.getProperty("error",{}).toString().toRawUTF8());
        const auto snapshot=f.snapshot();
        const auto effectState=snapshot.getProperty("hostedEffect",{});
        const auto chainState=snapshot.getProperty("hostedEffectChain",{});
        hostedCheck(static_cast<int>(effectState.getProperty("latencySamples",{}))==latency
            &&static_cast<bool>(effectState.getProperty("latencyCompensated",{}))
            &&static_cast<int>(chainState.getProperty("latencySamples",{}))==latency
            &&static_cast<bool>(chainState.getProperty("latencyCompensated",{})),
            "hosted effect snapshot exposes honest compensated latency");
        const auto* chainPlacements=chainState.getProperty("placements",{}).getArray();
        hostedCheck(chainPlacements&&chainPlacements->size()==1
            &&static_cast<int>((*chainPlacements)[0].getProperty("latencySamples",{}))==latency
            &&static_cast<bool>((*chainPlacements)[0].getProperty("latencyCompensated",{})),
            "per-placement reported/compensated latency");
        f.pump(2048,0.0f,0.0f);
        const auto path=f.historyRoot.getChildFile("d6-hosted-effect.wav");
        const auto run=runHostedImpulseMaster(f,frames,stimulusLeft,stimulusRight,path);
        const int alignedImpulse=impulse+latency;
        hostedCheckImpulseTake(run,frames,alignedImpulse,alignedImpulse,
            0.8f,-0.4f,0.2f,-0.1f,0.1f,-0.05f,
            "nonzero hosted effect latency aligns DRY/WET/master/monitor/stems");
        // Armed-loop WET capture uses the same aligned tap timeline. Use a
        // zero-mean pair away from the loop seam crossfade so the loop
        // finalizer's DC removal/crossfade do not alter the stored impulses.
        constexpr int loopFrames=512,loopImpulse=300,loopSecond=400;
        std::vector<float> loopStimulusLeft(static_cast<std::size_t>(loopFrames),0.0f);
        std::vector<float> loopStimulusRight(static_cast<std::size_t>(loopFrames),0.0f);
        loopStimulusLeft[static_cast<std::size_t>(loopImpulse)]=0.8f;
        loopStimulusRight[static_cast<std::size_t>(loopImpulse)]=-0.4f;
        loopStimulusLeft[static_cast<std::size_t>(loopSecond)]=-0.8f;
        loopStimulusRight[static_cast<std::size_t>(loopSecond)]=0.4f;
        auto loopCommand=[&](const char* action){
            const auto reply=f.call([&](juce::DynamicObject& o){
                o.setProperty("operation","loop");o.setProperty("action",action);
                o.setProperty("track",0);o.setProperty("value",0);
                o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
                o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            });
            hostedCheck(static_cast<bool>(reply.getProperty("ok",{})),
                reply.getProperty("error",{}).toString().toRawUTF8());
        };
        auto recordImpulseLoop=[&](int track){
            loopCommand("record");
            for(int offset=0;offset<loopFrames;offset+=block){
                for(int i=0;i<block;++i){
                    f.audio.setSample(0,i,loopStimulusLeft[static_cast<std::size_t>(offset+i)]);
                    f.audio.setSample(1,i,loopStimulusRight[static_cast<std::size_t>(offset+i)]);
                }
                f.p->processBlock(f.audio,f.midi);f.midi.clear();
            }
            loopCommand("finish");
            juce::String loopState;
            for(unsigned n=0;n<20000;++n){
                f.pump(1,0.0f,0.0f);
                const auto snap=f.snapshot();
                auto* list=snap.getProperty("tracks",{}).getArray();
                loopState=list&&list->size()
                    ?list->getUnchecked(static_cast<int>(track)).getProperty("state",{}).toString():juce::String{};
                if(loopState=="stopped"||loopState=="playing")break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            hostedCheck(loopState=="stopped"||loopState=="playing","hosted D6 loop capture commits");
            hostedCheck(f.p->exportClipFloatForTest(static_cast<unsigned>(track)),"hosted D6 loop export admitted");
            aion::WavExport exported;bool ready=false;
            for(unsigned n=0;n<20000&&!ready;++n){
                f.pump(1,0.0f,0.0f);
                if(f.p->takeClipFloatForTest(static_cast<unsigned>(track),exported))ready=true;
                else std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            hostedCheck(ready&&exported.floatLeft.size()==static_cast<std::size_t>(loopFrames)
                &&exported.floatRight.size()==static_cast<std::size_t>(loopFrames),
                "hosted D6 loop export exact frames");
            return exported;
        };
        const auto wetLoop=recordImpulseLoop(0);
        // Capture removes the hosted chain latency once and stores the take on
        // the transport/grid timeline; Engine's single playback delay then
        // aligns it with the click and native loops (no double delay).
        for(int i=0;i<loopFrames;++i){
            const auto index=static_cast<std::size_t>(i);
            const bool first=i==loopImpulse;
            const bool second=i==loopSecond;
            const float expectedL=first?0.2f:(second?-0.2f:0.0f);
            const float expectedR=first?-0.1f:(second?0.1f:0.0f);
            hostedCheck(std::abs(wetLoop.floatLeft[index]-expectedL)<1e-6f
                &&std::abs(wetLoop.floatRight[index]-expectedR)<1e-6f,
                "hosted D6 armed-loop WET capture placed on grid timeline");
        }
        // Bypass preserves the prepared latency on the dry path instead of
        // stepping the timeline; unbypass and replacement latency stay aligned.
        const auto bypassed=hostedEffectAction(f,"bypass",[](juce::DynamicObject& o){
            o.setProperty("bypass",true);
        });
        hostedCheck(static_cast<bool>(bypassed.getProperty("ok",{})),
            bypassed.getProperty("error",{}).toString().toRawUTF8());
        f.pump(2048,0.0f,0.0f);
        const auto bypassPath=f.historyRoot.getChildFile("d6-hosted-bypass.wav");
        const auto bypassRun=runHostedImpulseMaster(f,frames,stimulusLeft,stimulusRight,bypassPath);
        hostedCheckImpulseTake(bypassRun,frames,alignedImpulse,alignedImpulse,
            0.8f,-0.4f,0.4f,-0.2f,0.2f,-0.1f,
            "bypassed hosted placement keeps latency/DRY/WET/master aligned");
        const auto unbypassed=hostedEffectAction(f,"bypass",[](juce::DynamicObject& o){
            o.setProperty("bypass",false);
        });
        hostedCheck(static_cast<bool>(unbypassed.getProperty("ok",{})),
            unbypassed.getProperty("error",{}).toString().toRawUTF8());
        delayEffectLatency=11;
        const auto replaced=setDelayState(f,0.5f,0.5f);
        hostedCheck(static_cast<bool>(replaced.getProperty("ok",{}))
            &&static_cast<int>(replaced.getProperty("hostedEffect",{})
                .getProperty("latencySamples",{}))==11,
            "immediate latency change reports new pending prepared latency");
        f.pump(2048,0.0f,0.0f);
        const auto changedPath=f.historyRoot.getChildFile("d6-hosted-changed.wav");
        const auto changedRun=runHostedImpulseMaster(f,frames,stimulusLeft,stimulusRight,changedPath);
        const int changedImpulse=impulse+11;
        hostedCheckImpulseTake(changedRun,frames,changedImpulse,changedImpulse,
            0.8f,-0.4f,0.2f,-0.1f,0.1f,-0.05f,
            "rapid setState latency change reapplies alignment without stale delay");
        const auto unloaded=hostedEffectAction(f,"unload",{});
        hostedCheck(static_cast<bool>(unloaded.getProperty("ok",{}))
            &&!static_cast<bool>(unloaded.getProperty("hostedEffect",{}).getProperty("selected",true))
            &&static_cast<int>(unloaded.getProperty("hostedEffect",{}).getProperty("latencySamples",-1))==0,
            "unload clears reported latency immediately");
        f.pump(2048,0.0f,0.0f);
        const auto unloadedPath=f.historyRoot.getChildFile("d6-hosted-unloaded.wav");
        const auto unloadedRun=runHostedImpulseMaster(f,frames,stimulusLeft,stimulusRight,unloadedPath);
        hostedCheckImpulseTake(unloadedRun,frames,impulse,impulse,0.8f,-0.4f,0.4f,-0.2f,0.2f,-0.1f,
            "unloaded hosted effect restores unchanged native timing");
        // Over-bound plugin latency is rejected atomically without leaking.
        delayEffectLatency=aion::hostedInputMaxLatencySamples+1;
        const int liveBefore=delayEffectLive.load();
        const auto rejected=loadDelay(f);
        hostedCheck(!static_cast<bool>(rejected.getProperty("ok",true))
            &&rejected.getProperty("error",{}).toString().containsIgnoreCase("bound")
            &&delayEffectLive.load()==liveBefore,
            "over-bound hosted latency rejected atomically");
        delayEffectLatency=17;
    }
    // Prepare/rate change re-prepares the runtime and its bounded delay storage.
    {
        MixerFixture f(block);
        installGainFactory(*f.p);
        setStrip(f);
        delayEffectLatency=17;
        const auto loaded=loadDelay(f);
        hostedCheck(static_cast<bool>(loaded.getProperty("ok",{})),"rate-change hosted effect load");
        hostedCheck(static_cast<bool>(setDelayState(f,0.5f,0.5f).getProperty("ok",{})),
            "rate-change hosted effect state");
        f.pump(2048,0.0f,0.0f);
        delayEffectLatency=23;
        f.p->setPlayConfigDetails(2,2,44100,block);
        f.p->prepareToPlay(44100,block);
        f.pump(2048,0.0f,0.0f);
        const auto state=f.snapshot().getProperty("hostedEffect",{});
        hostedCheck(static_cast<int>(state.getProperty("latencySamples",{}))==23
            &&static_cast<bool>(state.getProperty("latencyCompensated",{})),
            "prepare rate change reports re-prepared hosted latency");
        const auto path=f.historyRoot.getChildFile("d6-hosted-rate.wav");
        const auto run=runHostedImpulseMaster(f,frames,stimulusLeft,stimulusRight,path,44100.0);
        hostedCheckImpulseTake(run,frames,impulse+23,impulse+23,
            0.8f,-0.4f,0.2f,-0.1f,0.1f,-0.05f,
            "prepare rate change reapplies bounded latency alignment");
        delayEffectLatency=17;
    }
    // Hosted instrument prepared latency, state recapture and host restore.
    {
        MixerFixture f(block);
        installFactory(*f.p);
        setStrip(f);
        toneLatency=17;
        auto hostedAction=[&](MixerFixture& target,const char* action,
                const std::function<void(juce::DynamicObject&)>& build)->juce::var{
            return target.call([&](juce::DynamicObject& o){
                o.setProperty("operation","hostedInstrument");o.setProperty("action",action);
                o.setProperty("generation",static_cast<int>(target.snapshot().getProperty("generation",{})));
                o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
                if(build)build(o);
            });
        };
        const auto loaded=hostedAction(f,"load",[](juce::DynamicObject& o){
            o.setProperty("format","VST3");
            o.setProperty("identifier",juce::String(HostedTonePlugin::identity.identifier));
            o.setProperty("uniqueId",static_cast<juce::int64>(HostedTonePlugin::identity.uniqueId));
        });
        hostedCheck(static_cast<bool>(loaded.getProperty("ok",{})),
            loaded.getProperty("error",{}).toString().toRawUTF8());
        const auto initial=f.snapshot().getProperty("hostedInstrument",{});
        hostedCheck(static_cast<int>(initial.getProperty("latencySamples",{}))==17
            &&static_cast<bool>(initial.getProperty("latencyCompensated",{})),
            "hosted instrument snapshot exposes honest prepared latency");
        f.pump(2048,0.0f,0.0f);
        juce::MemoryBlock saved;
        f.p->getStateInformation(saved);
        const auto afterSave=f.snapshot().getProperty("hostedInstrument",{});
        hostedCheck(static_cast<int>(afterSave.getProperty("latencySamples",{}))==17
            &&static_cast<bool>(afterSave.getProperty("latencyCompensated",{}))
            &&afterSave.getProperty("recaptureStatus",{}).toString()=="captured",
            "save recapture retains honest prepared latency");
        f.pump(2048,0.0f,0.0f);
        hostedCheck(std::abs(f.audio.getSample(0,block-1)-rawLeft*0.25f)<1e-5f
            &&std::abs(f.audio.getSample(1,block-1)-rawRight*0.25f)<1e-5f,
            "hosted instrument latency path resumes identical PCM after recapture");
        {
            MixerFixture restored(block);
            installFactory(*restored.p);
            restored.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
            restored.pump(2048,0.0f,0.0f);
            const auto state=restored.snapshot().getProperty("hostedInstrument",{});
            hostedCheck(static_cast<int>(state.getProperty("latencySamples",{}))==17
                &&static_cast<bool>(state.getProperty("latencyCompensated",{}))
                &&std::abs(restored.audio.getSample(0,block-1)-rawLeft*0.25f)<1e-5f
                &&std::abs(restored.audio.getSample(1,block-1)-rawRight*0.25f)<1e-5f,
                "host restore preserves prepared instrument latency alignment");
        }
        toneLatency=5;
        const auto changed=hostedAction(f,"setState",[&](juce::DynamicObject& o){
            o.setProperty("state",toneBase64(0.4f,-0.2f));
        });
        hostedCheck(static_cast<bool>(changed.getProperty("ok",{}))
            &&static_cast<int>(changed.getProperty("hostedInstrument",{})
                .getProperty("latencySamples",{}))==5,
            "hosted instrument rapid setState reports new prepared latency");
        f.pump(2048,0.0f,0.0f);
        const auto unloaded=hostedAction(f,"unload",{});
        hostedCheck(static_cast<bool>(unloaded.getProperty("ok",{}))
            &&static_cast<int>(unloaded.getProperty("hostedInstrument",{})
                .getProperty("latencySamples",-1))==0
            &&!static_cast<bool>(unloaded.getProperty("hostedInstrument",{})
                .getProperty("latencyCompensated",true)),
            "hosted instrument unload clears latency/compensation claim");
        resetToneCounters();
    }
    std::cout<<"PASS: hosted InputId 0 D6 bounded latency compensation, stems, bypass, rapid latency changes and recapture at "<<block<<'\n';
    return 0;
}
int hostedInstrumentProcessorTests(int block){
    using namespace hosted_fixture;
    hostedCheck(block==64||block==128,"hosted block size 64/128");
    resetToneCounters();
    auto stripResult=[&](MixerFixture& f){
        f.setParameter("masterGain",1.0);
        f.setParameter("inputMonitor",1.0);
        auto reply=f.mixerSet([](juce::DynamicObject& o){
            o.setProperty("trim",0.5);o.setProperty("fader",0.5);o.setProperty("pan",5.0);
            o.setProperty("mute",false);o.setProperty("solo",false);
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"hosted strip settings");
    };
    {
        MixerFixture f(block);
        std::atomic<HostedTonePlugin*> toneInstance{nullptr};
        installFactory(*f.p,&toneInstance);
        auto hostedAction=[&](const char* action,const std::function<void(juce::DynamicObject&)>& build,
                              bool envelope=true){
            int generation=0;
            if(envelope)generation=static_cast<int>(f.snapshot().getProperty("generation",{}));
            return f.call([&](juce::DynamicObject& o){
                o.setProperty("operation","hostedInstrument");
                o.setProperty("action",action);
                if(envelope){
                    o.setProperty("generation",generation);
                    o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
                }
                if(build)build(o);
            });
        };
        auto pluginLibraryAction=[&](const char* action,
                const std::function<void(juce::DynamicObject&)>& build,bool envelope=true){
            int generation=0;
            if(envelope)generation=static_cast<int>(f.snapshot().getProperty("generation",{}));
            return f.call([&](juce::DynamicObject& o){
                o.setProperty("operation","pluginLibrary");
                o.setProperty("action",action);
                if(envelope){
                    o.setProperty("generation",generation);
                    o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
                }
                if(build)build(o);
            });
        };
        const auto formats=hostedAction("formats",{},false);
        hostedCheck(static_cast<bool>(formats.getProperty("ok",{})),"hosted formats ok");
        hostedCheck(static_cast<bool>(formats.getProperty("vst3",{}))&&
            static_cast<bool>(formats.getProperty("lv2",{})),"hosted formats VST3/LV2");
        const auto discoverPaths=[&](const std::vector<juce::String>& paths){
            return hostedAction("discover",[&](juce::DynamicObject& o){
                juce::Array<juce::var> values;
                for(const auto& path:paths)values.add(path);
                o.setProperty("paths",values);
            },false);
        };
        const auto emptyDir=f.historyRoot.getChildFile("empty-hosted-bundles");
        hostedCheck(emptyDir.createDirectory().wasOk(),"hosted empty discovery fixture");
        const auto discover=discoverPaths({emptyDir.getFullPathName()});
        hostedCheck(static_cast<bool>(discover.getProperty("ok",{})),"hosted discover ok");
        hostedCheck((discover.getProperty("plugins",{}).getArray()!=nullptr)
            &&discover.getProperty("plugins",{}).getArray()->isEmpty(),"hosted discover empty dir");
        // Explicit discovery paths must be strictly path-scoped for LV2 because
        // JUCE preloads default locations into its lilv world. Directory-boundary
        // safety keeps sibling prefixes from matching the explicit root.
        const auto explicitUri=juce::String("http://aion.invalid/plugins/explicit");
        const auto scopedRoot=f.historyRoot.getChildFile("hosted-scoped-bundles");
        const auto scopedBundle=scopedRoot.getChildFile("aion-explicit.lv2");
        writeHostedLv2Fixture(scopedBundle,explicitUri,"Aion Explicit LV2");
        const auto siblingRoot=f.historyRoot.getChildFile("hosted-scoped-bundles-other");
        const auto siblingBundle=siblingRoot.getChildFile("aion-sibling.lv2");
        writeHostedLv2Fixture(siblingBundle,"http://aion.invalid/plugins/sibling","Aion Sibling LV2");
        const auto scoped=discoverPaths({scopedRoot.getFullPathName()});
        hostedCheck(static_cast<bool>(scoped.getProperty("ok",{})),"hosted explicit scoped discover ok");
        const auto* scopedPlugins=scoped.getProperty("plugins",{}).getArray();
        hostedCheck(scopedPlugins!=nullptr&&scopedPlugins->size()==1,
            "hosted explicit directory returns only its own LV2 bundle");
        if(scopedPlugins!=nullptr&&scopedPlugins->size()==1){
            const auto& entry=(*scopedPlugins)[0];
            hostedCheck(entry.getProperty("format",{}).toString()=="LV2"
                &&entry.getProperty("identifier",{}).toString()==explicitUri
                &&entry.getProperty("name",{}).toString()=="Aion Explicit LV2"
                &&static_cast<bool>(entry.getProperty("isInstrument",{})),
                "hosted explicit LV2 bundle identity");
        }
        const auto fakeRoot=f.historyRoot.getChildFile("hosted-fake-bundles");
        hostedCheck(fakeRoot.getChildFile("not-a-bundle.lv2").createDirectory().wasOk(),
            "hosted fake LV2 entry fixture");
        const auto fake=discoverPaths({fakeRoot.getFullPathName()});
        hostedCheck(static_cast<bool>(fake.getProperty("ok",{}))
            &&fake.getProperty("plugins",{}).getArray()!=nullptr
            &&fake.getProperty("plugins",{}).getArray()->isEmpty(),
            "hosted explicit non-plugin LV2 dir has no default leakage");
        const auto direct=discoverPaths({scopedBundle.getFullPathName()});
        hostedCheck(static_cast<bool>(direct.getProperty("ok",{}))
            &&direct.getProperty("plugins",{}).getArray()!=nullptr
            &&direct.getProperty("plugins",{}).getArray()->size()==1
            &&(*direct.getProperty("plugins",{}).getArray())[0]
                .getProperty("identifier",{}).toString()==explicitUri,
            "hosted explicit LV2 bundle path discovery");
        const auto multiple=discoverPaths({scopedRoot.getFullPathName(),
            siblingRoot.getFullPathName()});
        hostedCheck(static_cast<bool>(multiple.getProperty("ok",{}))
            &&multiple.getProperty("plugins",{}).getArray()!=nullptr
            &&multiple.getProperty("plugins",{}).getArray()->size()==2,
            "hosted multiple explicit LV2 roots return their bundles only");
        const auto initial=f.snapshot();
        const auto initialMixer=initial.getProperty("mixer",{});
        const auto initialHosted=initial.getProperty("hostedInstrument",{});
        hostedCheck(!static_cast<bool>(initialHosted.getProperty("selected",true)),"hosted initially empty");

        auto invalidLoad=hostedAction("load",[](juce::DynamicObject& o){
            o.setProperty("format","VST3");
            o.setProperty("identifier","synthetic:missing.vst3");
            o.setProperty("uniqueId",static_cast<juce::int64>(7));
        });
        hostedCheck(!static_cast<bool>(invalidLoad.getProperty("ok",true))
            &&!invalidLoad.getProperty("error",{}).toString().isEmpty(),"unavailable hosted plugin rejected");
        hostedCheck(toneCreated.load()==0&&toneLive.load()==0,"unavailable plugin creates no instance");
        const auto expired=f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","hostedInstrument");o.setProperty("action","load");
            o.setProperty("format","VST3");
            o.setProperty("identifier",juce::String(HostedTonePlugin::identity.identifier));
            o.setProperty("uniqueId",static_cast<juce::int64>(HostedTonePlugin::identity.uniqueId));
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()-1000));
        });
        hostedCheck(!static_cast<bool>(expired.getProperty("ok",true))
            &&expired.getProperty("error",{}).toString().contains("expired"),"expired hosted command rejected");
        const auto stale=f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","hostedInstrument");o.setProperty("action","load");
            o.setProperty("format","VST3");
            o.setProperty("identifier",juce::String(HostedTonePlugin::identity.identifier));
            o.setProperty("uniqueId",static_cast<juce::int64>(HostedTonePlugin::identity.uniqueId));
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{}))+99);
            o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        });
        hostedCheck(!static_cast<bool>(stale.getProperty("ok",true))
            &&stale.getProperty("error",{}).toString().contains("generation"),"stale hosted generation rejected");
        const auto malformed=hostedAction("load",[](juce::DynamicObject& o){
            o.setProperty("format","VST3");
            o.setProperty("identifier",juce::String(HostedTonePlugin::identity.identifier));
            o.setProperty("uniqueId",static_cast<juce::int64>(HostedTonePlugin::identity.uniqueId));
            o.setProperty("state","not-base64!!!");
        });
        hostedCheck(!static_cast<bool>(malformed.getProperty("ok",true))
            &&malformed.getProperty("error",{}).toString().contains("state is invalid"),"malformed hosted load state rejected");
        hostedCheck(toneCreated.load()==0,"rejected load creates no runtime");
        auto unchanged=f.snapshot();
        hostedCheck(juce::JSON::toString(unchanged.getProperty("mixer",{}))
            ==juce::JSON::toString(initialMixer),"rejected hosted loads preserve mixer");
        hostedCheck(juce::JSON::toString(unchanged.getProperty("hostedInstrument",{}))
            ==juce::JSON::toString(initialHosted),"rejected hosted loads preserve hosted state");

        auto load=[&](){
            return hostedAction("load",[](juce::DynamicObject& o){
                o.setProperty("format","VST3");
                o.setProperty("identifier",juce::String(HostedTonePlugin::identity.identifier));
                o.setProperty("uniqueId",static_cast<juce::int64>(HostedTonePlugin::identity.uniqueId));
            });
        };
        const auto loaded=load();
        hostedCheck(static_cast<bool>(loaded.getProperty("ok",{})),
            loaded.getProperty("error",{}).toString().toRawUTF8());
        hostedCheck(toneCreated.load()==1&&toneLive.load()==1,"hosted load creates one instance");
        auto afterLoad=f.snapshot();
        hostedCheck(afterLoad.getProperty("mixer",{}).getProperty("inputs",{}).getArray()!=nullptr
            &&afterLoad.getProperty("mixer",{}).getProperty("inputs",{})[0]
                .getProperty("sourceMode",{}).toString()=="hosted-instrument",
            "hosted load selects hosted-instrument source");
        hostedCheck(static_cast<bool>(afterLoad.getProperty("hostedInstrument",{}).getProperty("selected",false))
            &&afterLoad.getProperty("hostedInstrument",{}).getProperty("status",{}).toString()=="ready",
            "hosted load publishes ready identity");
        stripResult(f);
        f.pump(4096,0.75f,-0.5f);
        hostedCheck(std::abs(f.audio.getSample(0,block-1)-rawLeft*0.25f)<1e-5f
            &&std::abs(f.audio.getSample(1,block-1)-rawRight*0.25f)<1e-5f,
            "hosted source replaces hardware input on monitor path");
        // MIDI input is forwarded to the hosted instrument on the audio callback.
        f.midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8{100}),0);
        f.audio.clear();
        f.p->processBlock(f.audio,f.midi);f.midi.clear();
        hostedCheck(toneNoteOns.load()>=1,"hosted instrument receives MIDI note");
        // Zero allocation/deletion/locking on our audio callback path.
        {
            const auto before=operations;watching=true;
            f.process(0.75f,-0.5f);
            watching=false;
            hostedCheck(operations==before,"hosted instrument callback zero allocation/free");
            hostedCheck(toneDestroyed.load()==0,"hosted active instance not deleted on callback");
        }
        // Master take and aligned DRY/WET stems through trim/fader.
        const auto masterPath=f.historyRoot.getChildFile("hosted-take.wav");
        const int frames=2048;
        auto run=runProcessorMaster(f,frames,0.75f,-0.5f,masterPath);
        hostedCheck(run.takeLeft.size()==static_cast<std::size_t>(frames)
            &&run.monitorLeft.size()==static_cast<std::size_t>(frames),"hosted take frame count");
        const float expectedWetL=rawLeft*0.5f,expectedWetR=rawRight*0.5f;
        const float expectedPerfL=expectedWetL*0.5f,expectedPerfR=expectedWetR*0.5f;
        for(int i=0;i<frames;++i){
            hostedCheck(std::abs(run.takeLeft[static_cast<std::size_t>(i)]-expectedPerfL)<1e-6f
                &&std::abs(run.takeRight[static_cast<std::size_t>(i)]-expectedPerfR)<1e-6f,
                "hosted performed master equals WET*fader*masterGain");
            hostedCheck(std::abs(run.monitorLeft[static_cast<std::size_t>(i)]-expectedPerfL)<1e-6f
                &&std::abs(run.monitorRight[static_cast<std::size_t>(i)]-expectedPerfR)<1e-6f,
                "hosted monitor equals performed path");
        }
        auto decodeStem=[&](const juce::File& file){
            const auto bytes=readMasterFile(file);
            aion::WavData data;
            masterCheck(aion::decodeWavProjectFloat32(
                std::span<const std::uint8_t>(bytes.data(),bytes.size()),
                48000.0,static_cast<std::uint32_t>(frames),data)==aion::WavDecodeStatus::ok,
                "hosted stem WAV decode");
            return data;
        };
        const auto dryStem=decodeStem(masterPath.getParentDirectory().getChildFile(
            masterPath.getFileNameWithoutExtension()+".input0-dry.wav"));
        const auto wetStem=decodeStem(masterPath.getParentDirectory().getChildFile(
            masterPath.getFileNameWithoutExtension()+".input0-wet.wav"));
        hostedCheck(dryStem.left.size()==static_cast<std::size_t>(frames),"hosted dry stem frames");
        for(int i=0;i<frames;++i){
            hostedCheck(std::abs(dryStem.left[static_cast<std::size_t>(i)]-rawLeft)<1e-6f
                &&std::abs(dryStem.right[static_cast<std::size_t>(i)]-rawRight)<1e-6f,
                "hosted DRY stem is pre-trim source");
            hostedCheck(std::abs(wetStem.left[static_cast<std::size_t>(i)]-expectedWetL)<1e-6f
                &&std::abs(wetStem.right[static_cast<std::size_t>(i)]-expectedWetR)<1e-6f,
                "hosted WET stem is post-trim before fader");
        }
        // Existing input FX chain processes hosted WET; mute affects performed
        // master/monitor but leaves aligned stems carrying the wet signal.
        const auto fxReply=f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action","fx");
            o.setProperty("inputId",0);o.setProperty("slot",0);
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            o.setProperty("backend","native:drive");o.setProperty("enabled",true);
            o.setProperty("preset","tube-warmth");
        });
        hostedCheck(static_cast<bool>(fxReply.getProperty("ok",{})),"hosted input FX placement");
        hostedCheck(static_cast<bool>(f.mixerSet([](juce::DynamicObject& o){
            o.setProperty("mute",true);
        }).getProperty("ok",{})),"hosted mute applied");
        f.pump(4096,0.75f,-0.5f);
        hostedCheck(std::abs(f.audio.getSample(0,block-1))<1e-7f
            &&std::abs(f.audio.getSample(1,block-1))<1e-7f,"hosted mute silences monitor while input present");
        const auto mutedPath=f.historyRoot.getChildFile("hosted-muted.wav");
        auto mutedRun=runProcessorMaster(f,frames,0.75f,-0.5f,mutedPath);
        float maxMuted=0.0f;
        for(int i=0;i<frames;++i){
            maxMuted=std::max(maxMuted,std::abs(mutedRun.takeLeft[static_cast<std::size_t>(i)]));
            maxMuted=std::max(maxMuted,std::abs(mutedRun.takeRight[static_cast<std::size_t>(i)]));
            maxMuted=std::max(maxMuted,std::abs(mutedRun.monitorLeft[static_cast<std::size_t>(i)]));
            maxMuted=std::max(maxMuted,std::abs(mutedRun.monitorRight[static_cast<std::size_t>(i)]));
        }
        hostedCheck(maxMuted<1e-6f,"hosted muted performed master is silent");
        const auto mutedDryBytes=readMasterFile(mutedPath.getParentDirectory().getChildFile(
            mutedPath.getFileNameWithoutExtension()+".input0-dry.wav"));
        const auto mutedWetBytes=readMasterFile(mutedPath.getParentDirectory().getChildFile(
            mutedPath.getFileNameWithoutExtension()+".input0-wet.wav"));
        aion::WavData mutedDry,mutedWet;
        masterCheck(aion::decodeWavProjectFloat32(
            std::span<const std::uint8_t>(mutedDryBytes.data(),mutedDryBytes.size()),
            48000.0,static_cast<std::uint32_t>(frames),mutedDry)==aion::WavDecodeStatus::ok
            &&aion::decodeWavProjectFloat32(
                std::span<const std::uint8_t>(mutedWetBytes.data(),mutedWetBytes.size()),
                48000.0,static_cast<std::uint32_t>(frames),mutedWet)==aion::WavDecodeStatus::ok,
            "hosted muted stems decode");
        bool wetDiffers=false;
        for(int i=0;i<frames;++i){
            hostedCheck(std::abs(mutedDry.left[static_cast<std::size_t>(i)]-rawLeft)<1e-6f
                &&std::abs(mutedDry.right[static_cast<std::size_t>(i)]-rawRight)<1e-6f,
                "hosted muted DRY stem still carries source");
            hostedCheck(std::abs(mutedWet.left[static_cast<std::size_t>(i)]-expectedWetL)>1e-4f
                ||std::abs(mutedWet.right[static_cast<std::size_t>(i)]-expectedWetR)>1e-4f,
                "hosted WET stem carries input FX chain");
            wetDiffers=true;
        }
        hostedCheck(wetDiffers&&mutedWet.left.size()==static_cast<std::size_t>(frames),
            "hosted input FX wet stem exact frames");
        // Clear FX and unmute for state/crash tests.
        const auto clearFx=f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action","fx");
            o.setProperty("inputId",0);o.setProperty("slot",0);
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            o.setProperty("backend","empty");
        });
        hostedCheck(static_cast<bool>(clearFx.getProperty("ok",{})),"hosted input FX cleared");
        hostedCheck(static_cast<bool>(f.mixerSet([](juce::DynamicObject& o){
            o.setProperty("mute",false);
        }).getProperty("ok",{})),"hosted unmuted");
        f.pump(4096,0.75f,-0.5f);

        // Opaque state apply/reject and host-state versioned persistence.
        const auto setTone=[&](float left,float right){
            return hostedAction("setState",[&](juce::DynamicObject& o){
                o.setProperty("state",toneBase64(left,right));
            });
        };
        hostedCheck(static_cast<bool>(setTone(0.4f,-0.2f).getProperty("ok",{})),"hosted setState ok");
        f.pump(4096,0.75f,-0.5f);
        hostedCheck(std::abs(f.audio.getSample(0,0)-0.4f*0.5f*0.5f)<1e-5f
            &&std::abs(f.audio.getSample(1,0)+0.2f*0.5f*0.5f)<1e-5f,
            "hosted setState changes rendered instrument audio");
        const auto badState=f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","hostedInstrument");o.setProperty("action","setState");
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            std::vector<std::uint8_t> bytes(3,0x11);
            const auto encoded=aion::encodeHostedStateBase64(bytes);
            o.setProperty("state",juce::String::fromUTF8(encoded.data(),static_cast<int>(encoded.size())));
        });
        hostedCheck(!static_cast<bool>(badState.getProperty("ok",true)),"invalid plugin state rejected");
        f.pump(4096,0.75f,-0.5f);
        hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.1f)<1e-5f
            &&std::abs(f.audio.getSample(1,block-1)+0.05f)<1e-5f,
            "invalid plugin state leaves active audio unchanged");
        juce::MemoryBlock saved;
        f.p->getStateInformation(saved);
        auto savedXml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        masterCheck(savedXml!=nullptr,"hosted state XML");
        auto* mixerXml=savedXml? savedXml->getChildByName("MixerState"):nullptr;
        auto* hostedXml=savedXml? savedXml->getChildByName("HostedInstrumentState"):nullptr;
        masterCheck(mixerXml!=nullptr&&mixerXml->getIntAttribute("version")==3,
            "Hosted integration keeps MixerState v3");
        masterCheck(hostedXml!=nullptr&&hostedXml->getIntAttribute("version")==1,
            "HostedInstrumentState v1 present");
        masterCheck(hostedXml&&hostedXml->getStringAttribute("format")=="VST3"
            &&hostedXml->getStringAttribute("identifier")==juce::String(HostedTonePlugin::identity.identifier)
            &&hostedXml->getStringAttribute("name")=="Aion Test Tone"
            &&hostedXml->getStringAttribute("uniqueId")==juce::String(static_cast<juce::int64>(HostedTonePlugin::identity.uniqueId))
            &&hostedXml->getStringAttribute("state")==toneBase64(0.4f,-0.2f),
            "hosted identity and opaque state persisted");
        const auto goodXml=std::make_unique<juce::XmlElement>(*savedXml);
        auto rejectedRestore=[&](juce::XmlElement& bad,const char* why){
            juce::MemoryBlock xmlBlock;
            AionProcessor::copyXmlToBinary(bad,xmlBlock);
            f.p->setStateInformation(xmlBlock.getData(),static_cast<int>(xmlBlock.getSize()));
            const auto state=f.snapshot();
            hostedCheck(static_cast<bool>(state.getProperty("hostedInstrument",{}).getProperty("selected",false))
                &&state.getProperty("mixer",{}).getProperty("inputs",{})[0]
                    .getProperty("sourceMode",{}).toString()=="hosted-instrument",why);
            f.pump(4096,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.1f)<1e-5f
                &&std::abs(f.audio.getSample(1,block-1)+0.05f)<1e-5f,why);
        };
        {
            auto bad=std::make_unique<juce::XmlElement>(*goodXml);
            bad->getChildByName("HostedInstrumentState")->setAttribute("version",2);
            rejectedRestore(*bad,"future hosted state version rejected atomically");
        }
        {
            auto bad=std::make_unique<juce::XmlElement>(*goodXml);
            bad->getChildByName("HostedInstrumentState")->setAttribute("state","@@@");
            rejectedRestore(*bad,"malformed hosted state XML rejected atomically");
        }
        {
            auto bad=std::make_unique<juce::XmlElement>(*goodXml);
            bad->getChildByName("HostedInstrumentState")->setAttribute("identifier","synthetic:missing.vst3");
            rejectedRestore(*bad,"unavailable hosted state restore rejected atomically");
        }
        {
            auto bad=std::make_unique<juce::XmlElement>(*goodXml);
            bad->removeChildElement(bad->getChildByName("HostedInstrumentState"),true);
            rejectedRestore(*bad,"hosted source without identity rejected atomically");
        }
        // Legacy hardware state without hosted section restores and unloads the plugin.
        {
            auto legacy=std::make_unique<juce::XmlElement>(*goodXml);
            legacy->removeChildElement(legacy->getChildByName("HostedInstrumentState"),true);
            legacy->getChildByName("MixerState")->getChildByName("InputStrip")->setAttribute("sourceMode","stereo");
            juce::MemoryBlock xmlBlock;
            AionProcessor::copyXmlToBinary(*legacy,xmlBlock);
            f.p->setStateInformation(xmlBlock.getData(),static_cast<int>(xmlBlock.getSize()));
            f.pump(4096,0.75f,-0.5f);
            const auto state=f.snapshot();
            hostedCheck(!static_cast<bool>(state.getProperty("hostedInstrument",{}).getProperty("selected",true)),
                "legacy hardware state clears hosted selection");
            hostedCheck(state.getProperty("mixer",{}).getProperty("inputs",{})[0]
                .getProperty("sourceMode",{}).toString()=="stereo","legacy hardware source restored");
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.75f*0.5f*0.5f)<1e-5f
                &&std::abs(f.audio.getSample(1,block-1)+0.5f*0.5f*0.5f)<1e-5f,
                "hardware input path restored unchanged after unload");
            hostedCheck(toneDestroyed.load()>=1&&toneLive.load()==0,
                "unloaded hosted instance deleted off audio");
        }
        // Restore saved hosted state through the production host-state path.
        {
            juce::MemoryBlock xmlBlock;
            AionProcessor::copyXmlToBinary(*goodXml,xmlBlock);
            f.p->setStateInformation(xmlBlock.getData(),static_cast<int>(xmlBlock.getSize()));
            hostedCheck(toneLive.load()==1&&toneCreated.load()>=2,
                "hosted state restore recreates plugin identity/state");
            f.pump(4096,0.75f,-0.5f);
            const auto state=f.snapshot();
            hostedCheck(static_cast<bool>(state.getProperty("hostedInstrument",{}).getProperty("selected",false))
                &&state.getProperty("hostedInstrument",{}).getProperty("sourceMode",{}).toString()=="hosted-instrument",
                "hosted state restore reselects hosted source");
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.1f)<1e-5f
                &&std::abs(f.audio.getSample(1,block-1)+0.05f)<1e-5f,
                "hosted state restore renders saved opaque state");
        }
        // Crash/failure fail-closed: no hardware substitution, zeros until reload.
        {
            toneFailProcess=true;
            f.pump(block,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1))<1e-7f
                &&std::abs(f.audio.getSample(1,block-1))<1e-7f,
                "failed hosted plugin latches silence without hardware substitution");
            auto state=f.snapshot();
            hostedCheck(state.getProperty("hostedInstrument",{}).getProperty("status",{}).toString()=="failed"
                &&!static_cast<bool>(state.getProperty("hostedInstrument",{}).getProperty("available",true)),
                "failed hosted plugin reports failed status");
            f.pump(block,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1))<1e-7f,
                "failed hosted plugin remains fail-closed");
            toneFailProcess=false;
            hostedCheck(static_cast<bool>(setTone(0.4f,-0.2f).getProperty("ok",{})),
                "hosted reload after failure accepted");
            f.pump(4096,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.1f)<1e-5f
                &&std::abs(f.audio.getSample(1,block-1)+0.05f)<1e-5f,
                "hosted state reload recovers audio after failure");
            (void)f.snapshot(); // Message service retires the failed instance off audio.
            hostedCheck(toneLive.load()==1&&toneMaxLive.load()<=2,
                "bounded hosted instance handoff count");
        }
        // Safe off-audio live state recapture for host/project saves.
        {
            toneCaptureMode=0;toneCaptureBlock=false;toneCaptureBlockInstance=nullptr;
            auto* livePlugin=toneInstance.load();
            hostedCheck(livePlugin!=nullptr,"hosted recapture live instance available");
            livePlugin->state={0.6f,-0.3f};
            f.pump(block,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.15f)<1e-5f
                &&std::abs(f.audio.getSample(1,block-1)+0.075f)<1e-5f,
                "hosted live plugin-internal edit changes rendered PCM");
            const int callsBefore=toneCaptureCalls.load();
            const int overlapBefore=toneCaptureOverlap.load();
            juce::MemoryBlock savedLive;
            f.p->getStateInformation(savedLive);
            hostedCheck(toneCaptureCalls.load()==callsBefore+1,
                "hosted save performs one off-audio state capture");
            hostedCheck(toneCaptureOverlap.load()==overlapBefore,
                "hosted state capture never runs during plugin processBlock");
            auto savedXml=f.p->getXmlFromBinary(savedLive.getData(),
                static_cast<int>(savedLive.getSize()));
            auto* savedHosted=savedXml?savedXml->getChildByName("HostedInstrumentState"):nullptr;
            hostedCheck(savedHosted&&savedHosted->getStringAttribute("state")==toneBase64(0.6f,-0.3f),
                "hosted host save recaptures live plugin state");
            auto recapturedSnapshot=f.snapshot().getProperty("hostedInstrument",{});
            hostedCheck(static_cast<int>(recapturedSnapshot.getProperty("stateBytes",{}))==8
                &&recapturedSnapshot.getProperty("recaptureStatus",{}).toString()=="captured"
                &&recapturedSnapshot.getProperty("error",{}).toString().isEmpty(),
                "hosted snapshot exposes recaptured state with honest status");
            const auto recapturedGet=hostedAction("get",{},false);
            hostedCheck(static_cast<bool>(recapturedGet.getProperty("ok",{}))
                &&recapturedGet.getProperty("hostedInstrument",{}).getProperty("state",{}).toString()
                    ==toneBase64(0.6f,-0.3f),
                "hosted get exposes recaptured opaque state");
            f.pump(block,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.15f)<1e-5f
                &&std::abs(f.audio.getSample(1,block-1)+0.075f)<1e-5f,
                "hosted runtime resumes recaptured PCM after save");
            juce::MemoryBlock savedXmlBlock;
            AionProcessor::copyXmlToBinary(*savedXml,savedXmlBlock);
            f.p->setStateInformation(savedXmlBlock.getData(),static_cast<int>(savedXmlBlock.getSize()));
            f.pump(block,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.15f)<1e-5f
                &&std::abs(f.audio.getSample(1,block-1)+0.075f)<1e-5f,
                "hosted state restore renders recaptured live state");
            (void)f.snapshot();
            // Failure modes retain the last committed state rather than an empty,
            // partial or oversized blob while the live runtime still resumes.
            livePlugin=toneInstance.load();
            hostedCheck(livePlugin!=nullptr,"hosted recapture restored instance available");
            livePlugin->state={0.7f,-0.35f};
            const auto checkFailedSave=[&](int mode,const char* errorFragment,const char* why){
                toneCaptureMode=mode;
                juce::MemoryBlock failedSave;
                f.p->getStateInformation(failedSave);
                auto xml=f.p->getXmlFromBinary(failedSave.getData(),
                    static_cast<int>(failedSave.getSize()));
                auto* hosted=xml?xml->getChildByName("HostedInstrumentState"):nullptr;
                hostedCheck(hosted&&hosted->getStringAttribute("state")==toneBase64(0.6f,-0.3f),why);
                auto snapshot=f.snapshot().getProperty("hostedInstrument",{});
                hostedCheck(static_cast<int>(snapshot.getProperty("stateBytes",{}))==8
                    &&snapshot.getProperty("recaptureStatus",{}).toString()=="failed"
                    &&snapshot.getProperty("error",{}).toString().contains(errorFragment),why);
                f.pump(block,0.75f,-0.5f);
                hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.175f)<1e-5f
                    &&std::abs(f.audio.getSample(1,block-1)+0.0875f)<1e-5f,why);
            };
            checkFailedSave(1,"capture failed","hosted capture exception preserves previous saved state");
            checkFailedSave(2,"empty state","hosted empty capture preserves previous saved state");
            checkFailedSave(3,"exceeds the supported bound","hosted oversized capture preserves previous saved state");
            toneCaptureMode=0;
            juce::MemoryBlock successfulRetry;
            f.p->getStateInformation(successfulRetry);
            auto retryXml=f.p->getXmlFromBinary(successfulRetry.getData(),
                static_cast<int>(successfulRetry.getSize()));
            auto* retryHosted=retryXml?retryXml->getChildByName("HostedInstrumentState"):nullptr;
            hostedCheck(retryHosted&&retryHosted->getStringAttribute("state")==toneBase64(0.7f,-0.35f),
                "hosted successful recapture replaces previous saved state");
            auto retrySnapshot=f.snapshot().getProperty("hostedInstrument",{});
            hostedCheck(retrySnapshot.getProperty("recaptureStatus",{}).toString()=="captured"
                &&retrySnapshot.getProperty("error",{}).toString().isEmpty(),
                "hosted successful recapture clears error status");
            f.pump(block,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.175f)<1e-5f
                &&std::abs(f.audio.getSample(1,block-1)+0.0875f)<1e-5f,
                "hosted recaptured state continues rendering after failures");
            (void)f.snapshot();
            // Timeout and a newer setState during the abandoned capture: the late
            // foreign result must never overwrite the newer accepted state/runtime.
            livePlugin=toneInstance.load();
            hostedCheck(livePlugin!=nullptr,"hosted timeout instance available");
            livePlugin->state={0.45f,-0.15f};
            toneCaptureBlock=true;toneCaptureBlockInstance=livePlugin;
            toneCaptureEntered=false;
            const auto timedStart=std::chrono::steady_clock::now();
            juce::MemoryBlock timedOut;
            f.p->getStateInformation(timedOut);
            const auto elapsedMs=std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now()-timedStart).count();
            hostedCheck(toneCaptureEntered.load()&&elapsedMs>=100&&elapsedMs<2000,
                "hosted recapture timeout is bounded and observed");
            auto timeoutXml=f.p->getXmlFromBinary(timedOut.getData(),
                static_cast<int>(timedOut.getSize()));
            auto* timeoutHosted=timeoutXml?timeoutXml->getChildByName("HostedInstrumentState"):nullptr;
            hostedCheck(timeoutHosted&&timeoutHosted->getStringAttribute("state")==toneBase64(0.7f,-0.35f),
                "hosted timed-out recapture preserves previous saved state");
            auto timeoutSnapshot=f.snapshot().getProperty("hostedInstrument",{});
            hostedCheck(timeoutSnapshot.getProperty("recaptureStatus",{}).toString()=="timeout"
                &&timeoutSnapshot.getProperty("error",{}).toString().contains("timed out"),
                "hosted timed-out recapture reports honest status");
            const auto setDuringCapture=setTone(0.2f,-0.1f);
            hostedCheck(static_cast<bool>(setDuringCapture.getProperty("ok",{})),
                "hosted setState accepted while abandoned capture is still blocked");
            f.pump(block,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.05f)<1e-5f
                &&std::abs(f.audio.getSample(1,block-1)+0.025f)<1e-5f,
                "hosted newer setState audio wins over abandoned capture");
            (void)f.snapshot();
            toneCaptureBlock=false;
            for(unsigned n=0;n<20000&&toneCaptureActive.load();++n)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            hostedCheck(!toneCaptureActive.load(),"hosted blocked capture released");
            for(unsigned n=0;n<200&&toneLive.load()!=1;++n){
                f.p->processBlock(f.flush,f.midi);f.midi.clear();
                (void)f.snapshot();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            hostedCheck(toneLive.load()==1,"hosted superseded capture runtime retired");
            livePlugin=toneInstance.load();
            hostedCheck(livePlugin!=nullptr,"hosted post-supersede instance available");
            livePlugin->state={0.8f,-0.4f};
            f.pump(block,0.75f,-0.5f);
            juce::MemoryBlock freshLive;
            f.p->getStateInformation(freshLive);
            auto freshXml=f.p->getXmlFromBinary(freshLive.getData(),
                static_cast<int>(freshLive.getSize()));
            auto* freshHosted=freshXml?freshXml->getChildByName("HostedInstrumentState"):nullptr;
            hostedCheck(freshHosted&&freshHosted->getStringAttribute("state")==toneBase64(0.8f,-0.4f),
                "hosted stale capture never overwrites newer live state");
            auto freshSnapshot=f.snapshot().getProperty("hostedInstrument",{});
            hostedCheck(freshSnapshot.getProperty("recaptureStatus",{}).toString()=="captured"
                &&freshSnapshot.getProperty("error",{}).toString().isEmpty(),
                "hosted recapture recovers after timeout and supersession");
            f.pump(block,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.2f)<1e-5f
                &&std::abs(f.audio.getSample(1,block-1)+0.1f)<1e-5f,
                "hosted recaptured live PCM persists after timeout recovery");
            (void)f.snapshot();
            // Recapture concurrent with live audio callbacks: no capture overlap
            // with processBlock and exact state after the audio thread stops.
            livePlugin=toneInstance.load();
            livePlugin->state={0.3f,-0.15f};
            f.pump(block,0.75f,-0.5f);
            std::atomic<bool> audioRunning{true};
            std::atomic<int> audioBlocks{0};
            std::thread audioThread([&]{
                juce::AudioBuffer<float> localAudio(2,block);
                juce::MidiBuffer localMidi;
                while(audioRunning.load(std::memory_order_acquire)){
                    for(int i=0;i<block;++i){
                        localAudio.setSample(0,i,0.75f);
                        localAudio.setSample(1,i,-0.5f);
                    }
                    f.p->processBlock(localAudio,localMidi);
                    localMidi.clear();
                    ++audioBlocks;
                }
            });
            for(unsigned n=0;n<20000&&audioBlocks.load()<8;++n)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            hostedCheck(audioBlocks.load()>=8,"hosted concurrent audio thread active");
            juce::MemoryBlock concurrentSave;
            const int concurrentOverlapBefore=toneCaptureOverlap.load();
            f.p->getStateInformation(concurrentSave);
            audioRunning=false;audioThread.join();
            hostedCheck(toneCaptureOverlap.load()==concurrentOverlapBefore,
                "hosted concurrent audio capture never overlaps processBlock");
            auto concurrentXml=f.p->getXmlFromBinary(concurrentSave.getData(),
                static_cast<int>(concurrentSave.getSize()));
            auto* concurrentHosted=concurrentXml
                ?concurrentXml->getChildByName("HostedInstrumentState"):nullptr;
            hostedCheck(concurrentHosted
                &&concurrentHosted->getStringAttribute("state")==toneBase64(0.3f,-0.15f),
                "hosted concurrent audio save recaptures exact state");
            f.pump(block,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.075f)<1e-5f
                &&std::abs(f.audio.getSample(1,block-1)+0.0375f)<1e-5f,
                "hosted audio resumes exact PCM after concurrent save");
            (void)f.snapshot();
        }
        // Unload returns to hardware source; old instance deleted only on message service.
        {
            const int destroyedBefore=toneDestroyed.load();
            const auto unloaded=hostedAction("unload",{});
            hostedCheck(static_cast<bool>(unloaded.getProperty("ok",{})),"hosted unload accepted");
            f.process(0.75f,-0.5f);
            hostedCheck(toneDestroyed.load()==destroyedBefore,
                "hosted unload does not delete plugin on audio callback");
            auto state=f.snapshot();
            hostedCheck(!static_cast<bool>(state.getProperty("hostedInstrument",{}).getProperty("selected",true))
                &&state.getProperty("mixer",{}).getProperty("inputs",{})[0]
                    .getProperty("sourceMode",{}).toString()=="stereo",
                "hosted unload returns explicit hardware source");
            hostedCheck(toneDestroyed.load()==destroyedBefore+1&&toneLive.load()==0,
                "retired hosted plugin deleted on message service");
            f.pump(4096,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-0.75f*0.5f*0.5f)<1e-5f,
                "hardware source after hosted unload");
        }
        // Plugin library: verified VST3/LV2 instrument/effect entries, stable key,
        // alias validation/collision, rename, missing status, effect open gate and
        // instrument open through the same hosted input load path.
        {
            auto libraryEntries=[](const juce::var& reply)->const juce::Array<juce::var>*{
                return reply.getProperty("pluginLibrary",{}).getProperty("entries",{}).getArray();
            };
            auto entryFor=[&](const juce::var& reply,const juce::String& reference){
                if(const auto* entries=libraryEntries(reply))
                    for(const auto& entry:*entries)
                        if(entry.getProperty("reference",{}).toString()==reference)return entry;
                return juce::var{};
            };
            const auto bundles=f.historyRoot.getChildFile("library-bundles");
            hostedCheck(bundles.createDirectory().wasOk(),"plugin library fixture root");
            const auto instrumentBundle=bundles.getChildFile("library-inst.lv2");
            const auto effectBundle=bundles.getChildFile("library-fx.lv2");
            writeHostedLv2Fixture(instrumentBundle,"http://aion.invalid/library/inst","Library Inst",true);
            writeHostedLv2Fixture(effectBundle,"http://aion.invalid/library/fx","Library Effect",false);
            auto scanBundles=[&](const juce::String& path){
                return pluginLibraryAction("scan",[&](juce::DynamicObject& o){
                    juce::Array<juce::var> paths;paths.add(path);o.setProperty("paths",paths);
                });
            };
            const auto scanned=scanBundles(bundles.getFullPathName());
            hostedCheck(static_cast<bool>(scanned.getProperty("ok",{})),"plugin library scan ok");
            const auto* discovered=scanned.getProperty("plugins",{}).getArray();
            hostedCheck(discovered!=nullptr&&discovered->size()==2,
                "plugin library scan returns both fixture plugins");
            juce::var discoveredInstrument,discoveredEffect;
            for(const auto& plugin:*discovered){
                const auto id=plugin.getProperty("identifier",{}).toString();
                if(id=="http://aion.invalid/library/inst")discoveredInstrument=plugin;
                if(id=="http://aion.invalid/library/fx")discoveredEffect=plugin;
            }
            hostedCheck(static_cast<bool>(discoveredInstrument.getProperty("isInstrument",{}))
                &&!static_cast<bool>(discoveredEffect.getProperty("isInstrument",{})),
                "plugin library keeps instrument and effect discovery distinct");
            hostedCheck(entryFor(scanned,"C1").isVoid(),"scan does not invent library entries");
            auto addFrom=[&](const juce::var& plugin,const char* reference,bool instrument){
                return pluginLibraryAction("add",[&](juce::DynamicObject& o){
                    o.setProperty("reference",juce::String(reference));
                    o.setProperty("format",plugin.getProperty("format",{}).toString());
                    o.setProperty("identifier",plugin.getProperty("identifier",{}).toString());
                    o.setProperty("uniqueId",plugin.getProperty("uniqueId",{}));
                });
            };
            const auto addedEffect=addFrom(discoveredEffect,"efx",false);
            hostedCheck(static_cast<bool>(addedEffect.getProperty("ok",{})),
                addedEffect.getProperty("error",{}).toString().toRawUTF8());
            const auto effectEntry=entryFor(addedEffect,"EFX");
            hostedCheck(!effectEntry.isVoid()
                &&effectEntry.getProperty("type",{}).toString()=="effect"
                &&!static_cast<bool>(effectEntry.getProperty("instrument",true))
                &&effectEntry.getProperty("status",{}).toString()=="ready"
                &&static_cast<juce::int64>(effectEntry.getProperty("key",{}))>0,
                "verified effect added with reference/type/status/key");
            const auto effectKey=static_cast<std::uint64_t>(static_cast<juce::int64>(addedEffect.getProperty("key",{})));
            const auto addedLv2Instrument=addFrom(discoveredInstrument,"lin",true);
            hostedCheck(static_cast<bool>(addedLv2Instrument.getProperty("ok",{})),
                addedLv2Instrument.getProperty("error",{}).toString().toRawUTF8());
            const auto lv2InstrumentEntry=entryFor(addedLv2Instrument,"LIN");
            hostedCheck(!lv2InstrumentEntry.isVoid()
                &&lv2InstrumentEntry.getProperty("type",{}).toString()=="instrument"
                &&static_cast<bool>(lv2InstrumentEntry.getProperty("instrument",{}))
                &&lv2InstrumentEntry.getProperty("identifier",{}).toString()
                    =="http://aion.invalid/library/inst",
                "verified LV2 instrument added with instrument type and stable identity");
            const auto lv2InstrumentKey=static_cast<std::uint64_t>(static_cast<juce::int64>(addedLv2Instrument.getProperty("key",{})));
            const auto duplicateReference=addFrom(discoveredInstrument,"EFX",true);
            hostedCheck(!static_cast<bool>(duplicateReference.getProperty("ok",true))
                &&duplicateReference.getProperty("error",{}).toString().contains("reference"),
                "duplicate plugin reference rejected");
            hostedCheck(libraryEntries(f.snapshot())!=nullptr
                &&libraryEntries(f.snapshot())->size()==2,
                "rejected add preserves library");
            const auto addedInstrument=pluginLibraryAction("add",[&](juce::DynamicObject& o){
                o.setProperty("reference","c1");
                o.setProperty("format","VST3");
                o.setProperty("identifier",juce::String(HostedTonePlugin::identity.identifier));
                o.setProperty("uniqueId",static_cast<juce::int64>(HostedTonePlugin::identity.uniqueId));
            });
            hostedCheck(static_cast<bool>(addedInstrument.getProperty("ok",{})),
                addedInstrument.getProperty("error",{}).toString().toRawUTF8());
            const auto instrumentEntry=entryFor(addedInstrument,"C1");
            hostedCheck(!instrumentEntry.isVoid()
                &&instrumentEntry.getProperty("type",{}).toString()=="instrument"
                &&static_cast<bool>(instrumentEntry.getProperty("instrument",{}))
                &&instrumentEntry.getProperty("status",{}).toString()=="ready",
                "verified instrument added with reference C1");
            const auto instrumentKey=static_cast<std::uint64_t>(static_cast<juce::int64>(addedInstrument.getProperty("key",{})));
            hostedCheck(instrumentKey!=effectKey&&instrumentKey>effectKey,
                "stable library keys increase independently of aliases");
            const auto duplicateIdentity=pluginLibraryAction("add",[&](juce::DynamicObject& o){
                o.setProperty("reference","other");
                o.setProperty("format","VST3");
                o.setProperty("identifier",juce::String(HostedTonePlugin::identity.identifier));
                o.setProperty("uniqueId",static_cast<juce::int64>(HostedTonePlugin::identity.uniqueId));
            });
            hostedCheck(!static_cast<bool>(duplicateIdentity.getProperty("ok",true)),
                "duplicate plugin identity rejected");
            const auto invalidAlias=pluginLibraryAction("rename",[&](juce::DynamicObject& o){
                o.setProperty("key",static_cast<juce::int64>(effectKey));
                o.setProperty("reference","1bad");
            });
            hostedCheck(!static_cast<bool>(invalidAlias.getProperty("ok",true)),
                "invalid plugin reference rejected");
            const auto renamed=pluginLibraryAction("rename",[&](juce::DynamicObject& o){
                o.setProperty("key",static_cast<juce::int64>(effectKey));
                o.setProperty("reference","space_1");
            });
            hostedCheck(static_cast<bool>(renamed.getProperty("ok",{}))
                &&renamed.getProperty("reference",{}).toString()=="SPACE_1"
                &&entryFor(renamed,"SPACE_1").getProperty("identifier",{}).toString()
                    =="http://aion.invalid/library/fx"
                &&entryFor(renamed,"SPACE_1").getProperty("status",{}).toString()=="ready",
                "rename changes display reference while preserving identity/status");
            const auto collisionRename=pluginLibraryAction("rename",[&](juce::DynamicObject& o){
                o.setProperty("key",static_cast<juce::int64>(effectKey));
                o.setProperty("reference","c1");
            });
            hostedCheck(!static_cast<bool>(collisionRename.getProperty("ok",true))
                &&collisionRename.getProperty("error",{}).toString().contains("exists"),
                "rename collision rejected without editing library");
            const auto openEffect=pluginLibraryAction("open",[&](juce::DynamicObject& o){
                o.setProperty("key",static_cast<juce::int64>(effectKey));
            });
            hostedCheck(!static_cast<bool>(openEffect.getProperty("ok",true))
                &&!openEffect.getProperty("error",{}).toString().isEmpty()
                &&!static_cast<bool>(f.snapshot().getProperty("hostedInstrument",{}).getProperty("selected",true))
                &&!static_cast<bool>(f.snapshot().getProperty("hostedEffect",{}).getProperty("selected",true)),
                "missing-effect binary open fails honestly without loading an instrument or fake effect");
            stripResult(f);
            const int beforeLibraryLoad=toneCreated.load();
            const auto openInstrument=pluginLibraryAction("open",[&](juce::DynamicObject& o){
                o.setProperty("key",static_cast<juce::int64>(instrumentKey));
            });
            hostedCheck(static_cast<bool>(openInstrument.getProperty("ok",{})),
                openInstrument.getProperty("error",{}).toString().toRawUTF8());
            hostedCheck(toneCreated.load()==beforeLibraryLoad+1,
                "library instrument open creates one hosted runtime");
            const auto openedInstrument=f.snapshot().getProperty("hostedInstrument",{});
            hostedCheck(static_cast<bool>(openedInstrument.getProperty("selected",{}))
                &&openedInstrument.getProperty("status",{}).toString()=="ready"
                &&f.snapshot().getProperty("mixer",{}).getProperty("inputs",{})[0]
                    .getProperty("sourceMode",{}).toString()=="hosted-instrument",
                "library open selects the verified instrument as InputId 0 source");
            f.pump(4096,0.75f,-0.5f);
            hostedCheck(std::abs(f.audio.getSample(0,block-1)-rawLeft*0.25f)<1e-5f
                &&std::abs(f.audio.getSample(1,block-1)-rawRight*0.25f)<1e-5f,
                "library opened instrument renders through the existing input path");
            hostedCheck(static_cast<bool>(hostedAction("unload",{}).getProperty("ok",{})),
                "library test unloads hosted input");
            hostedCheck(effectBundle.deleteRecursively(),
                "plugin library removed-effect fixture cleanup");
            const auto rescanned=scanBundles(bundles.getFullPathName());
            hostedCheck(static_cast<bool>(rescanned.getProperty("ok",{}))
                &&entryFor(rescanned,"SPACE_1").getProperty("status",{}).toString()=="missing"
                &&entryFor(rescanned,"C1").getProperty("status",{}).toString()=="missing",
                "rescan marks absent library plugins missing");
            const auto removed=pluginLibraryAction("remove",[&](juce::DynamicObject& o){
                o.setProperty("key",static_cast<juce::int64>(effectKey));
            });
            hostedCheck(static_cast<bool>(removed.getProperty("ok",{}))
                &&entryFor(removed,"SPACE_1").isVoid()
                &&libraryEntries(removed)!=nullptr&&libraryEntries(removed)->size()==2,
                "library remove deletes only the selected entry");
            const auto removedLv2=pluginLibraryAction("remove",[&](juce::DynamicObject& o){
                o.setProperty("key",static_cast<juce::int64>(lv2InstrumentKey));
            });
            hostedCheck(static_cast<bool>(removedLv2.getProperty("ok",{}))
                &&libraryEntries(removedLv2)!=nullptr&&libraryEntries(removedLv2)->size()==1,
                "library removes the temporary LV2 instrument entry");
            const auto readOnly=pluginLibraryAction("list",{},false);
            hostedCheck(static_cast<bool>(readOnly.getProperty("ok",{}))
                &&entryFor(readOnly,"C1").getProperty("status",{}).toString()=="missing",
                "plugin library list is read-only without an envelope");
        }
        // Save/load hosted project archive through the shared project transaction.
        {
            const auto projectRoot=f.historyRoot.getChildFile("hosted-project");
            masterCheck(projectRoot.createDirectory().wasOk(),"hosted project fixture dir");
            const auto archive=projectRoot.getChildFile("hosted.aionp");
            const auto restore=load();
            hostedCheck(static_cast<bool>(restore.getProperty("ok",{})),"hosted project source load");
            hostedCheck(static_cast<bool>(setTone(0.4f,-0.2f).getProperty("ok",{})),"hosted project state load");
            f.pump(4096,0.75f,-0.5f);
            auto* projectLivePlugin=toneInstance.load();
            hostedCheck(projectLivePlugin!=nullptr,"hosted project live instance available");
            projectLivePlugin->state={0.5f,-0.25f};
            f.pump(block,0.75f,-0.5f);
            auto snapshot=f.snapshot();
            auto save=f.call([&](juce::DynamicObject& o){
                o.setProperty("operation","project");o.setProperty("action","save");
                o.setProperty("path",archive.getFullPathName());
                o.setProperty("overwrite",false);o.setProperty("projectName","Hosted Project");
                o.setProperty("generation",static_cast<int>(snapshot.getProperty("generation",{})));
                o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            });
            masterCheck(static_cast<bool>(save.getProperty("ok",{})),
                save.getProperty("error",{}).toString().toRawUTF8());
            const auto saveWanted=static_cast<int>(save.getProperty("requestId",{}));
            for(unsigned n=0;n<20000;++n){
                f.p->processBlock(f.flush,f.midi);f.midi.clear();
                snapshot=f.snapshot();
                if(static_cast<int>(snapshot.getProperty("projectSaveRequest",{}))==saveWanted
                    &&!static_cast<bool>(snapshot.getProperty("projectSaveBusy",true)))break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            masterCheck(snapshot.getProperty("projectSaveState",{}).toString()=="saved",
                "hosted project archive saved");
            const auto beforeOpenCreated=toneCreated.load();
            const int beforeOpenLive=toneLive.load();
            auto restored=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{},nullptr,nullptr,
                projectRoot.getChildFile("restore-recent.json"),projectRoot.getChildFile("restore-recovery"));
            restored->setPlayConfigDetails(2,2,48000,block);
            restored->prepareToPlay(48000,block);
            juce::AudioBuffer<float> restoreAudio(2,block);
            juce::MidiBuffer restoreMidi;
            auto restorePump=[&](float left,float right){
                for(int i=0;i<block;++i){restoreAudio.setSample(0,i,left);restoreAudio.setSample(1,i,right);}
                restored->processBlock(restoreAudio,restoreMidi);restoreMidi.clear();
            };
            auto snapshotOf=[&](AionProcessor& processor){
                return processor.request({juce::JSON::parse(R"({"operation":"snapshot"})")});
            };
            auto openRequest=[&](AionProcessor& processor){
                auto request=juce::JSON::parse(R"({"operation":"project","action":"open"})");
                request.getDynamicObject()->setProperty("path",archive.getFullPathName());
                return processor.request({request});
            };
            auto waitOpen=[&](AionProcessor& processor,const juce::var& reply,const char* why){
                const int wanted=static_cast<int>(reply.getProperty("requestId",{}));
                juce::var state;
                for(unsigned n=0;n<20000;++n){
                    restorePump(0.75f,-0.5f);
                    state=snapshotOf(processor);
                    if(static_cast<int>(state.getProperty("projectOpenRequest",{}))==wanted
                        &&!static_cast<bool>(state.getProperty("projectOpenBusy",true)))return state;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                masterCheck(false,why);return state;
            };
            // Unavailable plugin during project open fails closed before commit.
            restorePump(0.75f,-0.5f);
            auto missingFactoryOpen=openRequest(*restored);
            auto missingState=waitOpen(*restored,missingFactoryOpen,
                "project open without hosted plugin terminal");
            hostedCheck(missingState.getProperty("projectOpenState",{}).toString()=="failed",
                "unavailable hosted project open rejected");
            hostedCheck(!static_cast<bool>(missingState.getProperty("hostedInstrument",{}).getProperty("selected",true))
                &&missingState.getProperty("mixer",{}).getProperty("inputs",{})[0]
                    .getProperty("sourceMode",{}).toString()=="stereo",
                "rejected hosted project open preserves prior session");
            installFactory(*restored);
            auto validOpen=openRequest(*restored);
            auto opened=waitOpen(*restored,validOpen,"project open with hosted plugin terminal");
            hostedCheck(opened.getProperty("projectOpenState",{}).toString()=="opened",
                (juce::String("hosted project open: ")+opened.getProperty("projectOpenStatus",{}).toString()).toRawUTF8());
            hostedCheck(toneCreated.load()>beforeOpenCreated&&toneLive.load()==beforeOpenLive+1,
                "hosted project open creates plugin instance");
            hostedCheck(static_cast<bool>(opened.getProperty("hostedInstrument",{}).getProperty("selected",false))
                &&opened.getProperty("hostedInstrument",{}).getProperty("identifier",{}).toString()
                    ==juce::String(HostedTonePlugin::identity.identifier),
                "hosted project open restores identity/source");
            {
                const auto* entries=opened.getProperty("pluginLibrary",{}).getProperty("entries",{}).getArray();
                bool restoredEntry=false;
                if(entries)for(const auto& entry:*entries)
                    if(entry.getProperty("reference",{}).toString()=="C1"
                        &&entry.getProperty("format",{}).toString()=="VST3"
                        &&entry.getProperty("type",{}).toString()=="instrument"
                        &&entry.getProperty("status",{}).toString()=="unscanned")
                        restoredEntry=true;
                hostedCheck(restoredEntry,
                    "hosted project open restores plugin library entries honestly as unscanned");
            }
            for(unsigned n=0;n<80;++n)restorePump(0.75f,-0.5f);
            hostedCheck(std::abs(restoreAudio.getSample(0,block-1)-0.125f)<1e-5f
                &&std::abs(restoreAudio.getSample(1,block-1)+0.0625f)<1e-5f,
                "hosted project open renders recaptured live state audio");
            // Restore previous fixture cleanup: destroy restored processor before removing root.
            restored.reset();
        }
    }
    // Hosted instrument panic: detach the active runtime on the audio callback,
    // reset the plugin off-audio on the message owner, then resume unchanged.
    {
        MixerFixture panicFixture(block);
        installFactory(*panicFixture.p);
        stripResult(panicFixture);
        panicFixture.pump(block,0.75f,-0.5f);
        const auto loaded=panicFixture.call([&](juce::DynamicObject& o){
            o.setProperty("operation","hostedInstrument");o.setProperty("action","load");
            o.setProperty("format","VST3");
            o.setProperty("identifier",juce::String(HostedTonePlugin::identity.identifier));
            o.setProperty("uniqueId",static_cast<juce::int64>(HostedTonePlugin::identity.uniqueId));
            o.setProperty("generation",static_cast<int>(panicFixture.snapshot().getProperty("generation",{})));
            o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        });
        hostedCheck(static_cast<bool>(loaded.getProperty("ok",{})),
            loaded.getProperty("error",{}).toString().toRawUTF8());
        panicFixture.pump(4096,0.75f,-0.5f);
        hostedCheck(static_cast<bool>(panicFixture.snapshot().getProperty("hostedInstrument",{})
            .getProperty("selected",false)),"hosted panic instrument selected");
        const int resetsBefore=toneResets.load();
        const auto panicReply=panicFixture.call([](juce::DynamicObject& o){
            o.setProperty("operation","panic");
        });
        hostedCheck(static_cast<bool>(panicReply.getProperty("ok",{}))
            &&static_cast<bool>(panicReply.getProperty("panic",{})),
            "hosted instrument panic admitted");
        panicFixture.process(0.75f,-0.5f);
        hostedCheck(toneResets.load()==resetsBefore,
            "hosted instrument panic does not call plugin reset on the audio callback");
        const auto afterPanic=panicFixture.snapshot();
        hostedCheck(toneResets.load()==resetsBefore+1,
            "hosted instrument panic resets the plugin on the message owner");
        hostedCheck(static_cast<bool>(afterPanic.getProperty("hostedInstrument",{})
                .getProperty("selected",false))
            &&afterPanic.getProperty("hostedInstrument",{}).getProperty("identifier",{}).toString()
                ==juce::String(HostedTonePlugin::identity.identifier)
            &&afterPanic.getProperty("hostedInstrument",{}).getProperty("status",{}).toString()=="ready",
            "hosted instrument panic preserves identity/status");
        panicFixture.pump(16384,0.75f,-0.5f);
        hostedCheck(std::abs(panicFixture.audio.getSample(0,block-1)-rawLeft*0.25f)<1e-5f
            &&std::abs(panicFixture.audio.getSample(1,block-1)-rawRight*0.25f)<1e-5f,
            "hosted instrument resurfaces with intact DSP after panic reset");
    }
    std::cout<<"PASS: hosted InputId 0 VST3/LV2 owner plumbing, stereo routing, stems, state, failure and project open at "<<block<<'\n';
    if(const auto result=hostedEffectProcessorTests(block))return result;
    if(const auto result=hostedEffectChainProcessorTests(block))return result;
    return hostedD6LatencyProcessorTests(block);
}
namespace hosted_fixture {
struct D6DelayEffectSource final : aion::HostedEffectSource {
    int latency=0;
    bool available=true;
    std::vector<float> ringLeft,ringRight;
    int ringPosition=0;
    explicit D6DelayEffectSource(int frames):latency(frames),
        ringLeft(static_cast<std::size_t>(std::max(0,frames)),0.0f),
        ringRight(static_cast<std::size_t>(std::max(0,frames)),0.0f) {}
    void beginBlock(std::uint64_t) noexcept override {}
    bool hasActiveEffect() const noexcept override {return available;}
    int slotLatencySamples(std::uint32_t slot) const noexcept override {
        return available&&slot==0?latency:0;
    }
    bool renderSlot(std::uint32_t slot,float* left,float* right,int frames) noexcept override {
        if(slot!=0||!available||!left||!right||frames<0)return false;
        if(latency<=0)return true;
        if(static_cast<int>(ringLeft.size())!=latency){
            ringLeft.assign(static_cast<std::size_t>(latency),0.0f);
            ringRight.assign(static_cast<std::size_t>(latency),0.0f);
            ringPosition=0;
        }
        for(int i=0;i<frames;++i){
            const auto position=static_cast<std::size_t>(ringPosition);
            const float inLeft=left[i],inRight=right[i];
            left[i]=ringLeft[position];right[i]=ringRight[position];
            ringLeft[position]=inLeft;ringRight[position]=inRight;
            if(++ringPosition>=latency)ringPosition=0;
        }
        return true;
    }
    bool render(float* left,float* right,int frames) noexcept override {
        return renderSlot(0,left,right,frames);
    }
    void endBlock() noexcept override {}
};
struct D6ReportingInstrumentSource final : aion::HostedInstrumentSource {
    int latency=0;
    bool available=true;
    float signal=0.0f;
    explicit D6ReportingInstrumentSource(int frames):latency(frames){}
    void beginBlock() noexcept override {}
    int activeLatencySamples() const noexcept override {return available?latency:0;}
    bool render(float* left,float* right,int frames,const aion::MidiEvent*,
                std::size_t,std::uint32_t) noexcept override {
        if(!available||!left||!right||frames<0)return false;
        for(int i=0;i<frames;++i){left[i]=signal;right[i]=-signal;}
        return true;
    }
    void endBlock() noexcept override {}
};
// Reports and causally applies an instrument latency, emitting a zero-mean
// stereo impulse pair at performance frames first/second (plugin output is
// latency frames later).
struct D6ImpulseInstrumentSource final : aion::HostedInstrumentSource {
    int latency=0;
    int first=-1,second=-1;
    float left=0.0f,right=0.0f;
    std::uint64_t frame=0;
    explicit D6ImpulseInstrumentSource(int frames):latency(frames){}
    void beginBlock() noexcept override {}
    int activeLatencySamples() const noexcept override {return latency;}
    bool render(float* outLeft,float* outRight,int frames,const aion::MidiEvent*,
                std::size_t,std::uint32_t) noexcept override {
        if(!outLeft||!outRight||frames<0)return false;
        const auto firstAt=static_cast<std::uint64_t>(std::max(0,first+latency));
        const auto secondAt=static_cast<std::uint64_t>(std::max(0,second+latency));
        for(int i=0;i<frames;++i,++frame){
            outLeft[i]=0.0f;outRight[i]=0.0f;
            if(first>=0&&frame==firstAt){outLeft[i]=left;outRight[i]=right;}
            else if(second>=0&&frame==secondAt){outLeft[i]=-left;outRight[i]=-right;}
        }
        return true;
    }
    void endBlock() noexcept override {}
};
std::pair<std::vector<float>,std::vector<float>> runHostedD6Monitor(aion::Engine& engine,int block,int frames){
    std::vector<float> left(static_cast<std::size_t>(block),0.0f),right(static_cast<std::size_t>(block),0.0f);
    float* channels[2]{left.data(),right.data()};
    std::vector<float> outLeft,outRight;
    outLeft.reserve(static_cast<std::size_t>(frames));outRight.reserve(static_cast<std::size_t>(frames));
    for(int offset=0;offset<frames;offset+=block){
        std::fill(left.begin(),left.end(),0.0f);std::fill(right.begin(),right.end(),0.0f);
        engine.process(channels,2,block);
        outLeft.insert(outLeft.end(),left.begin(),left.end());
        outRight.insert(outRight.end(),right.begin(),right.end());
    }
    return {std::move(outLeft),std::move(outRight)};
}
void hostedD6CoreLatencyTests(int block){
    using namespace hosted_fixture;
    hostedCheck(block==64||block==128,"hosted D6 core latency block");
    const int frames=384;
    auto configureClock=[&](aion::Engine& engine){
        engine.setTarget(1.0f);engine.setMonitoring(true);
        engine.configureSync({aion::SyncMode::off,120,1,4,4,false,false});
        engine.setMetronome(true,0.5f);
    };
    auto referenceStorage=std::make_unique<aion::Engine>();
    auto& reference=*referenceStorage;
    reference.prepare(48000.0,8192);
    configureClock(reference);
    reference.configureMixer(aion::MixerSettings{});
    const auto refMonitor=runHostedD6Monitor(reference,block,frames);
    double referenceEnergy=0;
    for(int i=0;i<frames;++i)
        referenceEnergy+=std::abs(refMonitor.first[static_cast<std::size_t>(i)])
            +std::abs(refMonitor.second[static_cast<std::size_t>(i)]);
    hostedCheck(referenceEnergy>1e-4,"hosted D6 native click reference is audible");
    auto compareShifted=[&](const aion::Engine& engine,const std::vector<float>& outLeft,
            const std::vector<float>& outRight,int latency,const char* why){
        hostedCheck(engine.appliedHostedInputLatencySamples()==latency
            &&engine.appliedHostedEffectLatencySamples()==0&&!engine.appliedHostedLatencyQuarantined(),why);
        for(int i=0;i<frames;++i){
            const auto index=static_cast<std::size_t>(i);
            const float expectedLeft=i>=latency?refMonitor.first[static_cast<std::size_t>(i-latency)]:0.0f;
            const float expectedRight=i>=latency?refMonitor.second[static_cast<std::size_t>(i-latency)]:0.0f;
            hostedCheck(std::abs(outLeft[index]-expectedLeft)<1e-6f
                &&std::abs(outRight[index]-expectedRight)<1e-6f,why);
        }
    };
    {
        D6DelayEffectSource effect(17);
        auto engineStorage=std::make_unique<aion::Engine>();
        auto& engine=*engineStorage;
        engine.setHostedEffectSource(&effect);
        engine.prepare(48000.0,8192);
        configureClock(engine);
        aion::MixerSettings settings{};
        settings.input.order.steps[0].hosted=true;settings.input.order.steps[0].hostSlot=0;
        settings.input.order.size=1;
        engine.configureMixer(settings);
        const auto out=runHostedD6Monitor(engine,block,frames);
        hostedCheck(engine.appliedHostedEffectLatencySamples()==17,
            "hosted D6 effect chain latency applied");
        hostedCheck(engine.appliedHostedInputLatencySamples()==17,
            "hosted D6 total latency includes effect chain");
        for(int i=0;i<frames;++i){
            const auto index=static_cast<std::size_t>(i);
            const float expectedLeft=i>=17?refMonitor.first[static_cast<std::size_t>(i-17)]:0.0f;
            const float expectedRight=i>=17?refMonitor.second[static_cast<std::size_t>(i-17)]:0.0f;
            hostedCheck(std::abs(out.first[index]-expectedLeft)<1e-6f
                &&std::abs(out.second[index]-expectedRight)<1e-6f,
                "hosted D6 native click is delayed with hosted effect chain latency");
        }
    }
    {
        D6ReportingInstrumentSource instrument(17);
        auto engineStorage=std::make_unique<aion::Engine>();
        auto& engine=*engineStorage;
        engine.setHostedInstrumentSource(&instrument);
        engine.prepare(48000.0,8192);
        configureClock(engine);
        aion::MixerSettings settings{};
        settings.input.sourceMode=aion::InputSourceMode::hostedInstrument;
        engine.configureMixer(settings);
        const auto out=runHostedD6Monitor(engine,block,frames);
        compareShifted(engine,out.first,out.second,17,
            "hosted D6 native click aligns with hosted instrument prepared latency");
    }
    {
        D6ReportingInstrumentSource instrument(0);
        auto engineStorage=std::make_unique<aion::Engine>();
        auto& engine=*engineStorage;
        engine.setHostedInstrumentSource(&instrument);
        engine.prepare(48000.0,8192);
        configureClock(engine);
        aion::MixerSettings settings{};
        settings.input.sourceMode=aion::InputSourceMode::hostedInstrument;
        engine.configureMixer(settings);
        const auto out=runHostedD6Monitor(engine,block,frames);
        compareShifted(engine,out.first,out.second,0,
            "hosted D6 zero reported latency keeps native path unchanged");
    }
    // A failed hosted instrument fails closed to silence even with an active
    // hosted effect chain: no stale DRY delay pre-roll or effect tail leaks.
    {
        D6ReportingInstrumentSource instrument(0);
        instrument.signal=0.25f;
        D6DelayEffectSource effect(17);
        auto engineStorage=std::make_unique<aion::Engine>();
        auto& engine=*engineStorage;
        engine.setHostedInstrumentSource(&instrument);
        engine.setHostedEffectSource(&effect);
        engine.prepare(48000.0,4096);
        engine.setTarget(1.0f);engine.setMonitoring(true);
        engine.configureSync({aion::SyncMode::off,120,1,4,4,false,false});
        engine.setMetronome(false,0.0f);
        aion::MixerSettings settings{};
        settings.input.sourceMode=aion::InputSourceMode::hostedInstrument;
        settings.input.order.steps[0].hosted=true;settings.input.order.steps[0].hostSlot=0;
        settings.input.order.size=1;
        engine.configureMixer(settings);
        const auto healthy=runHostedD6Monitor(engine,block,block);
        bool healthyEnergy=false;
        for(float value:healthy.first)healthyEnergy|=std::abs(value)>1e-4f;
        hostedCheck(healthyEnergy,"D6 hosted source/effect healthy signal reaches monitor");
        instrument.available=false;
        const auto failed=runHostedD6Monitor(engine,block,block);
        for(int i=0;i<block;++i)
            hostedCheck(std::abs(failed.first[static_cast<std::size_t>(i)])<1e-6f
                &&std::abs(failed.second[static_cast<std::size_t>(i)])<1e-6f,
                "failed hosted instrument fails closed without stale delayed history");
        instrument.available=true;instrument.signal=0.0f;
    }
    {
        D6DelayEffectSource effect(aion::hostedInputMaxLatencySamples+1);
        auto engineStorage=std::make_unique<aion::Engine>();
        auto& engine=*engineStorage;
        engine.setHostedEffectSource(&effect);
        engine.prepare(48000.0,4096);
        configureClock(engine);
        engine.setMetronome(false,0.0f);
        aion::MixerSettings settings{};
        settings.input.order.steps[0].hosted=true;settings.input.order.steps[0].hostSlot=0;
        settings.input.order.size=1;
        engine.configureMixer(settings);
        const auto out=runHostedD6Monitor(engine,block,block);
        hostedCheck(engine.appliedHostedLatencyQuarantined()
            &&engine.appliedHostedInputLatencySamples()==0
            &&engine.appliedHostedEffectLatencySamples()==0,
            "over-bound hosted chain latency quarantines instead of unbounded delay");
        for(int i=0;i<block;++i)
            hostedCheck(std::abs(out.first[static_cast<std::size_t>(i)])<1e-6f,
                "quarantined hosted input fails closed");
    }
    // Native loop playback/master and EXP ALL loop stems shift by the same
    // total hosted latency while ordinary native-only runs stay unchanged.
    {
        struct LoopTake {
            std::vector<float> masterL,masterR,dryL,dryR,wetL,wetR;
        };
        auto makeLoopEngine=[&](D6DelayEffectSource* effect){
            auto engine=std::make_unique<aion::Engine>();
            if(effect)engine->setHostedEffectSource(effect);
            engine->prepare(48000.0,4096);
            engine->setMonitoring(false);
            engine->setTarget(1.0f);
            engine->configureSync({aion::SyncMode::off,120,1,4,4,false,false});
            engine->setAutoPlay(false);
            if(effect){
                aion::MixerSettings settings{};
                settings.input.order.steps[0].hosted=true;settings.input.order.steps[0].hostSlot=0;
                settings.input.order.size=1;
                hostedCheck(engine->configureMixer(settings),"D6 loop engine hosted chain config");
            }
            return engine;
        };
        constexpr int clipFrames=512,loopImpulse=300,takeFrames=512;
        std::vector<float> clipLeft(static_cast<std::size_t>(clipFrames),0.0f);
        std::vector<float> clipRight(static_cast<std::size_t>(clipFrames),0.0f);
        clipLeft[static_cast<std::size_t>(loopImpulse)]=0.8f;
        clipRight[static_cast<std::size_t>(loopImpulse)]=-0.4f;
        auto runLoopTake=[&](aion::Engine& engine){
            std::vector<float> oneLeft(1,0.0f),oneRight(1,0.0f);
            float* oneChannels[2]{oneLeft.data(),oneRight.data()};
            std::vector<float> warmLeft(static_cast<std::size_t>(block),0.0f);
            std::vector<float> warmRight(static_cast<std::size_t>(block),0.0f);
            float* warmChannels[2]{warmLeft.data(),warmRight.data()};
            for(int n=0;n<2048;n+=block)engine.process(warmChannels,2,block);
            aion::EngineView view{};
            engine.process(oneChannels,2,1);
            while(engine.popView(view)){}
            hostedCheck(engine.enqueueLoad(0,view.tracks[0].clearEpoch,engine.generation(),
                48000.0,2,std::vector<float>(clipLeft),std::vector<float>(clipRight),91),
                "D6 native loop load admitted");
            aion::LoopBank::LoadResult loadResult{};
            for(unsigned n=0;n<20000&&loadResult.requestId!=91;++n){
                engine.process(oneChannels,2,1);
                if(engine.popLoadResult(loadResult)&&loadResult.requestId==91)break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            hostedCheck(loadResult.requestId==91&&loadResult.status==aion::LoopBank::LoadStatus::accepted,
                "D6 native loop load accepted");
            hostedCheck(engine.prepareMasterRecordLoopStems(aion::LoopTrackMask{1}),
                "D6 native loop stem prepare");
            const auto token=engine.generation()+1000u;
            hostedCheck(engine.startMasterRecord(token,aion::LoopTrackMask{1}),
                "D6 native loop master start");
            hostedCheck(engine.enqueueLoop({aion::LoopAction::play,0,2,engine.generation(),0,0}),
                "D6 native loop play admitted");
            std::vector<float> l(static_cast<std::size_t>(block),0.0f),r(static_cast<std::size_t>(block),0.0f);
            float* channels[2]{l.data(),r.data()};
            for(int offset=0;offset<takeFrames;offset+=block){
                std::fill(l.begin(),l.end(),0.0f);std::fill(r.begin(),r.end(),0.0f);
                engine.process(channels,2,block);
            }
            hostedCheck(engine.stopMasterRecord(token),"D6 native loop master stop");
            engine.process(nullptr,0,0);
            LoopTake out;
            for(auto* field:{&out.masterL,&out.masterR,&out.dryL,&out.dryR,&out.wetL,&out.wetR})
                field->assign(static_cast<std::size_t>(takeFrames),0.0f);
            std::vector<float> dryL(static_cast<std::size_t>(takeFrames),0.0f);
            std::vector<float> dryR(static_cast<std::size_t>(takeFrames),0.0f);
            std::vector<float> wetL(static_cast<std::size_t>(takeFrames),0.0f);
            std::vector<float> wetR(static_cast<std::size_t>(takeFrames),0.0f);
            std::vector<float> loopDryL(static_cast<std::size_t>(takeFrames),0.0f);
            std::vector<float> loopDryR(static_cast<std::size_t>(takeFrames),0.0f);
            std::vector<float> loopWetL(static_cast<std::size_t>(takeFrames),0.0f);
            std::vector<float> loopWetR(static_cast<std::size_t>(takeFrames),0.0f);
            unsigned total=0;
            while(engine.availableMasterRecord()!=0){
                float* loopDryLeft[1]{loopDryL.data()+total};
                float* loopDryRight[1]{loopDryR.data()+total};
                float* loopWetLeft[1]{loopWetL.data()+total};
                float* loopWetRight[1]{loopWetR.data()+total};
                unsigned got=0;
                hostedCheck(engine.drainMasterRecordWithAllStems(
                    out.masterL.data()+total,out.masterR.data()+total,
                    dryL.data()+total,dryR.data()+total,wetL.data()+total,wetR.data()+total,
                    loopDryLeft,loopDryRight,loopWetLeft,loopWetRight,1,takeFrames-total,got),
                    "D6 native loop master drain");
                if(!got)break;
                total+=got;
            }
            hostedCheck(total==static_cast<unsigned>(takeFrames),"D6 native loop take exact frames");
            out.dryL=loopDryL;out.dryR=loopDryR;out.wetL=loopWetL;out.wetR=loopWetR;
            return out;
        };
        auto nativeEngine=makeLoopEngine(nullptr);
        const auto native=runLoopTake(*nativeEngine);
        double energy=0;
        for(int i=0;i<takeFrames;++i)
            energy+=std::abs(native.masterL[static_cast<std::size_t>(i)])
                +std::abs(native.wetL[static_cast<std::size_t>(i)]);
        hostedCheck(energy>1e-3,"D6 native loop take carries signal");
        D6DelayEffectSource effect(17);
        auto hostedEngine=makeLoopEngine(&effect);
        const auto shifted=runLoopTake(*hostedEngine);
        hostedCheck(hostedEngine->appliedHostedInputLatencySamples()==17,
            "D6 native loop take applies hosted total latency");
        for(int i=0;i<takeFrames;++i){
            const auto index=static_cast<std::size_t>(i);
            const auto prev=static_cast<std::size_t>(i>=17?i-17:0);
            const bool source= i>=17;
            const bool ok=std::abs(shifted.masterL[index]-(source?native.masterL[prev]:0.0f))<1e-6f
                &&std::abs(shifted.masterR[index]-(source?native.masterR[prev]:0.0f))<1e-6f
                &&std::abs(shifted.dryL[index]-(source?native.dryL[prev]:0.0f))<1e-6f
                &&std::abs(shifted.dryR[index]-(source?native.dryR[prev]:0.0f))<1e-6f
                &&std::abs(shifted.wetL[index]-(source?native.wetL[prev]:0.0f))<1e-6f
                &&std::abs(shifted.wetR[index]-(source?native.wetR[prev]:0.0f))<1e-6f;
            hostedCheck(ok,"D6 native loop master and EXP ALL stems share hosted latency timeline");
        }
    }
    // Reproduces the hosted-loop double-delay defect: record an impulse pair
    // through the hosted instrument + effect chain, finalize the loop, then
    // play it with the monitor click and an identical pre-existing native loop.
    // The recorded clip must store the impulse on the grid timeline and play
    // once delayed in exact alignment with click and native loop (at 64/128).
    {
        const int instrumentLatency=11,effectLatency=17,totalLatency=instrumentLatency+effectLatency;
        constexpr int recordingFrames=512,impulseFrame=300,secondImpulseFrame=400;
        hostedCheck(impulseFrame>240&&secondImpulseFrame<recordingFrames&&secondImpulseFrame+totalLatency<recordingFrames,
            "D6 recorded impulse fixture bounds");
        const float impulseLeft=0.8f,impulseRight=-0.4f;
        D6ImpulseInstrumentSource recordInstrument(instrumentLatency);
        recordInstrument.first=impulseFrame;recordInstrument.second=secondImpulseFrame;
        recordInstrument.left=impulseLeft;recordInstrument.right=impulseRight;
        D6DelayEffectSource recordEffect(effectLatency);
        auto recorded=std::make_unique<aion::Engine>();
        recorded->setHostedInstrumentSource(&recordInstrument);
        recorded->setHostedEffectSource(&recordEffect);
        recorded->prepare(48000.0,4096);
        recorded->configureSync({aion::SyncMode::off,120,1,4,4,false,false});
        recorded->setMonitoring(false);recorded->setTarget(1.0f);recorded->setAutoPlay(false);
        aion::MixerSettings hostedSettings{};
        hostedSettings.input.sourceMode=aion::InputSourceMode::hostedInstrument;
        hostedSettings.input.order.steps[0].hosted=true;hostedSettings.input.order.steps[0].hostSlot=0;
        hostedSettings.input.order.size=1;
        hostedCheck(recorded->configureMixer(hostedSettings),"D6 recorded hosted chain config");
        const auto recordGeneration=recorded->generation();
        hostedCheck(recorded->enqueueLoop({aion::LoopAction::record,0,1,recordGeneration,0,0}),
            "D6 recorded hosted loop record admitted");
        std::vector<float> zeroLeft(static_cast<std::size_t>(block),0.0f);
        std::vector<float> zeroRight(static_cast<std::size_t>(block),0.0f);
        float* zeroChannels[2]{zeroLeft.data(),zeroRight.data()};
        for(int offset=0;offset<recordingFrames;offset+=block)
            recorded->process(zeroChannels,2,block);
        hostedCheck(recorded->enqueueLoop({aion::LoopAction::finish,0,2,recordGeneration,0,0}),
            "D6 recorded hosted loop finish admitted");
        recorded->process(zeroChannels,2,1);
        aion::EngineView view{};
        for(unsigned n=0;n<20000;++n){
            while(recorded->popView(view)){}
            const auto track=recorded->inspectAudioThread(0).track;
            if(track.waveformId&&track.state!=aion::LoopState::finalizing
                &&track.state!=aion::LoopState::recording)break;
            recorded->process(nullptr,0,0);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto recordedTrack=recorded->inspectAudioThread(0).track;
        hostedCheck(recordedTrack.waveformId!=0&&recordedTrack.length==recordingFrames
            &&recordedTrack.state!=aion::LoopState::finalizing,
            "D6 recorded hosted loop finalized on grid timeline");
        hostedCheck(recorded->enqueueExport({0,recordGeneration,recordedTrack.waveformId,true}),
            "D6 recorded hosted loop export admitted");
        recorded->process(nullptr,0,0);
        aion::WavExport recordedExport;
        for(unsigned n=0;n<20000;++n){
            while(recorded->popView(view)){}
            if(recorded->popExport(recordedExport))break;
            recorded->process(nullptr,0,0);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        hostedCheck(recordedExport.floatLeft.size()==recordingFrames
            &&recordedExport.floatRight.size()==recordingFrames,
            "D6 recorded hosted loop exact frame count");
        std::vector<float> nativeLeft(static_cast<std::size_t>(recordingFrames),0.0f);
        std::vector<float> nativeRight(static_cast<std::size_t>(recordingFrames),0.0f);
        nativeLeft[impulseFrame]=impulseLeft;nativeRight[impulseFrame]=impulseRight;
        nativeLeft[secondImpulseFrame]=-impulseLeft;nativeRight[secondImpulseFrame]=-impulseRight;
        for(int i=0;i<recordingFrames;++i){
            const auto index=static_cast<std::size_t>(i);
            const bool first=i==impulseFrame;
            const bool second=i==secondImpulseFrame;
            const float expectedL=first?impulseLeft:(second?-impulseLeft:0.0f);
            const float expectedR=first?impulseRight:(second?-impulseRight:0.0f);
            hostedCheck(std::abs(recordedExport.floatLeft[index]-expectedL)<1e-6f
                &&std::abs(recordedExport.floatRight[index]-expectedR)<1e-6f,
                "D6 recorded hosted loop stored on transport/grid timeline without latency offset");
        }
        struct PlaybackResult {
            std::vector<float> left,right;
        };
        // The same zero-mean stereo impulse pair is the pre-existing native
        // loop; track 0 loads the actual recorded clip PCM for playback.
        std::vector<float> nativeLeftClip(static_cast<std::size_t>(recordingFrames),0.0f);
        std::vector<float> nativeRightClip(static_cast<std::size_t>(recordingFrames),0.0f);
        nativeLeftClip[impulseFrame]=impulseLeft;nativeRightClip[impulseFrame]=impulseRight;
        nativeLeftClip[secondImpulseFrame]=-impulseLeft;nativeRightClip[secondImpulseFrame]=-impulseRight;
        auto loadPlayback=[&](int frames,bool withRecorded,bool withNative){
            D6ImpulseInstrumentSource silentInstrument(instrumentLatency);
            D6DelayEffectSource effect(effectLatency);
            auto engine=std::make_unique<aion::Engine>();
            engine->setHostedInstrumentSource(&silentInstrument);
            engine->setHostedEffectSource(&effect);
            engine->prepare(48000.0,4096);
            engine->configureSync({aion::SyncMode::off,120,1,4,4,false,false});
            engine->setMonitoring(false);engine->setTarget(1.0f);engine->setAutoPlay(false);
            engine->setMetronome(true,0.5f);
            hostedCheck(engine->configureMixer(hostedSettings),"D6 playback hosted chain config");
            const auto generation=engine->generation();
            auto loadChannelPair=[&](std::uint32_t track,const std::vector<float>& leftClip,
                    const std::vector<float>& rightClip){
                aion::EngineView current{};
                engine->process(nullptr,0,0);
                aion::EngineView view{};
                while(engine->popView(view))current=view;
                hostedCheck(engine->enqueueLoad(track,current.tracks[track].clearEpoch,generation,
                    48000.0,2,std::vector<float>(leftClip),std::vector<float>(rightClip),300u+track),
                    "D6 playback stereo clip load admitted");
                bool loaded=false;
                for(unsigned n=0;n<20000&&!loaded;++n){
                    while(engine->popView(current)){}
                    engine->process(nullptr,0,0);
                    aion::LoopBank::LoadResult result{};
                    while(engine->popLoadResult(result))
                        if(result.requestId==300u+track
                            &&result.status==aion::LoopBank::LoadStatus::accepted)loaded=true;
                    if(!loaded)std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                hostedCheck(loaded,"D6 playback stereo clip load accepted");
            };
            if(withRecorded)loadChannelPair(0,recordedExport.floatLeft,recordedExport.floatRight);
            if(withNative)loadChannelPair(1,nativeLeftClip,nativeRightClip);
            for(std::uint32_t track=0;track<2;++track)
                if((track==0&&withRecorded)||(track==1&&withNative))
                    hostedCheck(engine->enqueueLoop({aion::LoopAction::play,track,400u+track,generation,0,0}),
                        "D6 playback loop play admitted");
            PlaybackResult result;
            std::vector<float> left(static_cast<std::size_t>(block),0.0f);
            std::vector<float> right(static_cast<std::size_t>(block),0.0f);
            float* channels[2]{left.data(),right.data()};
            result.left.reserve(static_cast<std::size_t>(frames));
            result.right.reserve(static_cast<std::size_t>(frames));
            for(int offset=0;offset<frames;offset+=block){
                std::fill(left.begin(),left.end(),0.0f);
                std::fill(right.begin(),right.end(),0.0f);
                engine->process(channels,2,block);
                result.left.insert(result.left.end(),left.begin(),left.end());
                result.right.insert(result.right.end(),right.begin(),right.end());
            }
            return result;
        };
        const auto clickOnly=loadPlayback(recordingFrames,false,false);
        const auto recordedPlusNative=loadPlayback(recordingFrames,true,true);
        const auto nativeOnly=loadPlayback(recordingFrames,false,true);
        // Native click reference (no hosted chain) shifted once by totalLatency.
        std::vector<float> refLeft,refRight;
        {
            auto reference=std::make_unique<aion::Engine>();
            reference->prepare(48000.0,4096);
            reference->configureSync({aion::SyncMode::off,120,1,4,4,false,false});
            reference->setMonitoring(false);reference->setTarget(1.0f);
            reference->setMetronome(true,0.5f);
            reference->configureMixer(aion::MixerSettings{});
            std::vector<float> left(static_cast<std::size_t>(block),0.0f);
            std::vector<float> right(static_cast<std::size_t>(block),0.0f);
            float* channels[2]{left.data(),right.data()};
            refLeft.reserve(static_cast<std::size_t>(recordingFrames));
            refRight.reserve(static_cast<std::size_t>(recordingFrames));
            for(int offset=0;offset<recordingFrames;offset+=block){
                std::fill(left.begin(),left.end(),0.0f);std::fill(right.begin(),right.end(),0.0f);
                reference->process(channels,2,block);
                refLeft.insert(refLeft.end(),left.begin(),left.end());
                refRight.insert(refRight.end(),right.begin(),right.end());
            }
        }
        for(int i=0;i<recordingFrames;++i){
            const auto index=static_cast<std::size_t>(i);
            const float expectedClickL=i>=totalLatency?refLeft[static_cast<std::size_t>(i-totalLatency)]:0.0f;
            const float expectedClickR=i>=totalLatency?refRight[static_cast<std::size_t>(i-totalLatency)]:0.0f;
            hostedCheck(std::abs(clickOnly.left[index]-expectedClickL)<1e-6f
                &&std::abs(clickOnly.right[index]-expectedClickR)<1e-6f,
                "D6 hosted playback monitor click matches native click delayed once");
            const auto nativeL=nativeOnly.left[index]-clickOnly.left[index];
            const auto nativeR=nativeOnly.right[index]-clickOnly.right[index];
            const auto bothL=recordedPlusNative.left[index]-clickOnly.left[index];
            const auto bothR=recordedPlusNative.right[index]-clickOnly.right[index];
            const bool impulse=i==impulseFrame+totalLatency||i==secondImpulseFrame+totalLatency;
            if(impulse){
                hostedCheck(std::abs(nativeL)>1e-4f&&std::abs(bothL-2.0f*nativeL)<1e-5f
                    &&std::abs(nativeR)>1e-4f&&std::abs(bothR-2.0f*nativeR)<1e-5f,
                    "D6 recorded hosted loop plays aligned with pre-existing native loop once");
            }else{
                hostedCheck(std::abs(nativeL)<1e-6f&&std::abs(nativeR)<1e-6f
                    &&std::abs(bothL)<1e-6f&&std::abs(bothR)<1e-6f,
                    "D6 recorded hosted loop adds no double-delayed impulse");
            }
        }
        // Explicitly reject the prior double-delay landing positions.
        for(int frame:{impulseFrame+2*totalLatency,secondImpulseFrame+2*totalLatency}){
            const auto index=static_cast<std::size_t>(frame);
            hostedCheck(std::abs(recordedPlusNative.left[index]-clickOnly.left[index])<1e-6f
                &&std::abs(recordedPlusNative.right[index]-clickOnly.right[index])<1e-6f,
                "D6 recorded hosted loop not delayed twice into late frame");
        }
    }
}
} // namespace hosted_fixture
int hostedInstrumentCoreTests(int block){
    using namespace hosted_fixture;
    hostedCheck(block==64||block==128,"hosted core block size");
    hostedD6CoreLatencyTests(block);
    // Core validation/base64 helpers.
    {
        aion::HostedInstrumentState state{};
        hostedCheck(aion::validHostedInstrumentState(state)&&aion::emptyHostedInstrumentState(state),
            "empty hosted state valid");
        state.plugin=HostedTonePlugin::identity;
        state.state={1,2,3,4,5};
        hostedCheck(aion::validHostedInstrumentState(state),"hosted identity/state valid");
        const auto encoded=aion::encodeHostedStateBase64(state.state);
        std::vector<std::uint8_t> decoded;
        hostedCheck(encoded=="AQIDBAU="&&aion::decodeHostedStateBase64(encoded,decoded)
            &&decoded==state.state,"hosted base64 round trip");
        hostedCheck(!aion::decodeHostedStateBase64("A===",decoded)
            &&!aion::decodeHostedStateBase64("!!!!",decoded)
            &&!aion::decodeHostedStateBase64("AQI",decoded)
            &&!aion::decodeHostedStateBase64("AB==",decoded),"hosted malformed base64 rejected");
        auto invalid=state;invalid.plugin.format="AU";
        hostedCheck(!aion::validHostedInstrumentState(invalid),"unsupported hosted format rejected");
        invalid=state;invalid.plugin.identifier.clear();
        hostedCheck(!aion::validHostedInstrumentState(invalid),"empty hosted identifier rejected");
        invalid=state;invalid.plugin.name="bad\x01name";
        hostedCheck(!aion::validHostedInstrumentState(invalid),"hosted identity control character rejected");
        invalid=state;invalid.plugin.format.clear();invalid.plugin.identifier.clear();
        invalid.plugin.name.clear();invalid.plugin.manufacturer.clear();invalid.plugin.pluginVersion.clear();
        invalid.plugin.uniqueId=0;
        hostedCheck(!aion::validHostedInstrumentState(invalid),"partial hosted identity rejected");
    }
    {
        aion::HostedEffectState effectState{};
        hostedCheck(aion::validHostedEffectState(effectState)
            &&aion::emptyHostedEffectState(effectState),"empty hosted effect state valid");
        effectState.plugin=HostedTonePlugin::identity;
        effectState.state={1,2,3,4,5};effectState.bypass=true;
        hostedCheck(aion::validHostedEffectState(effectState),"hosted effect state valid");
        auto invalidEffect=effectState;invalidEffect.plugin.format="AU";
        hostedCheck(!aion::validHostedEffectState(invalidEffect),"unsupported hosted effect format rejected");
        invalidEffect=effectState;invalidEffect.plugin.identifier.clear();
        hostedCheck(!aion::validHostedEffectState(invalidEffect),"empty hosted effect identifier rejected");
        invalidEffect=effectState;invalidEffect.state.assign(aion::hostedInstrumentStateMaxBytes+1,0);
        hostedCheck(!aion::validHostedEffectState(invalidEffect),"oversized hosted effect state rejected");
    }
    // Plugin library value validation: canonical references, stable keys,
    // collision rejection and verified identities.
    {
        aion::PluginLibraryState library{};
        hostedCheck(aion::emptyPluginLibrary(library)&&aion::validPluginLibraryState(library),
            "empty plugin library valid");
        aion::plugin_chain::Alias alias,c1;
        hostedCheck(aion::plugin_chain::parseAlias("c1",alias)&&alias.text()=="C1"
            &&aion::plugin_chain::parseAlias("space_2",c1)&&c1.text()=="SPACE_2",
            "library references normalize to canonical aliases");
        for(const char* bad:{"","1C","A B","A.B","ABCDEFGHIJKLMNOPQ","_A"}){
            aion::plugin_chain::Alias rejected{};
            hostedCheck(!aion::plugin_chain::parseAlias(bad,rejected),"invalid library reference rejected");
        }
        aion::PluginLibraryEntry entry{};
        entry.key=1;entry.reference=alias;entry.plugin=HostedTonePlugin::identity;
        entry.instrument=true;entry.status=aion::PluginLibraryStatus::ready;
        library.entries.push_back(entry);library.nextKey=2;
        hostedCheck(aion::validPluginLibraryState(library),"valid plugin library entry");
        hostedCheck(aion::findPluginLibraryEntry(library,1)==&library.entries[0]
            &&aion::findPluginLibraryEntry(library,2)==nullptr,"plugin library key lookup");
        hostedCheck(aion::pluginLibraryReferenceAvailable(library,c1)
            &&!aion::pluginLibraryReferenceAvailable(library,alias)
            &&aion::pluginLibraryReferenceAvailable(library,alias,1),
            "plugin library alias collision check");
        hostedCheck(aion::pluginLibraryIdentityPresent(library,HostedTonePlugin::identity)
            &&!aion::pluginLibraryIdentityPresent(library,HostedTonePlugin::identity,1),
            "plugin library duplicate identity check");
        auto duplicate=library;duplicate.entries.push_back(entry);
        hostedCheck(!aion::validPluginLibraryState(duplicate),"duplicate key/reference rejected");
        auto badAlias=library;badAlias.entries[0].reference.size=0;
        hostedCheck(!aion::validPluginLibraryState(badAlias),"empty library alias rejected");
        auto badKey=library;badKey.entries[0].key=2;
        hostedCheck(!aion::validPluginLibraryState(badKey),"library key beyond nextKey rejected");
        auto badIdentity=library;badIdentity.entries[0].plugin.format.clear();
        hostedCheck(!aion::validPluginLibraryState(badIdentity),"library invalid plugin identity rejected");
    }
    // Interleaved publish between pending-swap observation and swap: the newest
    // runtime must remain active across subsequent blocks. A revision-gated
    // handoff sampled before this publish would see an empty pending exchange on
    // the next block and retire the newest runtime, producing silence.
    {
        aion::HostedInstrumentHost host;
        host.setTestFactory([](const aion::HostedPluginIdentity& identity,juce::String& error)
                ->std::unique_ptr<juce::AudioPluginInstance>{
            if(!aion::sameHostedPluginIdentity(identity,HostedTonePlugin::identity)){
                error="Hosted instrument unavailable";return {};
            }
            return std::make_unique<HostedTonePlugin>();
        },{HostedTonePlugin::identity});
        auto makeRuntime=[&](float left,float right){
            ToneState state{left,right};
            std::vector<std::uint8_t> bytes(sizeof(state));
            std::memcpy(bytes.data(),&state,sizeof(state));
            std::vector<std::uint8_t> captured;
            juce::String error;
            auto runtime=host.createRuntime(HostedTonePlugin::identity,bytes,true,48000.0,&captured,error);
            hostedCheck(runtime!=nullptr,error.isNotEmpty()?error.toRawUTF8():"hosted handoff runtime");
            return runtime;
        };
        host.publish(makeRuntime(0.25f,-0.125f));
        struct PendingPublish {
            aion::HostedInstrumentHost* host=nullptr;
            std::unique_ptr<aion::HostedRuntime> runtime;
        } interleaved{&host,makeRuntime(0.5f,-0.25f)};
        const auto publishBeforeSwap=[](void* raw) noexcept {
            auto* pending=static_cast<PendingPublish*>(raw);
            pending->host->publish(std::move(pending->runtime));
        };
        host.setBeforePendingSwapHookForTest(publishBeforeSwap,&interleaved);
        host.beginBlock();
        host.setBeforePendingSwapHookForTest(nullptr);
        host.beginBlock(); // Must not retire the newest runtime on an empty pending exchange.
        float left=0.0f,right=0.0f;
        const bool rendered=host.render(&left,&right,1,nullptr,0,0);
        hostedCheck(rendered&&std::abs(left-0.5f)<1e-6f&&std::abs(right+0.25f)<1e-6f,
            "interleaved publish between revision observation and swap keeps newest runtime active");
        hostedCheck(host.hasRuntime()&&!host.activeFailed(),
            "newest hosted runtime remains loaded after interleaved publish");
        host.publish({});
        host.beginBlock();
        float clearedLeft=0.0f,clearedRight=0.0f;
        hostedCheck(!host.hasRuntime()&&!host.render(&clearedLeft,&clearedRight,1,nullptr,0,0),
            "explicit empty publish clears active hosted runtime on the next block");
        // Transactional staged publication: a rolled-back clear must not remove
        // the earlier accepted pending runtime, and clear allocation failure must
        // still publish a clear through the preallocated token fallback.
        host.publishRuntime(makeRuntime(0.5f,-0.25f),false,20);
        host.commitStagedEpoch(20);
        host.setClearAllocationFailureForTest(true);
        host.publishClear(21);
        host.rollbackStagedEpoch(21);
        host.beginBlock(20);
        float keptLeft=0.0f,keptRight=0.0f;
        hostedCheck(host.hasRuntime()&&host.render(&keptLeft,&keptRight,1,nullptr,0,0)
            &&std::abs(keptLeft-0.5f)<1e-6f&&std::abs(keptRight+0.25f)<1e-6f,
            "rolled-back staged clear preserves earlier accepted pending runtime");
        host.publishClear(22);
        host.commitStagedEpoch(22);
        host.beginBlock(22);
        float fallbackLeft=1.0f,fallbackRight=1.0f;
        hostedCheck(!host.hasRuntime()&&!host.hasActiveEffect()
            &&!host.render(&fallbackLeft,&fallbackRight,1,nullptr,0,0),
            "clear allocation failure still publishes a clear through pooled fallback token");
        host.setClearAllocationFailureForTest(false);
        host.drainRetired();
        // Stale audio staged-epoch observation interleaved with rollback E1 and
        // fresh publication E2: audio must never retire E2's staged token, and
        // the following commit must promote E2 intact for status/audio.
        struct StaleStagedObservation {
            aion::HostedInstrumentHost* host=nullptr;
            std::uint64_t rolledBackEpoch=0;
            std::uint64_t freshEpoch=0;
            bool publishClear=false;
            bool hookRan=false;
            std::unique_ptr<aion::HostedRuntime> runtime;
        };
        const auto staleObservationHook=[](void* raw) noexcept {
            auto* state=static_cast<StaleStagedObservation*>(raw);
            state->host->rollbackStagedEpoch(state->rolledBackEpoch);
            if(state->publishClear)state->host->publishClear(state->freshEpoch);
            else state->host->publishRuntime(std::move(state->runtime),false,state->freshEpoch);
            state->hookRan=true;
        };
        {
            host.publishRuntime(makeRuntime(0.75f,0.625f),false,30);
            StaleStagedObservation stale{&host,30,31,false,false,makeRuntime(0.5f,-0.25f)};
            host.setAfterStagedObservationHookForTest(staleObservationHook,&stale);
            host.beginBlock(1);
            host.setAfterStagedObservationHookForTest(nullptr);
            hostedCheck(stale.hookRan&&host.hasPendingEpoch(31),
                "stale audio observation preserves newer staged runtime before commit");
            host.commitStagedEpoch(31);
            hostedCheck(host.hasPendingEpoch(31),
                "commit promotes newer runtime after stale audio observation");
            host.beginBlock(31);
            float staleLeft=0.0f,staleRight=0.0f;
            hostedCheck(host.hasRuntime()&&!host.activeFailed()
                &&host.render(&staleLeft,&staleRight,1,nullptr,0,0)
                &&std::abs(staleLeft-0.5f)<1e-6f&&std::abs(staleRight+0.25f)<1e-6f,
                "newer runtime survives stale audio observation with correct audio");
            host.drainRetired();
        }
        {
            host.publishRuntime(makeRuntime(0.25f,-0.125f),false,32);
            host.commitStagedEpoch(32);
            host.beginBlock(32);
            float baseLeft=0.0f,baseRight=0.0f;
            hostedCheck(host.render(&baseLeft,&baseRight,1,nullptr,0,0)
                &&std::abs(baseLeft-0.25f)<1e-6f&&std::abs(baseRight+0.125f)<1e-6f,
                "clear race fixture has an active runtime before E1 rollback");
            host.publishRuntime(makeRuntime(0.75f,0.625f),false,40);
            StaleStagedObservation staleClear{&host,40,41,true,false,nullptr};
            host.setAfterStagedObservationHookForTest(staleObservationHook,&staleClear);
            host.beginBlock(32);
            host.setAfterStagedObservationHookForTest(nullptr);
            hostedCheck(staleClear.hookRan&&host.hasPendingEpoch(41),
                "stale audio observation preserves newer staged clear before commit");
            host.commitStagedEpoch(41);
            hostedCheck(host.hasPendingEpoch(41),
                "commit promotes newer clear after stale audio observation");
            host.beginBlock(41);
            float clearLeft=1.0f,clearRight=1.0f;
            hostedCheck(!host.hasRuntime()&&!host.hasActiveEffect()
                &&!host.render(&clearLeft,&clearRight,1,nullptr,0,0),
                "newer clear survives stale audio observation and removes active runtime");
            host.drainRetired();
        }
        {
            // Commit racing an audio observation that already holds the staged
            // token: the token must move to pending, never vanish or be retired.
            host.publishRuntime(makeRuntime(0.375f,-0.625f),false,50);
            struct CommitObservation {
                aion::HostedInstrumentHost* host=nullptr;
                std::uint64_t epoch=0;
                bool hookRan=false;
            } commitObserved{&host,50,false};
            const auto commitObservationHook=[](void* raw) noexcept {
                auto* state=static_cast<CommitObservation*>(raw);
                state->host->commitStagedEpoch(state->epoch);
                state->hookRan=true;
            };
            host.setAfterStagedObservationHookForTest(commitObservationHook,&commitObserved);
            host.beginBlock(50);
            host.setAfterStagedObservationHookForTest(nullptr);
            hostedCheck(commitObserved.hookRan&&host.hasPendingEpoch(50),
                "commit racing an observed staged token leaves the token pending");
            host.beginBlock(50);
            float commitLeft=0.0f,commitRight=0.0f;
            hostedCheck(host.hasRuntime()&&host.render(&commitLeft,&commitRight,1,nullptr,0,0)
                &&std::abs(commitLeft-0.375f)<1e-6f&&std::abs(commitRight+0.625f)<1e-6f,
                "commit racing an observed staged token still produces the runtime audio");
            host.drainRetired();
        }
    }
    auto settings=[](float trim,float fader,float pan,bool mute){
        aion::MixerSettings s{};
        s.input.sourceMode=aion::InputSourceMode::hostedInstrument;
        s.input.trim=trim;s.input.fader=fader;s.input.pan=pan;s.input.mute=mute;
        return s;
    };
    // Armed-loop WET capture uses the hosted source through the same complete
    // capture/finalization conditioner as hardware input; compare with a
    // reference engine fed the identical raw value on the hardware path.
    {
        aion::Engine reference;
        auto referenceSettings=settings(0.5f,0.25f,5.0f,true);
        referenceSettings.input.sourceMode=aion::InputSourceMode::stereo;
        reference.prepare(48000.0,4096u*64u);
        reference.setMonitoring(true);
        reference.configureSync({aion::SyncMode::off,120,1,4,4,false,false});
        reference.setAutoPlay(false);
        reference.setTarget(1.0f);
        reference.configureMixer(referenceSettings);
        feedEngine(reference,block,2048,0.0f,0.0f);
        const auto expected=exportEngineLoop(reference,block,1024,rawLeft,rawRight);
        float expectedEnergy=0;
        for(std::size_t i=0;i<expected.first.size();++i)
            expectedEnergy+=std::abs(expected.first[i])+std::abs(expected.second[i]);
        hostedCheck(expectedEnergy>1.0f,"hosted armed-loop reference carries signal");
        aion::Engine engine;
        engine.prepare(48000.0,4096u*64u);
        ConstantHostedSource source;
        engine.setHostedInstrumentSource(&source);
        engine.setMonitoring(true);
        engine.setTarget(1.0f);
        engine.configureSync({aion::SyncMode::off,120,1,4,4,false,false});
        engine.setAutoPlay(false);
        engine.configureMixer(settings(0.5f,0.25f,5.0f,true));
        feedEngine(engine,block,2048,0.0f,0.0f);
        const std::uint32_t frames=1024;
        const auto captured=exportEngineLoop(engine,block,frames,0.9f,-0.9f);
        hostedCheck(source.begins>0&&source.renders>0&&source.ends==source.begins,
            "hosted core begin/render/end balanced");
        double maxDifference=0;
        for(std::uint32_t i=0;i<frames;++i){
            maxDifference=std::max(maxDifference,
                std::abs(static_cast<double>(captured.first[i])-expected.first[i]));
            maxDifference=std::max(maxDifference,
                std::abs(static_cast<double>(captured.second[i])-expected.second[i]));
        }
        hostedCheck(maxDifference<1e-6,"armed loop captures hosted WET independent of fader/mute/hardware");
        // Hosted source unavailable: capture/monitor fail closed (zeros), never
        // substitute the hardware input.
        source.available=false;
        std::vector<float> l(static_cast<std::size_t>(block)),r(static_cast<std::size_t>(block));
        float* channels[2]{l.data(),r.data()};
        engine.enqueueLoop({aion::LoopAction::record,1,3,engine.generation(),0,0});
        for(int i=0;i<2048;i+=block){
            std::fill(l.begin(),l.end(),0.9f);std::fill(r.begin(),r.end(),-0.9f);
            engine.process(channels,2,block);
            hostedCheck(std::abs(l[static_cast<std::size_t>(block-1)])<1e-6f,
                "unavailable hosted core source fails closed without hardware");
        }
        engine.enqueueLoop({aion::LoopAction::clear,1,4,engine.generation(),0,0});
        engine.process(nullptr,0,0);
    }
    // Missing source pointer fails closed too.
    {
        aion::Engine engine;
        engine.configureMixer(settings(1.0f,1.0f,5.0f,false));
        engine.prepare(48000.0,4096u*32u);
        engine.setMonitoring(true);engine.setTarget(1.0f);
        std::vector<float> l(static_cast<std::size_t>(block)),r(static_cast<std::size_t>(block));
        float* channels[2]{l.data(),r.data()};
        engine.process(channels,2,0);
        for(int n=0;n<20;++n){
            std::fill(l.begin(),l.end(),0.7f);std::fill(r.begin(),r.end(),-0.7f);
            engine.process(channels,2,block);
        }
        hostedCheck(std::abs(l[static_cast<std::size_t>(block-1)])<1e-7f
            &&std::abs(r[static_cast<std::size_t>(block-1)])<1e-7f,
            "missing hosted source pointer fails closed");
    }
    std::cout<<"PASS: hosted core armed-loop WET capture, fail-closed source and state validation at "<<block<<'\n';
    return 0;
}
