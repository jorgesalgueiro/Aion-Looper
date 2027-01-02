// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "core/MidiController.h"
#include "core/PluginChain.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>
namespace aion {
// Stable plugin identity and opaque state for the InputId 0 hosted instrument.
// These pure value types are shared by host-state persistence and the message
// owner; plugin formats, instance ownership and audio rendering live behind the
// HostedInstrumentSource boundary below.
inline constexpr std::size_t hostedIdentifierBytes=1024;
inline constexpr std::size_t hostedNameBytes=256;
inline constexpr std::size_t hostedManufacturerBytes=256;
inline constexpr std::size_t hostedVersionBytes=64;
inline constexpr std::size_t hostedInstrumentStateMaxBytes=384u*1024u;
inline constexpr std::uint32_t hostedInstrumentStateVersion=1;
// Bounded host/project save recapture budget. The active plugin is detached from
// rendering for this short off-audio transaction; failure/timeout keeps the last
// committed opaque state.
inline constexpr double hostedInstrumentRecaptureTimeoutMs=250.0;
struct HostedPluginIdentity {
    std::string format; // Canonical "VST3" or "LV2".
    std::string identifier; // Stable JUCE fileOrIdentifier path/URI, never a display index.
    std::string name;
    std::string manufacturer;
    std::string pluginVersion;
    std::int32_t uniqueId=0;
};
inline bool validHostedUtf8Text(std::string_view text,std::size_t minimumBytes,std::size_t maximumBytes) noexcept {
    if(text.size()<minimumBytes||text.size()>maximumBytes)return false;
    for(std::size_t i=0;i<text.size();){
        const auto c=static_cast<unsigned char>(text[i]);
        if(c<0x80){
            if(c<0x20||c==0x7f)return false;
            ++i;continue;
        }
        std::size_t extra=0;std::uint32_t codepoint=0;
        if(c>=0xC2&&c<=0xDF){extra=1;codepoint=c&0x1fu;}
        else if(c>=0xE0&&c<=0xEF){extra=2;codepoint=c&0x0fu;}
        else if(c>=0xF0&&c<=0xF4){extra=3;codepoint=c&0x07u;}
        else return false;
        if(i+extra>=text.size())return false;
        for(std::size_t j=1;j<=extra;++j){
            const auto next=static_cast<unsigned char>(text[i+j]);
            if((next&0xC0)!=0x80)return false;
            codepoint=(codepoint<<6)|(next&0x3fu);
        }
        if((extra==2&&(codepoint<0x800||(codepoint>=0xD800&&codepoint<=0xDFFF)))
            ||(extra==3&&(codepoint<0x10000||codepoint>0x10FFFF))
            ||(codepoint>=0x80&&codepoint<=0x9F))return false;
        i+=extra+1;
    }
    return true;
}
inline bool validHostedPluginFormat(std::string_view format) noexcept {
    return format=="VST3"||format=="LV2";
}
inline bool validHostedPluginIdentity(const HostedPluginIdentity& identity) noexcept {
    if(!validHostedPluginFormat(identity.format))return false;
    if(!validHostedUtf8Text(identity.identifier,1,hostedIdentifierBytes))return false;
    if(!validHostedUtf8Text(identity.name,1,hostedNameBytes))return false;
    if(!validHostedUtf8Text(identity.manufacturer,0,hostedManufacturerBytes))return false;
    if(!validHostedUtf8Text(identity.pluginVersion,0,hostedVersionBytes))return false;
    return true;
}
inline bool sameHostedPluginIdentity(const HostedPluginIdentity& a,const HostedPluginIdentity& b) noexcept {
    return a.format==b.format&&a.identifier==b.identifier&&a.name==b.name
        &&a.manufacturer==b.manufacturer&&a.pluginVersion==b.pluginVersion
        &&a.uniqueId==b.uniqueId;
}
struct HostedInstrumentState {
    HostedPluginIdentity plugin{};
    std::vector<std::uint8_t> state;
};
inline bool emptyHostedInstrumentState(const HostedInstrumentState& settings) noexcept {
    return settings.plugin.format.empty()&&settings.plugin.identifier.empty()
        &&settings.plugin.name.empty()&&settings.plugin.manufacturer.empty()
        &&settings.plugin.pluginVersion.empty()&&settings.plugin.uniqueId==0
        &&settings.state.empty();
}
inline bool validHostedInstrumentState(const HostedInstrumentState& settings) noexcept {
    if(emptyHostedInstrumentState(settings))return true;
    if(!validHostedPluginIdentity(settings.plugin))return false;
    return settings.state.size()<=hostedInstrumentStateMaxBytes;
}
inline bool hostedPluginFormatSupported(std::string_view format) noexcept {
    return validHostedPluginFormat(format);
}
inline std::string encodeHostedStateBase64(std::span<const std::uint8_t> bytes){
    static constexpr char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size()+2)/3)*4);
    for(std::size_t i=0;i<bytes.size();i+=3){
        const std::uint32_t a=bytes[i];
        const std::uint32_t b=i+1<bytes.size()?bytes[i+1]:0;
        const std::uint32_t c=i+2<bytes.size()?bytes[i+2]:0;
        const std::uint32_t triple=(a<<16)|(b<<8)|c;
        out.push_back(alphabet[(triple>>18)&0x3fu]);
        out.push_back(alphabet[(triple>>12)&0x3fu]);
        out.push_back(i+1<bytes.size()?alphabet[(triple>>6)&0x3fu]:'=');
        out.push_back(i+2<bytes.size()?alphabet[triple&0x3fu]:'=');
    }
    return out;
}
inline bool decodeHostedStateBase64(std::string_view text,std::vector<std::uint8_t>& out,
                                    std::size_t maximumBytes=hostedInstrumentStateMaxBytes) noexcept {
    out.clear();
    if(text.empty())return true;
    if(text.size()%4!=0)return false;
    const auto decodedSize=(text.size()/4)*3;
    if(decodedSize>maximumBytes+2)return false;
    const auto value=[](char c)->int{
        if(c>='A'&&c<='Z')return c-'A';
        if(c>='a'&&c<='z')return c-'a'+26;
        if(c>='0'&&c<='9')return c-'0'+52;
        if(c=='+')return 62;
        if(c=='/')return 63;
        return -1;
    };
    try{out.reserve(decodedSize);}catch(...){out.clear();return false;}
    for(std::size_t i=0;i<text.size();i+=4){
        const char c0=text[i],c1=text[i+1],c2=text[i+2],c3=text[i+3];
        const bool pad2=c2=='=',pad3=c3=='=';
        const int v0=value(c0),v1=value(c1);
        if(v0<0||v1<0)return false;
        if(pad2&&!pad3)return false;
        if((pad2||pad3)&&i+4!=text.size())return false;
        const int v2=pad2?0:value(c2);
        const int v3=pad3?0:value(c3);
        if(v2<0||v3<0)return false;
        if(pad2&&(v1&0x0f))return false;
        if(!pad2&&pad3&&(v2&0x03))return false;
        const std::uint32_t triple=(static_cast<std::uint32_t>(v0)<<18)
            |(static_cast<std::uint32_t>(v1)<<12)
            |(static_cast<std::uint32_t>(v2)<<6)
            |static_cast<std::uint32_t>(v3);
        out.push_back(static_cast<std::uint8_t>((triple>>16)&0xffu));
        if(!pad2)out.push_back(static_cast<std::uint8_t>((triple>>8)&0xffu));
        if(!pad3)out.push_back(static_cast<std::uint8_t>(triple&0xffu));
        if(out.size()>maximumBytes){out.clear();return false;}
    }
    return true;
}
// Audio-owner boundary for the hosted InputId 0 source. Implementations own all
// plugin/JUCE state; the core engine only calls these methods from process().
class HostedInstrumentSource {
public:
    virtual ~HostedInstrumentSource()=default;
    // Consumes a message-owner handoff and prepares the active instance for
    // this callback without allocating, deleting, locking or blocking on audio.
    virtual void beginBlock() noexcept=0;
    // Renders one chunk starting at frameOffset within the current callback.
    // Returns false (and leaves the caller to use zeros) when unavailable,
    // failed or not loaded. Never substitutes hardware input.
    virtual bool render(float* left,float* right,int frames,const MidiEvent* events,
                        std::size_t eventCount,std::uint32_t frameOffset) noexcept=0;
    // Publishes the previous instance for off-audio retirement after the callback.
    virtual void endBlock() noexcept=0;
    // Optional non-destructive live panic for stuck notes/internal tails.
    virtual void panic() noexcept {}
    // Audio-owner view of the adopted runtime's prepared reported latency.
    // Zero when no ready runtime is active; never read from the message owner.
    virtual int activeLatencySamples() const noexcept {return 0;}
    // True only while save recapture has temporarily detached the live runtime
    // (input is fail-closed silence); audio may retain the previous alignment
    // until the same runtime returns instead of jumping the native timeline.
    virtual bool latencyHoldForStateCapture() const noexcept {return false;}
};
inline constexpr std::uint32_t hostedEffectStateVersion=1;
struct HostedEffectState {
    HostedPluginIdentity plugin{};
    std::vector<std::uint8_t> state;
    bool bypass=false;
};
inline bool emptyHostedEffectState(const HostedEffectState& settings) noexcept {
    return settings.plugin.format.empty()&&settings.plugin.identifier.empty()
        &&settings.plugin.name.empty()&&settings.plugin.manufacturer.empty()
        &&settings.plugin.pluginVersion.empty()&&settings.plugin.uniqueId==0
        &&settings.state.empty()&&!settings.bypass;
}
inline bool validHostedEffectState(const HostedEffectState& settings) noexcept {
    if(emptyHostedEffectState(settings))return true;
    if(!validHostedPluginIdentity(settings.plugin))return false;
    return settings.state.size()<=hostedInstrumentStateMaxBytes;
}
// Ordered InputId 0 hosted effect chain. Placement IDs are durable per input
// and independent of aliases, transient order positions or runtime host slots.
inline constexpr std::size_t hostedEffectChainMaxPlacements=plugin_chain::Plan::maxExternal;
inline constexpr std::size_t hostedEffectChainMaxNative=11;
inline constexpr std::size_t hostedEffectChainMaxSteps=hostedEffectChainMaxNative+hostedEffectChainMaxPlacements;
inline constexpr std::uint32_t hostedEffectChainStateVersion=1;
struct HostedEffectPlacementState {
    std::uint64_t placementId=0;
    std::uint64_t libraryKey=0;
    plugin_chain::Alias reference{};
    HostedPluginIdentity plugin{};
    std::vector<std::uint8_t> state;
    bool bypass=false;
};
inline bool validHostedEffectPlacementState(const HostedEffectPlacementState& placement) noexcept {
    if(placement.placementId==0)return false;
    if(!validHostedPluginIdentity(placement.plugin))return false;
    if(placement.reference.size!=0){
        plugin_chain::Alias validated;
        if(!plugin_chain::parseAlias(placement.reference.text(),validated)
            ||validated!=placement.reference)return false;
    }
    return placement.state.size()<=hostedInstrumentStateMaxBytes;
}
struct HostedEffectChainStep {
    bool hosted=false;
    std::uint8_t nativeSlot=0;
    std::uint64_t placementId=0;
    bool operator==(const HostedEffectChainStep&) const=default;
};
struct HostedEffectChainState {
    std::uint64_t nextPlacementId=1;
    std::vector<HostedEffectPlacementState> placements;
    std::array<HostedEffectChainStep,hostedEffectChainMaxSteps> order{};
    std::uint8_t orderSize=0;
};
inline bool emptyHostedEffectChain(const HostedEffectChainState& state) noexcept {
    return state.placements.empty()&&state.orderSize==0;
}
inline bool validHostedEffectChainState(const HostedEffectChainState& state) noexcept {
    if(state.nextPlacementId==0||state.placements.size()>hostedEffectChainMaxPlacements
        ||state.orderSize>hostedEffectChainMaxSteps)return false;
    for(std::size_t i=0;i<state.placements.size();++i){
        const auto& placement=state.placements[i];
        if(!validHostedEffectPlacementState(placement)||placement.placementId>=state.nextPlacementId)
            return false;
        for(std::size_t j=0;j<i;++j)
            if(state.placements[j].placementId==placement.placementId)return false;
    }
    if(state.placements.empty())return state.orderSize==0;
    if(state.orderSize==0)return false;
    std::uint32_t nativeMask=0;
    std::vector<std::uint64_t> referenced;
    referenced.reserve(state.placements.size());
    for(std::size_t i=0;i<state.orderSize;++i){
        const auto& step=state.order[i];
        if(step.hosted){
            if(!step.placementId)return false;
            bool found=false;
            for(const auto& placement:state.placements)
                if(placement.placementId==step.placementId){found=true;break;}
            if(!found)return false;
            for(const auto id:referenced)if(id==step.placementId)return false;
            referenced.push_back(step.placementId);
        }else{
            if(step.nativeSlot>=hostedEffectChainMaxNative)return false;
            const std::uint32_t bit=1u<<step.nativeSlot;
            if(nativeMask&bit)return false;
            nativeMask|=bit;
        }
    }
    return referenced.size()==state.placements.size();
}
// Audio-owner boundary for the InputId 0 hosted effect chain. The effect is
// processed in place on the post-trim/native-FX WET stream before fader/pan.
// Slots are runtime-local host indices, never persisted placement IDs.
class HostedEffectSource {
public:
    virtual ~HostedEffectSource()=default;
    virtual void beginBlock(std::uint64_t chainEpoch) noexcept=0;
    // True when an active runtime exists for this callback (bypassed or not).
    virtual bool hasActiveEffect() const noexcept=0;
    // Processes one ordered chain slot in place; false leaves the supplied WET
    // stream untouched (bypass, unavailable or failed). Never allocates.
    virtual bool renderSlot(std::uint32_t slot,float* left,float* right,int frames) noexcept=0;
    virtual bool render(float* left,float* right,int frames) noexcept {return renderSlot(0,left,right,frames);}
    virtual void endBlock() noexcept=0;
    // Optional non-destructive live panic for effect feedback tails.
    virtual void panic() noexcept {}
    // Audio-owner view of one adopted placement's prepared reported latency.
    // Zero for missing, failed or not-yet-active slots; never message metadata.
    virtual int slotLatencySamples(std::uint32_t /*slot*/) const noexcept {return 0;}
};
} // namespace aion
