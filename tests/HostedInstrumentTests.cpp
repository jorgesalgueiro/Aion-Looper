// SPDX-License-Identifier: AGPL-3.0-only
// InputId 0 native VST3/LV2 hosted-instrument foundation. Embedded in the
// existing production processor test target because the CMake source list is
// owner-protected. Deterministic tests inject a JUCE AudioPluginInstance through
// the same host/state/audio owner path; external plugin binaries, audio devices
// and listening remain honest separate validation.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "core/PluginLibrary.h"
#include "plugin/HostedInstrumentHost.h"
namespace hosted_fixture {
struct ToneState { float left=0.25f,right=-0.125f; };
std::atomic<int> toneCreated{0},toneDestroyed{0},toneLive{0},toneMaxLive{0};
std::atomic<bool> toneFailProcess{false};
std::atomic<int> toneNoteOns{0};
void resetToneCounters(){
    toneCreated=0;toneDestroyed=0;toneLive=0;toneMaxLive=0;
    toneFailProcess=false;toneNoteOns=0;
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
    void prepareToPlay(double,int) override {}
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>& buffer,juce::MidiBuffer& midi) override {
        if(toneFailProcess.load(std::memory_order_relaxed))
            throw std::runtime_error("simulated hosted plugin failure");
        for(const auto metadata:midi)
            if(metadata.numBytes>=1&&metadata.data[0]==0x90&&metadata.numBytes>=3&&metadata.data[2]>0)
                ++toneNoteOns;
        const int channels=buffer.getNumChannels(),frames=buffer.getNumSamples();
        for(int c=0;c<channels;++c){
            auto* data=buffer.getWritePointer(c);
            const float value=c==0?state.left:(c==1?state.right:0.0f);
            for(int i=0;i<frames;++i)data[i]=value;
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
std::atomic<int> gainLatency{32};
void resetGainCounters(){
    gainCreated=0;gainDestroyed=0;gainLive=0;gainMaxLive=0;
    gainFailProcess=false;gainLatency=32;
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
            if(aion::sameHostedPluginIdentity(identity,HostedBadEffectIdentity)){
                error="simulated hosted effect load failure";return {};
            }
            error="Hosted effect unavailable";return {};
        },{HostedGainEffectPlugin::identity,HostedBadEffectIdentity});
}
juce::String toneBase64(float left,float right){
    const auto text=toneBytes(left,right);
    return juce::String::fromUTF8(text.data(),static_cast<int>(text.size()));
}
void installFactory(AionProcessor& processor){
    processor.setHostedInstrumentTestFactoryForTest(
        [](const aion::HostedPluginIdentity& identity,juce::String& error)
            ->std::unique_ptr<juce::AudioPluginInstance>{
            if(!aion::sameHostedPluginIdentity(identity,HostedTonePlugin::identity)){
                error="Hosted instrument unavailable";return {};
            }
            return std::make_unique<HostedTonePlugin>();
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
        installFactory(*f.p);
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
            hostedCheck(std::abs(restoreAudio.getSample(0,block-1)-0.1f)<1e-5f
                &&std::abs(restoreAudio.getSample(1,block-1)+0.05f)<1e-5f,
                "hosted project open renders restored state audio");
            // Restore previous fixture cleanup: destroy restored processor before removing root.
            restored.reset();
        }
    }
    std::cout<<"PASS: hosted InputId 0 VST3/LV2 owner plumbing, stereo routing, stems, state, failure and project open at "<<block<<'\n';
    return hostedEffectProcessorTests(block);
}
int hostedInstrumentCoreTests(int block){
    using namespace hosted_fixture;
    hostedCheck(block==64||block==128,"hosted core block size");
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
        host.drainRetired();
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
