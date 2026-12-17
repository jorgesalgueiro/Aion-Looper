// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "core/LoopBank.h"
#include "core/Equalizer.h"
#include "core/CompressorSettings.h"
#include "core/Delay.h"
#include "core/Drive.h"
#include "core/Reverb.h"
#include "core/ReverbImpulse.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
namespace aion {
// One-strip input mixer/router foundation. InputId 0 is the stable logical
// input strip; device/channel indices are never identities. All processing and
// meter taps are bounded, allocation-free and lock-free on the audio owner.
inline constexpr std::uint32_t primaryInputId=0;
enum class InputSourceMode : std::uint8_t {stereo=0,monoLeft=1,monoRight=2};
enum class LoopCaptureTap : std::uint8_t {dry=0,wet=1};
// Stable backend identity, independent of user labels or placement indices.
// This slice implements native:eq, native:compressor, native:delay,
// native:drive (fixed owner-approved distortion DriveKind) and native:reverb
// (fixed convolution engine); the bounded registry can gain backends later
// without renumbering existing IDs.
enum class InputFxBackend : std::uint8_t {empty=0,equalizer=1,compressor=2,delay=3,drive=4,reverb=5};
// Fixed native:drive kind contract. No kind UI or per-slot kind field exists;
// the backend always reuses the existing Distortion controls/ranges/presets.
inline constexpr DriveKind inputDriveKind=DriveKind::distortion;
inline DriveValues inputDriveDefaults() noexcept {return driveDefaults(inputDriveKind).values;}
inline constexpr std::size_t inputFxCapacity=4;
// Fixed native:reverb contract: convolution engine only, existing six controls
// and frozen convolution preset names/values; no engine selector or kind field.
inline constexpr std::uint32_t inputReverbSeed(std::size_t slot) noexcept {
    return 0x1001u+static_cast<std::uint32_t>(slot);
}
// Preallocated prepared-graph pool per slot. Direct prepare/open graphs use
// directReverbs; live prepared replacements are handed off lock-free from the
// non-audio owner and retired back for collection off the audio callback.
inline constexpr std::size_t inputReverbPoolPerSlot=6;
struct InputFxSettings {
    InputFxBackend backend=InputFxBackend::empty;
    bool enabled=false;
    EqValues parameters=eqDefaults();
    CompressorValues compressor=compressorDefaults();
    std::uint8_t compressorPreset=0;
    DelayValues delay=delayDefaults();
    std::uint8_t delayPreset=0;
    DriveValues drive=inputDriveDefaults();
    std::uint8_t drivePreset=0;
    ReverbValues reverb=reverbDefaults();
    std::uint8_t reverbPreset=0;
};
inline ReverbSettings inputReverbSettings(const InputFxSettings& fx) noexcept {
    ReverbSettings state{};
    state.engine=ReverbEngine::convolution;
    state.enabled=fx.enabled;
    state.values=fx.reverb;
    state.preset=fx.reverbPreset;
    state.convolutionPreset=fx.reverbPreset;
    state.machinePreset=0;
    if(fx.reverbPreset&&fx.reverbPreset<=reverbPresetNames.size()){
        ReverbSettings expected{};
        if(applyReverbPreset(expected,fx.reverbPreset))state.room=expected.room;
    }
    return state;
}
using InputFxChain=std::array<InputFxSettings,inputFxCapacity>;
inline bool validInputFxSettings(const InputFxSettings& fx) noexcept {
    if(fx.backend!=InputFxBackend::empty&&fx.backend!=InputFxBackend::equalizer
        &&fx.backend!=InputFxBackend::compressor&&fx.backend!=InputFxBackend::delay
        &&fx.backend!=InputFxBackend::drive&&fx.backend!=InputFxBackend::reverb)return false;
    if(fx.backend==InputFxBackend::empty&&fx.enabled)return false;
    if(!validEqValues(fx.parameters)||!validCompressorValues(fx.compressor))return false;
    if(fx.compressorPreset>compressorPresetNames.size())return false;
    if(fx.compressorPreset){
        CompressorValues expected{};
        if(!compressorPreset(fx.compressorPreset,expected)||fx.compressor!=expected)return false;
    }
    DelaySettings delayState{};
    delayState.values=fx.delay;delayState.enabled=fx.enabled;delayState.preset=fx.delayPreset;
    if(!validDelaySettings(delayState))return false;
    DriveSettings driveState{};
    driveState.values=fx.drive;driveState.enabled=fx.enabled;driveState.preset=fx.drivePreset;
    if(!validDriveSettings(inputDriveKind,driveState))return false;
    if(fx.reverbPreset>reverbPresetNames.size())return false;
    const auto reverbState=inputReverbSettings(fx);
    if(reverbState.engine!=ReverbEngine::convolution||!validReverbSettings(reverbState))return false;
    // One canonical parameter block per backend; switching backend replaces the
    // previous backend data so presets/saved slots never carry hidden state.
    if(fx.backend!=InputFxBackend::equalizer&&fx.parameters!=eqDefaults())return false;
    if(fx.backend!=InputFxBackend::compressor
        &&(fx.compressor!=compressorDefaults()||fx.compressorPreset!=0))return false;
    if(fx.backend!=InputFxBackend::delay
        &&(fx.delay!=delayDefaults()||fx.delayPreset!=0))return false;
    if(fx.backend!=InputFxBackend::drive
        &&(fx.drive!=inputDriveDefaults()||fx.drivePreset!=0))return false;
    if(fx.backend!=InputFxBackend::reverb
        &&(fx.reverb!=reverbDefaults()||fx.reverbPreset!=0))return false;
    return true;
}
inline bool validInputFxChain(const InputFxChain& chain) noexcept {
    for(const auto& fx:chain)if(!validInputFxSettings(fx))return false;
    return true;
}
// Input FX-only preset library. Presets capture the complete four-slot FX chain
// and never strip gain/routing/monitor fields. IDs are stable monotonic anchors
// separate from the user-facing UTF-8 name. Library ownership is message-side;
// the audio owner only receives the resolved InputFxChain through MixerSettings.
inline constexpr std::size_t inputFxPresetCapacity=32;
inline constexpr std::size_t inputFxPresetNameBytes=64;
struct InputFxPreset {
    std::uint32_t id=0;
    std::string name;
    InputFxChain chain{};
};
struct InputFxLibrary {
    std::uint32_t nextPresetId=1;
    std::array<InputFxPreset,inputFxPresetCapacity> presets{};
    std::size_t count=0;
};
inline bool validInputFxPresetName(std::string_view name) noexcept {
    if(name.empty()||name.size()>inputFxPresetNameBytes)return false;
    bool hasText=false;
    for(std::size_t i=0;i<name.size();){
        const auto c=static_cast<unsigned char>(name[i]);
        if(c<0x80){
            if(c<0x20||c==0x7f)return false;
            if(c!=' ')hasText=true;
            ++i;continue;
        }
        std::size_t extra=0;std::uint32_t codepoint=0;
        if(c>=0xC2&&c<=0xDF){extra=1;codepoint=c&0x1f;}
        else if(c>=0xE0&&c<=0xEF){extra=2;codepoint=c&0x0f;}
        else if(c>=0xF0&&c<=0xF4){extra=3;codepoint=c&0x07;}
        else return false;
        if(i+extra>=name.size())return false;
        for(std::size_t j=1;j<=extra;++j){
            const auto next=static_cast<unsigned char>(name[i+j]);
            if((next&0xC0)!=0x80)return false;
            codepoint=(codepoint<<6)|(next&0x3f);
        }
        if((extra==2&&(codepoint<0x800||(codepoint>=0xD800&&codepoint<=0xDFFF)))
            ||(extra==3&&(codepoint<0x10000||codepoint>0x10FFFF))
            ||(codepoint>=0x80&&codepoint<=0x9F))return false;
        hasText=true;i+=extra+1;
    }
    return hasText;
}
inline bool validInputFxLibrary(const InputFxLibrary& library) noexcept {
    if(library.nextPresetId<1||library.count>inputFxPresetCapacity)return false;
    for(std::size_t i=0;i<library.count;++i){
        const auto& preset=library.presets[i];
        if(preset.id<1||preset.id>=library.nextPresetId
            ||!validInputFxPresetName(preset.name)||!validInputFxChain(preset.chain))return false;
        for(std::size_t j=0;j<i;++j)
            if(library.presets[j].id==preset.id||library.presets[j].name==preset.name)return false;
    }
    return true;
}
inline const InputFxPreset* findInputFxPreset(const InputFxLibrary& library,std::uint32_t id) noexcept {
    for(std::size_t i=0;i<library.count;++i)
        if(library.presets[i].id==id)return &library.presets[i];
    return nullptr;
}
struct InputStripSettings {
    std::uint32_t inputId=primaryInputId;
    InputSourceMode sourceMode=InputSourceMode::stereo;
    float trim=1.0f;
    float fader=1.0f;
    float pan=5.0f; // 0..10 balance; 5 is center/unity for both channels.
    bool mute=false;
    bool solo=false; // Monitor-only; never edits M, DRY or WET.
    LoopCaptureTap loopCaptureTap=LoopCaptureTap::wet;
    InputFxChain fx{};
};
struct MixerSettings {
    static constexpr std::uint32_t version=3;
    std::uint32_t nextInputId=1; // Persisted monotonic allocation anchor.
    float monitorLevel=1.0f;     // Monitor branch only; never in M/stems/capture.
    InputStripSettings input{};
};
inline bool validMixerSettings(const MixerSettings& s) noexcept {
    if(s.nextInputId<1)return false;
    if(!std::isfinite(s.monitorLevel)||s.monitorLevel<0.0f||s.monitorLevel>2.0f)return false;
    if(s.input.inputId!=primaryInputId)return false;
    if(s.input.sourceMode!=InputSourceMode::stereo&&s.input.sourceMode!=InputSourceMode::monoLeft
        &&s.input.sourceMode!=InputSourceMode::monoRight)return false;
    if(!std::isfinite(s.input.trim)||s.input.trim<0.0f||s.input.trim>2.0f)return false;
    if(!std::isfinite(s.input.fader)||s.input.fader<0.0f||s.input.fader>2.0f)return false;
    if(!std::isfinite(s.input.pan)||s.input.pan<0.0f||s.input.pan>10.0f)return false;
    if(s.input.loopCaptureTap!=LoopCaptureTap::dry&&s.input.loopCaptureTap!=LoopCaptureTap::wet)return false;
    return validInputFxChain(s.input.fx);
}
struct InputStripView {
    std::uint32_t inputId=0;
    InputSourceMode sourceMode=InputSourceMode::stereo;
    float trim=1.0f,fader=1.0f,pan=5.0f;
    bool mute=false,solo=false;
    LoopCaptureTap loopCaptureTap=LoopCaptureTap::wet;
};
struct InputTapSample {Stereo dry{},wet{},metered{},performed{};};
class InputMixer {
public:
    InputMixer(){snap();adoptHandles.fill(-1);}
    void prepare(double sampleRate) noexcept {
        rate=std::isfinite(sampleRate)&&sampleRate>0?sampleRate:48000.0;
        rampStep=1.0f/static_cast<float>(std::max(1.0,rate*0.02));
        reverbFadeFrames=static_cast<unsigned>(std::ceil(rate*0.02));
        tempo=120.0;
        MixerConfig pending{};
        for(unsigned n=0;n<63&&configs.pop(pending);++n)
            if(validMixerSettings(pending.settings))settings=pending.settings;
        resetReverbRuntime(true);
        ReverbPoolReturn returned{};
        while(reverbReturns.pop(returned)){}
        for(std::size_t i=0;i<inputFxCapacity;++i){
            reverbPoolFree[i]=static_cast<std::uint16_t>((1u<<inputReverbPoolPerSlot)-1u);
            for(auto& graph:reverbPool[i])graph.reset();
        }
        adoptStaged.store(false,std::memory_order_release);
        adoptHandles.fill(-1);
        seenReverbOpenSerial=reverbOpenSerial.load(std::memory_order_acquire);
        inputMeter.prepare(rate);
        recordMeter.prepare(rate);
        snap();prepareDelayStorage();prepareFx();
        fxPrepared=true;
        for(std::size_t i=0;i<inputFxCapacity;++i){
            const auto& fx=settings.input.fx[i];
            messageReverbShapeValid[i]=fx.backend==InputFxBackend::reverb;
            if(messageReverbShapeValid[i])messageReverbShape[i]=fx.reverb;
        }
    }
    // Audio-owner tempo update. Delay sync derives its read position without
    // allocating; unrelated/disabled slots and non-synced delays do no work.
    void setTempo(double bpm) noexcept {
        if(!std::isfinite(bpm)||bpm<10.0||bpm>999.0)bpm=120.0;
        if(tempo==bpm)return;
        tempo=bpm;
        for(std::size_t i=0;i<inputFxCapacity;++i){
            auto& runtime=effects[i];auto& delay=(*delays)[i];
            if(!runtime.delayEngaged||!runtime.delaySettings.values[6])continue;
            if(!runtime.delaySettings.enabled&&delay.idle())continue;
            (void)delay.set(runtime.delaySettings,tempo);
        }
    }
    bool configure(const MixerSettings& next) noexcept {
        if(!validMixerSettings(next))return false;
        reclaimReverbHandles();
        if(!configs.canPush())return false;
        const auto openSerial=reverbOpenSerial.load(std::memory_order_acquire);
        if(openSerial!=seenReverbOpenSerial){
            for(std::size_t i=0;i<inputFxCapacity;++i)messageReverbShapeValid[i]=false;
            seenReverbOpenSerial=openSerial;
        }
        MixerConfig config{};
        config.settings=next;
        config.reverbHandle.fill(-1);
        std::array<int,inputFxCapacity> acquired{};
        acquired.fill(-1);
        bool ok=true;
        if(fxPrepared){
            for(std::size_t i=0;i<inputFxCapacity;++i){
                const auto& fx=next.input.fx[i];
                if(fx.backend!=InputFxBackend::reverb)continue;
                const bool sameShape=messageReverbShapeValid[i]
                    &&messageReverbShape[i][2]==fx.reverb[2]
                    &&messageReverbShape[i][3]==fx.reverb[3];
                if(sameShape)continue;
                const int handle=acquireReverbHandle(i);
                if(handle<0){ok=false;break;}
                acquired[i]=handle;
                if(!prepareReverbGraph(*reverbPool[i][static_cast<std::size_t>(handle)],
                    inputReverbSettings(fx),i)){
                    ok=false;break;
                }
                config.reverbHandle[i]=static_cast<std::int8_t>(handle);
            }
        }
        if(!ok||!configs.push(config)){
            for(std::size_t i=0;i<inputFxCapacity;++i)
                if(acquired[i]>=0)freeReverbHandleNow(i,acquired[i]);
            return false;
        }
        if(fxPrepared)for(std::size_t i=0;i<inputFxCapacity;++i){
            const auto& fx=next.input.fx[i];
            messageReverbShapeValid[i]=fx.backend==InputFxBackend::reverb;
            if(messageReverbShapeValid[i])messageReverbShape[i]=fx.reverb;
        }
        return true;
    }
    // Sole message producer capacity check; audio only frees room.
    bool canConfigure() const noexcept {return configs.canPush();}
    // Project-open staging: prepare all target Reverb graphs off the audio
    // callback before the install transaction is admitted. Audio adoption then
    // only swaps prepared handles and allocates nothing.
    bool prepareAdopt(const MixerSettings& next,double sampleRate) noexcept {
        if(!validMixerSettings(next))return false;
        if(!fxPrepared||!std::isfinite(sampleRate)||sampleRate!=rate)return false;
        cancelAdopt();
        reclaimReverbHandles();
        for(std::size_t i=0;i<inputFxCapacity;++i){
            if(next.input.fx[i].backend!=InputFxBackend::reverb)continue;
            const int handle=acquireReverbHandle(i);
            if(handle<0){cancelAdopt();return false;}
            adoptHandles[i]=static_cast<std::int8_t>(handle);
            if(!prepareReverbGraph(*reverbPool[i][static_cast<std::size_t>(handle)],
                inputReverbSettings(next.input.fx[i]),i)){
                cancelAdopt();return false;
            }
        }
        adoptStaged.store(true,std::memory_order_release);
        return true;
    }
    void cancelAdopt() noexcept {
        adoptStaged.store(false,std::memory_order_release);
        for(std::size_t i=0;i<inputFxCapacity;++i)
            if(adoptHandles[i]>=0)freeReverbHandleNow(i,adoptHandles[i]);
        adoptHandles.fill(-1);
    }
    // Project-open audio-boundary adoption: prevalidated, non-failing, snap.
    void adopt(const MixerSettings& next) noexcept {
        if(!validMixerSettings(next))return;
        reverbOpenSerial.fetch_add(1u,std::memory_order_release);
        // Supersede every configuration queued before the install boundary. A
        // message-owner push after this sample is a genuinely newer intent.
        MixerConfig discarded{};
        const auto pendingConfigs=configs.size();
        for(std::uint32_t n=0;n<pendingConfigs&&configs.pop(discarded);++n){
            for(std::size_t i=0;i<inputFxCapacity;++i)
                if(discarded.reverbHandle[i]>=0)retireReverbHandle(i,discarded.reverbHandle[i]);
        }
        settings=next;snap();
        resetReverbRuntime(true);
        prepareFx();
        adoptStaged.store(false,std::memory_order_release);
    }
    void begin() noexcept {
        MixerSettings next{};
        std::array<std::int8_t,inputFxCapacity> pendingHandles{};
        pendingHandles.fill(-1);
        MixerConfig config{};
        bool changed=false;
        for(unsigned n=0;n<63&&configs.pop(config);++n){
            if(!validMixerSettings(config.settings)){
                for(std::size_t i=0;i<inputFxCapacity;++i)
                    if(config.reverbHandle[i]>=0)retireReverbHandle(i,config.reverbHandle[i]);
                continue;
            }
            next=config.settings;changed=true;
            for(std::size_t i=0;i<inputFxCapacity;++i){
                const auto handle=config.reverbHandle[i];
                if(handle<0)continue;
                if(pendingHandles[i]>=0)retireReverbHandle(i,pendingHandles[i]);
                pendingHandles[i]=handle;
            }
        }
        if(changed){
            settings=next;
            for(std::size_t i=0;i<inputFxCapacity;++i){
                if(settings.input.fx[i].backend!=InputFxBackend::reverb&&pendingHandles[i]>=0){
                    retireReverbHandle(i,pendingHandles[i]);pendingHandles[i]=-1;
                }
            }
            applyPreparedReverbs(pendingHandles);
        }
        syncFx();
    }
    InputTapSample process(float left,float right) noexcept {
        left=std::isfinite(left)?left:0.0f;
        right=std::isfinite(right)?right:0.0f;
        float dryLeft=left,dryRight=right;
        switch(settings.input.sourceMode){
        case InputSourceMode::monoLeft:dryLeft=dryRight=left;break;
        case InputSourceMode::monoRight:dryLeft=dryRight=right;break;
        case InputSourceMode::stereo:break;
        }
        advance();
        // Zero-latency DRY path: DRY remains untouched; WET is post trim/FX.
        float wetLeft=dryLeft*trimCurrent,wetRight=dryRight*trimCurrent;
        for(std::size_t i=0;i<inputFxCapacity;++i){
            auto& effect=effects[i];const auto& target=settings.input.fx[i];
            const float destination=target.backend==InputFxBackend::equalizer&&target.enabled?1.0f:0.0f;
            if(effect.mix<destination)effect.mix=std::min(destination,effect.mix+rampStep);
            else if(effect.mix>destination)effect.mix=std::max(destination,effect.mix-rampStep);
            if(target.backend==InputFxBackend::equalizer||effect.mix>0.0f){
                float leftEq=0,rightEq=0;
                effect.eq.process(&wetLeft,&wetRight,&leftEq,&rightEq,1);
                if(effect.mix==1.0f){wetLeft=leftEq;wetRight=rightEq;}
                else if(effect.mix>0.0f){wetLeft+=(leftEq-wetLeft)*effect.mix;wetRight+=(rightEq-wetRight)*effect.mix;}
            }
            if(effect.compressorActive){
                auto& compressor=(*compressors)[i];
                const float inLeft=wetLeft,inRight=wetRight;
                compressor.process(&inLeft,&inRight,2,&wetLeft,&wetRight,1);
                if(effect.compressorTail&&!compressor.transitioning()){
                    effect.compressorTail=false;effect.compressorActive=false;
                    compressor.cancelTransition();
                }
            }
            if(effect.delayEngaged){
                auto& delay=(*delays)[i];
                if(effect.delaySettings.enabled||!delay.idle()){
                    float outLeft=wetLeft,outRight=wetRight;
                    delay.tick(wetLeft,wetRight,outLeft,outRight);
                    wetLeft=outLeft;wetRight=outRight;
                }
                if(!effect.delaySettings.enabled&&delay.idle()
                    &&settings.input.fx[i].backend!=InputFxBackend::delay)
                    effect.delayEngaged=false;
            }
            if(effect.driveReady&&!(*drives)[i].isBypassed()){
                const auto out=(*drives)[i].tick(wetLeft,wetRight);
                wetLeft=out[0];wetRight=out[1];
            }
            if(effect.reverbActive||effect.reverbPrevious){
                const float inputLeft=wetLeft,inputRight=wetRight;
                float nextLeft=inputLeft,nextRight=inputRight;
                if(effect.reverbActive)
                    (void)effect.reverbActive->tick(inputLeft,inputRight,nextLeft,nextRight);
                if(effect.reverbPrevious&&effect.reverbFadeRemaining){
                    float oldLeft=inputLeft,oldRight=inputRight;
                    (void)effect.reverbPrevious->tick(inputLeft,inputRight,oldLeft,oldRight);
                    const double blend=1.0-static_cast<double>(effect.reverbFadeRemaining)
                        /static_cast<double>(reverbFadeFrames);
                    nextLeft=static_cast<float>(oldLeft+blend*(static_cast<double>(nextLeft)-oldLeft));
                    nextRight=static_cast<float>(oldRight+blend*(static_cast<double>(nextRight)-oldRight));
                    if(!--effect.reverbFadeRemaining){
                        retireReverbHandle(i,effect.reverbPreviousHandle);
                        effect.reverbPrevious=nullptr;effect.reverbPreviousHandle=-1;
                    }
                }else if(effect.reverbPrevious){
                    retireReverbHandle(i,effect.reverbPreviousHandle);
                    effect.reverbPrevious=nullptr;effect.reverbPreviousHandle=-1;
                }
                wetLeft=nextLeft;wetRight=nextRight;
            }
        }
        // Input meter: post-FX/fader/pan, before mute and solo.
        const float meteredLeft=wetLeft*faderCurrent*panLeftCurrent;
        const float meteredRight=wetRight*faderCurrent*panRightCurrent;
        // Performed strip contribution: mute applies; solo is monitor-only.
        const float performedLeft=meteredLeft*muteCurrent;
        const float performedRight=meteredRight*muteCurrent;
        (void)inputMeter.push(meteredLeft,meteredRight);
        last={{dryLeft,dryRight},{wetLeft,wetRight},{meteredLeft,meteredRight},
              {performedLeft,performedRight}};
        return last;
    }
    void pushRecordMeter(float left,float right) noexcept {(void)recordMeter.push(left,right);}
    InputStripView view() const noexcept {
        const auto& s=settings.input;
        return {s.inputId,s.sourceMode,s.trim,s.fader,s.pan,s.mute,s.solo,s.loopCaptureTap};
    }
    const LoopMeter::Reading& inputMeterReading() const noexcept {return inputMeter.value();}
    const LoopMeter::Reading& recordMeterReading() const noexcept {return recordMeter.value();}
    const InputTapSample& lastTaps() const noexcept {return last;}
    bool solo() const noexcept {return settings.input.solo;}
    bool captureWet() const noexcept {return settings.input.loopCaptureTap==LoopCaptureTap::wet;}
    float monitorLevel() const noexcept {return monitorLevelCurrent;}
private:
    struct EffectRuntime {
        SmoothedEqualizer eq{};
        InputFxBackend backend=InputFxBackend::empty;
        float mix=0.0f;
        bool compressorActive=false;
        bool compressorTail=false;
        bool delayEngaged=false;
        bool driveReady=false;
        DelaySettings delaySettings{};
        DriveSettings driveSettings{};
        Reverb* reverbActive=nullptr;
        Reverb* reverbPrevious=nullptr;
        int reverbActiveHandle=-1;
        int reverbPreviousHandle=-1;
        unsigned reverbFadeRemaining=0;
        ReverbSettings reverbSettings{};
    };
    struct ReverbPoolReturn {std::uint8_t slot=0,handle=0;};
    struct MixerConfig {
        MixerSettings settings{};
        std::array<std::int8_t,inputFxCapacity> reverbHandle{};
    };
    static_assert(std::is_trivially_copyable_v<MixerConfig>);
    void reclaimReverbHandles() noexcept {
        ReverbPoolReturn item{};
        while(reverbReturns.pop(item)){
            if(item.slot>=inputFxCapacity||item.handle>=inputReverbPoolPerSlot)continue;
            const std::uint16_t bit=static_cast<std::uint16_t>(1u<<item.handle);
            if(reverbPoolFree[item.slot]&bit)continue;
            reverbPool[item.slot][item.handle].reset();
            reverbPoolFree[item.slot]|=bit;
        }
    }
    int acquireReverbHandle(std::size_t slot) noexcept {
        for(std::size_t handle=0;handle<inputReverbPoolPerSlot;++handle){
            const std::uint16_t bit=static_cast<std::uint16_t>(1u<<handle);
            if(!(reverbPoolFree[slot]&bit))continue;
            try {
                reverbPool[slot][handle]=std::make_unique<Reverb>();
            }catch(...){return -1;}
            reverbPoolFree[slot]&=static_cast<std::uint16_t>(~bit);
            return static_cast<int>(handle);
        }
        return -1;
    }
    void freeReverbHandleNow(std::size_t slot,int handle) noexcept {
        if(slot>=inputFxCapacity||handle<0||handle>=static_cast<int>(inputReverbPoolPerSlot))return;
        reverbPool[slot][static_cast<std::size_t>(handle)].reset();
        reverbPoolFree[slot]|=static_cast<std::uint16_t>(1u<<handle);
    }
    bool prepareReverbGraph(Reverb& graph,const ReverbSettings& target,std::size_t slot) noexcept {
        if(!validReverbSettings(target)||target.engine!=ReverbEngine::convolution)return false;
        ReverbImpulse impulse;
        if(!impulse.prepare(rate,target,inputReverbSeed(slot)))return false;
        return graph.prepare(rate,target,impulse.channel(0),impulse.channel(1));
    }
    void retireReverbHandle(std::size_t slot,int handle) noexcept {
        if(handle<0)return;
        ReverbPoolReturn item{static_cast<std::uint8_t>(slot),static_cast<std::uint8_t>(handle)};
        (void)reverbReturns.push(item);
    }
    void resetReverbRuntime(bool returnHandles) noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            auto& runtime=effects[i];
            if(returnHandles){
                if(runtime.reverbPrevious)retireReverbHandle(i,runtime.reverbPreviousHandle);
                if(runtime.reverbActive)retireReverbHandle(i,runtime.reverbActiveHandle);
            }
            runtime.reverbActive=nullptr;runtime.reverbPrevious=nullptr;
            runtime.reverbActiveHandle=-1;runtime.reverbPreviousHandle=-1;
            runtime.reverbFadeRemaining=0;runtime.reverbSettings={};
        }
    }
    void applyPreparedReverbs(const std::array<std::int8_t,inputFxCapacity>& handles) noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            const auto handle=handles[i];
            if(handle<0)continue;
            if(handle>=static_cast<int>(inputReverbPoolPerSlot)||!reverbPool[i][static_cast<std::size_t>(handle)]){
                retireReverbHandle(i,handle);
                continue;
            }
            auto& runtime=effects[i];
            if(runtime.reverbPrevious){
                retireReverbHandle(i,runtime.reverbPreviousHandle);
                runtime.reverbPrevious=nullptr;runtime.reverbPreviousHandle=-1;
            }
            runtime.reverbFadeRemaining=0;
            if(runtime.reverbActive){
                runtime.reverbPrevious=runtime.reverbActive;
                runtime.reverbPreviousHandle=runtime.reverbActiveHandle;
                runtime.reverbFadeRemaining=reverbFadeFrames?reverbFadeFrames:1u;
            }
            runtime.reverbActive=reverbPool[i][static_cast<std::size_t>(handle)].get();
            runtime.reverbActiveHandle=handle;
            runtime.reverbSettings=runtime.reverbActive->settings();
        }
    }
    void prepareDelayStorage() noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            DelaySettings initial{};
            const auto& target=settings.input.fx[i];
            if(target.backend==InputFxBackend::delay){
                initial.values=target.delay;initial.enabled=target.enabled;initial.preset=target.delayPreset;
            }
            delayReady[i]=(*delays)[i].prepare(rate,initial,tempo);
            effects[i].delayEngaged=false;
            effects[i].delaySettings=initial;
        }
    }
    void prepareFx() noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            auto& runtime=effects[i];const auto& target=settings.input.fx[i];
            auto& compressor=(*compressors)[i];
            (void)runtime.eq.prepare(rate,target.parameters);
            runtime.backend=target.backend;
            runtime.mix=target.backend==InputFxBackend::equalizer&&target.enabled?1.0f:0.0f;
            runtime.compressorActive=false;runtime.compressorTail=false;
            if(target.backend==InputFxBackend::compressor&&target.enabled
                &&compressor.prepare(rate,target.compressor))runtime.compressorActive=true;
            auto& drive=(*drives)[i];
            DriveSettings driveState=driveDefaults(inputDriveKind);
            if(target.backend==InputFxBackend::drive){
                driveState.values=target.drive;driveState.enabled=target.enabled;driveState.preset=target.drivePreset;
            }
            runtime.driveReady=drive.prepare(rate,inputDriveKind,driveState);
            runtime.driveSettings=driveState;
            auto& delay=(*delays)[i];
            if(delayReady[i]){
                DelaySettings next{};
                if(target.backend==InputFxBackend::delay){
                    next.values=target.delay;next.enabled=target.enabled;next.preset=target.delayPreset;
                }
                if(delay.settings()!=next)(void)delay.set(next,tempo);
                delay.reset();
                runtime.delayEngaged=true;
                runtime.delaySettings=next;
            }else{
                runtime.delayEngaged=false;
                runtime.delaySettings={};
            }
            runtime.reverbActive=nullptr;runtime.reverbPrevious=nullptr;
            runtime.reverbActiveHandle=-1;runtime.reverbPreviousHandle=-1;
            runtime.reverbFadeRemaining=0;runtime.reverbSettings={};
            if(target.backend==InputFxBackend::reverb){
                const auto staged=adoptStaged.load(std::memory_order_acquire)?adoptHandles[i]:-1;
                if(staged>=0&&staged<static_cast<int>(inputReverbPoolPerSlot)
                    &&reverbPool[i][static_cast<std::size_t>(staged)]){
                    adoptHandles[i]=-1;
                    runtime.reverbActive=reverbPool[i][static_cast<std::size_t>(staged)].get();
                    runtime.reverbActiveHandle=staged;
                    runtime.reverbSettings=runtime.reverbActive->settings();
                }else{
                    const auto reverbTarget=inputReverbSettings(target);
                    if(prepareReverbGraph(directReverbs[i],reverbTarget,i)){
                        runtime.reverbActive=&directReverbs[i];
                        runtime.reverbSettings=reverbTarget;
                    }
                }
            }
        }
    }
    void syncFx() noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            auto& runtime=effects[i];const auto& target=settings.input.fx[i];
            if(target.backend==InputFxBackend::equalizer){
                if(runtime.backend!=target.backend&&runtime.mix==0.0f)(void)runtime.eq.prepare(rate,target.parameters);
                else if(runtime.eq.targets()!=target.parameters)(void)runtime.eq.setTargets(target.parameters);
            }
            auto& compressor=(*compressors)[i];
            const bool enabledCompressor=target.backend==InputFxBackend::compressor&&target.enabled;
            if(enabledCompressor){
                if(runtime.compressorActive&&runtime.compressorTail){
                    if(compressor.transitioning()){
                        (void)compressor.setTargets(target.compressor);
                        compressor.retargetTransition(1,compressor.manualTransitionFrames());
                        runtime.compressorTail=false;
                    }else if(compressor.prepare(rate,target.compressor)){
                        compressor.beginTransitionIn(compressor.manualTransitionFrames());
                        runtime.compressorActive=true;runtime.compressorTail=false;
                    }
                }else if(!runtime.compressorActive){
                    if(compressor.prepare(rate,target.compressor)){
                        compressor.beginTransitionIn(compressor.manualTransitionFrames());
                        runtime.compressorActive=true;runtime.compressorTail=false;
                    }
                }else if(compressor.targets()!=target.compressor){
                    (void)compressor.setTargets(target.compressor);
                }
            }else if(runtime.compressorActive&&!runtime.compressorTail){
                compressor.beginTransitionOut(compressor.manualTransitionFrames());
                runtime.compressorTail=true;
            }
            auto& delay=(*delays)[i];
            if(target.backend==InputFxBackend::delay){
                DelaySettings next{};
                next.values=target.delay;next.enabled=target.enabled;next.preset=target.delayPreset;
                if(delayReady[i]&&(!runtime.delayEngaged||runtime.delaySettings!=next)){
                    const bool wasEnabled=runtime.delayEngaged&&runtime.delaySettings.enabled;
                    if(delay.set(next,tempo)){
                        if(!wasEnabled&&next.enabled)delay.armFirstEchoFade();
                        runtime.delayEngaged=true;runtime.delaySettings=next;
                    }
                }
            }else if(runtime.delayEngaged&&runtime.delaySettings.enabled){
                auto next=runtime.delaySettings;next.enabled=false;
                if(delay.set(next,tempo))runtime.delaySettings=next;
            }
            auto& drive=(*drives)[i];
            if(runtime.driveReady){
                if(target.backend==InputFxBackend::drive){
                    DriveSettings next{};
                    next.values=target.drive;next.enabled=target.enabled;next.preset=target.drivePreset;
                    if(runtime.driveSettings!=next&&drive.set(next))runtime.driveSettings=next;
                }else if(runtime.driveSettings.enabled){
                    auto next=runtime.driveSettings;next.enabled=false;
                    if(drive.set(next))runtime.driveSettings=next;
                }
            }
            if(runtime.reverbActive){
                if(target.backend==InputFxBackend::reverb){
                    const auto desired=inputReverbSettings(target);
                    if(runtime.reverbSettings!=desired&&runtime.reverbActive->set(desired)){
                        runtime.reverbSettings=desired;
                        if(runtime.reverbPrevious){
                            auto live=runtime.reverbPrevious->settings();
                            (void)setReverbControl(live,0,desired.values[0]);
                            (void)setReverbControl(live,1,desired.values[1]);
                            (void)setReverbControl(live,4,desired.values[4]);
                            (void)setReverbControl(live,5,desired.values[5]);
                            live.enabled=desired.enabled;
                            (void)runtime.reverbPrevious->set(live);
                        }
                    }
                }else{
                    auto desired=runtime.reverbSettings;desired.enabled=false;
                    if(runtime.reverbSettings!=desired&&runtime.reverbActive->set(desired)){
                        runtime.reverbSettings=desired;
                        if(runtime.reverbPrevious){
                            auto live=runtime.reverbPrevious->settings();live.enabled=false;
                            (void)runtime.reverbPrevious->set(live);
                        }
                    }
                }
            }
            runtime.backend=target.backend;
        }
    }
    void snap() noexcept {
        trimCurrent=settings.input.trim;
        faderCurrent=settings.input.fader;
        muteCurrent=settings.input.mute?0.0f:1.0f;
        const float pan=std::clamp(settings.input.pan,0.0f,10.0f);
        panLeftCurrent=pan<=5.0f?1.0f:(10.0f-pan)/5.0f;
        panRightCurrent=pan>=5.0f?1.0f:pan/5.0f;
        monitorLevelCurrent=settings.monitorLevel;
    }
    void advance() noexcept {
        const auto move=[](float& current,float target,float step) noexcept {
            if(current<target)current=std::min(target,current+step);
            else if(current>target)current=std::max(target,current-step);
        };
        const auto& s=settings.input;
        move(trimCurrent,s.trim,rampStep);
        move(faderCurrent,s.fader,rampStep);
        move(muteCurrent,s.mute?0.0f:1.0f,rampStep);
        const float pan=std::clamp(s.pan,0.0f,10.0f);
        move(panLeftCurrent,pan<=5.0f?1.0f:(10.0f-pan)/5.0f,rampStep);
        move(panRightCurrent,pan>=5.0f?1.0f:pan/5.0f,rampStep);
        move(monitorLevelCurrent,settings.monitorLevel,rampStep);
    }
    // Construction-time heap storage keeps fixed compressor delay lines off
    // audio/device stack frames. Never allocated on the audio callback.
    std::unique_ptr<std::array<Compressor,inputFxCapacity>> compressors=std::make_unique<std::array<Compressor,inputFxCapacity>>();
    // Delay rings are allocated only on the stopped prepare boundary and then
    // reused for every slot update/bypass so the callback never allocates/frees.
    std::unique_ptr<std::array<Delay,inputFxCapacity>> delays=std::make_unique<std::array<Delay,inputFxCapacity>>();
    // Drive storage is fixed-size and prepared only on the stopped prepare/open
    // boundary, so live backend/bypass/parameter transitions stay allocation-free.
    std::unique_ptr<std::array<Drive,inputFxCapacity>> drives=std::make_unique<std::array<Drive,inputFxCapacity>>();
    // Reverb graphs are fixed-storage: direct graphs for stopped prepare/open,
    // plus a bounded per-slot pool for live shape/preset replacements prepared
    // off the audio callback and returned lock-free after retirement.
    std::array<Reverb,inputFxCapacity> directReverbs{};
    std::array<std::array<std::unique_ptr<Reverb>,inputReverbPoolPerSlot>,inputFxCapacity> reverbPool{};
    std::array<std::uint16_t,inputFxCapacity> reverbPoolFree{};
    std::array<std::int8_t,inputFxCapacity> adoptHandles{};
    std::atomic<bool> adoptStaged{false};
    SpscQueue<ReverbPoolReturn,64> reverbReturns;
    std::array<ReverbValues,inputFxCapacity> messageReverbShape{};
    std::array<bool,inputFxCapacity> messageReverbShapeValid{};
    std::atomic<std::uint32_t> reverbOpenSerial{0};
    std::uint32_t seenReverbOpenSerial=0;
    bool fxPrepared=false;
    unsigned reverbFadeFrames=0;
    std::array<bool,inputFxCapacity> delayReady{};
    std::array<EffectRuntime,inputFxCapacity> effects{};
    MixerSettings settings{};
    SpscQueue<MixerConfig,64> configs;
    LoopMeter inputMeter{},recordMeter{};
    InputTapSample last{};
    double rate=48000,tempo=120.0;
    float rampStep=1.0f/960.0f;
    float trimCurrent=1.0f,faderCurrent=1.0f,muteCurrent=1.0f;
    float panLeftCurrent=1.0f,panRightCurrent=1.0f,monitorLevelCurrent=1.0f;
};
}
