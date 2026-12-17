// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "core/LoopBank.h"
#include "core/Equalizer.h"
#include "core/CompressorSettings.h"
#include "core/Delay.h"
#include "core/Drive.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
namespace aion {
// One-strip input mixer/router foundation. InputId 0 is the stable logical
// input strip; device/channel indices are never identities. All processing and
// meter taps are bounded, allocation-free and lock-free on the audio owner.
inline constexpr std::uint32_t primaryInputId=0;
enum class InputSourceMode : std::uint8_t {stereo=0,monoLeft=1,monoRight=2};
enum class LoopCaptureTap : std::uint8_t {dry=0,wet=1};
// Stable backend identity, independent of user labels or placement indices.
// This slice implements native:eq, native:compressor, native:delay and
// native:drive (fixed owner-approved distortion DriveKind); the bounded
// registry can gain backends later without renumbering existing IDs.
enum class InputFxBackend : std::uint8_t {empty=0,equalizer=1,compressor=2,delay=3,drive=4};
// Fixed native:drive kind contract. No kind UI or per-slot kind field exists;
// the backend always reuses the existing Distortion controls/ranges/presets.
inline constexpr DriveKind inputDriveKind=DriveKind::distortion;
inline DriveValues inputDriveDefaults() noexcept {return driveDefaults(inputDriveKind).values;}
inline constexpr std::size_t inputFxCapacity=4;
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
};
using InputFxChain=std::array<InputFxSettings,inputFxCapacity>;
inline bool validInputFxSettings(const InputFxSettings& fx) noexcept {
    if(fx.backend!=InputFxBackend::empty&&fx.backend!=InputFxBackend::equalizer
        &&fx.backend!=InputFxBackend::compressor&&fx.backend!=InputFxBackend::delay
        &&fx.backend!=InputFxBackend::drive)return false;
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
    // One canonical parameter block per backend; switching backend replaces the
    // previous backend data so presets/saved slots never carry hidden state.
    if(fx.backend!=InputFxBackend::equalizer&&fx.parameters!=eqDefaults())return false;
    if(fx.backend!=InputFxBackend::compressor
        &&(fx.compressor!=compressorDefaults()||fx.compressorPreset!=0))return false;
    if(fx.backend!=InputFxBackend::delay
        &&(fx.delay!=delayDefaults()||fx.delayPreset!=0))return false;
    if(fx.backend!=InputFxBackend::drive
        &&(fx.drive!=inputDriveDefaults()||fx.drivePreset!=0))return false;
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
    InputMixer(){snap();}
    void prepare(double sampleRate) noexcept {
        rate=std::isfinite(sampleRate)&&sampleRate>0?sampleRate:48000.0;
        rampStep=1.0f/static_cast<float>(std::max(1.0,rate*0.02));
        tempo=120.0;
        MixerSettings pending;
        for(unsigned n=0;n<63&&configs.pop(pending);++n)if(validMixerSettings(pending))settings=pending;
        inputMeter.prepare(rate);
        recordMeter.prepare(rate);
        snap();prepareDelayStorage();prepareFx();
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
        return validMixerSettings(next)&&configs.push(next);
    }
    // Sole message producer capacity check; audio only frees room.
    bool canConfigure() const noexcept {return configs.canPush();}
    // Project-open audio-boundary adoption: prevalidated, non-failing, snap.
    void adopt(const MixerSettings& next) noexcept {
        if(!validMixerSettings(next))return;
        // Supersede every configuration queued before the install boundary. A
        // message-owner push after this sample is a genuinely newer intent.
        MixerSettings discarded;
        const auto pendingConfigs=configs.size();
        for(std::uint32_t n=0;n<pendingConfigs&&configs.pop(discarded);++n){}
        settings=next;snap();prepareFx();
    }
    void begin() noexcept {
        MixerSettings next;
        for(unsigned n=0;n<63&&configs.pop(next);++n)if(validMixerSettings(next))settings=next;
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
    };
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
    std::array<bool,inputFxCapacity> delayReady{};
    std::array<EffectRuntime,inputFxCapacity> effects{};
    MixerSettings settings{};
    SpscQueue<MixerSettings,64> configs;
    LoopMeter inputMeter{},recordMeter{};
    InputTapSample last{};
    double rate=48000,tempo=120.0;
    float rampStep=1.0f/960.0f;
    float trimCurrent=1.0f,faderCurrent=1.0f,muteCurrent=1.0f;
    float panLeftCurrent=1.0f,panRightCurrent=1.0f,monitorLevelCurrent=1.0f;
};
}
