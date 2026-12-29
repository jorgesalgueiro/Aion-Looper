// SPDX-License-Identifier: AGPL-3.0-only
// Ordered hosted-effect / plugin-library message-owner implementation boundary.
// Production includes this unit from Processor.cpp for build compatibility; an
// opt-in development overlay may compile it separately.
#pragma once
#include "plugin/Processor.h"
#include <charconv>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>
namespace aion::hosted_detail {
inline bool mixerUnsigned(const juce::var& value,std::uint64_t maximum,std::uint64_t& out){
    if(value.isInt()||value.isInt64()){
        const auto number=static_cast<juce::int64>(value);
        if(number<0||static_cast<std::uint64_t>(number)>maximum)return false;
        out=static_cast<std::uint64_t>(number);
        return true;
    }
    if(!value.isString())return false;
    const auto text=value.toString();
    if(text.isEmpty())return false;
    const auto raw=text.toStdString();
    unsigned long long parsed=0;
    const auto result=std::from_chars(raw.data(),raw.data()+raw.size(),parsed);
    if(result.ec!=std::errc{}||result.ptr!=raw.data()+raw.size()||parsed>maximum)return false;
    out=static_cast<std::uint64_t>(parsed);
    return true;
}
inline bool mixerBoolean(const juce::var& value,bool& out){
    if(value.isBool()){out=static_cast<bool>(value);return true;}
    const auto text=value.toString();
    if(text=="0"){out=false;return true;}
    if(text=="1"){out=true;return true;}
    return false;
}
juce::String hostedString(const std::string& value);
bool parseHostedSignedId(const juce::var& value,std::int32_t& out);
bool parseHostedInstrumentStateTree(const juce::ValueTree& state,aion::HostedInstrumentState& next,
                                    juce::String& reason);
juce::ValueTree makeHostedInstrumentStateTree(const aion::HostedInstrumentState& settings);
juce::String pluginLibraryKeyString(std::uint64_t value);
bool parseHostedEffectChainNode(const juce::ValueTree& stored,
        aion::HostedEffectChainState& next,juce::String& reason);
juce::ValueTree makeHostedEffectChainTree(const juce::String& tag,
        const aion::HostedEffectChainState& state);
juce::ValueTree makeInputChainBindingsTree(const std::vector<aion::InputChainBinding>& bindings);
bool parseInputChainBindingsTree(const juce::ValueTree& stored,
        std::vector<aion::InputChainBinding>& bindings,juce::String& reason);
bool parseHostedEffectStateTree(const juce::ValueTree& state,aion::HostedEffectState& next,juce::String& reason);
juce::ValueTree makeHostedEffectStateTree(const aion::HostedEffectState& settings);
bool readRestoredHostedChain(const juce::ValueTree& state,const aion::PluginLibraryState& library,
        const aion::InputFxChain& fx,aion::HostedEffectChainState& out,bool& legacyMode,juce::String& reason);
bool attachHostedOrderToMixer(const aion::HostedEffectChainState& chain,aion::MixerSettings& mixer,
        juce::String& reason);
bool parsePluginLibraryStateTree(const juce::ValueTree& state,aion::PluginLibraryState& next,juce::String& reason);
juce::ValueTree makePluginLibraryStateTree(const aion::PluginLibraryState& state);
} // namespace aion::hosted_detail
