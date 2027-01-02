// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "core/LoopBank.h"
#include "core/ArpDelayGraph.h"
#include "core/ArpSettings.h"
#include "core/SignalChain.h"
#include "core/Equalizer.h"
#include "core/EqSettings.h"
#include "core/CompressorSettings.h"
#include "core/Delay.h"
#include "core/Drive.h"
#include "core/Dusk.h"
#include "core/ZigZ.h"
#include "core/Griz.h"
#include "core/Reverb.h"
#include "core/ReverbImpulse.h"
#include "core/HostedInstrument.h"
#include "core/HostedLatency.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
namespace aion {
// Tempo is published by the audio owner (configureSync) and read by the
// message owner when preparing Arp graphs. Keep it lock-free so neither side
// allocates or blocks; the two owners never share mutable graph state.
static_assert(std::atomic<double>::is_always_lock_free,
    "InputMixer tempo atomic must be lock-free");
// One-strip input mixer/router foundation. InputId 0 is the stable logical
// input strip; device/channel indices are never identities. All processing and
// meter taps are bounded, allocation-free and lock-free on the audio owner.
inline constexpr std::uint32_t primaryInputId=0;
enum class InputSourceMode : std::uint8_t {stereo=0,monoLeft=1,monoRight=2,hostedInstrument=3};
enum class LoopCaptureTap : std::uint8_t {dry=0,wet=1};
// Stable backend identity, independent of user labels or placement indices.
// This slice implements native:eq, native:compressor, native:delay,
// native:drive (fixed owner-approved distortion DriveKind), native:reverb
// (fixed convolution engine), native:dusk (fixed native Dusk DSP),
// native:zigZ (fixed native ZigZ pan DSP), native:fuzz (the same native
// Drive kernel with the fixed owner-approved fuzz DriveKind) and native:griz
// (the existing native Griz DSP); the bounded registry can gain backends later
// without renumbering existing IDs.
enum class InputFxBackend : std::uint8_t {empty=0,equalizer=1,compressor=2,delay=3,drive=4,reverb=5,dusk=6,zigZ=7,fuzz=8,griz=9,arpDelay=10,overdrive=11};
// Fixed native:drive/native:fuzz/native:overdrive kind contracts. No kind UI
// or per-slot kind field exists; each backend reuses its existing Drive
// controls/ranges/presets.
inline constexpr DriveKind inputDriveKind=DriveKind::distortion;
inline constexpr DriveKind inputFuzzKind=DriveKind::fuzz;
inline constexpr DriveKind inputOverdriveKind=DriveKind::overdrive;
inline DriveValues inputDriveDefaults() noexcept {return driveDefaults(inputDriveKind).values;}
inline DriveValues inputFuzzDefaults() noexcept {return driveDefaults(inputFuzzKind).values;}
inline DriveValues inputOverdriveDefaults() noexcept {return driveDefaults(inputOverdriveKind).values;}
inline constexpr std::uint32_t inputArpSeed(std::size_t slot) noexcept {return 0x3001u+static_cast<std::uint32_t>(slot);}
inline constexpr std::size_t inputFxCapacity=11;
inline constexpr int inputFxChunkCapacity=4096;
// Fixed native:reverb contract: convolution engine only, existing six controls
// and frozen convolution preset names/values; no engine selector or kind field.
inline constexpr std::uint32_t inputReverbSeed(std::size_t slot) noexcept {
    return 0x1001u+static_cast<std::uint32_t>(slot);
}
// Preallocated prepared-graph pool per slot. Direct prepare/open graphs use
// directReverbs; live prepared replacements are handed off lock-free from the
// non-audio owner and retired back for collection off the audio callback.
inline constexpr std::size_t inputReverbPoolPerSlot=6;
// Fixed native:dusk contract: existing Dusk controls/ranges/presets, fixed
// per-slot seed and bounded prepared-object pool. All Dusk storage is prepared
// off the audio callback; live parameter/enable/preset changes reuse the
// existing Dusk instance smoothing and allocate/free/lock nothing on audio.
inline constexpr std::uint32_t inputDuskSeed(std::size_t slot) noexcept {
    return 0x2001u+static_cast<std::uint32_t>(slot);
}
inline constexpr std::size_t inputDuskPoolPerSlot=3;
// Arp Delay prepared graphs use the same off-audio pool handoff: a graph owns
// a 4 s ring, so it is built only for enabled/needed A slots and retired
// lock-free for message-thread collection. Direct prepare/open graphs cover
// restored enabled A slots; live enables allocate off audio.
inline constexpr std::size_t inputArpPoolPerSlot=2;
struct InputFxSettings {
    InputFxBackend backend=InputFxBackend::empty;
    bool enabled=false;
    EqValues parameters=eqDefaults();
    std::uint8_t equalizerPreset=0;
    CompressorValues compressor=compressorDefaults();
    std::uint8_t compressorPreset=0;
    DelayValues delay=delayDefaults();
    std::uint8_t delayPreset=0;
    DriveValues drive=inputDriveDefaults();
    std::uint8_t drivePreset=0;
    DriveValues fuzz=inputFuzzDefaults();
    std::uint8_t fuzzPreset=0;
    ReverbValues reverb=reverbDefaults();
    std::uint8_t reverbPreset=0;
    DuskValues dusk=duskDefaults();
    std::uint8_t duskPreset=0;
    ZigZValues zigZ=zigZDefaults();
    std::uint8_t zigZPreset=0;
    GrizValues griz=grizDefaults();
    std::uint8_t grizPreset=0;
    ArpSettings arp{};
    DriveValues overdrive=inputOverdriveDefaults();
    std::uint8_t overdrivePreset=0;
};
inline ZigZSettings inputZigZSettings(const InputFxSettings& fx) noexcept {
    ZigZSettings state{};
    state.values=fx.zigZ;
    state.enabled=fx.enabled;
    state.preset=fx.zigZPreset;
    return state;
}
inline DriveSettings inputFuzzSettings(const InputFxSettings& fx) noexcept {
    DriveSettings state{};
    state.values=fx.fuzz;
    state.enabled=fx.enabled;
    state.preset=fx.fuzzPreset;
    return state;
}
inline GrizSettings inputGrizSettings(const InputFxSettings& fx) noexcept {
    GrizSettings state{};
    state.values=fx.griz;
    state.enabled=fx.enabled;
    state.preset=fx.grizPreset;
    return state;
}
inline DriveSettings inputOverdriveSettings(const InputFxSettings& fx) noexcept {
    DriveSettings state{};
    state.values=fx.overdrive;
    state.enabled=fx.enabled;
    state.preset=fx.overdrivePreset;
    return state;
}
inline void normalizeInputFxEnabled(InputFxSettings& fx) noexcept {
    const bool active=fx.backend==InputFxBackend::empty?false:fx.enabled;
    if(fx.backend==InputFxBackend::empty)fx.enabled=false;
    fx.arp.enabled=fx.backend==InputFxBackend::arpDelay?active:false;
}
inline DuskSettings inputDuskSettings(const InputFxSettings& fx) noexcept {
    DuskSettings state{};
    state.values=fx.dusk;
    state.enabled=fx.enabled;
    state.preset=fx.duskPreset;
    return state;
}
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
static_assert(inputFxCapacity==hostedEffectChainMaxNative,"input chain native capacity");
struct InputChainStep {
    bool hosted=false;
    std::uint8_t nativeSlot=0;
    std::uint8_t hostSlot=0;
    bool operator==(const InputChainStep&) const=default;
};
struct InputChainOrder {
    std::array<InputChainStep,hostedEffectChainMaxSteps> steps{};
    std::uint8_t size=0;
    bool operator==(const InputChainOrder&) const=default;
};
inline bool validInputChainOrder(const InputFxChain& chain,const InputChainOrder& order) noexcept {
    if(order.size==0)return true;
    if(order.size>order.steps.size())return false;
    std::uint32_t nativeSeen=0,hostSeen=0;
    for(std::size_t i=0;i<order.size;++i){
        const auto& step=order.steps[i];
        if(step.hosted){
            if(step.hostSlot>=hostedEffectChainMaxPlacements)return false;
            const std::uint32_t bit=1u<<step.hostSlot;
            if(hostSeen&bit)return false;
            hostSeen|=bit;
        }else{
            if(step.nativeSlot>=inputFxCapacity||chain[step.nativeSlot].backend==InputFxBackend::empty)
                return false;
            const std::uint32_t bit=1u<<step.nativeSlot;
            if(nativeSeen&bit)return false;
            nativeSeen|=bit;
        }
    }
    for(std::size_t i=0;i<inputFxCapacity;++i){
        const bool occupied=chain[i].backend!=InputFxBackend::empty;
        if(occupied&&!(nativeSeen&(1u<<i)))return false;
    }
    return true;
}
// Letters are presentation references. Reordering retains each occurrence's
// complete settings; parsing stages the result so rejection changes nothing.
inline char inputFxLetter(InputFxBackend backend) noexcept {
    switch(backend){
        case InputFxBackend::equalizer:return 'Q';
        case InputFxBackend::compressor:return 'C';
        case InputFxBackend::delay:return 'D';
        case InputFxBackend::drive:return 'T';
        case InputFxBackend::reverb:return 'B';
        case InputFxBackend::dusk:return 'K';
        case InputFxBackend::zigZ:return 'Z';
        case InputFxBackend::fuzz:return 'F';
        case InputFxBackend::griz:return 'G';
        case InputFxBackend::arpDelay:return 'A';
        case InputFxBackend::overdrive:return 'O';
        default:return '\0';
    }
}
inline bool reorderInputFx(InputFxChain& chain,std::string_view order) noexcept {
    if(order.size()>inputFxCapacity)return false;
    InputFxChain next{};
    std::array<bool,inputFxCapacity> used{};
    for(std::size_t i=0;i<order.size();++i){
        InputFxBackend backend=InputFxBackend::empty;
        for(unsigned b=1;b<=static_cast<unsigned>(InputFxBackend::overdrive);++b)
            if(inputFxLetter(static_cast<InputFxBackend>(b))==order[i])backend=static_cast<InputFxBackend>(b);
        if(backend==InputFxBackend::empty)return false;
        next[i].backend=backend;
        for(std::size_t j=0;j<inputFxCapacity;++j){
            if(!used[j]&&chain[j].backend==backend){next[i]=chain[j];used[j]=true;break;}
        }
    }
    chain=next;
    return true;
}
inline bool validInputFxSettings(const InputFxSettings& fx) noexcept {
    if(fx.backend!=InputFxBackend::empty&&fx.backend!=InputFxBackend::equalizer
        &&fx.backend!=InputFxBackend::compressor&&fx.backend!=InputFxBackend::delay
        &&fx.backend!=InputFxBackend::drive&&fx.backend!=InputFxBackend::reverb
        &&fx.backend!=InputFxBackend::dusk&&fx.backend!=InputFxBackend::zigZ
        &&fx.backend!=InputFxBackend::fuzz&&fx.backend!=InputFxBackend::griz
        &&fx.backend!=InputFxBackend::arpDelay&&fx.backend!=InputFxBackend::overdrive)return false;
    if(fx.backend==InputFxBackend::empty&&fx.enabled)return false;
    if(fx.backend!=InputFxBackend::arpDelay&&fx.arp.enabled)return false;
    if(fx.backend==InputFxBackend::arpDelay&&fx.arp.enabled!=fx.enabled)return false;
    if(!validEqValues(fx.parameters)||!validCompressorValues(fx.compressor))return false;
    if(fx.equalizerPreset>eqPresetNames.size())return false;
    if(fx.equalizerPreset&&fx.parameters!=eqPresetValues(fx.equalizerPreset))return false;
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
    if(!validDriveSettings(inputFuzzKind,inputFuzzSettings(fx)))return false;
    if(!validDriveSettings(inputOverdriveKind,inputOverdriveSettings(fx)))return false;
    if(fx.backend==InputFxBackend::arpDelay){
        if(!validArpSettings(fx.arp))return false;
    }else if(fx.arp!=ArpSettings{}||fx.arp.enabled)return false;
    if(fx.reverbPreset>reverbPresetNames.size())return false;
    const auto reverbState=inputReverbSettings(fx);
    if(reverbState.engine!=ReverbEngine::convolution||!validReverbSettings(reverbState))return false;
    if(!validDuskSettings(inputDuskSettings(fx)))return false;
    if(!validZigZSettings(inputZigZSettings(fx)))return false;
    if(!validGrizSettings(inputGrizSettings(fx)))return false;
    // One canonical parameter block per backend; switching backend replaces the
    // previous backend data so presets/saved slots never carry hidden state.
    if(fx.backend!=InputFxBackend::equalizer
        &&(fx.parameters!=eqDefaults()||fx.equalizerPreset!=0))return false;
    if(fx.backend!=InputFxBackend::compressor
        &&(fx.compressor!=compressorDefaults()||fx.compressorPreset!=0))return false;
    if(fx.backend!=InputFxBackend::delay
        &&(fx.delay!=delayDefaults()||fx.delayPreset!=0))return false;
    if(fx.backend!=InputFxBackend::drive
        &&(fx.drive!=inputDriveDefaults()||fx.drivePreset!=0))return false;
    if(fx.backend!=InputFxBackend::reverb
        &&(fx.reverb!=reverbDefaults()||fx.reverbPreset!=0))return false;
    if(fx.backend!=InputFxBackend::dusk
        &&(fx.dusk!=duskDefaults()||fx.duskPreset!=0))return false;
    if(fx.backend!=InputFxBackend::zigZ
        &&(fx.zigZ!=zigZDefaults()||fx.zigZPreset!=0))return false;
    if(fx.backend!=InputFxBackend::fuzz
        &&(fx.fuzz!=inputFuzzDefaults()||fx.fuzzPreset!=0))return false;
    if(fx.backend!=InputFxBackend::griz
        &&(fx.griz!=grizDefaults()||fx.grizPreset!=0))return false;
    if(fx.backend!=InputFxBackend::overdrive
        &&(fx.overdrive!=inputOverdriveDefaults()||fx.overdrivePreset!=0))return false;
    return true;
}
inline bool validInputFxChain(const InputFxChain& chain) noexcept {
    for(const auto& fx:chain)if(!validInputFxSettings(fx))return false;
    return true;
}
// Input FX-only preset library. Presets capture the complete bounded FX chain
// and never strip gain/routing/monitor fields. IDs are stable monotonic anchors
// separate from the user-facing UTF-8 name. Library ownership is message-side;
// the audio owner only receives the resolved InputFxChain through MixerSettings.
inline constexpr std::size_t inputFxPresetCapacity=32;
inline constexpr std::size_t inputFxPresetNameBytes=64;
struct InputFxPreset {
    std::uint32_t id=0;
    std::string name;
    InputFxChain chain{};
    HostedEffectChainState hosted{}; // Complete InputId 0 hosted chain state/order/bindings.
};
// Order-only chain presets are shared by loop chains and the InputId 0 FX chain.
// They carry no effect settings: recall keeps each matching placement's current
// settings and only changes order/membership. IDs are a separate monotonic
// namespace from complete FX presets, so a GUI/CLI request always names its kind.
inline constexpr std::size_t userChainPresetCapacity=32;
struct InputChainBinding {
    std::uint64_t libraryKey=0;
    plugin_chain::Alias reference{};
    bool operator==(const InputChainBinding&) const=default;
};
inline bool validInputChainBinding(const InputChainBinding& binding) noexcept {
    if(binding.libraryKey==0)return false;
    plugin_chain::Alias validated;
    return binding.reference.size!=0
        &&plugin_chain::parseAlias(binding.reference.text(),validated)
        &&validated==binding.reference;
}
struct UserChainPreset {
    std::uint32_t id=0;
    std::string name;
    std::string order; // Canonical uppercase effect letters and bracketed references.
    std::vector<InputChainBinding> bindings; // Hosted placement bindings, empty for native-only orders.
};
struct InputFxLibrary {
    std::uint32_t nextPresetId=1;
    std::array<InputFxPreset,inputFxPresetCapacity> presets{};
    std::size_t count=0;
    std::uint32_t nextChainPresetId=1;
    std::array<UserChainPreset,userChainPresetCapacity> chainPresets{};
    std::size_t chainPresetCount=0;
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
// Stored order is canonical text, not a normalized request: uppercase A..Z
// letters and bracketed plugin references within the 256-byte editor bound.
// Repeated letters are legal because an input FX chain may hold duplicate
// backends; a loop target then rejects them at recall instead of truncating.
// Whether a target can represent the letters/bindings is checked at recall.
inline bool validUserChainOrder(std::string_view order) noexcept {
    if(order.empty()||order.size()>plugin_chain::Plan::maxText)return false;
    unsigned native=0,external=0;
    for(std::size_t i=0;i<order.size();++i){
        if(order[i]=='['){
            const auto close=order.find(']',i+1);
            if(close==order.npos||++external>hostedEffectChainMaxPlacements)return false;
            plugin_chain::Alias alias;
            if(!plugin_chain::parseAlias(order.substr(i+1,close-i-1),alias))return false;
            i=close;
            continue;
        }
        if(order[i]<'A'||order[i]>'Z')return false;
        if(++native>SignalChain::capacity)return false;
    }
    return native+external>0;
}
inline bool validInputFxLibrary(const InputFxLibrary& library) noexcept {
    if(library.nextPresetId<1||library.count>inputFxPresetCapacity)return false;
    for(std::size_t i=0;i<library.count;++i){
        const auto& preset=library.presets[i];
        if(preset.id<1||preset.id>=library.nextPresetId
            ||!validInputFxPresetName(preset.name)||!validInputFxChain(preset.chain)
            ||!validHostedEffectChainState(preset.hosted))return false;
        if(!preset.hosted.placements.empty()){
            std::array<bool,inputFxCapacity> nativeSeen{};
            for(std::size_t stepIndex=0;stepIndex<preset.hosted.orderSize;++stepIndex){
                const auto& step=preset.hosted.order[stepIndex];
                if(step.hosted)continue;
                if(step.nativeSlot>=inputFxCapacity
                    ||preset.chain[step.nativeSlot].backend==InputFxBackend::empty
                    ||nativeSeen[step.nativeSlot])return false;
                nativeSeen[step.nativeSlot]=true;
            }
            for(std::size_t slot=0;slot<inputFxCapacity;++slot)
                if(preset.chain[slot].backend!=InputFxBackend::empty&&!nativeSeen[slot])return false;
        }
        for(std::size_t j=0;j<i;++j)
            if(library.presets[j].id==preset.id||library.presets[j].name==preset.name)return false;
    }
    if(library.nextChainPresetId<1||library.chainPresetCount>userChainPresetCapacity)return false;
    for(std::size_t i=0;i<library.chainPresetCount;++i){
        const auto& preset=library.chainPresets[i];
        if(preset.id<1||preset.id>=library.nextChainPresetId
            ||!validInputFxPresetName(preset.name)||!validUserChainOrder(preset.order)
            ||preset.bindings.size()>hostedEffectChainMaxPlacements)return false;
        for(const auto& binding:preset.bindings)
            if(!validInputChainBinding(binding))return false;
        if(!preset.bindings.empty()){
            std::size_t external=0;
            for(const char code:preset.order)if(code=='[')++external;
            if(external!=preset.bindings.size())return false;
        }
        for(std::size_t j=0;j<i;++j)
            if(library.chainPresets[j].id==preset.id||library.chainPresets[j].name==preset.name)return false;
    }
    return true;
}
inline const InputFxPreset* findInputFxPreset(const InputFxLibrary& library,std::uint32_t id) noexcept {
    for(std::size_t i=0;i<library.count;++i)
        if(library.presets[i].id==id)return &library.presets[i];
    return nullptr;
}
inline const UserChainPreset* findUserChainPreset(const InputFxLibrary& library,std::uint32_t id) noexcept {
    for(std::size_t i=0;i<library.chainPresetCount;++i)
        if(library.chainPresets[i].id==id)return &library.chainPresets[i];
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
    InputChainOrder order{}; // Explicit native+hosted order; empty means native slots in placement order.
    std::uint64_t chainEpoch=0; // Runtime-only host handoff boundary; never persisted.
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
        &&s.input.sourceMode!=InputSourceMode::monoRight
        &&s.input.sourceMode!=InputSourceMode::hostedInstrument)return false;
    if(!std::isfinite(s.input.trim)||s.input.trim<0.0f||s.input.trim>2.0f)return false;
    if(!std::isfinite(s.input.fader)||s.input.fader<0.0f||s.input.fader>2.0f)return false;
    if(!std::isfinite(s.input.pan)||s.input.pan<0.0f||s.input.pan>10.0f)return false;
    if(s.input.loopCaptureTap!=LoopCaptureTap::dry&&s.input.loopCaptureTap!=LoopCaptureTap::wet)return false;
    return validInputFxChain(s.input.fx)&&validInputChainOrder(s.input.fx,s.input.order);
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
    InputMixer(){snap();adoptHandles.fill(-1);adoptDuskHandles.fill(-1);adoptArpHandles.fill(-1);}
    void prepare(double sampleRate) noexcept {
        rate=std::isfinite(sampleRate)&&sampleRate>0?sampleRate:48000.0;
        rampStep=1.0f/static_cast<float>(std::max(1.0,rate*0.02));
        reverbFadeFrames=static_cast<unsigned>(std::ceil(rate*0.02));
        duskFadeFrames=reverbFadeFrames;
        zigZFadeFrames=reverbFadeFrames;
        grizFadeFrames=reverbFadeFrames;
        tempo.store(120.0,std::memory_order_release);
        MixerConfig pending{};
        for(unsigned n=0;n<63&&configs->pop(pending);++n)
            if(validMixerSettings(pending.settings))settings=pending.settings;
        resetReverbRuntime(true);
        resetDuskRuntime(true);
        resetArpRuntime(true);
        ReverbPoolReturn returned{};
        while(reverbReturns.pop(returned)){}
        DuskPoolReturn returnedDusk{};
        while(duskReturns.pop(returnedDusk)){}
        ArpPoolReturn returnedArp{};
        while(arpReturns.pop(returnedArp)){}
        for(std::size_t i=0;i<inputFxCapacity;++i){
            reverbPoolFree[i]=static_cast<std::uint16_t>((1u<<inputReverbPoolPerSlot)-1u);
            for(auto& graph:reverbPool[i])graph.reset();
            duskPoolFree[i]=static_cast<std::uint16_t>((1u<<inputDuskPoolPerSlot)-1u);
            for(auto& graph:duskPool[i])graph.reset();
            arpPoolFree[i]=static_cast<std::uint16_t>((1u<<inputArpPoolPerSlot)-1u);
            for(auto& graph:arpPool[i])graph.reset();
            directArps[i].reset();
        }
        adoptStaged.store(false,std::memory_order_release);
        adoptHandles.fill(-1);
        adoptDuskHandles.fill(-1);
        adoptArpHandles.fill(-1);
        seenReverbOpenSerial=reverbOpenSerial.load(std::memory_order_acquire);
        seenDuskOpenSerial=duskOpenSerial.load(std::memory_order_acquire);
        seenArpOpenSerial=arpOpenSerial.load(std::memory_order_acquire);
        inputMeter.prepare(rate);
        recordMeter.prepare(rate);
        snap();prepareDelayStorage();
        // Every prepare rebuilds active native effects off audio, including
        // native:dusk slots already prepared by an earlier prepare().
        prepareZigZStorage();
        prepareGrizStorage();
        prepareArpStorage();
        fxPrepared=false;prepareFx();
        fxPrepared=true;
        for(std::size_t i=0;i<inputFxCapacity;++i){
            const auto& fx=settings.input.fx[i];
            messageReverbShapeValid[i]=fx.backend==InputFxBackend::reverb;
            if(messageReverbShapeValid[i])messageReverbShape[i]=fx.reverb;
            messageDuskBackend[i]=fx.backend==InputFxBackend::dusk&&effects[i].duskActive!=nullptr;
            messageArpBackend[i]=fx.backend==InputFxBackend::arpDelay&&effects[i].arpActive!=nullptr;
        }
    }
    // Audio-owner tempo update. Delay sync derives its read position without
    // allocating; unrelated/disabled slots and non-synced delays do no work.
    void setTempo(double bpm) noexcept {
        if(!std::isfinite(bpm)||bpm<10.0||bpm>999.0)bpm=120.0;
        if(tempo.load(std::memory_order_acquire)==bpm)return;
        tempo.store(bpm,std::memory_order_release);
        for(std::size_t i=0;i<inputFxCapacity;++i){
            (*zigZs)[i].setBpm(bpm);
            auto& runtime=effects[i];auto& delay=(*delays)[i];
            if(runtime.arpActive){
                ArpRenderSettings comp;
                auto arp=settings.input.fx[i].arp;arp.enabled=settings.input.fx[i].enabled;
                if(compileArpSettings(arp,bpm,inputArpSeed(i),comp))runtime.arpActive->setBpmImmediate(comp.values[6]);
            }
            if(!runtime.delayEngaged||!runtime.delaySettings.values[6])continue;
            if(!runtime.delaySettings.enabled&&delay.idle())continue;
            (void)delay.set(runtime.delaySettings,bpm);
        }
    }
    // Native test seam only: simulate a prepared Arp graph becoming unavailable.
    void forceArpGraphUnavailableForTest(bool unavailable) noexcept {arpGraphUnavailableForTest=unavailable;}
    bool configure(const MixerSettings& next) noexcept {
        if(!validMixerSettings(next))return false;
        reclaimReverbHandles();
        reclaimDuskHandles();
        reclaimArpHandles();
        if(!configs->canPush())return false;
        const auto openSerial=reverbOpenSerial.load(std::memory_order_acquire);
        if(openSerial!=seenReverbOpenSerial){
            for(std::size_t i=0;i<inputFxCapacity;++i)messageReverbShapeValid[i]=false;
            seenReverbOpenSerial=openSerial;
        }
        const auto duskSerial=duskOpenSerial.load(std::memory_order_acquire);
        if(duskSerial!=seenDuskOpenSerial){
            for(std::size_t i=0;i<inputFxCapacity;++i)messageDuskBackend[i]=false;
            seenDuskOpenSerial=duskSerial;
        }
        const auto arpSerial=arpOpenSerial.load(std::memory_order_acquire);
        if(arpSerial!=seenArpOpenSerial){
            for(std::size_t i=0;i<inputFxCapacity;++i)messageArpBackend[i]=false;
            seenArpOpenSerial=arpSerial;
        }
        MixerConfig config{};
        config.settings=next;
        config.reverbHandle.fill(-1);
        config.duskHandle.fill(-1);
        config.arpHandle.fill(-1);
        std::array<int,inputFxCapacity> acquired{};
        acquired.fill(-1);
        std::array<int,inputFxCapacity> acquiredDusk{};
        acquiredDusk.fill(-1);
        std::array<int,inputFxCapacity> acquiredArp{};
        acquiredArp.fill(-1);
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
            if(ok)for(std::size_t i=0;i<inputFxCapacity;++i){
                const auto& fx=next.input.fx[i];
                if(fx.backend!=InputFxBackend::dusk||messageDuskBackend[i])continue;
                const int handle=acquireDuskHandle(i);
                if(handle<0){ok=false;break;}
                acquiredDusk[i]=handle;
                if(!prepareDuskGraph(*duskPool[i][static_cast<std::size_t>(handle)],
                    inputDuskSettings(fx),i)){
                    ok=false;break;
                }
                config.duskHandle[i]=static_cast<std::int8_t>(handle);
            }
            if(ok)for(std::size_t i=0;i<inputFxCapacity;++i){
                const auto& fx=next.input.fx[i];
                // A bypassed Arp slot needs no graph until it is enabled; an
                // already-prepared graph is retained while the slot stays A.
                if(fx.backend!=InputFxBackend::arpDelay||messageArpBackend[i]||!fx.enabled)continue;
                const int handle=acquireArpHandle(i);
                if(handle<0){ok=false;break;}
                acquiredArp[i]=handle;
                if(!prepareArpGraph(*arpPool[i][static_cast<std::size_t>(handle)],fx,i)){
                    ok=false;break;
                }
                config.arpHandle[i]=static_cast<std::int8_t>(handle);
            }
        }
        if(!ok||!configs->push(config)){
            for(std::size_t i=0;i<inputFxCapacity;++i){
                if(acquired[i]>=0)freeReverbHandleNow(i,acquired[i]);
                if(acquiredDusk[i]>=0)freeDuskHandleNow(i,acquiredDusk[i]);
                if(acquiredArp[i]>=0)freeArpHandleNow(i,acquiredArp[i]);
            }
            return false;
        }
        if(fxPrepared)for(std::size_t i=0;i<inputFxCapacity;++i){
            const auto& fx=next.input.fx[i];
            messageReverbShapeValid[i]=fx.backend==InputFxBackend::reverb;
            if(messageReverbShapeValid[i])messageReverbShape[i]=fx.reverb;
            messageDuskBackend[i]=fx.backend==InputFxBackend::dusk;
            if(fx.backend!=InputFxBackend::arpDelay)messageArpBackend[i]=false;
            else if(fx.enabled)messageArpBackend[i]=true;
        }
        return true;
    }
    // Sole message producer capacity check; audio only frees room.
    bool canConfigure() const noexcept {return configs->canPush();}
    // Project-open staging: prepare all target Reverb graphs off the audio
    // callback before the install transaction is admitted. Audio adoption then
    // only swaps prepared handles and allocates nothing.
    bool prepareAdopt(const MixerSettings& next,double sampleRate) noexcept {
        if(!validMixerSettings(next))return false;
        if(!fxPrepared||!std::isfinite(sampleRate)||sampleRate!=rate)return false;
        cancelAdopt();
        reclaimReverbHandles();
        reclaimDuskHandles();
        reclaimArpHandles();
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
        for(std::size_t i=0;i<inputFxCapacity;++i){
            if(next.input.fx[i].backend!=InputFxBackend::dusk)continue;
            const int handle=acquireDuskHandle(i);
            if(handle<0){cancelAdopt();return false;}
            adoptDuskHandles[i]=static_cast<std::int8_t>(handle);
            if(!prepareDuskGraph(*duskPool[i][static_cast<std::size_t>(handle)],
                inputDuskSettings(next.input.fx[i]),i)){
                cancelAdopt();return false;
            }
        }
        for(std::size_t i=0;i<inputFxCapacity;++i){
            if(next.input.fx[i].backend!=InputFxBackend::arpDelay||!next.input.fx[i].enabled)continue;
            const int handle=acquireArpHandle(i);
            if(handle<0){cancelAdopt();return false;}
            adoptArpHandles[i]=static_cast<std::int8_t>(handle);
            if(!prepareArpGraph(*arpPool[i][static_cast<std::size_t>(handle)],next.input.fx[i],i)){
                cancelAdopt();return false;
            }
        }
        adoptStaged.store(true,std::memory_order_release);
        return true;
    }
    void cancelAdopt() noexcept {
        adoptStaged.store(false,std::memory_order_release);
        for(std::size_t i=0;i<inputFxCapacity;++i){
            if(adoptHandles[i]>=0)freeReverbHandleNow(i,adoptHandles[i]);
            if(adoptDuskHandles[i]>=0)freeDuskHandleNow(i,adoptDuskHandles[i]);
            if(adoptArpHandles[i]>=0)freeArpHandleNow(i,adoptArpHandles[i]);
        }
        adoptHandles.fill(-1);
        adoptDuskHandles.fill(-1);
        adoptArpHandles.fill(-1);
    }
    // Project-open audio-boundary adoption: prevalidated, non-failing, snap.
    void adopt(const MixerSettings& next) noexcept {
        if(!validMixerSettings(next))return;
        reverbOpenSerial.fetch_add(1u,std::memory_order_release);
        duskOpenSerial.fetch_add(1u,std::memory_order_release);
        arpOpenSerial.fetch_add(1u,std::memory_order_release);
        // Supersede every configuration queued before the install boundary. A
        // message-owner push after this sample is a genuinely newer intent.
        MixerConfig discarded{};
        const auto pendingConfigs=configs->size();
        for(std::uint32_t n=0;n<pendingConfigs&&configs->pop(discarded);++n){
            for(std::size_t i=0;i<inputFxCapacity;++i){
                if(discarded.reverbHandle[i]>=0)retireReverbHandle(i,discarded.reverbHandle[i]);
                if(discarded.duskHandle[i]>=0)retireDuskHandle(i,discarded.duskHandle[i]);
                if(discarded.arpHandle[i]>=0)retireArpHandle(i,discarded.arpHandle[i]);
            }
        }
        settings=next;snap();
        resetReverbRuntime(true);
        resetDuskRuntime(true);
        resetArpRuntime(true);
        prepareFx();
        adoptStaged.store(false,std::memory_order_release);
    }
    void begin() noexcept {
        MixerSettings next{};
        std::array<std::int8_t,inputFxCapacity> pendingHandles{};
        pendingHandles.fill(-1);
        std::array<std::int8_t,inputFxCapacity> pendingDuskHandles{};
        pendingDuskHandles.fill(-1);
        std::array<std::int8_t,inputFxCapacity> pendingArpHandles{};
        pendingArpHandles.fill(-1);
        MixerConfig config{};
        bool changed=false;
        for(unsigned n=0;n<63&&configs->pop(config);++n){
            if(!validMixerSettings(config.settings)){
                for(std::size_t i=0;i<inputFxCapacity;++i){
                    if(config.reverbHandle[i]>=0)retireReverbHandle(i,config.reverbHandle[i]);
                    if(config.duskHandle[i]>=0)retireDuskHandle(i,config.duskHandle[i]);
                    if(config.arpHandle[i]>=0)retireArpHandle(i,config.arpHandle[i]);
                }
                continue;
            }
            next=config.settings;changed=true;
            for(std::size_t i=0;i<inputFxCapacity;++i){
                const auto handle=config.reverbHandle[i];
                if(handle>=0){
                    if(pendingHandles[i]>=0)retireReverbHandle(i,pendingHandles[i]);
                    pendingHandles[i]=handle;
                }
                const auto duskHandle=config.duskHandle[i];
                if(duskHandle>=0){
                    if(pendingDuskHandles[i]>=0)retireDuskHandle(i,pendingDuskHandles[i]);
                    pendingDuskHandles[i]=duskHandle;
                }
                const auto arpHandle=config.arpHandle[i];
                if(arpHandle>=0){
                    if(pendingArpHandles[i]>=0)retireArpHandle(i,pendingArpHandles[i]);
                    pendingArpHandles[i]=arpHandle;
                }
            }
        }
        if(changed){
            settings=next;
            for(std::size_t i=0;i<inputFxCapacity;++i){
                if(settings.input.fx[i].backend!=InputFxBackend::reverb&&pendingHandles[i]>=0){
                    retireReverbHandle(i,pendingHandles[i]);pendingHandles[i]=-1;
                }
                if(settings.input.fx[i].backend!=InputFxBackend::dusk&&pendingDuskHandles[i]>=0){
                    retireDuskHandle(i,pendingDuskHandles[i]);pendingDuskHandles[i]=-1;
                }
                // Retain a prepared Arp graph while the slot remains native A,
                // even when bypassed: a later live enable reuses it without
                // allocating on audio. Only leaving the A backend retires it.
                if(settings.input.fx[i].backend!=InputFxBackend::arpDelay&&pendingArpHandles[i]>=0){
                    retireArpHandle(i,pendingArpHandles[i]);pendingArpHandles[i]=-1;
                }
            }
            applyPreparedReverbs(pendingHandles);
            applyPreparedDusks(pendingDuskHandles);
            applyPreparedArps(pendingArpHandles);
        }
        syncFx();
    }
    InputTapSample process(float left,float right) noexcept {
        Stereo dry{},wet{};
        stripSample(left,right,dry,wet);
        finalizeSample(dry,wet);
        return last;
    }
    // Audio owner: hard live panic clears only runtime tails/state. Native slot
    // settings, hosted chain configuration, faders, mute/solo and monitoring
    // remain intact. Fixed work, no allocation or lock.
    void panic() noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            auto& runtime=effects[i];
            const auto& target=settings.input.fx[i];
            runtime.eq.reset();
            if(runtime.compressorActive||runtime.compressorTail){
                auto& compressor=(*compressors)[i];
                compressor.cancelTransition();
                compressor.reset();
                if(!(target.backend==InputFxBackend::compressor&&target.enabled)){
                    runtime.compressorActive=false;runtime.compressorTail=false;
                }
            }
            if(runtime.delayEngaged&&delayReady[i])(*delays)[i].reset();
            if(runtime.driveReady)(*drives)[i].reset();
            if(runtime.fuzzReady)(*fuzzes)[i].reset();
            if(runtime.overdriveReady)(*overdrives)[i].reset();
            if(runtime.arpActive)runtime.arpActive->reset(inputArpSeed(i),0);
            if(runtime.reverbActive)runtime.reverbActive->reset();
            if(runtime.reverbPrevious){runtime.reverbPrevious->reset();runtime.reverbFadeRemaining=0;}
            if(runtime.duskActive){runtime.duskActive->reset();runtime.duskFadeRemaining=0;}
            if(runtime.zigZActive){runtime.zigZActive->reset();runtime.zigZFadeRemaining=0;}
            if(runtime.grizActive){runtime.grizActive->reset();runtime.grizFadeRemaining=0;}
        }
    }
    // Chunked path used by the engine when an InputId 0 hosted effect chain is
    // active. Native and hosted placements execute in the exact persisted/edited
    // order; DRY stays unprocessed and WET is finalized before fader/pan/meters.
    // Every set is a prepared buffer or a lock-free host slot. Never allocates.
    const InputTapSample* processChunk(const float* inLeft,const float* inRight,int frames,
                                       HostedEffectSource* hosted) noexcept {
        if(!inLeft||!inRight||frames<=0||frames>inputFxChunkCapacity)return nullptr;
        auto& wetLeft=(*wetLeftScratch);
        auto& wetRight=(*wetRightScratch);
        auto& taps=(*tapsScratch);
        for(int n=0;n<frames;++n){
            float left=inLeft[n],right=inRight[n];
            left=std::isfinite(left)?left:0.0f;
            right=std::isfinite(right)?right:0.0f;
            float dryLeft=left,dryRight=right;
            switch(settings.input.sourceMode){
            case InputSourceMode::monoLeft:dryLeft=dryRight=left;break;
            case InputSourceMode::monoRight:dryLeft=dryRight=right;break;
            case InputSourceMode::stereo:
            case InputSourceMode::hostedInstrument:break;
            }
            advance();
            const auto index=static_cast<std::size_t>(n);
            taps[index].dry={dryLeft,dryRight};
            wetLeft[index]=dryLeft*trimCurrent;
            wetRight[index]=dryRight*trimCurrent;
        }
        if(settings.input.order.size>0){
            std::array<bool,inputFxCapacity> orderedNative{};
            for(std::size_t s=0;s<settings.input.order.size;++s){
                const auto& step=settings.input.order.steps[s];
                if(step.hosted){
                    if(hosted)(void)hosted->renderSlot(step.hostSlot,wetLeft.data(),wetRight.data(),frames);
                }else{
                    if(step.nativeSlot<inputFxCapacity)orderedNative[step.nativeSlot]=true;
                    for(int n=0;n<frames;++n){
                        const auto index=static_cast<std::size_t>(n);
                        processNativeSlot(step.nativeSlot,wetLeft[index],wetRight[index]);
                    }
                }
            }
            // A native slot cleared out of a still-ordered chain must keep
            // draining its tail (and returning pooled handles) exactly like the
            // fixed-slot strip path instead of freezing its runtime state.
            for(std::size_t i=0;i<inputFxCapacity;++i){
                if(orderedNative[i])continue;
                for(int n=0;n<frames;++n){
                    const auto index=static_cast<std::size_t>(n);
                    processNativeSlot(i,wetLeft[index],wetRight[index]);
                }
            }
        }else{
            for(std::size_t i=0;i<inputFxCapacity;++i)
                for(int n=0;n<frames;++n){
                    const auto index=static_cast<std::size_t>(n);
                    processNativeSlot(i,wetLeft[index],wetRight[index]);
                }
            if(hosted&&hosted->hasActiveEffect())
                (void)hosted->render(wetLeft.data(),wetRight.data(),frames);
        }
        for(int n=0;n<frames;++n){
            const std::size_t index=static_cast<std::size_t>(n);
            const Stereo wet{wetLeft[index],wetRight[index]};
            finalizeSample(taps[index].dry,wet);
            taps[index]=last;
        }
        return taps.data();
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
    bool usesHostedInstrument() const noexcept {return settings.input.sourceMode==InputSourceMode::hostedInstrument;}
    float monitorLevel() const noexcept {return monitorLevelCurrent;}
    std::uint64_t chainEpoch() const noexcept {return settings.input.chainEpoch;}
    bool hasOrderedChain() const noexcept {return settings.input.order.size>0;}
    // Audio-owner sum of the adopted ready hosted placement latencies in the
    // current InputId 0 processing order (or legacy slot 0). Missing, failed
    // and inactive placements contribute zero; an over-bound sum is reported
    // invalid so Engine can quarantine fail-closed instead of overflowing.
    int hostedChainLatencySamples(const HostedEffectSource* hosted,bool& withinBound) const noexcept {
        withinBound=true;
        if(!hosted)return 0;
        std::int64_t total=0;
        if(settings.input.order.size>0){
            for(std::size_t i=0;i<settings.input.order.size;++i){
                const auto& step=settings.input.order.steps[i];
                if(!step.hosted)continue;
                const int slotLatency=hosted->slotLatencySamples(step.hostSlot);
                if(slotLatency<0){withinBound=false;continue;}
                total+=slotLatency;
                if(total>hostedInputMaxLatencySamples){withinBound=false;return hostedInputMaxLatencySamples;}
            }
        }else if(hosted->hasActiveEffect()){
            const int slotLatency=hosted->slotLatencySamples(0);
            if(slotLatency<0)withinBound=false;
            else total=slotLatency;
        }
        if(total>hostedInputMaxLatencySamples){withinBound=false;return hostedInputMaxLatencySamples;}
        return static_cast<int>(std::max<std::int64_t>(0,total));
    }
private:
    struct EffectRuntime {
        SmoothedEqualizer eq{};
        InputFxBackend backend=InputFxBackend::empty;
        float mix=0.0f;
        bool compressorActive=false;
        bool compressorTail=false;
        bool delayEngaged=false;
        bool driveReady=false;
        bool fuzzReady=false;
        DelaySettings delaySettings{};
        DriveSettings driveSettings{};
        DriveSettings fuzzSettings{};
        Reverb* reverbActive=nullptr;
        Reverb* reverbPrevious=nullptr;
        int reverbActiveHandle=-1;
        int reverbPreviousHandle=-1;
        unsigned reverbFadeRemaining=0;
        ReverbSettings reverbSettings{};
        Dusk* duskActive=nullptr;
        int duskHandle=-1;
        unsigned duskFadeRemaining=0;
        DuskSettings duskSettings{};
        ZigZ* zigZActive=nullptr;
        unsigned zigZFadeRemaining=0;
        ZigZSettings zigZSettings{};
        Griz* grizActive=nullptr;
        unsigned grizFadeRemaining=0;
        GrizSettings grizSettings{};
        bool overdriveReady=false;
        DriveSettings overdriveSettings{};
        ArpDelayGraph* arpActive=nullptr;
        int arpHandle=-1;
        bool arpWasEnabled=false;
    };
    struct ReverbPoolReturn {std::uint8_t slot=0,handle=0;};
    struct DuskPoolReturn {std::uint8_t slot=0,handle=0;};
    struct ArpPoolReturn {std::uint8_t slot=0,handle=0;};
    struct MixerConfig {
        MixerSettings settings{};
        std::array<std::int8_t,inputFxCapacity> reverbHandle{};
        std::array<std::int8_t,inputFxCapacity> duskHandle{};
        std::array<std::int8_t,inputFxCapacity> arpHandle{};
    };
    static_assert(std::is_trivially_copyable_v<MixerConfig>);
    void processNativeSlot(std::size_t i,float& wetLeft,float& wetRight) noexcept {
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
        if(effect.fuzzReady&&!(*fuzzes)[i].isBypassed()){
            const auto out=(*fuzzes)[i].tick(wetLeft,wetRight);
            wetLeft=out[0];wetRight=out[1];
        }
        if(effect.overdriveReady&&!(*overdrives)[i].isBypassed()){
            const auto out=(*overdrives)[i].tick(wetLeft,wetRight);
            wetLeft=out[0];wetRight=out[1];
        }
        if(target.backend==InputFxBackend::arpDelay&&target.enabled){
            bool processed=false;
            if(effect.arpActive){
                const float inLeft=wetLeft,inRight=wetRight;
                float outLeft=inLeft,outRight=inRight;
                if(effect.arpActive->process(&inLeft,&inRight,2,&outLeft,&outRight,1)){
                    wetLeft=outLeft;wetRight=outRight;processed=true;
                }
            }
            // Fail closed: an enabled native Arp Delay never silently falls back
            // to the dry signal when its prepared graph is unavailable/failed.
            if(!processed){wetLeft=0.0f;wetRight=0.0f;}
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
        if(effect.duskActive&&(effect.duskSettings.enabled||effect.duskFadeRemaining)){
            const float il[1]{wetLeft},ir[1]{wetRight};
            float ol[1]{wetLeft},orr[1]{wetRight};
            if(effect.duskActive->process(std::span<const float>(il,1),
                std::span<const float>(ir,1),std::span<float>(ol,1),std::span<float>(orr,1))){
                wetLeft=ol[0];wetRight=orr[0];
            }
            if(!effect.duskSettings.enabled&&effect.duskFadeRemaining)
                --effect.duskFadeRemaining;
        }
        if(effect.zigZActive&&(effect.zigZSettings.enabled||effect.zigZFadeRemaining)){
            const float il[1]{wetLeft},ir[1]{wetRight};
            float ol[1]{wetLeft},orr[1]{wetRight};
            if(effect.zigZActive->process(std::span<const float>(il,1),
                std::span<const float>(ir,1),std::span<float>(ol,1),std::span<float>(orr,1))){
                wetLeft=ol[0];wetRight=orr[0];
            }
            if(!effect.zigZSettings.enabled&&effect.zigZFadeRemaining)
                --effect.zigZFadeRemaining;
        }
        if(effect.grizActive&&(effect.grizSettings.enabled||effect.grizFadeRemaining)){
            const float il[1]{wetLeft},ir[1]{wetRight};
            float ol[1]{wetLeft},orr[1]{wetRight};
            if(effect.grizActive->process(std::span<const float>(il,1),
                std::span<const float>(ir,1),std::span<float>(ol,1),std::span<float>(orr,1))){
                wetLeft=ol[0];wetRight=orr[0];
            }
            if(!effect.grizSettings.enabled&&effect.grizFadeRemaining)
                --effect.grizFadeRemaining;
        }
    }
    void stripSample(float left,float right,Stereo& dry,Stereo& wet) noexcept {
        left=std::isfinite(left)?left:0.0f;
        right=std::isfinite(right)?right:0.0f;
        float dryLeft=left,dryRight=right;
        switch(settings.input.sourceMode){
        case InputSourceMode::monoLeft:dryLeft=dryRight=left;break;
        case InputSourceMode::monoRight:dryLeft=dryRight=right;break;
        case InputSourceMode::stereo:
        case InputSourceMode::hostedInstrument:break;
        }
        advance();
        // Zero-latency DRY path: DRY remains untouched; WET is post trim/FX.
        float wetLeft=dryLeft*trimCurrent,wetRight=dryRight*trimCurrent;
        for(std::size_t i=0;i<inputFxCapacity;++i)
            processNativeSlot(i,wetLeft,wetRight);
        dry={dryLeft,dryRight};
        wet={wetLeft,wetRight};
    }
    void finalizeSample(const Stereo& dry,const Stereo& wet) noexcept {
        // Input meter: post-FX/fader/pan, before mute and solo.
        const float meteredLeft=wet.left*faderCurrent*panLeftCurrent;
        const float meteredRight=wet.right*faderCurrent*panRightCurrent;
        // Performed strip contribution: mute applies; solo is monitor-only.
        const float performedLeft=meteredLeft*muteCurrent;
        const float performedRight=meteredRight*muteCurrent;
        (void)inputMeter.push(meteredLeft,meteredRight);
        last={dry,wet,{meteredLeft,meteredRight},{performedLeft,performedRight}};
    }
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
    void reclaimDuskHandles() noexcept {
        DuskPoolReturn item{};
        while(duskReturns.pop(item)){
            if(item.slot>=inputFxCapacity||item.handle>=inputDuskPoolPerSlot)continue;
            const std::uint16_t bit=static_cast<std::uint16_t>(1u<<item.handle);
            if(duskPoolFree[item.slot]&bit)continue;
            duskPool[item.slot][item.handle].reset();
            duskPoolFree[item.slot]|=bit;
        }
    }
    int acquireDuskHandle(std::size_t slot) noexcept {
        for(std::size_t handle=0;handle<inputDuskPoolPerSlot;++handle){
            const std::uint16_t bit=static_cast<std::uint16_t>(1u<<handle);
            if(!(duskPoolFree[slot]&bit))continue;
            try {
                duskPool[slot][handle]=std::make_unique<Dusk>();
            }catch(...){return -1;}
            duskPoolFree[slot]&=static_cast<std::uint16_t>(~bit);
            return static_cast<int>(handle);
        }
        return -1;
    }
    void freeDuskHandleNow(std::size_t slot,int handle) noexcept {
        if(slot>=inputFxCapacity||handle<0||handle>=static_cast<int>(inputDuskPoolPerSlot))return;
        duskPool[slot][static_cast<std::size_t>(handle)].reset();
        duskPoolFree[slot]|=static_cast<std::uint16_t>(1u<<handle);
    }
    bool prepareDuskGraph(Dusk& graph,const DuskSettings& target,std::size_t slot) noexcept {
        if(!validDuskSettings(target))return false;
        return graph.prepare(rate,target,inputDuskSeed(slot));
    }
    void retireDuskHandle(std::size_t slot,int handle) noexcept {
        if(handle<0)return;
        DuskPoolReturn item{static_cast<std::uint8_t>(slot),static_cast<std::uint8_t>(handle)};
        (void)duskReturns.push(item);
    }
    void resetDuskRuntime(bool returnHandles) noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            auto& runtime=effects[i];
            if(returnHandles&&runtime.duskHandle>=0)
                retireDuskHandle(i,runtime.duskHandle);
            runtime.duskActive=nullptr;runtime.duskHandle=-1;
            runtime.duskFadeRemaining=0;runtime.duskSettings={};
        }
    }
    void applyPreparedDusks(const std::array<std::int8_t,inputFxCapacity>& handles) noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            const auto handle=handles[i];
            if(handle<0)continue;
            if(handle>=static_cast<int>(inputDuskPoolPerSlot)||!duskPool[i][static_cast<std::size_t>(handle)]){
                retireDuskHandle(i,handle);
                continue;
            }
            auto& runtime=effects[i];
            if(runtime.duskHandle>=0&&runtime.duskHandle!=handle)
                retireDuskHandle(i,runtime.duskHandle);
            runtime.duskActive=duskPool[i][static_cast<std::size_t>(handle)].get();
            runtime.duskHandle=handle;
            runtime.duskSettings=runtime.duskActive->settings();
            runtime.duskFadeRemaining=0;
        }
    }
    void reclaimArpHandles() noexcept {
        ArpPoolReturn item{};
        while(arpReturns.pop(item)){
            if(item.slot>=inputFxCapacity||item.handle>=inputArpPoolPerSlot)continue;
            const std::uint16_t bit=static_cast<std::uint16_t>(1u<<item.handle);
            if(arpPoolFree[item.slot]&bit)continue;
            arpPool[item.slot][item.handle].reset();
            arpPoolFree[item.slot]|=bit;
        }
    }
    int acquireArpHandle(std::size_t slot) noexcept {
        for(std::size_t handle=0;handle<inputArpPoolPerSlot;++handle){
            const std::uint16_t bit=static_cast<std::uint16_t>(1u<<handle);
            if(!(arpPoolFree[slot]&bit))continue;
            try {
                arpPool[slot][handle]=std::make_unique<ArpDelayGraph>();
            }catch(...){return -1;}
            arpPoolFree[slot]&=static_cast<std::uint16_t>(~bit);
            return static_cast<int>(handle);
        }
        return -1;
    }
    void freeArpHandleNow(std::size_t slot,int handle) noexcept {
        if(slot>=inputFxCapacity||handle<0||handle>=static_cast<int>(inputArpPoolPerSlot))return;
        arpPool[slot][static_cast<std::size_t>(handle)].reset();
        arpPoolFree[slot]|=static_cast<std::uint16_t>(1u<<handle);
    }
    bool prepareArpGraph(ArpDelayGraph& graph,const InputFxSettings& target,std::size_t slot) noexcept {
        ArpRenderSettings compiled;
        auto arp=target.arp;
        arp.enabled=target.enabled;
        if(!compileArpSettings(arp,tempoValue(),inputArpSeed(slot),compiled))return false;
        return graph.prepare(rate,compiled.values,inputArpSeed(slot),0,compiled.voicing);
    }
    void retireArpHandle(std::size_t slot,int handle) noexcept {
        if(handle<0)return;
        ArpPoolReturn item{static_cast<std::uint8_t>(slot),static_cast<std::uint8_t>(handle)};
        (void)arpReturns.push(item);
    }
    void resetArpRuntime(bool returnHandles) noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            auto& runtime=effects[i];
            if(returnHandles&&runtime.arpHandle>=0)
                retireArpHandle(i,runtime.arpHandle);
            runtime.arpActive=nullptr;runtime.arpHandle=-1;runtime.arpWasEnabled=false;
        }
    }
    void applyPreparedArps(const std::array<std::int8_t,inputFxCapacity>& handles) noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            const auto handle=handles[i];
            if(handle<0)continue;
            if(handle>=static_cast<int>(inputArpPoolPerSlot)||!arpPool[i][static_cast<std::size_t>(handle)]){
                retireArpHandle(i,handle);
                continue;
            }
            auto& runtime=effects[i];
            if(runtime.arpHandle>=0&&runtime.arpHandle!=handle)
                retireArpHandle(i,runtime.arpHandle);
            runtime.arpActive=arpPool[i][static_cast<std::size_t>(handle)].get();
            runtime.arpHandle=handle;
            runtime.arpWasEnabled=false;
            // The message owner prepared the graph from an atomic tempo
            // snapshot; audio adoption applies the current tempo immediately.
            const auto desired=static_cast<float>(std::clamp(tempoValue(),30.0,300.0));
            if(runtime.arpActive->targets()[6]!=desired)
                (void)runtime.arpActive->setBpmImmediate(desired);
        }
    }
    void prepareArpStorage() noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            directArps[i].reset();
            const auto& target=settings.input.fx[i];
            if(target.backend!=InputFxBackend::arpDelay||!target.enabled)continue;
            if(arpGraphUnavailableForTest)continue;
            auto graph=std::make_unique<ArpDelayGraph>();
            if(prepareArpGraph(*graph,target,i))directArps[i]=std::move(graph);
        }
    }
    void prepareZigZStorage() noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            ZigZSettings initial{};
            const auto& target=settings.input.fx[i];
            if(target.backend==InputFxBackend::zigZ)initial=inputZigZSettings(target);
            auto& graph=(*zigZs)[i];
            (void)graph.prepare(rate,initial);
            graph.setBpm(tempoValue());
            effects[i].zigZActive=&graph;
            effects[i].zigZSettings=initial;
            effects[i].zigZFadeRemaining=0;
        }
    }
    void prepareGrizStorage() noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            GrizSettings initial{};
            const auto& target=settings.input.fx[i];
            if(target.backend==InputFxBackend::griz)initial=inputGrizSettings(target);
            auto& graph=(*grizs)[i];
            (void)graph.prepare(rate,initial);
            effects[i].grizActive=&graph;
            effects[i].grizSettings=initial;
            effects[i].grizFadeRemaining=0;
        }
    }
    void prepareDelayStorage() noexcept {
        for(std::size_t i=0;i<inputFxCapacity;++i){
            DelaySettings initial{};
            const auto& target=settings.input.fx[i];
            if(target.backend==InputFxBackend::delay){
                initial.values=target.delay;initial.enabled=target.enabled;initial.preset=target.delayPreset;
            }
            delayReady[i]=(*delays)[i].prepare(rate,initial,tempoValue());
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
            auto& fuzz=(*fuzzes)[i];
            DriveSettings fuzzState=driveDefaults(inputFuzzKind);
            if(target.backend==InputFxBackend::fuzz){
                fuzzState.values=target.fuzz;fuzzState.enabled=target.enabled;fuzzState.preset=target.fuzzPreset;
            }
            runtime.fuzzReady=fuzz.prepare(rate,inputFuzzKind,fuzzState);
            runtime.fuzzSettings=fuzzState;
            auto& overdrive=(*overdrives)[i];
            DriveSettings overdriveState=driveDefaults(inputOverdriveKind);
            if(target.backend==InputFxBackend::overdrive){
                overdriveState.values=target.overdrive;overdriveState.enabled=target.enabled;overdriveState.preset=target.overdrivePreset;
            }
            runtime.overdriveReady=overdrive.prepare(rate,inputOverdriveKind,overdriveState);
            runtime.overdriveSettings=overdriveState;
            auto& delay=(*delays)[i];
            if(delayReady[i]){
                DelaySettings next{};
                if(target.backend==InputFxBackend::delay){
                    next.values=target.delay;next.enabled=target.enabled;next.preset=target.delayPreset;
                }
                if(delay.settings()!=next)(void)delay.set(next,tempoValue());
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
                    if(prepareReverbGraph((*directReverbs)[i],reverbTarget,i)){
                        runtime.reverbActive=&(*directReverbs)[i];
                        runtime.reverbSettings=reverbTarget;
                    }
                }
            }
            runtime.duskActive=nullptr;runtime.duskHandle=-1;
            runtime.duskFadeRemaining=0;runtime.duskSettings={};
            if(target.backend==InputFxBackend::dusk){
                const auto staged=adoptStaged.load(std::memory_order_acquire)?adoptDuskHandles[i]:-1;
                if(staged>=0&&staged<static_cast<int>(inputDuskPoolPerSlot)
                    &&duskPool[i][static_cast<std::size_t>(staged)]){
                    adoptDuskHandles[i]=-1;
                    runtime.duskActive=duskPool[i][static_cast<std::size_t>(staged)].get();
                    runtime.duskHandle=staged;
                    runtime.duskSettings=runtime.duskActive->settings();
                    runtime.duskFadeRemaining=0;
                }else if(!fxPrepared){
                    const int handle=acquireDuskHandle(i);
                    if(handle>=0){
                        const auto duskTarget=inputDuskSettings(target);
                        if(prepareDuskGraph(*duskPool[i][static_cast<std::size_t>(handle)],duskTarget,i)){
                            runtime.duskActive=duskPool[i][static_cast<std::size_t>(handle)].get();
                            runtime.duskHandle=handle;
                            runtime.duskSettings=duskTarget;
                            runtime.duskFadeRemaining=0;
                        }else freeDuskHandleNow(i,handle);
                    }
                }
            }
            runtime.arpActive=nullptr;runtime.arpHandle=-1;runtime.arpWasEnabled=false;
            if(target.backend==InputFxBackend::arpDelay){
                const auto staged=adoptStaged.load(std::memory_order_acquire)?adoptArpHandles[i]:-1;
                if(staged>=0&&staged<static_cast<int>(inputArpPoolPerSlot)
                    &&arpPool[i][static_cast<std::size_t>(staged)]){
                    adoptArpHandles[i]=-1;
                    runtime.arpActive=arpPool[i][static_cast<std::size_t>(staged)].get();
                    runtime.arpHandle=staged;
                    runtime.arpWasEnabled=target.enabled;
                }else if(directArps[i]){
                    runtime.arpActive=directArps[i].get();
                    runtime.arpWasEnabled=target.enabled;
                }
            }
            auto& zigZ=(*zigZs)[i];
            runtime.zigZActive=&zigZ;
            ZigZSettings zigZTarget{};
            if(target.backend==InputFxBackend::zigZ)zigZTarget=inputZigZSettings(target);
            (void)zigZ.set(zigZTarget);
            runtime.zigZSettings=zigZTarget;
            runtime.zigZFadeRemaining=0;
            auto& griz=(*grizs)[i];
            runtime.grizActive=&griz;
            GrizSettings grizTarget{};
            if(target.backend==InputFxBackend::griz)grizTarget=inputGrizSettings(target);
            (void)griz.set(grizTarget);
            runtime.grizSettings=grizTarget;
            runtime.grizFadeRemaining=0;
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
                    if(delay.set(next,tempoValue())){
                        if(!wasEnabled&&next.enabled)delay.armFirstEchoFade();
                        runtime.delayEngaged=true;runtime.delaySettings=next;
                    }
                }
            }else if(runtime.delayEngaged&&runtime.delaySettings.enabled){
                auto next=runtime.delaySettings;next.enabled=false;
                if(delay.set(next,tempoValue()))runtime.delaySettings=next;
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
            auto& fuzz=(*fuzzes)[i];
            if(runtime.fuzzReady){
                if(target.backend==InputFxBackend::fuzz){
                    DriveSettings next{};
                    next.values=target.fuzz;next.enabled=target.enabled;next.preset=target.fuzzPreset;
                    if(runtime.fuzzSettings!=next&&fuzz.set(next))runtime.fuzzSettings=next;
                }else if(runtime.fuzzSettings.enabled){
                    auto next=runtime.fuzzSettings;next.enabled=false;
                    if(fuzz.set(next))runtime.fuzzSettings=next;
                }
            }
            auto& overdrive=(*overdrives)[i];
            if(runtime.overdriveReady){
                if(target.backend==InputFxBackend::overdrive){
                    DriveSettings next{};
                    next.values=target.overdrive;next.enabled=target.enabled;next.preset=target.overdrivePreset;
                    if(runtime.overdriveSettings!=next&&overdrive.set(next))runtime.overdriveSettings=next;
                }else if(runtime.overdriveSettings.enabled){
                    auto next=runtime.overdriveSettings;next.enabled=false;
                    if(overdrive.set(next))runtime.overdriveSettings=next;
                }
            }
            if(runtime.arpActive){
                if(target.backend==InputFxBackend::arpDelay&&target.enabled){
                    ArpRenderSettings compiled;
                    auto arp=target.arp;arp.enabled=true;
                    if(compileArpSettings(arp,tempoValue(),inputArpSeed(i),compiled)){
                        (void)runtime.arpActive->setTargets(compiled.values);
                        (void)runtime.arpActive->setVoicing(compiled.voicing);
                        if(!runtime.arpWasEnabled)(void)runtime.arpActive->reset(inputArpSeed(i),0);
                        runtime.arpWasEnabled=true;
                    }
                }else if(runtime.arpWasEnabled){
                    (void)runtime.arpActive->reset(inputArpSeed(i),0);
                    runtime.arpWasEnabled=false;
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
            if(runtime.duskActive){
                DuskSettings desired{};
                if(target.backend==InputFxBackend::dusk)desired=inputDuskSettings(target);
                else {desired=runtime.duskSettings;desired.enabled=false;}
                if(runtime.duskSettings!=desired){
                    const bool wasEnabled=runtime.duskSettings.enabled;
                    if(runtime.duskActive->set(desired)){
                        runtime.duskSettings=desired;
                        if(desired.enabled)runtime.duskFadeRemaining=0;
                        else if(wasEnabled)runtime.duskFadeRemaining=duskFadeFrames?duskFadeFrames:1u;
                    }
                }
            }
            if(runtime.zigZActive){
                ZigZSettings desired{};
                if(target.backend==InputFxBackend::zigZ)desired=inputZigZSettings(target);
                else {desired=runtime.zigZSettings;desired.enabled=false;}
                if(runtime.zigZSettings!=desired){
                    const bool wasEnabled=runtime.zigZSettings.enabled;
                    if(runtime.zigZActive->set(desired)){
                        runtime.zigZSettings=desired;
                        if(desired.enabled)runtime.zigZFadeRemaining=0;
                        else if(wasEnabled)runtime.zigZFadeRemaining=zigZFadeFrames?zigZFadeFrames:1u;
                    }
                }
            }
            if(runtime.grizActive){
                GrizSettings desired{};
                if(target.backend==InputFxBackend::griz)desired=inputGrizSettings(target);
                else {desired=runtime.grizSettings;desired.enabled=false;}
                if(runtime.grizSettings!=desired){
                    const bool wasEnabled=runtime.grizSettings.enabled;
                    if(runtime.grizActive->set(desired)){
                        runtime.grizSettings=desired;
                        if(desired.enabled)runtime.grizFadeRemaining=0;
                        else if(wasEnabled)runtime.grizFadeRemaining=grizFadeFrames?grizFadeFrames:1u;
                    }
                }
            }
            runtime.backend=target.backend;
        }
    }
    double tempoValue() const noexcept {return tempo.load(std::memory_order_acquire);}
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
    // Fuzz reuses the same native Drive kernel with its own fixed DriveKind, so a
    // slot can cross between T and F without re-preparing on the audio callback.
    std::unique_ptr<std::array<Drive,inputFxCapacity>> fuzzes=std::make_unique<std::array<Drive,inputFxCapacity>>();
    // Overdrive shares the same Drive kernel with its fixed overdrive kind.
    std::unique_ptr<std::array<Drive,inputFxCapacity>> overdrives=std::make_unique<std::array<Drive,inputFxCapacity>>();
    // ZigZ state is prepared only on the stopped prepare boundary; live
    // enable/bypass/parameter/preset edits reuse the prepared instance.
    std::unique_ptr<std::array<ZigZ,inputFxCapacity>> zigZs=std::make_unique<std::array<ZigZ,inputFxCapacity>>();
    // Griz is prepared only on the stopped prepare boundary; live
    // enable/bypass/parameter/preset edits reuse the prepared instance.
    std::unique_ptr<std::array<Griz,inputFxCapacity>> grizs=std::make_unique<std::array<Griz,inputFxCapacity>>();
    // Reverb graphs are fixed-storage: direct graphs for stopped prepare/open,
    // plus a bounded per-slot pool for live shape/preset replacements prepared
    // off the audio callback and returned lock-free after retirement.
    std::unique_ptr<std::array<Reverb,inputFxCapacity>> directReverbs=std::make_unique<std::array<Reverb,inputFxCapacity>>();
    std::array<std::array<std::unique_ptr<Reverb>,inputReverbPoolPerSlot>,inputFxCapacity> reverbPool{};
    std::array<std::uint16_t,inputFxCapacity> reverbPoolFree{};
    std::array<std::int8_t,inputFxCapacity> adoptHandles{};
    std::atomic<bool> adoptStaged{false};
    SpscQueue<ReverbPoolReturn,64> reverbReturns;
    // Dusk storage is fixed-size and prepared off the audio callback into a
    // bounded per-slot pool. Live enable/bypass/parameter/preset edits reuse
    // the prepared Dusk object; replacements are handed off lock-free and the
    // retired objects are collected off audio through duskReturns.
    std::array<std::array<std::unique_ptr<Dusk>,inputDuskPoolPerSlot>,inputFxCapacity> duskPool{};
    std::array<std::uint16_t,inputFxCapacity> duskPoolFree{};
    std::array<std::int8_t,inputFxCapacity> adoptDuskHandles{};
    SpscQueue<DuskPoolReturn,64> duskReturns;
    std::array<bool,inputFxCapacity> messageDuskBackend{};
    std::atomic<std::uint32_t> duskOpenSerial{0};
    std::uint32_t seenDuskOpenSerial=0;
    // Arp Delay prepared graph storage: direct graphs for restored enabled A
    // slots and a bounded per-slot pool for live enables/edits.
    std::array<std::unique_ptr<ArpDelayGraph>,inputFxCapacity> directArps{};
    std::array<std::array<std::unique_ptr<ArpDelayGraph>,inputArpPoolPerSlot>,inputFxCapacity> arpPool{};
    std::array<std::uint16_t,inputFxCapacity> arpPoolFree{};
    std::array<std::int8_t,inputFxCapacity> adoptArpHandles{};
    SpscQueue<ArpPoolReturn,64> arpReturns;
    std::array<bool,inputFxCapacity> messageArpBackend{};
    std::atomic<std::uint32_t> arpOpenSerial{0};
    std::uint32_t seenArpOpenSerial=0;
    std::array<ReverbValues,inputFxCapacity> messageReverbShape{};
    std::array<bool,inputFxCapacity> messageReverbShapeValid{};
    std::atomic<std::uint32_t> reverbOpenSerial{0};
    std::uint32_t seenReverbOpenSerial=0;
    bool fxPrepared=false;
    bool arpGraphUnavailableForTest=false;
    unsigned reverbFadeFrames=0,duskFadeFrames=0,zigZFadeFrames=0,grizFadeFrames=0;
    std::array<bool,inputFxCapacity> delayReady{};
    std::array<EffectRuntime,inputFxCapacity> effects{};
    std::unique_ptr<std::array<float,inputFxChunkCapacity>> wetLeftScratch=std::make_unique<std::array<float,inputFxChunkCapacity>>();
    std::unique_ptr<std::array<float,inputFxChunkCapacity>> wetRightScratch=std::make_unique<std::array<float,inputFxChunkCapacity>>();
    std::unique_ptr<std::array<InputTapSample,inputFxChunkCapacity>> tapsScratch=std::make_unique<std::array<InputTapSample,inputFxChunkCapacity>>();
    MixerSettings settings{};
    // Full MixerConfig snapshots are large; keep the bounded queue on the
    // construction-time heap so Engine remains safe in stack-allocated tests.
    std::unique_ptr<SpscQueue<MixerConfig,64>> configs=std::make_unique<SpscQueue<MixerConfig,64>>();
    LoopMeter inputMeter{},recordMeter{};
    InputTapSample last{};
    double rate=48000;
    std::atomic<double> tempo{120.0};
    float rampStep=1.0f/960.0f;
    float trimCurrent=1.0f,faderCurrent=1.0f,muteCurrent=1.0f;
    float panLeftCurrent=1.0f,panRightCurrent=1.0f,monitorLevelCurrent=1.0f;
};
}
