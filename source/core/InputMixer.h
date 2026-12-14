// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "core/LoopBank.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace aion {
// One-strip input mixer/router foundation. InputId 0 is the stable logical
// input strip; device/channel indices are never identities. All processing and
// meter taps are bounded, allocation-free and lock-free on the audio owner.
inline constexpr std::uint32_t primaryInputId=0;
enum class InputSourceMode : std::uint8_t {stereo=0,monoLeft=1,monoRight=2};
enum class LoopCaptureTap : std::uint8_t {dry=0,wet=1};
struct InputStripSettings {
    std::uint32_t inputId=primaryInputId;
    InputSourceMode sourceMode=InputSourceMode::stereo;
    float trim=1.0f;
    float fader=1.0f;
    float pan=5.0f; // 0..10 balance; 5 is center/unity for both channels.
    bool mute=false;
    bool solo=false; // Monitor-only; never edits M, DRY or WET.
    LoopCaptureTap loopCaptureTap=LoopCaptureTap::wet;
};
struct MixerSettings {
    static constexpr std::uint32_t version=1;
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
    return true;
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
        MixerSettings pending;
        for(unsigned n=0;n<63&&configs.pop(pending);++n)if(validMixerSettings(pending))settings=pending;
        inputMeter.prepare(rate);
        recordMeter.prepare(rate);
        snap();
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
        settings=next;snap();
    }
    void begin() noexcept {
        MixerSettings next;
        for(unsigned n=0;n<63&&configs.pop(next);++n)if(validMixerSettings(next))settings=next;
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
        // Empty input FX slot (Lmax=0): trim is the only pre-WET stage.
        const float wetLeft=dryLeft*trimCurrent,wetRight=dryRight*trimCurrent;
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
    MixerSettings settings{};
    SpscQueue<MixerSettings,64> configs;
    LoopMeter inputMeter{},recordMeter{};
    InputTapSample last{};
    double rate=48000;
    float rampStep=1.0f/960.0f;
    float trimCurrent=1.0f,faderCurrent=1.0f,muteCurrent=1.0f;
    float panLeftCurrent=1.0f,panRightCurrent=1.0f,monitorLevelCurrent=1.0f;
};
}
