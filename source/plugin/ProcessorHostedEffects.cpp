// SPDX-License-Identifier: AGPL-3.0-only
// Ordered hosted-effect / plugin-library message-owner implementation unit.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define JUCE_PLUGINHOST_VST3 1
#define JUCE_PLUGINHOST_LV2 1
#include "plugin/Processor.h"
#include "plugin/ProcessorHostedEffects.h"
#include "plugin/HostedInstrumentHost.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <filesystem>
#include <vector>
#include <juce_audio_utils/juce_audio_utils.h>
namespace aion::hosted_detail {
juce::String hostedString(const std::string& value){
    return juce::String::fromUTF8(value.data(),static_cast<int>(value.size()));
}
bool parseHostedSignedId(const juce::var& value,std::int32_t& out){
    if(value.isInt()||value.isInt64()){
        const auto number=static_cast<juce::int64>(value);
        if(number<std::numeric_limits<std::int32_t>::min()||number>std::numeric_limits<std::int32_t>::max())return false;
        out=static_cast<std::int32_t>(number);return true;
    }
    if(!value.isString())return false;
    const auto text=value.toString();
    if(text.isEmpty())return false;
    const auto raw=text.toStdString();
    long long parsed=0;
    const auto result=std::from_chars(raw.data(),raw.data()+raw.size(),parsed);
    if(result.ec!=std::errc{}||result.ptr!=raw.data()+raw.size())return false;
    if(parsed<std::numeric_limits<std::int32_t>::min()||parsed>std::numeric_limits<std::int32_t>::max())return false;
    out=static_cast<std::int32_t>(parsed);return true;
}
bool parseHostedInstrumentStateTree(const juce::ValueTree& state,aion::HostedInstrumentState& next,
                                    juce::String& reason){
    next={};
    unsigned count=0;
    for(const auto& child:state)if(child.hasType("HostedInstrumentState"))++count;
    if(count==0)return true; // Legacy states without hosting load the exact prior defaults.
    if(count>1){reason="Project hosted instrument state appears more than once";return false;}
    const auto stored=state.getChildWithName("HostedInstrumentState");
    if(stored.getProperty("version").toString()!=juce::String(static_cast<int>(aion::hostedInstrumentStateVersion))){
        reason="Project hosted instrument state uses an unsupported version";return false;
    }
    const char* const properties[]={"version","format","identifier","name","manufacturer","pluginVersion","uniqueId","state"};
    if(stored.getNumProperties()!=8){reason="Project hosted instrument state has unsupported properties";return false;}
    for(const auto* name:properties)if(!stored.hasProperty(name)){
        reason="Project hosted instrument state has unsupported properties";return false;
    }
    const auto stringProperty=[&](const char* name,std::string& out)->bool{
        const auto value=stored.getProperty(name);
        if(!value.isString())return false;
        const auto text=value.toString();
        out.assign(text.toRawUTF8(),static_cast<std::size_t>(text.getNumBytesAsUTF8()));
        return true;
    };
    aion::HostedPluginIdentity identity;
    if(!stringProperty("format",identity.format)||!stringProperty("identifier",identity.identifier)
        ||!stringProperty("name",identity.name)||!stringProperty("manufacturer",identity.manufacturer)
        ||!stringProperty("pluginVersion",identity.pluginVersion)
        ||!parseHostedSignedId(stored.getProperty("uniqueId"),identity.uniqueId)){
        reason="Project hosted instrument identity is invalid";return false;
    }
    const auto stateValue=stored.getProperty("state");
    if(!stateValue.isString()){reason="Project hosted instrument state is invalid";return false;}
    const auto encoded=stateValue.toString().toStdString();
    std::vector<std::uint8_t> bytes;
    if(!aion::decodeHostedStateBase64(encoded,bytes)){
        reason="Project hosted instrument state is malformed";return false;
    }
    next.plugin=std::move(identity);next.state=std::move(bytes);
    if(!aion::validHostedInstrumentState(next)){
        reason="Project hosted instrument state has out-of-range values";return false;
    }
    return true;
}
juce::ValueTree makeHostedInstrumentStateTree(const aion::HostedInstrumentState& settings){
    juce::ValueTree hosted("HostedInstrumentState");
    hosted.setProperty("version",juce::String(static_cast<int>(aion::hostedInstrumentStateVersion)),nullptr);
    hosted.setProperty("format",hostedString(settings.plugin.format),nullptr);
    hosted.setProperty("identifier",hostedString(settings.plugin.identifier),nullptr);
    hosted.setProperty("name",hostedString(settings.plugin.name),nullptr);
    hosted.setProperty("manufacturer",hostedString(settings.plugin.manufacturer),nullptr);
    hosted.setProperty("pluginVersion",hostedString(settings.plugin.pluginVersion),nullptr);
    hosted.setProperty("uniqueId",juce::String(static_cast<juce::int64>(settings.plugin.uniqueId)),nullptr);
    hosted.setProperty("state",hostedString(aion::encodeHostedStateBase64(settings.state)),nullptr);
    return hosted;
}
juce::String pluginLibraryKeyString(std::uint64_t value){
    return juce::String(std::to_string(value));
}
bool parseHostedEffectChainNode(const juce::ValueTree& stored,
        aion::HostedEffectChainState& next,juce::String& reason){
    next={};
    if(!stored.hasProperty("version")||!stored.hasProperty("nextPlacementId")
        ||stored.getNumProperties()!=2){
        reason="Project hosted effect chain has unsupported properties";return false;
    }
    if(stored.getProperty("version").toString()!=juce::String(static_cast<int>(aion::hostedEffectChainStateVersion))){
        reason="Project hosted effect chain uses an unsupported version";return false;
    }
    std::uint64_t nextId=0;
    if(!mixerUnsigned(stored.getProperty("nextPlacementId"),std::numeric_limits<std::uint64_t>::max(),nextId)
        ||nextId<1){reason="Project hosted effect chain has an invalid placement anchor";return false;}
    aion::HostedEffectChainState parsed;
    parsed.nextPlacementId=nextId;
    bool orderSeen=false;
    for(const auto& child:stored){
        if(child.hasType("Placement")){
            if(orderSeen||parsed.placements.size()>=aion::hostedEffectChainMaxPlacements){
                reason="Project hosted effect chain placement order or capacity is invalid";return false;
            }
            if(child.getNumChildren()!=0||child.getNumProperties()!=11
                ||!child.hasProperty("placementId")||!child.hasProperty("libraryKey")
                ||!child.hasProperty("reference")||!child.hasProperty("format")
                ||!child.hasProperty("identifier")||!child.hasProperty("name")
                ||!child.hasProperty("manufacturer")||!child.hasProperty("pluginVersion")
                ||!child.hasProperty("uniqueId")||!child.hasProperty("bypass")
                ||!child.hasProperty("state")){
                reason="Project hosted effect chain placement is malformed";return false;
            }
            aion::HostedEffectPlacementState placement;
            if(!mixerUnsigned(child.getProperty("placementId"),std::numeric_limits<std::uint64_t>::max(),placement.placementId)
                ||placement.placementId==0
                ||!mixerUnsigned(child.getProperty("libraryKey"),std::numeric_limits<std::uint64_t>::max(),placement.libraryKey)){
                reason="Project hosted effect chain placement IDs are invalid";return false;
            }
            const auto stringProperty=[&](const char* name,std::string& out)->bool{
                const auto value=child.getProperty(name);
                if(!value.isString())return false;
                const auto text=value.toString();
                out.assign(text.toRawUTF8(),static_cast<std::size_t>(text.getNumBytesAsUTF8()));
                return true;
            };
            if(!stringProperty("format",placement.plugin.format)
                ||!stringProperty("identifier",placement.plugin.identifier)
                ||!stringProperty("name",placement.plugin.name)
                ||!stringProperty("manufacturer",placement.plugin.manufacturer)
                ||!stringProperty("pluginVersion",placement.plugin.pluginVersion)
                ||!parseHostedSignedId(child.getProperty("uniqueId"),placement.plugin.uniqueId)
                ||!mixerBoolean(child.getProperty("bypass"),placement.bypass)){
                reason="Project hosted effect chain placement identity or bypass is invalid";return false;
            }
            const auto aliasValue=child.getProperty("reference");
            if(!aliasValue.isString()){
                reason="Project hosted effect chain placement reference is invalid";return false;
            }
            const auto aliasText=aliasValue.toString().toStdString();
            if(aliasText.empty())placement.reference={};
            else if(!aion::plugin_chain::parseAlias(aliasText,placement.reference)
                ||std::string(placement.reference.text())!=aliasText){
                reason="Project hosted effect chain placement reference is invalid";return false;
            }
            const auto stateValue=child.getProperty("state");
            if(!stateValue.isString()){reason="Project hosted effect chain placement state is invalid";return false;}
            if(!aion::decodeHostedStateBase64(stateValue.toString().toStdString(),placement.state)){
                reason="Project hosted effect chain placement state is malformed";return false;
            }
            if(!aion::validHostedEffectPlacementState(placement)){
                reason="Project hosted effect chain placement has out-of-range values";return false;
            }
            parsed.placements.push_back(std::move(placement));
            continue;
        }
        if(child.hasType("Order")){
            if(orderSeen||child.getNumProperties()!=0){reason="Project hosted effect chain order is malformed";return false;}
            orderSeen=true;
            for(const auto& stepNode:child){
                if(!stepNode.hasType("Step")||stepNode.getNumChildren()!=0||parsed.orderSize>=parsed.order.size()){
                    reason="Project hosted effect chain order step is malformed";return false;
                }
                const auto kind=stepNode.getProperty("kind");
                if(!kind.isString()){reason="Project hosted effect chain order step is malformed";return false;}
                aion::HostedEffectChainStep step;
                if(kind.toString()=="native"){
                    if(stepNode.getNumProperties()!=2||!stepNode.hasProperty("slot")){
                        reason="Project hosted effect chain native order step is malformed";return false;
                    }
                    std::uint64_t slot=0;
                    if(!mixerUnsigned(stepNode.getProperty("slot"),aion::hostedEffectChainMaxNative-1,slot)){
                        reason="Project hosted effect chain native slot is invalid";return false;
                    }
                    step.hosted=false;step.nativeSlot=static_cast<std::uint8_t>(slot);
                }else if(kind.toString()=="hosted"){
                    if(stepNode.getNumProperties()!=2||!stepNode.hasProperty("placementId")){
                        reason="Project hosted effect chain hosted order step is malformed";return false;
                    }
                    if(!mixerUnsigned(stepNode.getProperty("placementId"),std::numeric_limits<std::uint64_t>::max(),step.placementId)
                        ||step.placementId==0){
                        reason="Project hosted effect chain hosted placement is invalid";return false;
                    }
                    step.hosted=true;
                }else{
                    reason="Project hosted effect chain order step type is invalid";return false;
                }
                parsed.order[parsed.orderSize++]=step;
            }
            continue;
        }
        reason="Project hosted effect chain contains an unknown entry";return false;
    }
    if(!orderSeen&&!parsed.placements.empty()){
        reason="Project hosted effect chain is missing its order";return false;
    }
    if(!aion::validHostedEffectChainState(parsed)){
        reason="Project hosted effect chain is invalid or out of range";return false;
    }
    next=std::move(parsed);
    return true;
}
juce::ValueTree makeHostedEffectChainTree(const juce::String& tag,
        const aion::HostedEffectChainState& state){
    juce::ValueTree tree(tag);
    tree.setProperty("version",juce::String(static_cast<int>(aion::hostedEffectChainStateVersion)),nullptr);
    tree.setProperty("nextPlacementId",pluginLibraryKeyString(state.nextPlacementId),nullptr);
    for(const auto& placement:state.placements){
        juce::ValueTree item("Placement");
        item.setProperty("placementId",pluginLibraryKeyString(placement.placementId),nullptr);
        item.setProperty("libraryKey",pluginLibraryKeyString(placement.libraryKey),nullptr);
        item.setProperty("reference",juce::String(placement.reference.text().data(),
            static_cast<int>(placement.reference.text().size())),nullptr);
        item.setProperty("format",hostedString(placement.plugin.format),nullptr);
        item.setProperty("identifier",hostedString(placement.plugin.identifier),nullptr);
        item.setProperty("name",hostedString(placement.plugin.name),nullptr);
        item.setProperty("manufacturer",hostedString(placement.plugin.manufacturer),nullptr);
        item.setProperty("pluginVersion",hostedString(placement.plugin.pluginVersion),nullptr);
        item.setProperty("uniqueId",juce::String(static_cast<juce::int64>(placement.plugin.uniqueId)),nullptr);
        item.setProperty("bypass",placement.bypass?"1":"0",nullptr);
        item.setProperty("state",hostedString(aion::encodeHostedStateBase64(placement.state)),nullptr);
        tree.appendChild(item,nullptr);
    }
    if(state.orderSize>0){
        juce::ValueTree order("Order");
        for(std::size_t i=0;i<state.orderSize;++i){
            const auto& step=state.order[i];
            juce::ValueTree node("Step");
            if(step.hosted){
                node.setProperty("kind","hosted",nullptr);
                node.setProperty("placementId",pluginLibraryKeyString(step.placementId),nullptr);
            }else{
                node.setProperty("kind","native",nullptr);
                node.setProperty("slot",juce::String(static_cast<int>(step.nativeSlot)),nullptr);
            }
            order.appendChild(node,nullptr);
        }
        tree.appendChild(order,nullptr);
    }
    return tree;
}
juce::ValueTree makeInputChainBindingsTree(const std::vector<aion::InputChainBinding>& bindings){
    juce::ValueTree tree("HostedBindings");
    for(const auto& binding:bindings){
        juce::ValueTree item("Binding");
        item.setProperty("libraryKey",pluginLibraryKeyString(binding.libraryKey),nullptr);
        item.setProperty("reference",juce::String(binding.reference.text().data(),
            static_cast<int>(binding.reference.text().size())),nullptr);
        tree.appendChild(item,nullptr);
    }
    return tree;
}
bool parseInputChainBindingsTree(const juce::ValueTree& stored,
        std::vector<aion::InputChainBinding>& bindings,juce::String& reason){
    bindings.clear();
    if(!stored.hasType("HostedBindings")||stored.getNumProperties()!=0
        ||stored.getNumChildren()>static_cast<int>(aion::hostedEffectChainMaxPlacements)){
        reason="Project chain preset bindings are invalid";return false;
    }
    for(const auto& child:stored){
        if(!child.hasType("Binding")||child.getNumChildren()!=0||child.getNumProperties()!=2
            ||!child.hasProperty("libraryKey")||!child.hasProperty("reference")){
            reason="Project chain preset binding is malformed";return false;
        }
        aion::InputChainBinding binding;
        if(!mixerUnsigned(child.getProperty("libraryKey"),std::numeric_limits<std::uint64_t>::max(),binding.libraryKey)){
            reason="Project chain preset binding key is invalid";return false;
        }
        const auto aliasValue=child.getProperty("reference");
        if(!aliasValue.isString()){reason="Project chain preset binding reference is invalid";return false;}
        const auto aliasText=aliasValue.toString().toStdString();
        if(!aion::plugin_chain::parseAlias(aliasText,binding.reference)
            ||std::string(binding.reference.text())!=aliasText){
            reason="Project chain preset binding reference is invalid";return false;
        }
        if(!aion::validInputChainBinding(binding)){
            reason="Project chain preset binding identity is invalid";return false;
        }
        bindings.push_back(std::move(binding));
    }
    return true;
}
bool parseHostedEffectStateTree(const juce::ValueTree& state,aion::HostedEffectState& next,
                                juce::String& reason){
    next={};
    unsigned count=0;
    for(const auto& child:state)if(child.hasType("HostedEffectState"))++count;
    if(count==0)return true; // Legacy states without an effect insert load empty.
    if(count>1){reason="Project hosted effect state appears more than once";return false;}
    const auto stored=state.getChildWithName("HostedEffectState");
    if(stored.getProperty("version").toString()!=juce::String(static_cast<int>(aion::hostedEffectStateVersion))){
        reason="Project hosted effect state uses an unsupported version";return false;
    }
    const char* const properties[]={"version","format","identifier","name","manufacturer","pluginVersion","uniqueId","state","bypass"};
    if(stored.getNumProperties()!=9){reason="Project hosted effect state has unsupported properties";return false;}
    for(const auto* name:properties)if(!stored.hasProperty(name)){
        reason="Project hosted effect state has unsupported properties";return false;
    }
    const auto stringProperty=[&](const char* name,std::string& out)->bool{
        const auto value=stored.getProperty(name);
        if(!value.isString())return false;
        const auto text=value.toString();
        out.assign(text.toRawUTF8(),static_cast<std::size_t>(text.getNumBytesAsUTF8()));
        return true;
    };
    aion::HostedPluginIdentity identity;
    bool bypass=false;
    if(!stringProperty("format",identity.format)||!stringProperty("identifier",identity.identifier)
        ||!stringProperty("name",identity.name)||!stringProperty("manufacturer",identity.manufacturer)
        ||!stringProperty("pluginVersion",identity.pluginVersion)
        ||!parseHostedSignedId(stored.getProperty("uniqueId"),identity.uniqueId)
        ||!mixerBoolean(stored.getProperty("bypass"),bypass)){
        reason="Project hosted effect identity or bypass is invalid";return false;
    }
    const auto stateValue=stored.getProperty("state");
    if(!stateValue.isString()){reason="Project hosted effect state is invalid";return false;}
    const auto encoded=stateValue.toString().toStdString();
    std::vector<std::uint8_t> bytes;
    if(!aion::decodeHostedStateBase64(encoded,bytes)){
        reason="Project hosted effect state is malformed";return false;
    }
    next.plugin=std::move(identity);next.state=std::move(bytes);next.bypass=bypass;
    if(!aion::validHostedEffectState(next)){
        reason="Project hosted effect state has out-of-range values";return false;
    }
    return true;
}
juce::ValueTree makeHostedEffectStateTree(const aion::HostedEffectState& settings){
    juce::ValueTree hosted("HostedEffectState");
    hosted.setProperty("version",juce::String(static_cast<int>(aion::hostedEffectStateVersion)),nullptr);
    hosted.setProperty("format",hostedString(settings.plugin.format),nullptr);
    hosted.setProperty("identifier",hostedString(settings.plugin.identifier),nullptr);
    hosted.setProperty("name",hostedString(settings.plugin.name),nullptr);
    hosted.setProperty("manufacturer",hostedString(settings.plugin.manufacturer),nullptr);
    hosted.setProperty("pluginVersion",hostedString(settings.plugin.pluginVersion),nullptr);
    hosted.setProperty("uniqueId",juce::String(static_cast<juce::int64>(settings.plugin.uniqueId)),nullptr);
    hosted.setProperty("state",hostedString(aion::encodeHostedStateBase64(settings.state)),nullptr);
    hosted.setProperty("bypass",settings.bypass?"1":"0",nullptr);
    return hosted;
}
bool readRestoredHostedChain(const juce::ValueTree& state,const aion::PluginLibraryState& library,
        const aion::InputFxChain& fx,aion::HostedEffectChainState& out,bool& legacyMode,juce::String& reason){
    out={};legacyMode=false;
    aion::HostedEffectState legacy;
    if(!parseHostedEffectStateTree(state,legacy,reason))return false;
    unsigned chainCount=0;
    for(const auto& child:state)if(child.hasType("HostedEffectChain"))++chainCount;
    if(chainCount>1){reason="Project hosted effect chain appears more than once";return false;}
    if(chainCount==1){
        if(!parseHostedEffectChainNode(state.getChildWithName("HostedEffectChain"),out,reason))return false;
        if(!aion::emptyHostedEffectState(legacy)){
            reason="Project contains both legacy and ordered hosted effect state";return false;
        }
        for(std::size_t i=0;i<out.orderSize;++i){
            const auto& step=out.order[i];
            if(step.hosted)continue;
            if(step.nativeSlot>=aion::inputFxCapacity
                ||fx[step.nativeSlot].backend==aion::InputFxBackend::empty){
                reason="Project hosted effect chain references an empty native slot";return false;
            }
        }
        legacyMode=false;
        return true;
    }
    if(aion::emptyHostedEffectState(legacy))return true;
    out.nextPlacementId=2;
    aion::HostedEffectPlacementState placement;
    placement.placementId=1;
    placement.plugin=legacy.plugin;
    placement.state=legacy.state;
    placement.bypass=legacy.bypass;
    for(const auto& entry:library.entries){
        if(entry.instrument)continue;
        if(aion::sameHostedPluginIdentity(entry.plugin,legacy.plugin)){
            placement.libraryKey=entry.key;
            placement.reference=entry.reference;
            break;
        }
    }
    out.placements.push_back(std::move(placement));
    for(std::size_t i=0;i<aion::inputFxCapacity;++i){
        if(fx[i].backend==aion::InputFxBackend::empty)continue;
        out.order[out.orderSize++]=aion::HostedEffectChainStep{false,static_cast<std::uint8_t>(i),0};
    }
    out.order[out.orderSize++]=aion::HostedEffectChainStep{true,0,1};
    legacyMode=true;
    return true;
}
bool attachHostedOrderToMixer(const aion::HostedEffectChainState& chain,aion::MixerSettings& mixer,
        juce::String& reason){
    mixer.input.order={};
    if(chain.placements.empty())return true;
    if(!aion::validHostedEffectChainState(chain)){
        reason="Hosted effect chain state is invalid";return false;
    }
    std::array<std::uint8_t,aion::hostedEffectChainMaxPlacements> slots{};
    for(std::size_t i=0;i<chain.placements.size();++i)slots[i]=static_cast<std::uint8_t>(i);
    for(std::size_t i=0;i<chain.orderSize;++i){
        const auto& source=chain.order[i];
        aion::InputChainStep step;
        if(source.hosted){
            bool found=false;
            for(std::size_t p=0;p<chain.placements.size();++p)
                if(chain.placements[p].placementId==source.placementId){
                    step.hosted=true;step.hostSlot=slots[p];found=true;break;
                }
            if(!found){reason="Hosted effect chain order placement is missing";return false;}
        }else{
            step.hosted=false;step.nativeSlot=source.nativeSlot;
        }
        mixer.input.order.steps[mixer.input.order.size++]=step;
    }
    if(!aion::validMixerSettings(mixer)){
        reason="Hosted effect chain order is incompatible with the input chain";return false;
    }
    return true;
}
bool parsePluginLibraryStateTree(const juce::ValueTree& state,aion::PluginLibraryState& next,
                                 juce::String& reason){
    next={};
    unsigned count=0;
    for(const auto& child:state)if(child.hasType("PluginLibrary"))++count;
    if(count==0)return true; // Legacy states without a library load empty.
    if(count>1){reason="Project plugin library appears more than once";return false;}
    const auto stored=state.getChildWithName("PluginLibrary");
    if(stored.getProperty("version").toString()!=juce::String(static_cast<int>(aion::pluginLibraryStateVersion))){
        reason="Project plugin library uses an unsupported version";return false;
    }
    if(stored.getNumProperties()!=2||!stored.hasProperty("version")||!stored.hasProperty("nextKey")){
        reason="Project plugin library has unsupported properties";return false;
    }
    std::uint64_t nextKey=0;
    if(!mixerUnsigned(stored.getProperty("nextKey"),std::numeric_limits<std::uint64_t>::max(),nextKey)
        ||nextKey<1){reason="Project plugin library has an invalid key anchor";return false;}
    aion::PluginLibraryState parsed;
    parsed.nextKey=nextKey;
    for(const auto& child:stored){
        if(!child.hasType("PluginEntry")||child.getNumChildren()!=0
            ||child.getNumProperties()!=9||!child.hasProperty("key")||!child.hasProperty("reference")
            ||!child.hasProperty("format")||!child.hasProperty("identifier")||!child.hasProperty("name")
            ||!child.hasProperty("manufacturer")||!child.hasProperty("pluginVersion")
            ||!child.hasProperty("uniqueId")||!child.hasProperty("instrument")){
            reason="Project plugin library contains an invalid entry";return false;
        }
        if(parsed.entries.size()>=aion::pluginLibraryCapacity){
            reason="Project plugin library exceeds its capacity";return false;
        }
        aion::PluginLibraryEntry entry;
        if(!mixerUnsigned(child.getProperty("key"),std::numeric_limits<std::uint64_t>::max(),entry.key)
            ||entry.key==0){reason="Project plugin library entry key is invalid";return false;}
        const auto aliasValue=child.getProperty("reference");
        if(!aliasValue.isString()){reason="Project plugin library reference is invalid";return false;}
        const auto aliasText=aliasValue.toString().toStdString();
        if(!aion::plugin_chain::parseAlias(aliasText,entry.reference)
            ||std::string(entry.reference.text())!=aliasText){
            reason="Project plugin library reference is invalid";return false;
        }
        const auto stringProperty=[&](const char* name,std::string& out)->bool{
            const auto value=child.getProperty(name);
            if(!value.isString())return false;
            const auto text=value.toString();
            out.assign(text.toRawUTF8(),static_cast<std::size_t>(text.getNumBytesAsUTF8()));
            return true;
        };
        if(!stringProperty("format",entry.plugin.format)
            ||!stringProperty("identifier",entry.plugin.identifier)
            ||!stringProperty("name",entry.plugin.name)
            ||!stringProperty("manufacturer",entry.plugin.manufacturer)
            ||!stringProperty("pluginVersion",entry.plugin.pluginVersion)
            ||!parseHostedSignedId(child.getProperty("uniqueId"),entry.plugin.uniqueId)
            ||!mixerBoolean(child.getProperty("instrument"),entry.instrument)){
            reason="Project plugin library entry identity is invalid";return false;
        }
        entry.status=aion::PluginLibraryStatus::unscanned;
        parsed.entries.push_back(std::move(entry));
    }
    if(!aion::validPluginLibraryState(parsed)){
        reason="Project plugin library has duplicate or out-of-range entries";return false;
    }
    next=std::move(parsed);
    return true;
}
juce::ValueTree makePluginLibraryStateTree(const aion::PluginLibraryState& state){
    juce::ValueTree library("PluginLibrary");
    library.setProperty("version",juce::String(static_cast<int>(aion::pluginLibraryStateVersion)),nullptr);
    library.setProperty("nextKey",pluginLibraryKeyString(state.nextKey),nullptr);
    for(const auto& entry:state.entries){
        juce::ValueTree item("PluginEntry");
        item.setProperty("key",pluginLibraryKeyString(entry.key),nullptr);
        item.setProperty("reference",juce::String(entry.reference.text().data(),
            static_cast<int>(entry.reference.text().size())),nullptr);
        item.setProperty("format",hostedString(entry.plugin.format),nullptr);
        item.setProperty("identifier",hostedString(entry.plugin.identifier),nullptr);
        item.setProperty("name",hostedString(entry.plugin.name),nullptr);
        item.setProperty("manufacturer",hostedString(entry.plugin.manufacturer),nullptr);
        item.setProperty("pluginVersion",hostedString(entry.plugin.pluginVersion),nullptr);
        item.setProperty("uniqueId",juce::String(static_cast<juce::int64>(entry.plugin.uniqueId)),nullptr);
        item.setProperty("instrument",entry.instrument,nullptr);
        library.appendChild(item,nullptr);
    }
    return library;
}
} // namespace aion::hosted_detail
using namespace aion::hosted_detail;
void AionProcessor::setHostedEffectTestFactoryForTest(
        std::function<std::unique_ptr<juce::AudioPluginInstance>(const aion::HostedPluginIdentity&,juce::String&)> factory,
        std::vector<aion::HostedPluginIdentity> identities){
    if(hostedEffect)hostedEffect->setTestFactory(std::move(factory),std::move(identities));
}
aion::HostedEffectChainState AionProcessor::hostedChainStateLocked() const {
    aion::HostedEffectChainState state;
    state.nextPlacementId=hostedNextPlacementId;
    if(hostedPlacements.empty())return state;
    const auto appendPlacement=[&](const HostedPlacementRecord& record){
        state.placements.push_back(record.state);
        if(state.orderSize<state.order.size()){
            state.order[state.orderSize]=aion::HostedEffectChainStep{true,0,record.state.placementId};
            ++state.orderSize;
        }
    };
    if(mixerSettings.input.order.size>0&&mixerSettings.input.order.size<=state.order.size()){
        for(std::size_t i=0;i<mixerSettings.input.order.size;++i){
            const auto& step=mixerSettings.input.order.steps[i];
            if(step.hosted){
                for(const auto& record:hostedPlacements)
                    if(record.slot==static_cast<int>(step.hostSlot)){appendPlacement(record);break;}
            }else if(step.nativeSlot<aion::inputFxCapacity){
                state.order[state.orderSize++]=aion::HostedEffectChainStep{false,step.nativeSlot,0};
            }
        }
    }else{
        for(const auto& record:hostedPlacements)appendPlacement(record);
    }
    return state;
}
bool AionProcessor::prepareHostedChainRestore(const aion::HostedEffectChainState& saved,bool legacyMode,
        double sampleRate,HostedChainStage& stage,juce::String& error) const {
    stage=HostedChainStage{};
    if(!aion::validHostedEffectChainState(saved)){
        error="Hosted effect chain state is invalid";return false;
    }
    if(!hostedEffect){error="Hosted effect owner is unavailable";return false;}
    const double rate=std::isfinite(sampleRate)&&sampleRate>0.0?sampleRate:48000.0;
    stage.placements.resize(saved.placements.size());
    stage.runtimes.resize(saved.placements.size());
    stage.replaceRuntime.assign(saved.placements.size(),true);
    for(std::size_t i=0;i<saved.placements.size();++i){
        auto& record=stage.placements[i];
        record.state=saved.placements[i];
        record.slot=static_cast<int>(i);
        record.missing=false;record.error={};
        juce::String reason;
        auto runtime=hostedEffect->createRuntime(record.state.plugin,record.state.state,
            !record.state.state.empty(),rate,nullptr,reason);
        if(!runtime){
            record.missing=true;
            record.error=reason.isNotEmpty()?reason:juce::String("Hosted effect is unavailable");
        }
        stage.runtimes[i]=std::move(runtime);
    }
    stage.order={};
    if(!stage.placements.empty()){
        if(saved.orderSize==0){error="Hosted effect chain is missing its order";return false;}
        for(std::size_t i=0;i<saved.orderSize;++i){
            const auto& source=saved.order[i];
            aion::InputChainStep step;
            if(source.hosted){
                bool found=false;
                for(const auto& record:stage.placements)
                    if(record.state.placementId==source.placementId){
                        step.hosted=true;step.hostSlot=static_cast<std::uint8_t>(record.slot);
                        found=true;break;
                    }
                if(!found){error="Hosted effect chain order references a missing placement";return false;}
            }else{
                step.hosted=false;step.nativeSlot=source.nativeSlot;
            }
            stage.order.steps[stage.order.size++]=step;
        }
    }
    stage.nextPlacementId=saved.nextPlacementId;
    stage.legacyMode=legacyMode&&!stage.placements.empty();
    stage.legacyViewId=!stage.placements.empty()
        ?stage.placements[0].state.placementId:0;
    return true;
}
int AionProcessor::hostedEffectChainReportedLatencyLocked() const noexcept {
    if(!hostedEffect)return 0;
    std::int64_t total=0;
    if(mixerSettings.input.order.size>0){
        for(std::size_t i=0;i<mixerSettings.input.order.size;++i){
            const auto& step=mixerSettings.input.order.steps[i];
            if(!step.hosted)continue;
            if(hostedEffect->slotActiveFailed(step.hostSlot))continue;
            const int latency=hostedEffect->slotReportedLatency(step.hostSlot);
            if(latency<0)return aion::hostedInputMaxLatencySamples+1;
            total+=latency;
            if(total>aion::hostedInputMaxLatencySamples)
                return aion::hostedInputMaxLatencySamples+1;
        }
    }else if(hostedEffect->hasActiveEffect()&&!hostedEffect->slotActiveFailed(0)){
        const int latency=hostedEffect->slotReportedLatency(0);
        if(latency<0)return aion::hostedInputMaxLatencySamples+1;
        total=latency;
    }
    return total>aion::hostedInputMaxLatencySamples
        ?aion::hostedInputMaxLatencySamples+1:static_cast<int>(total);
}
int AionProcessor::hostedStageReportedLatencyLocked(const HostedChainStage& stage) const noexcept {
    std::int64_t total=0;
    for(std::size_t i=0;i<stage.placements.size();++i){
        int latency=0;
        if(i<stage.replaceRuntime.size()&&stage.replaceRuntime[i]
            &&i<stage.runtimes.size()&&stage.runtimes[i]){
            latency=std::max(0,stage.runtimes[i]->latencySamples.load(std::memory_order_relaxed));
        }else if(hostedEffect&&stage.placements[i].slot>=0
            &&!hostedEffect->slotActiveFailed(static_cast<std::size_t>(stage.placements[i].slot))){
            latency=std::max(0,hostedEffect->slotReportedLatency(
                static_cast<std::size_t>(stage.placements[i].slot)));
        }
        total+=latency;
        if(total>aion::hostedInputMaxLatencySamples)
            return aion::hostedInputMaxLatencySamples+1;
    }
    return static_cast<int>(total);
}
bool AionProcessor::hostedCombinedLatencyWithinBoundLocked(int instrumentLatency) const noexcept {
    if(instrumentLatency<0||instrumentLatency>aion::hostedInputMaxLatencySamples)return false;
    const int effectLatency=hostedEffectChainReportedLatencyLocked();
    return effectLatency>=0&&effectLatency<=aion::hostedInputMaxLatencySamples
        &&static_cast<std::int64_t>(instrumentLatency)+effectLatency<=aion::hostedInputMaxLatencySamples;
}
bool AionProcessor::commitHostedChainStageLocked(HostedChainStage& stage,aion::MixerSettings next,
        juce::String& error){
    if(!hostedEffect){error="Hosted effect owner is unavailable";return false;}
    const std::uint64_t epoch=nextHostedChainEpochLocked();
    next.input.order=stage.order;
    next.input.chainEpoch=epoch;
    if(!aion::validMixerSettings(next)){error="Invalid mixer settings";return false;}
    {
        const int stageLatency=hostedStageReportedLatencyLocked(stage);
        const int instrumentLatency=next.input.sourceMode==aion::InputSourceMode::hostedInstrument&&hostedInstrument
            ?std::max(0,hostedInstrument->reportedLatencySamples()):0;
        if(stageLatency>aion::hostedInputMaxLatencySamples
            ||instrumentLatency>aion::hostedInputMaxLatencySamples
            ||static_cast<std::int64_t>(stageLatency)+instrumentLatency>aion::hostedInputMaxLatencySamples){
            error="Hosted input latency exceeds the supported bound";
            return false;
        }
    }
    if(!engine.canConfigureMixer()){error="Mixer queue is full or audio is unavailable";return false;}
    std::array<bool,aion::HostedEffectChainHost::maxSlots> used{};
    if(stage.placements.size()>aion::HostedEffectChainHost::maxSlots||stage.nextPlacementId==0){
        error="Hosted chain capacity is exhausted";return false;
    }
    for(const auto& record:stage.placements){
        if(!aion::validHostedEffectPlacementState(record.state)
            ||record.state.placementId>=stage.nextPlacementId){
            error="Hosted placement state is invalid";return false;
        }
        for(const auto& other:stage.placements)
            if(&other!=&record&&other.state.placementId==record.state.placementId){
                error="Hosted placement IDs are not unique";return false;
            }
        if(record.slot<0||record.slot>=static_cast<int>(aion::HostedEffectChainHost::maxSlots)
            ||used[static_cast<std::size_t>(record.slot)]){
            error="Hosted chain slot capacity is exhausted";return false;
        }
        used[static_cast<std::size_t>(record.slot)]=true;
    }
    std::array<bool,aion::HostedEffectChainHost::maxSlots> touched{};
    for(std::size_t i=0;i<stage.placements.size();++i){
        auto& record=stage.placements[i];
        const bool replace=i<stage.replaceRuntime.size()&&stage.replaceRuntime[i];
        if(!replace)continue;
        const auto slot=static_cast<std::size_t>(record.slot);
        if(i<stage.runtimes.size()&&stage.runtimes[i])
            hostedEffect->publishSlotRuntime(slot,std::move(stage.runtimes[i]),record.state.bypass,epoch);
        else
            hostedEffect->publishSlotClear(slot,epoch);
        touched[slot]=true;
    }
    for(const auto& old:hostedPlacements){
        if(old.slot<0||old.slot>=static_cast<int>(aion::HostedEffectChainHost::maxSlots))continue;
        if(used[static_cast<std::size_t>(old.slot)])continue;
        hostedEffect->publishSlotClear(static_cast<std::size_t>(old.slot),epoch);
        touched[static_cast<std::size_t>(old.slot)]=true;
    }
    const bool injectedConfigureFailure=hostedChainConfigureFailureForTest;
    hostedChainConfigureFailureForTest=false;
    if(injectedConfigureFailure||!engine.configureMixer(next)){
        for(std::size_t slot=0;slot<aion::HostedEffectChainHost::maxSlots;++slot)
            if(touched[slot])hostedEffect->discardSlotPendingEpoch(slot,epoch);
        error=injectedConfigureFailure
            ?juce::String("Mixer configuration failed before commit")
            :juce::String("Mixer queue is full or audio is unavailable");
        return false;
    }
    for(std::size_t slot=0;slot<aion::HostedEffectChainHost::maxSlots;++slot)
        if(touched[slot])hostedEffect->commitSlotStaged(slot,epoch);
    hostedPlacements=std::move(stage.placements);
    hostedNextPlacementId=stage.nextPlacementId;
    hostedLegacyViewId=stage.legacyViewId;
    hostedChainMode=!hostedPlacements.empty()&&!stage.legacyMode;
    mixerSettings=next;
    midiMixerRetry=false;
    if(hostedChainEpochCounter<epoch)hostedChainEpochCounter=epoch;
    return true;
}
bool AionProcessor::stageInputChainOrderLocked(const std::string& order,
        const std::vector<aion::InputChainBinding>* providedBindings,aion::MixerSettings& next,
        HostedChainStage& stage,juce::String& error){
    stage=HostedChainStage{};
    next=mixerSettings;
    const auto hasBracket=order.find('[')!=std::string::npos||order.find(']')!=std::string::npos;
    if(!hasBracket){
        aion::InputFxChain nextFx=mixerSettings.input.fx;
        if(!aion::reorderInputFx(nextFx,order)){
            error="Input chain supports up to eleven effects: Q C A T F O D B K Z G";return false;
        }
        next.input.fx=nextFx;
        next.input.order={};
        stage.nextPlacementId=hostedNextPlacementId;
        stage.legacyMode=false;stage.legacyViewId=0;
        return true;
    }
    std::uint32_t allowed=0;
    for(unsigned b=1;b<=static_cast<unsigned>(aion::InputFxBackend::overdrive);++b)
        allowed|=aion::signalChainLetterBit(aion::inputFxLetter(static_cast<aion::InputFxBackend>(b)));
    aion::plugin_chain::Plan plan;
    const auto parsed=aion::plugin_chain::parseWithRepeatedLetters(order,plan,allowed,
        aion::hostedEffectChainMaxNative,aion::hostedEffectChainMaxPlacements);
    const auto parseErrorText=[&](const aion::plugin_chain::Result& result)->juce::String{
        const auto offset=juce::String(static_cast<juce::int64>(result.offset));
        switch(result.error){
            case aion::plugin_chain::Error::none:return {};
            case aion::plugin_chain::Error::tooLong:return "Input chain text exceeds 256 bytes";
            case aion::plugin_chain::Error::missingClose:return "Input chain has an unclosed plugin reference at offset "+offset;
            case aion::plugin_chain::Error::invalidAlias:return "Invalid plugin reference at offset "+offset;
            case aion::plugin_chain::Error::invalidLetter:return "Unsupported input chain effect at offset "+offset;
            case aion::plugin_chain::Error::tooManyLetters:return "Input chain supports up to eleven native effects";
            case aion::plugin_chain::Error::tooManyPlugins:return "Input chain supports up to sixteen hosted effects";
            case aion::plugin_chain::Error::unknownAlias:return "Unknown plugin reference at offset "+offset;
            case aion::plugin_chain::Error::ambiguousAlias:return "Ambiguous plugin reference at offset "+offset;
            case aion::plugin_chain::Error::instrument:return "Plugin reference at offset "+offset+" is an instrument";
            default:return "Invalid input chain";
        }
    };
    if(!parsed){error=parseErrorText(parsed);return false;}
    struct ResolvedSource {
        std::uint64_t libraryKey=0;
        aion::HostedPluginIdentity plugin{};
        aion::plugin_chain::Alias reference{};
        int existingIndex=-1;
    };
    std::vector<ResolvedSource> sources;
    std::vector<aion::plugin_chain::LibraryEntry> entries;
    const auto tokenUsed=[&](std::uint64_t token){
        for(const auto& entry:entries)if(entry.id==token)return true;
        return false;
    };
    std::size_t externalSlotCount=0;
    for(unsigned i=0;i<plan.size;++i)if(plan.slots[i].external())++externalSlotCount;
    const bool useProvidedBindings=providedBindings!=nullptr&&!providedBindings->empty();
    if(useProvidedBindings&&providedBindings->size()!=externalSlotCount){
        error="Chain preset bindings do not match its plugin order";return false;
    }
    aion::plugin_chain::Bindings bindings{};
    if(!useProvidedBindings){
        for(const auto& entry:pluginLibrary.entries){
            if(entry.instrument)continue;
            if(entries.size()>=4096){error="Plugin library is too large";return false;}
            sources.push_back({entry.key,entry.plugin,entry.reference,-1});
            entries.push_back({entry.reference,entry.key,false});
        }
        for(std::size_t i=0;i<hostedPlacements.size();++i){
            const auto& record=hostedPlacements[i];
            bool covered=false;
            for(const auto& source:sources)
                if(source.libraryKey!=0&&source.libraryKey==record.state.libraryKey
                    &&aion::sameHostedPluginIdentity(source.plugin,record.state.plugin)){covered=true;break;}
            if(covered)continue;
            if(record.state.reference.size==0)continue;
            if(entries.size()>=4096){error="Plugin library is too large";return false;}
            std::uint64_t token=record.state.libraryKey;
            if(token==0||tokenUsed(token)){
                token=0x8000000000000000ull|record.state.placementId;
                while(token==0||tokenUsed(token))++token;
            }
            sources.push_back({record.state.libraryKey,record.state.plugin,record.state.reference,
                static_cast<int>(i)});
            entries.push_back({record.state.reference,token,false});
        }
        const auto resolved=aion::plugin_chain::resolve(plan,entries,bindings);
        if(resolved.error!=aion::plugin_chain::Error::none){
            error=parseErrorText({resolved.error,resolved.slot});return false;
        }
    }
    const auto backendForLetter=[](char letter)->aion::InputFxBackend{
        switch(letter){
            case 'Q':return aion::InputFxBackend::equalizer;
            case 'C':return aion::InputFxBackend::compressor;
            case 'A':return aion::InputFxBackend::arpDelay;
            case 'D':return aion::InputFxBackend::delay;
            case 'T':return aion::InputFxBackend::drive;
            case 'F':return aion::InputFxBackend::fuzz;
            case 'O':return aion::InputFxBackend::overdrive;
            case 'B':return aion::InputFxBackend::reverb;
            case 'K':return aion::InputFxBackend::dusk;
            case 'Z':return aion::InputFxBackend::zigZ;
            case 'G':return aion::InputFxBackend::griz;
            default:return aion::InputFxBackend::empty;
        }
    };
    aion::InputFxChain nextFx{};
    std::array<bool,aion::inputFxCapacity> usedNative{};
    std::vector<bool> usedPlacement(hostedPlacements.size(),false);
    std::vector<HostedPlacementRecord> records;
    std::vector<std::unique_ptr<aion::HostedRuntime>> runtimes;
    std::vector<bool> replaceRuntime;
    struct StepRef {bool hosted=false;std::uint8_t nativeSlot=0;std::size_t recordIndex=0;};
    std::vector<StepRef> steps;
    unsigned nativeCount=0,externalOrdinal=0;
    std::uint64_t nextId=hostedNextPlacementId;
    const double rate=engine.sampleRate()>0.0?engine.sampleRate():48000.0;
    for(unsigned i=0;i<plan.size;++i){
        const auto& slot=plan.slots[i];
        if(!slot.external()){
            const auto backend=backendForLetter(slot.letter);
            if(backend==aion::InputFxBackend::empty||nativeCount>=aion::inputFxCapacity){
                error="Unsupported input chain effect";return false;
            }
            aion::InputFxSettings settings{};
            bool reused=false;
            for(std::size_t j=0;j<aion::inputFxCapacity;++j){
                if(!usedNative[j]&&mixerSettings.input.fx[j].backend==backend){
                    settings=mixerSettings.input.fx[j];usedNative[j]=true;reused=true;break;
                }
            }
            if(!reused){settings=aion::InputFxSettings{};settings.backend=backend;}
            nextFx[nativeCount]=settings;
            steps.push_back({false,static_cast<std::uint8_t>(nativeCount),0});
            ++nativeCount;
            continue;
        }
        auto reference=slot.alias;
        std::uint64_t libraryKey=0;
        aion::HostedPluginIdentity plugin{};
        if(providedBindings&&externalOrdinal<providedBindings->size()){
            const auto& binding=(*providedBindings)[externalOrdinal];
            if(!aion::validInputChainBinding(binding)){
                error="Chain preset plugin binding is invalid";return false;
            }
            const aion::PluginLibraryEntry* entry=nullptr;
            for(const auto& candidate:pluginLibrary.entries)
                if(!candidate.instrument&&candidate.key==binding.libraryKey){entry=&candidate;break;}
            if(entry){
                libraryKey=entry->key;plugin=entry->plugin;reference=entry->reference;
            }else{
                const HostedPlacementRecord* existing=nullptr;
                for(const auto& record:hostedPlacements)
                    if(record.state.libraryKey==binding.libraryKey){existing=&record;break;}
                if(!existing){error="Chain preset plugin binding is unavailable";return false;}
                libraryKey=binding.libraryKey;
                plugin=existing->state.plugin;
                reference=binding.reference.size?binding.reference:existing->state.reference;
            }
        }else{
            const auto token=bindings[i];
            const ResolvedSource* source=nullptr;
            for(std::size_t s=0;s<entries.size();++s)
                if(entries[s].id==token){source=&sources[s];break;}
            if(!source){error="Unknown plugin reference";return false;}
            libraryKey=source->libraryKey;
            plugin=source->plugin;
            if(source->reference.size)reference=source->reference;
        }
        if(!aion::validHostedPluginIdentity(plugin)||reference.size==0){
            error="Hosted plugin reference is invalid";return false;
        }
        int matched=-1;
        for(std::size_t p=0;p<hostedPlacements.size();++p){
            if(usedPlacement[p])continue;
            const auto& candidate=hostedPlacements[p];
            const bool identityMatch=aion::sameHostedPluginIdentity(candidate.state.plugin,plugin);
            const bool keyMatch=libraryKey!=0&&candidate.state.libraryKey!=0
                &&candidate.state.libraryKey==libraryKey;
            if(!identityMatch)continue;
            if(libraryKey!=0&&candidate.state.libraryKey!=0&&!keyMatch)continue;
            matched=static_cast<int>(p);break;
        }
        const std::size_t recordIndex=records.size();
        if(matched>=0){
            usedPlacement[static_cast<std::size_t>(matched)]=true;
            HostedPlacementRecord record=hostedPlacements[static_cast<std::size_t>(matched)];
            record.state.reference=reference;
            if(libraryKey!=0&&record.state.libraryKey==0)record.state.libraryKey=libraryKey;
            records.push_back(std::move(record));
            runtimes.emplace_back();
            replaceRuntime.push_back(false);
        }else{
            if(nextId==0||nextId==std::numeric_limits<std::uint64_t>::max()){
                error="Hosted placement IDs are exhausted";return false;
            }
            std::vector<std::uint8_t> captured;
            juce::String reason;
            auto runtime=hostedEffect->createRuntime(plugin,{},false,rate,&captured,reason);
            if(!runtime){
                error=reason.isNotEmpty()?reason:juce::String("Hosted effect unavailable");return false;
            }
            HostedPlacementRecord record;
            record.state.placementId=nextId++;
            record.state.libraryKey=libraryKey;
            record.state.reference=reference;
            record.state.plugin=plugin;
            record.state.state=std::move(captured);
            record.state.bypass=false;
            record.slot=-1;
            records.push_back(std::move(record));
            runtimes.push_back(std::move(runtime));
            replaceRuntime.push_back(true);
        }
        steps.push_back({true,0,recordIndex});
        ++externalOrdinal;
    }
    std::array<bool,aion::HostedEffectChainHost::maxSlots> usedSlots{};
    for(const auto& record:records){
        if(record.slot<0)continue;
        if(record.slot>=static_cast<int>(aion::HostedEffectChainHost::maxSlots)
            ||usedSlots[static_cast<std::size_t>(record.slot)]){
            error="Hosted chain slot capacity is exhausted";return false;
        }
        usedSlots[static_cast<std::size_t>(record.slot)]=true;
    }
    for(auto& record:records){
        if(record.slot>=0)continue;
        int chosen=-1;
        for(int s=0;s<static_cast<int>(aion::HostedEffectChainHost::maxSlots);++s)
            if(!usedSlots[static_cast<std::size_t>(s)]){chosen=s;break;}
        if(chosen<0){error="Hosted chain slot capacity is exhausted";return false;}
        record.slot=chosen;
        usedSlots[static_cast<std::size_t>(chosen)]=true;
    }
    stage.order={};
    for(const auto& ref:steps){
        if(stage.order.size>=stage.order.steps.size())break;
        aion::InputChainStep step;
        if(ref.hosted){
            step.hosted=true;step.hostSlot=static_cast<std::uint8_t>(records[ref.recordIndex].slot);
        }else{
            step.hosted=false;step.nativeSlot=ref.nativeSlot;
        }
        stage.order.steps[stage.order.size++]=step;
    }
    stage.placements=std::move(records);
    stage.runtimes=std::move(runtimes);
    stage.replaceRuntime=std::move(replaceRuntime);
    stage.nextPlacementId=nextId;
    stage.legacyMode=false;
    stage.legacyViewId=0;
    if(const auto* legacy=findHostedPlacementLocked(hostedLegacyViewId)){
        for(const auto& record:stage.placements)
            if(record.state.placementId==legacy->state.placementId){stage.legacyViewId=legacy->state.placementId;break;}
    }
    if(stage.legacyViewId==0&&!stage.placements.empty())
        stage.legacyViewId=stage.placements[0].state.placementId;
    next.input.fx=nextFx;
    return true;
}
bool AionProcessor::stagePreservingNativeOrderLocked(const std::string& order,
        aion::MixerSettings& next,HostedChainStage& stage,juce::String& error){
    stage=HostedChainStage{};
    next=mixerSettings;
    aion::InputFxChain nextFx=mixerSettings.input.fx;
    if(!aion::reorderInputFx(nextFx,order)){
        error="Input chain supports up to eleven effects: Q C A T F O D B K Z G";return false;
    }
    if(!aion::validInputFxChain(nextFx)){error="Invalid input FX settings";return false;}
    next.input.fx=nextFx;
    next.input.order={};
    stage.nextPlacementId=hostedNextPlacementId;
    stage.legacyMode=false;stage.legacyViewId=0;
    if(hostedPlacements.empty())return true;
    // Chain-preset recall is order-only: every existing hosted placement keeps
    // its durable ID, reference, runtime slot, state and relative order. Native
    // placements follow the recalled order ahead of the preserved hosted steps.
    for(const auto& record:hostedPlacements){
        stage.placements.push_back(record);
        stage.runtimes.emplace_back();
        stage.replaceRuntime.push_back(false);
    }
    for(std::size_t i=0;i<aion::inputFxCapacity;++i){
        if(nextFx[i].backend==aion::InputFxBackend::empty)continue;
        aion::InputChainStep step;step.hosted=false;step.nativeSlot=static_cast<std::uint8_t>(i);
        if(stage.order.size>=stage.order.steps.size()){error="Input chain order capacity is exhausted";return false;}
        stage.order.steps[stage.order.size++]=step;
    }
    auto appendHosted=[&](const HostedPlacementRecord& record){
        aion::InputChainStep step;step.hosted=true;step.hostSlot=static_cast<std::uint8_t>(record.slot);
        if(stage.order.size>=stage.order.steps.size()){error="Input chain order capacity is exhausted";return false;}
        stage.order.steps[stage.order.size++]=step;return true;
    };
    std::vector<std::uint64_t> emitted;
    if(mixerSettings.input.order.size>0){
        for(std::size_t i=0;i<mixerSettings.input.order.size;++i){
            const auto& step=mixerSettings.input.order.steps[i];
            if(!step.hosted)continue;
            for(const auto& record:hostedPlacements)if(record.slot==static_cast<int>(step.hostSlot)
                &&std::find(emitted.begin(),emitted.end(),record.state.placementId)==emitted.end()){
                if(!appendHosted(record))return false;
                emitted.push_back(record.state.placementId);break;
            }
        }
    }
    for(const auto& record:hostedPlacements)
        if(std::find(emitted.begin(),emitted.end(),record.state.placementId)==emitted.end())
            if(!appendHosted(record))return false;
    stage.legacyMode=!hostedChainMode;
    stage.legacyViewId=hostedLegacyViewId;
    return true;
}
bool AionProcessor::stageFullInputPresetLocked(const aion::InputFxPreset& preset,aion::MixerSettings& next,
        HostedChainStage& stage,juce::String& error){
    stage=HostedChainStage{};
    next=mixerSettings;
    next.input.fx=preset.chain;
    next.input.order={};
    stage.nextPlacementId=hostedNextPlacementId;
    stage.legacyMode=false;stage.legacyViewId=0;
    if(preset.hosted.placements.empty())return true;
    if(!aion::validHostedEffectChainState(preset.hosted)){
        error="Input FX preset hosted chain is invalid";return false;
    }
    if(!hostedEffect){error="Hosted effect owner is unavailable";return false;}
    const double rate=engine.sampleRate()>0.0?engine.sampleRate():48000.0;
    std::uint64_t nextId=hostedNextPlacementId;
    std::array<std::uint64_t,aion::hostedEffectChainMaxPlacements> remap{};
    for(std::size_t i=0;i<preset.hosted.placements.size();++i){
        if(nextId==0||nextId==std::numeric_limits<std::uint64_t>::max()){
            error="Hosted placement IDs are exhausted";return false;
        }
        remap[i]=nextId++;
        HostedPlacementRecord record;
        record.state=preset.hosted.placements[i];
        record.state.placementId=remap[i];
        for(const auto& entry:pluginLibrary.entries){
            if(entry.instrument)continue;
            if(entry.key==record.state.libraryKey
                &&aion::sameHostedPluginIdentity(entry.plugin,record.state.plugin)){
                record.state.reference=entry.reference;break;
            }
        }
        record.slot=static_cast<int>(i);
        juce::String reason;
        auto runtime=hostedEffect->createRuntime(record.state.plugin,record.state.state,
            !record.state.state.empty(),rate,nullptr,reason);
        if(!runtime){
            record.missing=true;
            record.error=reason.isNotEmpty()?reason:juce::String("Hosted effect is unavailable");
        }
        stage.placements.push_back(std::move(record));
        stage.runtimes.push_back(std::move(runtime));
        stage.replaceRuntime.push_back(true);
    }
    stage.order={};
    for(std::size_t i=0;i<preset.hosted.orderSize;++i){
        const auto& source=preset.hosted.order[i];
        aion::InputChainStep step;
        if(source.hosted){
            bool found=false;
            for(std::size_t p=0;p<preset.hosted.placements.size();++p){
                if(preset.hosted.placements[p].placementId==source.placementId){
                    step.hosted=true;step.hostSlot=static_cast<std::uint8_t>(p);found=true;break;
                }
            }
            if(!found){error="Input FX preset hosted order is invalid";return false;}
        }else{
            if(source.nativeSlot>=aion::inputFxCapacity
                ||preset.chain[source.nativeSlot].backend==aion::InputFxBackend::empty){
                error="Input FX preset native order is invalid";return false;
            }
            step.hosted=false;step.nativeSlot=source.nativeSlot;
        }
        stage.order.steps[stage.order.size++]=step;
    }
    stage.nextPlacementId=nextId;
    if(!stage.placements.empty())stage.legacyViewId=stage.placements[0].state.placementId;
    return true;
}
bool AionProcessor::stageFactoryInputPresetLocked(const aion::InputFxChain& chain,aion::MixerSettings& next,
        HostedChainStage& stage,juce::String& error){
    stage=HostedChainStage{};
    next=mixerSettings;
    next.input.fx=chain;
    next.input.order={};
    stage.nextPlacementId=hostedNextPlacementId;
    stage.legacyMode=false;stage.legacyViewId=0;
    if(hostedPlacements.empty()){
        if(!aion::validInputFxChain(chain)){error="Invalid input FX settings";return false;}
        return true;
    }
    // Factory presets never unload or alter existing hosted placement state or
    // references. Keep them intact and place native slots in the factory order
    // ahead of the hosted steps' original relative order.
    for(const auto& record:hostedPlacements){
        stage.placements.push_back(record);
        stage.runtimes.emplace_back();
        stage.replaceRuntime.push_back(false);
    }
    for(std::size_t i=0;i<aion::inputFxCapacity;++i){
        if(chain[i].backend==aion::InputFxBackend::empty)continue;
        aion::InputChainStep step;step.hosted=false;step.nativeSlot=static_cast<std::uint8_t>(i);
        if(stage.order.size>=stage.order.steps.size()){error="Input chain order capacity is exhausted";return false;}
        stage.order.steps[stage.order.size++]=step;
    }
    auto appendHosted=[&](const HostedPlacementRecord& record){
        aion::InputChainStep step;step.hosted=true;step.hostSlot=static_cast<std::uint8_t>(record.slot);
        if(stage.order.size>=stage.order.steps.size()){error="Input chain order capacity is exhausted";return false;}
        stage.order.steps[stage.order.size++]=step;return true;
    };
    std::vector<std::uint64_t> emitted;
    if(mixerSettings.input.order.size>0){
        for(std::size_t i=0;i<mixerSettings.input.order.size;++i){
            const auto& step=mixerSettings.input.order.steps[i];
            if(!step.hosted)continue;
            for(const auto& record:hostedPlacements)if(record.slot==static_cast<int>(step.hostSlot)
                &&std::find(emitted.begin(),emitted.end(),record.state.placementId)==emitted.end()){
                if(!appendHosted(record))return false;
                emitted.push_back(record.state.placementId);break;
            }
        }
    }
    for(const auto& record:hostedPlacements)
        if(std::find(emitted.begin(),emitted.end(),record.state.placementId)==emitted.end())
            if(!appendHosted(record))return false;
    stage.legacyMode=!hostedChainMode;
    stage.legacyViewId=hostedLegacyViewId;
    if(!aion::validInputFxChain(chain)){error="Invalid input FX settings";return false;}
    return true;
}

bool AionProcessor::loadHostedEffectLocked(const aion::HostedPluginIdentity& identity,
        const std::vector<std::uint8_t>& state,bool applyState,bool bypass,juce::String& error){
    if(!hostedEffect){error="Hosted effect owner is unavailable";return false;}
    if(!aion::validHostedPluginIdentity(identity)){error="Hosted effect identity is invalid";return false;}
    std::vector<std::uint8_t> captured;
    const double sampleRate=engine.sampleRate()>0.0?engine.sampleRate():48000.0;
    auto runtime=hostedEffect->createRuntime(identity,state,applyState,sampleRate,&captured,error);
    if(!runtime){if(error.isEmpty())error="Hosted effect unavailable";return false;}
    aion::HostedEffectPlacementState nextState;
    nextState.plugin=identity;
    nextState.state=std::move(captured);
    nextState.bypass=bypass;
    if(!aion::validHostedEffectState({nextState.plugin,nextState.state,nextState.bypass})){
        error="Hosted effect state is invalid";return false;
    }
    const HostedPlacementRecord* existing=hostedLegacyPlacementLocked();
    const std::uint64_t placementId=existing?existing->state.placementId:hostedNextPlacementId;
    const std::uint64_t anchor=hostedNextPlacementId;
    if(!existing&&(anchor==0||anchor==std::numeric_limits<std::uint64_t>::max())){
        error="Hosted placement IDs are exhausted";return false;
    }
    nextState.placementId=placementId;
    nextState.libraryKey=existing?existing->state.libraryKey:0;
    nextState.reference=existing?existing->state.reference:aion::plugin_chain::Alias{};
    for(const auto& entry:pluginLibrary.entries){
        if(entry.instrument)continue;
        if(aion::sameHostedPluginIdentity(entry.plugin,identity)){
            nextState.libraryKey=entry.key;
            nextState.reference=entry.reference;
            break;
        }
    }
    if(nextState.libraryKey==0&&existing&&existing->state.libraryKey!=0){
        nextState.libraryKey=existing->state.libraryKey;
        if(nextState.reference.size==0)nextState.reference=existing->state.reference;
    }
    HostedChainStage stage;
    HostedPlacementRecord record;
    record.state=std::move(nextState);
    record.slot=0;
    stage.placements.push_back(std::move(record));
    stage.runtimes.push_back(std::move(runtime));
    stage.replaceRuntime.push_back(true);
    aion::MixerSettings next=mixerSettings;
    stage.order={};
    for(std::size_t i=0;i<aion::inputFxCapacity;++i){
        if(mixerSettings.input.fx[i].backend==aion::InputFxBackend::empty)continue;
        aion::InputChainStep step;step.hosted=false;step.nativeSlot=static_cast<std::uint8_t>(i);
        stage.order.steps[stage.order.size++]=step;
    }
    {
        aion::InputChainStep step;step.hosted=true;step.hostSlot=0;
        stage.order.steps[stage.order.size++]=step;
    }
    stage.nextPlacementId=anchor+(existing?0:1);
    stage.legacyMode=true;
    stage.legacyViewId=placementId;
    if(!commitHostedChainStageLocked(stage,next,error))return false;
    return true;
}
bool AionProcessor::unloadHostedEffectLocked(juce::String& error){
    if(!hostedEffect){error="Hosted effect owner is unavailable";return false;}
    HostedChainStage stage;
    stage.order={};
    stage.nextPlacementId=hostedNextPlacementId;
    stage.legacyMode=false;stage.legacyViewId=0;
    aion::MixerSettings next=mixerSettings;
    next.input.order={};
    return commitHostedChainStageLocked(stage,next,error);
}
bool AionProcessor::hostedEffectRequest(const juce::var& request,juce::DynamicObject& result){
    const auto fail=[&](const juce::String& message){result.setProperty("error",message);return false;};
    const auto action=request.getProperty("action",{}).toString();
    std::lock_guard guard(midiSettingsMutex);
    if(action=="get"){
        const auto placementValue=request.getProperty("placementId",{});
        if(!placementValue.isVoid()){
            std::uint64_t placementId=0;
            if(!mixerUnsigned(placementValue,std::numeric_limits<std::uint64_t>::max(),placementId)
                ||placementId==0)return fail("Unknown hosted placement");
            auto* target=findHostedPlacementLocked(placementId);
            if(!target)return fail("Unknown hosted placement");
            auto* item=new juce::DynamicObject();
            juce::var snapshotValue(item);
            const bool runtime=target->slot>=0&&hostedEffect
                &&hostedEffect->slotHasRuntime(static_cast<std::size_t>(target->slot));
            const bool failed=target->slot>=0&&hostedEffect
                &&hostedEffect->slotActiveFailed(static_cast<std::size_t>(target->slot));
            item->setProperty("version",static_cast<int>(aion::hostedEffectStateVersion));
            item->setProperty("selected",true);
            item->setProperty("placementId",static_cast<juce::int64>(target->state.placementId));
            item->setProperty("libraryKey",static_cast<juce::int64>(target->state.libraryKey));
            item->setProperty("reference",juce::String(target->state.reference.text().data(),
                static_cast<int>(target->state.reference.text().size())));
            item->setProperty("format",hostedString(target->state.plugin.format));
            item->setProperty("identifier",hostedString(target->state.plugin.identifier));
            item->setProperty("name",hostedString(target->state.plugin.name));
            item->setProperty("manufacturer",hostedString(target->state.plugin.manufacturer));
            item->setProperty("pluginVersion",hostedString(target->state.plugin.pluginVersion));
            item->setProperty("uniqueId",static_cast<juce::int64>(target->state.plugin.uniqueId));
            item->setProperty("stateBytes",static_cast<int>(target->state.state.size()));
            item->setProperty("bypass",target->state.bypass);
            const int reportedLatency=runtime&&hostedEffect
                ?std::max(0,hostedEffect->slotReportedLatency(static_cast<std::size_t>(target->slot))):0;
            item->setProperty("latencySamples",reportedLatency);
            const bool available=!target->missing&&runtime&&!failed;
            item->setProperty("latencyCompensated",available
                &&reportedLatency<=aion::hostedInputMaxLatencySamples);
            item->setProperty("available",available);
            item->setProperty("status",target->missing?"missing":failed?"failed":runtime?"ready":"unavailable");
            item->setProperty("error",target->error);
            item->setProperty("state",hostedString(aion::encodeHostedStateBase64(target->state.state)));
            result.setProperty("hostedEffect",snapshotValue);
        }else result.setProperty("hostedEffect",hostedEffectSnapshot(true));
        result.setProperty("hostedEffectChain",hostedEffectChainSnapshot(true));
        return true;
    }
    juce::String envelopeError;
    if(!hostedInstrumentEnvelope(request,envelopeError))return fail(envelopeError);
    auto targetPlacement=[&]()->HostedPlacementRecord*{
        const auto placementValue=request.getProperty("placementId",{});
        if(!placementValue.isVoid()){
            std::uint64_t placementId=0;
            if(!mixerUnsigned(placementValue,std::numeric_limits<std::uint64_t>::max(),placementId)
                ||placementId==0)return nullptr;
            return findHostedPlacementLocked(placementId);
        }
        return hostedLegacyPlacementLocked();
    };
    if(action=="setState"){
        auto* target=targetPlacement();
        if(!target)return fail("No hosted effect loaded");
        const auto value=request.getProperty("state",{});
        if(!value.isString())return fail("Expected hosted effect state");
        std::vector<std::uint8_t> stateBytes;
        if(!aion::decodeHostedStateBase64(value.toString().toStdString(),stateBytes))
            return fail("Hosted effect state is invalid");
        std::vector<std::uint8_t> captured;
        juce::String reason;
        const double rate=engine.sampleRate()>0.0?engine.sampleRate():48000.0;
        auto runtime=hostedEffect->createRuntime(target->state.plugin,stateBytes,
            !stateBytes.empty(),rate,&captured,reason);
        if(!runtime)return fail(reason.isNotEmpty()?reason:"Hosted effect state rejected");
        HostedChainStage stage;
        aion::MixerSettings next=mixerSettings;
        for(std::size_t i=0;i<hostedPlacements.size();++i){
            auto record=hostedPlacements[i];
            stage.runtimes.emplace_back();
            stage.replaceRuntime.push_back(false);
            if(record.state.placementId==target->state.placementId){
                record.state.state=std::move(captured);
                record.missing=false;record.error={};
                stage.runtimes.back()=std::move(runtime);
                stage.replaceRuntime.back()=true;
            }
            stage.placements.push_back(std::move(record));
        }
        stage.order=mixerSettings.input.order;
        stage.nextPlacementId=hostedNextPlacementId;
        stage.legacyMode=!hostedChainMode;
        stage.legacyViewId=hostedLegacyViewId;
        if(!commitHostedChainStageLocked(stage,next,reason))
            return fail(reason.isNotEmpty()?reason:"Hosted effect state rejected");
        result.setProperty("hostedEffect",hostedEffectSnapshot(false));
        result.setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
        return true;
    }
    if(action=="bypass"){
        auto* target=targetPlacement();
        if(!target)return fail("No hosted effect loaded");
        const auto value=request.getProperty("bypass",{});
        if(!value.isBool())return fail("Expected hosted effect bypass flag");
        const bool bypass=static_cast<bool>(value);
        target->state.bypass=bypass;
        if(target->slot>=0&&hostedEffect)
            hostedEffect->setSlotBypassTarget(static_cast<std::size_t>(target->slot),bypass);
        result.setProperty("hostedEffect",hostedEffectSnapshot(false));
        result.setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
        return true;
    }
    if(action=="unload"){
        const auto placementValue=request.getProperty("placementId",{});
        std::uint64_t placementId=0;
        if(!placementValue.isVoid()){
            if(!mixerUnsigned(placementValue,std::numeric_limits<std::uint64_t>::max(),placementId)
                ||placementId==0)return fail("Unknown hosted placement");
        }else if(auto* legacy=hostedLegacyPlacementLocked()){
            placementId=legacy->state.placementId;
        }else if(hostedPlacements.size()==1){
            placementId=hostedPlacements[0].state.placementId;
        }else if(hostedPlacements.empty()){
            return fail("No hosted effect loaded");
        }else return fail("Select a hosted placement to unload");
        if(!findHostedPlacementLocked(placementId))return fail("Unknown hosted placement");
        HostedChainStage stage;
        stage.nextPlacementId=hostedNextPlacementId;
        stage.legacyMode=!hostedChainMode;
        stage.legacyViewId=hostedLegacyViewId;
        for(const auto& record:hostedPlacements){
            if(record.state.placementId==placementId)continue;
            stage.placements.push_back(record);
            stage.runtimes.emplace_back();
            stage.replaceRuntime.push_back(false);
        }
        // Rebuild order without removed hosted steps.
        stage.order={};
        for(std::size_t i=0;i<mixerSettings.input.order.size;++i){
            const auto& step=mixerSettings.input.order.steps[i];
            if(step.hosted){
                bool kept=false;
                for(const auto& record:stage.placements)
                    if(record.slot==static_cast<int>(step.hostSlot)){kept=true;break;}
                if(!kept)continue;
            }
            stage.order.steps[stage.order.size++]=step;
        }
        if(stage.placements.empty())stage.order={};
        if(stage.legacyViewId==placementId)
            stage.legacyViewId=stage.placements.size()==1?stage.placements[0].state.placementId:0;
        else if(stage.legacyViewId==0&&stage.placements.size()==1)
            stage.legacyViewId=stage.placements[0].state.placementId;
        if(stage.placements.empty())stage.legacyMode=false;
        aion::MixerSettings next=mixerSettings;
        juce::String reason;
        if(!commitHostedChainStageLocked(stage,next,reason))
            return fail(reason.isNotEmpty()?reason:"Hosted effect unload failed");
        result.setProperty("hostedEffect",hostedEffectSnapshot(false));
        result.setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
        return true;
    }
    if(action=="load"){
        const auto formatValue=request.getProperty("format",{});
        const auto identifierValue=request.getProperty("identifier",{});
        if(!formatValue.isString()||!identifierValue.isString())
            return fail("Expected hosted effect identity");
        std::int32_t uniqueId=0;
        if(!parseHostedSignedId(request.getProperty("uniqueId",{}),uniqueId))
            return fail("Invalid hosted plugin ID");
        const auto format=formatValue.toString().toStdString();
        const auto identifier=identifierValue.toString().toStdString();
        if(!aion::validHostedPluginFormat(format)
            ||!aion::validHostedUtf8Text(identifier,1,aion::hostedIdentifierBytes))
            return fail("Invalid hosted plugin identity");
        if(!hostedEffect)return fail("Hosted effect owner is unavailable");
        aion::HostedPluginIdentity identity;
        juce::String reason;
        if(!hostedEffect->describe(format,identifier,uniqueId,identity,reason))
            return fail(reason.isNotEmpty()?reason:"Hosted effect unavailable");
        std::vector<std::uint8_t> stateBytes;
        bool applyState=false;
        if(const auto* fields=request.getDynamicObject()){
            if(fields->hasProperty("state")){
                const auto value=request.getProperty("state",{});
                if(!value.isString())return fail("Expected hosted effect state");
                if(!aion::decodeHostedStateBase64(value.toString().toStdString(),stateBytes))
                    return fail("Hosted effect state is invalid");
                applyState=!stateBytes.empty();
            }
        }
        if(!loadHostedEffectLocked(identity,stateBytes,applyState,false,reason))
            return fail(reason.isNotEmpty()?reason:"Hosted effect unavailable");
        result.setProperty("hostedEffect",hostedEffectSnapshot(false));
        result.setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
        return true;
    }
    return fail("Unsupported hosted effect action");
}
bool AionProcessor::readHostedEffect(const juce::ValueTree& state,
        aion::HostedEffectState& next,juce::String& reason){
    return parseHostedEffectStateTree(state,next,reason);
}
bool AionProcessor::readHostedEffectChain(const juce::ValueTree& state,
        aion::HostedEffectChainState& next,juce::String& reason){
    next={};
    unsigned count=0;
    for(const auto& child:state)if(child.hasType("HostedEffectChain"))++count;
    if(count==0)return true;
    if(count>1){reason="Project hosted effect chain appears more than once";return false;}
    return parseHostedEffectChainNode(state.getChildWithName("HostedEffectChain"),next,reason);
}
void AionProcessor::saveHostedEffect(juce::ValueTree& state){
    state.removeChild(state.getChildWithName("HostedEffectState"),nullptr);
    state.removeChild(state.getChildWithName("HostedEffectChain"),nullptr);
    if(hostedChainMode&&!hostedPlacements.empty()){
        state.appendChild(makeHostedEffectChainTree("HostedEffectChain",hostedChainStateLocked()),nullptr);
    }else{
        aion::HostedEffectState legacy{};
        if(const auto* target=hostedLegacyPlacementLocked()){
            legacy.plugin=target->state.plugin;
            legacy.state=target->state.state;
            legacy.bypass=target->state.bypass;
        }
        state.appendChild(makeHostedEffectStateTree(legacy),nullptr);
    }
}
juce::var AionProcessor::pluginLibrarySnapshot(){
    std::lock_guard guard(midiSettingsMutex);
    auto* root=new juce::DynamicObject();
    root->setProperty("version",static_cast<int>(aion::pluginLibraryStateVersion));
    root->setProperty("nextKey",pluginLibraryKeyString(pluginLibrary.nextKey));
    juce::Array<juce::var> entries;
    for(const auto& entry:pluginLibrary.entries){
        auto* item=new juce::DynamicObject();
        juce::var value(item);
        item->setProperty("key",static_cast<juce::int64>(entry.key));
        item->setProperty("reference",juce::String(entry.reference.text().data(),
            static_cast<int>(entry.reference.text().size())));
        item->setProperty("name",hostedString(entry.plugin.name));
        item->setProperty("format",hostedString(entry.plugin.format));
        item->setProperty("type",juce::String(entry.instrument?"instrument":"effect"));
        item->setProperty("instrument",entry.instrument);
        item->setProperty("identifier",hostedString(entry.plugin.identifier));
        item->setProperty("manufacturer",hostedString(entry.plugin.manufacturer));
        item->setProperty("pluginVersion",hostedString(entry.plugin.pluginVersion));
        item->setProperty("uniqueId",static_cast<juce::int64>(entry.plugin.uniqueId));
        item->setProperty("status",juce::String(aion::pluginLibraryStatusName(entry.status)));
        item->setProperty("error",hostedString(entry.error));
        bool activeEffect=false,allBypassed=true;
        int placementCount=0;
        if(!entry.instrument){
            for(const auto& placement:hostedPlacements){
                if(!aion::sameHostedPluginIdentity(placement.state.plugin,entry.plugin))continue;
                if(entry.key!=0&&placement.state.libraryKey!=0
                    &&placement.state.libraryKey!=entry.key)continue;
                activeEffect=true;++placementCount;
                if(!placement.state.bypass)allBypassed=false;
            }
        }
        item->setProperty("activeEffect",activeEffect);
        item->setProperty("effectBypassed",activeEffect&&allBypassed);
        item->setProperty("placementCount",placementCount);
        entries.add(value);
    }
    root->setProperty("entries",entries);
    root->setProperty("status",pluginLibraryStatus);
    return juce::var(root);
}
void AionProcessor::savePluginLibrary(juce::ValueTree& state){
    state.removeChild(state.getChildWithName("PluginLibrary"),nullptr);
    state.appendChild(makePluginLibraryStateTree(pluginLibrary),nullptr);
}
bool AionProcessor::readPluginLibrary(const juce::ValueTree& state,
        aion::PluginLibraryState& next,juce::String& reason){
    return parsePluginLibraryStateTree(state,next,reason);
}
bool AionProcessor::hostedInstrumentEnvelope(const juce::var& request,juce::String& error){
    const auto expiration=request.getProperty("expiresAt",{});
    if(!(expiration.isInt()||expiration.isInt64()||expiration.isDouble())){
        error="Missing command expiration";return false;
    }
    const double expiresAt=static_cast<double>(expiration);
    const double now=static_cast<double>(juce::Time::currentTimeMillis());
    if(!std::isfinite(expiresAt)||expiresAt<now||expiresAt>now+5000.0){
        error="Command expired; refresh state before retrying";return false;
    }
    const auto generation=request.getProperty("generation",{});
    if(!generation.isInt()||static_cast<int>(generation)<=0
        ||static_cast<int>(generation)!=static_cast<int>(engine.generation())){
        error="Audio generation changed";return false;
    }
    return true;
}
juce::File AionProcessor::pluginScanFoldersFile() const {
    // Honour the same isolated settings directory used by the Standalone
    // wrapper's test/profile runs so UI tests never touch user app data.
    const auto standaloneSettings=juce::SystemStats::getEnvironmentVariable(
        "AION_STANDALONE_SETTINGS_DIR",{});
    if(standaloneSettings.isNotEmpty()&&juce::File::isAbsolutePath(standaloneSettings))
        return juce::File(standaloneSettings).getChildFile("plugin-scan-folders.json");
    const auto recent=projectRecent.getFile();
    const auto parent=recent.getParentDirectory();
    if(parent==juce::File{}||parent.getFullPathName().isEmpty())
        return aion::ProjectRecentStore::defaultFile().getParentDirectory().getChildFile("plugin-scan-folders.json");
    return parent.getChildFile("plugin-scan-folders.json");
}
bool AionProcessor::loadPluginScanFolders(){
    pluginScanFolders.clear();
    const auto file=pluginScanFoldersFile();
    if(!file.existsAsFile())return true;
    if(file.getSize()<=0||file.getSize()>32768)return false;
    const auto parsed=juce::JSON::parse(file.loadFileAsString());
    if(!parsed.isArray())return false;
    const auto* array=parsed.getArray();
    if(!array||array->size()>32)return false;
    for(const auto& item:*array){
        if(!item.isString())return false;
        const auto text=item.toString();
        if(text.isEmpty()||text.getNumBytesAsUTF8()>1024)return false;
        juce::String key=pluginScanFolderKey(text);
        bool duplicate=false;
        for(const auto& existing:pluginScanFolders)
            if(pluginScanFolderKey(existing)==key){duplicate=true;break;}
        if(!duplicate)pluginScanFolders.push_back(text);
    }
    return true;
}
bool AionProcessor::savePluginScanFolders(juce::String& error) const {
    error={};
    const auto file=pluginScanFoldersFile();
    const auto parent=file.getParentDirectory();
    if(parent!=juce::File{}&&!parent.isDirectory()&&!parent.createDirectory()){
        error="Plugin scan folder settings directory is not writable";return false;
    }
    juce::Array<juce::var> array;
    for(const auto& folder:pluginScanFolders)array.add(folder);
    const auto text=juce::JSON::toString(juce::var(array),true);
    const auto injected=pluginScanFolderFailureInjection.exchange(0,std::memory_order_acq_rel);
    juce::TemporaryFile temporary(file);
    if(injected==static_cast<int>(PluginScanFolderInjectedFailure::write)
        ||!temporary.getFile().replaceWithText(text)){
        temporary.deleteTemporaryFile();
        error="Could not write plugin scan folder settings";return false;
    }
    juce::String cleanupFailures;
    if(!aion::publishSingleFileWithBackup(temporary,file,
            injected==static_cast<int>(PluginScanFolderInjectedFailure::backupCleanup),
            injected==static_cast<int>(PluginScanFolderInjectedFailure::publication),cleanupFailures)){
        temporary.deleteTemporaryFile();
        error="Could not publish plugin scan folder settings";return false;
    }
    if(cleanupFailures.isNotEmpty())
        error="Plugin scan folder settings saved; backup cleanup recovery required: could not remove staged backup file(s): "
            +cleanupFailures;
    return true;
}
juce::String AionProcessor::pluginScanFolderKey(const juce::String& path){
    std::filesystem::path input;
#if JUCE_WINDOWS
    input=std::filesystem::path(path.toWideCharPointer());
#else
    input=std::filesystem::path(path.toRawUTF8());
#endif
    std::error_code error;
    auto canonical=std::filesystem::weakly_canonical(input,error);
    if(error){error.clear();canonical=std::filesystem::absolute(input,error);}
    if(error)canonical=input.lexically_normal();
    auto text=canonical.string();
#if JUCE_WINDOWS
    for(auto& c:text)if(c>='A'&&c<='Z')c=static_cast<char>(c-'A'+'a');
#endif
    return juce::String::fromUTF8(text.data(),static_cast<int>(text.size()));
}
bool AionProcessor::addPluginScanFolder(const juce::String& path,juce::String& error){
    std::lock_guard guard(midiSettingsMutex);
    error={};
    const auto trimmed=path.trim();
    if(trimmed.isEmpty()||trimmed.getNumBytesAsUTF8()>1024){
        error="Invalid plugin scan folder path";return false;
    }
    const juce::File file(trimmed);
    if(!file.exists()||!file.isDirectory()){
        error="Plugin scan folder does not exist: "+trimmed;return false;
    }
    const auto full=file.getFullPathName();
    const auto key=pluginScanFolderKey(full);
    for(const auto& existing:pluginScanFolders)
        if(pluginScanFolderKey(existing)==key){
            error="Plugin scan folder already exists: "+full;return false;
        }
    if(pluginScanFolders.size()>=32){
        error="At most 32 plugin scan folders are supported";return false;
    }
    pluginScanFolders.push_back(full);
    if(!savePluginScanFolders(error)){
        pluginScanFolders.pop_back();return false;
    }
    return true;
}
bool AionProcessor::removePluginScanFolder(const juce::String& path,juce::String& error){
    std::lock_guard guard(midiSettingsMutex);
    error={};
    const auto trimmed=path.trim();
    if(trimmed.isEmpty()){error="Expected plugin scan folder path";return false;}
    const auto key=pluginScanFolderKey(trimmed);
    for(auto it=pluginScanFolders.begin();it!=pluginScanFolders.end();++it){
        if(pluginScanFolderKey(*it)!=key)continue;
        const auto removed=*it;
        pluginScanFolders.erase(it);
        if(!savePluginScanFolders(error)){
            pluginScanFolders.push_back(removed);return false;
        }
        return true;
    }
    error="Unknown plugin scan folder: "+trimmed;return false;
}
bool AionProcessor::startPluginScan(const juce::StringArray& paths){
    std::lock_guard guard(midiSettingsMutex);
    if(pluginScanJob&&!pluginScanJob->finished.load(std::memory_order_acquire)){
        pluginScanStatus="A plugin scan is already running";return false;
    }
    if(pluginScanJob){
        if(pluginScanJob->thread.joinable())pluginScanJob->thread.join();
        pluginScanJob.reset();
    }
    juce::StringArray scanPaths=paths;
    if(scanPaths.isEmpty())for(const auto& folder:pluginScanFolders)scanPaths.add(folder);
    auto job=std::make_unique<PluginScanJob>();
    job->serial=++pluginScanSerial;
    pluginScanActive=true;
    pluginScanLastResults.clear();
    pluginScanLastTruncated=false;pluginScanLastError={};
    pluginScanStatus=scanPaths.isEmpty()?juce::String("Scanning default VST3/LV2 plugin locations...")
        :juce::String("Scanning ")+juce::String(scanPaths.size())+" plugin folder"+(scanPaths.size()==1?"...":"s...");
    auto* raw=job.get();
    try{
        job->thread=std::thread([raw,scanPaths]{
            juce::Array<juce::var> plugins;bool truncated=false;juce::String error;
            bool ok=false;bool failed=false;
            try{
                auto worker=std::make_unique<aion::HostedInstrumentHost>();
                ok=worker->discover(scanPaths,plugins,truncated,error,&raw->cancel,30000.0);
            }catch(...){failed=true;error="Hosted plugin discovery failed";}
            try{
                std::lock_guard lock(raw->mutex);
                raw->plugins=plugins;raw->truncated=truncated;raw->error=error;
                raw->cancelled=raw->cancel.load(std::memory_order_acquire);
                if(raw->cancelled)raw->status="Scan cancelled";
                else if(failed||!ok)raw->status="Scan failed: "+(error.isNotEmpty()?error:juce::String("Hosted plugin discovery failed"));
                else raw->status="Scan complete: "+juce::String(plugins.size())+" plugin"+(plugins.size()==1?"":"s")+" discovered"+(truncated?" (truncated)":"");
                if(ok&&!failed&&!raw->cancelled&&error.isNotEmpty())raw->status+=" ("+error+")";
            }catch(...){
                std::lock_guard lock(raw->mutex);
                raw->plugins.clear();raw->truncated=false;raw->cancelled=false;
                raw->error="Hosted plugin discovery failed";
                raw->status="Scan failed: Hosted plugin discovery failed";
            }
            raw->finished.store(true,std::memory_order_release);
        });
    }catch(...){
        pluginScanActive=false;pluginScanStatus="Scan failed: could not start discovery worker";
        return false;
    }
    pluginScanJob=std::move(job);
    return true;
}
void AionProcessor::stopPluginScanThread(){
    if(!pluginScanJob)return;
    pluginScanJob->cancel.store(true,std::memory_order_release);
    if(pluginScanJob->thread.joinable())pluginScanJob->thread.join();
    pluginScanJob.reset();
    pluginScanActive=false;
}
void AionProcessor::servicePluginScan(){
    std::lock_guard guard(midiSettingsMutex);
    if(!pluginScanJob)return;
    if(!pluginScanJob->finished.load(std::memory_order_acquire))return;
    if(pluginScanJob->thread.joinable())pluginScanJob->thread.join();
    auto job=std::move(pluginScanJob);
    pluginScanActive=false;
    pluginScanCompletedSerial=job->serial;
    juce::Array<juce::var> plugins;
    bool truncated=false,cancelled=false;
    juce::String error,status;
    {
        std::lock_guard lock(job->mutex);
        plugins=job->plugins;truncated=job->truncated;cancelled=job->cancelled;error=job->error;status=job->status;
    }
    pluginScanLastResults=plugins;
    pluginScanLastTruncated=truncated;
    pluginScanLastError=error;
    pluginScanStatus=status;
    if(cancelled){
        pluginLibraryStatus="Plugin scan cancelled";return;
    }
    if(status.startsWith("Scan failed:")){
        pluginLibraryStatus=status;return;
    }
    auto next=pluginLibrary;
    for(auto& entry:next.entries){
        bool found=false,typeMismatch=false;
        const auto format=hostedString(entry.plugin.format);
        const auto identifier=hostedString(entry.plugin.identifier);
        for(const auto& candidate:plugins){
            if(candidate.getProperty("format",{}).toString()!=format
                ||candidate.getProperty("identifier",{}).toString()!=identifier
                ||candidate.getProperty("uniqueId",{}).isVoid())continue;
            std::int32_t candidateId=0;
            if(!parseHostedSignedId(candidate.getProperty("uniqueId",{}),candidateId)
                ||candidateId!=entry.plugin.uniqueId)continue;
            found=true;
            const bool instrument=static_cast<bool>(candidate.getProperty("isInstrument",{}));
            if(instrument!=entry.instrument)typeMismatch=true;
            break;
        }
        if(found&&!typeMismatch){entry.status=aion::PluginLibraryStatus::ready;entry.error.clear();}
        else if(found&&typeMismatch){entry.status=aion::PluginLibraryStatus::failed;entry.error="Plugin type changed";}
        else{entry.status=aion::PluginLibraryStatus::missing;entry.error="Plugin not found in scan";}
    }
    if(aion::validPluginLibraryState(next))pluginLibrary=std::move(next);
    if(hostedInstrument){
        for(const auto& plugin:plugins){
            aion::HostedPluginIdentity identity;
            identity.format=plugin.getProperty("format",{}).toString().toStdString();
            identity.identifier=plugin.getProperty("identifier",{}).toString().toStdString();
            identity.name=plugin.getProperty("name",{}).toString().toStdString();
            identity.manufacturer=plugin.getProperty("manufacturer",{}).toString().toStdString();
            identity.pluginVersion=plugin.getProperty("version",{}).toString().toStdString();
            std::int32_t uniqueId=0;
            if(!parseHostedSignedId(plugin.getProperty("uniqueId",{}),uniqueId))continue;
            identity.uniqueId=uniqueId;
            const auto sourcePath=plugin.getProperty("sourcePath",{}).toString();
            if(!aion::validHostedPluginIdentity(identity)||sourcePath.isEmpty())continue;
            const bool instrument=static_cast<bool>(plugin.getProperty("isInstrument",{}));
            hostedInstrument->rememberVerifiedSource(identity,sourcePath,instrument);
        }
    }
    pluginLibraryStatus=status;
}
juce::var AionProcessor::pluginScanStateValue() const {
    auto* state=new juce::DynamicObject();
    state->setProperty("active",pluginScanActive);
    state->setProperty("status",pluginScanStatus);
    state->setProperty("serial",static_cast<juce::int64>(pluginScanSerial));
    state->setProperty("completedSerial",static_cast<juce::int64>(pluginScanCompletedSerial));
    state->setProperty("truncated",pluginScanLastTruncated);
    state->setProperty("error",pluginScanLastError);
    state->setProperty("chooserOpen",pluginScanChooserOpen);
    state->setProperty("chooserStatus",pluginScanChooserStatus);
    return juce::var(state);
}
bool AionProcessor::pluginLibraryRequest(const juce::var& request,juce::DynamicObject& result){
    const auto fail=[&](const juce::String& message){result.setProperty("error",message);return false;};
    const auto action=request.getProperty("action",{}).toString();
    std::lock_guard guard(midiSettingsMutex);
    servicePluginScan();
    if(action=="get"||action=="list"){
        result.setProperty("pluginLibrary",pluginLibrarySnapshot());
        return true;
    }
    const auto foldersValue=[&](){
        juce::Array<juce::var> array;
        for(const auto& folder:pluginScanFolders)array.add(folder);
        return juce::var(array);
    };
    if(action=="getPaths"||action=="paths"||action=="scanState"||action=="scanResult"){
        result.setProperty("folders",foldersValue());
        result.setProperty("scanState",pluginScanStateValue());
        if(action=="scanResult"){
            result.setProperty("plugins",pluginScanLastResults);
            result.setProperty("truncated",pluginScanLastTruncated);
            result.setProperty("error",pluginScanLastError);
            result.setProperty("status",pluginScanStatus);
            result.setProperty("completedSerial",static_cast<juce::int64>(pluginScanCompletedSerial));
        }
        return true;
    }
    if(action=="scanFolders"){
        servicePluginScan();
        if(!startPluginScan({}))return fail(pluginScanStatus);
        result.setProperty("scanning",true);
        result.setProperty("scanState",pluginScanStateValue());
        return true;
    }
    if(action=="cancelScan"){
        if(pluginScanJob)pluginScanJob->cancel.store(true,std::memory_order_release);
        if(pluginScanActive)pluginScanStatus="Cancelling plugin scan...";
        result.setProperty("scanState",pluginScanStateValue());
        return true;
    }
    if(action=="addPath"){
        const auto value=request.getProperty("path",{});
        if(!value.isString())return fail("Expected plugin scan folder path");
        juce::String error;
        if(!addPluginScanFolder(value.toString(),error))return fail(error);
        if(error.isNotEmpty())result.setProperty("warning",error);
        result.setProperty("folders",foldersValue());
        result.setProperty("scanState",pluginScanStateValue());
        return true;
    }
    if(action=="removePath"){
        const auto value=request.getProperty("path",{});
        if(!value.isString())return fail("Expected plugin scan folder path");
        juce::String error;
        if(!removePluginScanFolder(value.toString(),error))return fail(error);
        if(error.isNotEmpty())result.setProperty("warning",error);
        result.setProperty("folders",foldersValue());
        result.setProperty("scanState",pluginScanStateValue());
        return true;
    }
    if(action=="browsePath"){
        if(pluginScanChooserOpen)return fail("A plugin folder chooser is already open");
        pluginScanChooserStatus={};
        pluginScanChooser=std::make_unique<juce::FileChooser>("Choose a VST3/LV2 plugin folder",
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory));
        pluginScanChooserOpen=true;
        auto alive=pluginScanChooserAlive;
        pluginScanChooser->launchAsync(juce::FileBrowserComponent::openMode
                |juce::FileBrowserComponent::canSelectDirectories,
            [this,alive](const juce::FileChooser& chooser){
                if(!alive||!alive->load(std::memory_order_acquire))return;
                const auto resultFile=chooser.getResult();
                pluginScanChooserOpen=false;
                if(resultFile==juce::File{}){
                    pluginScanChooserStatus="Folder selection cancelled";return;
                }
                juce::String error;
                if(addPluginScanFolder(resultFile.getFullPathName(),error))
                    pluginScanChooserStatus="Added plugin folder: "+resultFile.getFullPathName()
                        +(error.isNotEmpty()?"; "+error:juce::String());
                else pluginScanChooserStatus=error;
            });
        result.setProperty("chooserOpen",true);
        result.setProperty("scanState",pluginScanStateValue());
        return true;
    }
    if(!hostedInstrument)return fail("Hosted instrument owner is unavailable");
    juce::String envelopeError;
    if(!hostedInstrumentEnvelope(request,envelopeError))return fail(envelopeError);
    const auto envelopeGeneration=static_cast<int>(engine.generation());
    if(action=="scan"){
        juce::StringArray paths;
        const auto value=request.getProperty("paths",{});
        if(!value.isVoid()){
            if(!value.isArray())return fail("Expected hosted discovery paths");
            const auto* array=value.getArray();
            if(!array||array->size()>8)return fail("Expected at most eight hosted discovery paths");
            for(const auto& item:*array){
                if(!item.isString()||item.toString().isEmpty()
                    ||item.toString().getNumBytesAsUTF8()>1024)
                    return fail("Invalid hosted discovery path");
                paths.add(item.toString());
            }
        }
        const auto asyncValue=request.getProperty("async",{});
        if(!asyncValue.isVoid()){
            if(!asyncValue.isBool())return fail("Expected async scan flag");
            if(static_cast<bool>(asyncValue)){
                servicePluginScan();
                if(!startPluginScan(paths))return fail(pluginScanStatus);
                result.setProperty("scanning",true);
                result.setProperty("scanState",pluginScanStateValue());
                return true;
            }
        }
        juce::Array<juce::var> plugins;
        bool truncated=false;
        juce::String error;
        if(!hostedInstrument->discover(paths,plugins,truncated,error))
            return fail(error.isNotEmpty()?error:"Hosted plugin discovery failed");
        for(const auto& plugin:plugins){
            const auto sourcePath=plugin.getProperty("sourcePath",{}).toString();
            if(sourcePath.isEmpty())continue;
            aion::HostedPluginIdentity identity;
            identity.format=plugin.getProperty("format",{}).toString().toStdString();
            identity.identifier=plugin.getProperty("identifier",{}).toString().toStdString();
            identity.name=plugin.getProperty("name",{}).toString().toStdString();
            identity.manufacturer=plugin.getProperty("manufacturer",{}).toString().toStdString();
            identity.pluginVersion=plugin.getProperty("version",{}).toString().toStdString();
            std::int32_t uniqueId=0;
            if(!parseHostedSignedId(plugin.getProperty("uniqueId",{}),uniqueId))continue;
            identity.uniqueId=uniqueId;
            if(aion::validHostedPluginIdentity(identity))
                hostedInstrument->rememberVerifiedSource(identity,sourcePath,
                    static_cast<bool>(plugin.getProperty("isInstrument",{})));
        }
        auto next=pluginLibrary;
        for(auto& entry:next.entries){
            bool found=false,typeMismatch=false;
            const auto format=hostedString(entry.plugin.format);
            const auto identifier=hostedString(entry.plugin.identifier);
            for(const auto& candidate:plugins){
                if(candidate.getProperty("format",{}).toString()!=format
                    ||candidate.getProperty("identifier",{}).toString()!=identifier
                    ||candidate.getProperty("uniqueId",{}).isVoid())continue;
                std::int32_t candidateId=0;
                if(!parseHostedSignedId(candidate.getProperty("uniqueId",{}),candidateId)
                    ||candidateId!=entry.plugin.uniqueId)continue;
                found=true;
                const bool instrument=static_cast<bool>(candidate.getProperty("isInstrument",{}));
                if(instrument!=entry.instrument)typeMismatch=true;
                break;
            }
            if(found&&!typeMismatch){
                entry.status=aion::PluginLibraryStatus::ready;entry.error.clear();
            }else if(found&&typeMismatch){
                entry.status=aion::PluginLibraryStatus::failed;
                entry.error="Plugin type changed";
            }else{
                entry.status=aion::PluginLibraryStatus::missing;
                entry.error="Plugin not found in scan";
            }
        }
        if(!aion::validPluginLibraryState(next))return fail("Plugin library state is invalid");
        pluginLibrary=std::move(next);
        pluginLibraryStatus=juce::String("Scan complete: ")+juce::String(plugins.size())
            +" plugin(s) discovered"+(truncated?" (truncated)":"");
        result.setProperty("plugins",plugins);
        result.setProperty("truncated",truncated);
        result.setProperty("pluginLibrary",pluginLibrarySnapshot());
        return true;
    }
    if(action=="add"){
        const auto referenceValue=request.getProperty("reference",{});
        if(!referenceValue.isString())return fail("Expected plugin reference");
        const auto referenceText=referenceValue.toString().toStdString();
        aion::plugin_chain::Alias alias;
        if(!aion::plugin_chain::parseAlias(referenceText,alias))
            return fail("Invalid plugin reference");
        if(!aion::pluginLibraryReferenceAvailable(pluginLibrary,alias))
            return fail("Plugin reference already exists");
        if(pluginLibrary.entries.size()>=aion::pluginLibraryCapacity)
            return fail("Plugin library is full");
        const auto formatValue=request.getProperty("format",{});
        const auto identifierValue=request.getProperty("identifier",{});
        if(!formatValue.isString()||!identifierValue.isString())
            return fail("Expected hosted plugin identity");
        std::int32_t uniqueId=0;
        if(!parseHostedSignedId(request.getProperty("uniqueId",{}),uniqueId))
            return fail("Invalid hosted plugin ID");
        const auto format=formatValue.toString().toStdString();
        const auto identifier=identifierValue.toString().toStdString();
        if(!aion::validHostedPluginFormat(format)
            ||!aion::validHostedUtf8Text(identifier,1,aion::hostedIdentifierBytes))
            return fail("Invalid hosted plugin identity");
        aion::HostedPluginIdentity identity;
        bool instrument=false;
        juce::String reason;
        if(!hostedInstrument->inspect(format,identifier,uniqueId,identity,instrument,reason)){
            if(!hostedEffect||!hostedEffect->inspect(format,identifier,uniqueId,identity,instrument,reason))
                return fail(reason.isNotEmpty()?reason:"Hosted plugin unavailable");
        }
        if(!aion::validHostedPluginIdentity(identity))
            return fail("Hosted plugin identity is invalid");
        if(aion::pluginLibraryIdentityPresent(pluginLibrary,identity))
            return fail("Plugin is already in the library");
        if(pluginLibrary.nextKey==0
            ||pluginLibrary.nextKey==std::numeric_limits<std::uint64_t>::max())
            return fail("Plugin library key space is exhausted");
        aion::PluginLibraryEntry entry;
        entry.key=pluginLibrary.nextKey;
        entry.reference=alias;
        entry.plugin=identity;
        entry.instrument=instrument;
        entry.status=aion::PluginLibraryStatus::ready;
        auto next=pluginLibrary;
        next.entries.push_back(entry);
        ++next.nextKey;
        if(!aion::validPluginLibraryState(next))return fail("Plugin library state is invalid");
        pluginLibrary=std::move(next);
        pluginLibraryStatus="Plugin added";
        result.setProperty("key",static_cast<juce::int64>(entry.key));
        result.setProperty("reference",juce::String(entry.reference.text().data(),
            static_cast<int>(entry.reference.text().size())));
        result.setProperty("pluginLibrary",pluginLibrarySnapshot());
        return true;
    }
    if(action=="rename"){
        std::uint64_t key=0;
        if(!mixerUnsigned(request.getProperty("key",{}),std::numeric_limits<std::uint64_t>::max(),key)
            ||key==0)return fail("Invalid plugin key");
        const auto referenceValue=request.getProperty("reference",{});
        if(!referenceValue.isString())return fail("Expected plugin reference");
        const auto referenceText=referenceValue.toString().toStdString();
        aion::plugin_chain::Alias alias;
        if(!aion::plugin_chain::parseAlias(referenceText,alias))
            return fail("Invalid plugin reference");
        auto* entry=aion::findPluginLibraryEntry(pluginLibrary,key);
        if(!entry)return fail("Unknown plugin key");
        if(!aion::pluginLibraryReferenceAvailable(pluginLibrary,alias,key))
            return fail("Plugin reference already exists");
        entry->reference=alias;
        for(auto& placement:hostedPlacements)
            if(placement.state.libraryKey==key)placement.state.reference=alias;
        pluginLibraryStatus="Plugin renamed";
        result.setProperty("key",static_cast<juce::int64>(key));
        result.setProperty("reference",juce::String(alias.text().data(),
            static_cast<int>(alias.text().size())));
        result.setProperty("pluginLibrary",pluginLibrarySnapshot());
        result.setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
        return true;
    }
    if(action=="remove"){
        std::uint64_t key=0;
        if(!mixerUnsigned(request.getProperty("key",{}),std::numeric_limits<std::uint64_t>::max(),key)
            ||key==0)return fail("Invalid plugin key");
        bool removed=false;
        for(auto it=pluginLibrary.entries.begin();it!=pluginLibrary.entries.end();++it){
            if(it->key!=key)continue;
            pluginLibrary.entries.erase(it);
            removed=true;
            break;
        }
        if(!removed)return fail("Unknown plugin key");
        pluginLibraryStatus="Plugin removed";
        result.setProperty("key",static_cast<juce::int64>(key));
        result.setProperty("pluginLibrary",pluginLibrarySnapshot());
        return true;
    }
    if(action=="open"){
        std::uint64_t key=0;
        if(!mixerUnsigned(request.getProperty("key",{}),std::numeric_limits<std::uint64_t>::max(),key)
            ||key==0)return fail("Invalid plugin key");
        auto* entry=aion::findPluginLibraryEntry(pluginLibrary,key);
        if(!entry)return fail("Unknown plugin key");
        if(!entry->instrument){
            juce::String effectError;
            if(hostedInstrument&&hostedEffect){
                const auto sourcePath=hostedInstrument->verifiedSourcePath(entry->plugin.format,
                    entry->plugin.identifier,entry->plugin.uniqueId);
                if(sourcePath.isNotEmpty())hostedEffect->rememberVerifiedSource(entry->plugin,sourcePath);
            }
            const bool append=hostedChainMode||hostedPlacements.size()>1;
            if(!append){
                if(!loadHostedEffectLocked(entry->plugin,{},false,false,effectError)){
                    const auto error=effectError.isNotEmpty()?effectError:juce::String("Hosted effect unavailable");
                    entry->status=aion::PluginLibraryStatus::failed;
                    const auto errorBytes=error.toStdString();
                    entry->error=errorBytes.size()<=aion::pluginLibraryErrorBytes
                        &&aion::validHostedUtf8Text(errorBytes,0,aion::pluginLibraryErrorBytes)
                        ?errorBytes:std::string("Hosted effect unavailable");
                    pluginLibraryStatus=error;
                    result.setProperty("error",pluginLibraryStatus);
                    return false;
                }
            }else{
                HostedChainStage stage;
                std::array<bool,aion::HostedEffectChainHost::maxSlots> usedSlots{};
                for(const auto& placement:hostedPlacements)
                    if(placement.slot>=0&&placement.slot<static_cast<int>(aion::HostedEffectChainHost::maxSlots))
                        usedSlots[static_cast<std::size_t>(placement.slot)]=true;
                int freeSlot=-1;
                for(int slot=0;slot<static_cast<int>(aion::HostedEffectChainHost::maxSlots);++slot)
                    if(!usedSlots[static_cast<std::size_t>(slot)]){freeSlot=slot;break;}
                if(freeSlot<0)return fail("Hosted chain slot capacity is exhausted");
                if(hostedNextPlacementId==0
                    ||hostedNextPlacementId==std::numeric_limits<std::uint64_t>::max())
                    return fail("Hosted placement IDs are exhausted");
                for(const auto& placement:hostedPlacements){
                    stage.placements.push_back(placement);
                    stage.runtimes.emplace_back();
                    stage.replaceRuntime.push_back(false);
                }
                const double rate=engine.sampleRate()>0.0?engine.sampleRate():48000.0;
                std::vector<std::uint8_t> captured;
                juce::String createError;
                auto runtime=hostedEffect->createRuntime(entry->plugin,{},false,rate,&captured,createError);
                if(!runtime){
                    const auto error=createError.isNotEmpty()?createError:juce::String("Hosted effect unavailable");
                    entry->status=aion::PluginLibraryStatus::failed;
                    const auto errorBytes=error.toStdString();
                    entry->error=errorBytes.size()<=aion::pluginLibraryErrorBytes
                        &&aion::validHostedUtf8Text(errorBytes,0,aion::pluginLibraryErrorBytes)
                        ?errorBytes:std::string("Hosted effect unavailable");
                    pluginLibraryStatus=error;
                    result.setProperty("error",pluginLibraryStatus);
                    return false;
                }
                HostedPlacementRecord record;
                record.state.placementId=hostedNextPlacementId;
                record.state.libraryKey=entry->key;
                record.state.reference=entry->reference;
                record.state.plugin=entry->plugin;
                record.state.state=std::move(captured);
                record.state.bypass=false;
                record.slot=freeSlot;
                stage.placements.push_back(std::move(record));
                stage.runtimes.push_back(std::move(runtime));
                stage.replaceRuntime.push_back(true);
                stage.order={};
                for(std::size_t i=0;i<mixerSettings.input.order.size;++i)
                    stage.order.steps[stage.order.size++]=mixerSettings.input.order.steps[i];
                aion::InputChainStep hostedStep;
                hostedStep.hosted=true;hostedStep.hostSlot=static_cast<std::uint8_t>(freeSlot);
                stage.order.steps[stage.order.size++]=hostedStep;
                stage.nextPlacementId=hostedNextPlacementId+1;
                stage.legacyMode=false;
                stage.legacyViewId=hostedLegacyViewId?hostedLegacyViewId:hostedNextPlacementId;
                aion::MixerSettings nextMixer=mixerSettings;
                if(!commitHostedChainStageLocked(stage,nextMixer,effectError)){
                    const auto error=effectError.isNotEmpty()?effectError:juce::String("Hosted effect unavailable");
                    pluginLibraryStatus=error;
                    result.setProperty("error",pluginLibraryStatus);
                    return false;
                }
            }
            entry->status=aion::PluginLibraryStatus::ready;
            entry->error.clear();
            pluginLibraryStatus=juce::String("Opened ")+juce::String(entry->reference.text().data(),
                static_cast<int>(entry->reference.text().size()))+" into INPUT 0 effects";
            result.setProperty("hostedEffect",hostedEffectSnapshot(false));
            result.setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
            result.setProperty("key",static_cast<juce::int64>(entry->key));
            result.setProperty("pluginLibrary",pluginLibrarySnapshot());
            return true;
        }
        auto* fields=new juce::DynamicObject();
        juce::var loadRequest(fields);
        fields->setProperty("operation","hostedInstrument");
        fields->setProperty("action","load");
        fields->setProperty("format",hostedString(entry->plugin.format));
        fields->setProperty("identifier",hostedString(entry->plugin.identifier));
        fields->setProperty("uniqueId",static_cast<juce::int64>(entry->plugin.uniqueId));
        fields->setProperty("generation",envelopeGeneration);
        fields->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        juce::DynamicObject loadResultObject;
        if(!hostedInstrumentRequest(loadRequest,loadResultObject)){
            const auto error=loadResultObject.getProperty("error").toString();
            entry->status=aion::PluginLibraryStatus::failed;
            const auto errorBytes=error.toStdString();
            entry->error=errorBytes.size()<=aion::pluginLibraryErrorBytes
                &&aion::validHostedUtf8Text(errorBytes,0,aion::pluginLibraryErrorBytes)
                ?errorBytes:std::string("Hosted instrument unavailable");
            pluginLibraryStatus=error.isNotEmpty()?error:juce::String("Hosted instrument unavailable");
            result.setProperty("error",pluginLibraryStatus);
            return false;
        }
        entry->status=aion::PluginLibraryStatus::ready;
        entry->error.clear();
        pluginLibraryStatus=juce::String("Opened ")+juce::String(entry->reference.text().data(),
            static_cast<int>(entry->reference.text().size()));
        result.setProperty("hostedInstrument",loadResultObject.getProperty("hostedInstrument"));
        result.setProperty("key",static_cast<juce::int64>(entry->key));
        result.setProperty("pluginLibrary",pluginLibrarySnapshot());
        return true;
    }
    if(action=="bypass"){
        std::uint64_t key=0;
        if(!mixerUnsigned(request.getProperty("key",{}),std::numeric_limits<std::uint64_t>::max(),key)
            ||key==0)return fail("Invalid plugin key");
        auto* entry=aion::findPluginLibraryEntry(pluginLibrary,key);
        if(!entry)return fail("Unknown plugin key");
        if(entry->instrument)return fail("Not a hosted effect");
        std::uint64_t placementFilter=0;
        const auto placementValue=request.getProperty("placementId",{});
        if(!placementValue.isVoid()){
            if(!mixerUnsigned(placementValue,std::numeric_limits<std::uint64_t>::max(),placementFilter)
                ||placementFilter==0)return fail("Invalid hosted placement ID");
        }
        std::vector<HostedPlacementRecord*> targets;
        for(auto& placement:hostedPlacements){
            if(!aion::sameHostedPluginIdentity(placement.state.plugin,entry->plugin))continue;
            if(placement.state.libraryKey!=0&&entry->key!=0
                &&placement.state.libraryKey!=entry->key)continue;
            if(placementFilter&&placement.state.placementId!=placementFilter)continue;
            targets.push_back(&placement);
        }
        if(targets.empty())return fail("Hosted effect is not loaded for this key");
        const auto value=request.getProperty("bypass",{});
        if(!value.isBool())return fail("Expected hosted effect bypass flag");
        const bool bypass=static_cast<bool>(value);
        for(auto* placement:targets){
            placement->state.bypass=bypass;
            if(placement->slot>=0&&hostedEffect)
                hostedEffect->setSlotBypassTarget(static_cast<std::size_t>(placement->slot),bypass);
        }
        pluginLibraryStatus=bypass?"Hosted effect bypassed":"Hosted effect enabled";
        result.setProperty("key",static_cast<juce::int64>(key));
        result.setProperty("hostedEffect",hostedEffectSnapshot(false));
        result.setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
        result.setProperty("pluginLibrary",pluginLibrarySnapshot());
        return true;
    }
    if(action=="unload"){
        const auto keyValue=request.getProperty("key",{});
        const bool hasKey=!keyValue.isVoid();
        std::uint64_t unloadKey=0;
        if(hasKey){
            if(!mixerUnsigned(keyValue,std::numeric_limits<std::uint64_t>::max(),unloadKey)
                ||unloadKey==0)return fail("Invalid plugin key");
            auto* entry=aion::findPluginLibraryEntry(pluginLibrary,unloadKey);
            if(!entry)return fail("Unknown plugin key");
            if(entry->instrument)return fail("Not a hosted effect");
            std::uint64_t placementFilter=0;
            const auto placementValue=request.getProperty("placementId",{});
            if(!placementValue.isVoid()){
                if(!mixerUnsigned(placementValue,std::numeric_limits<std::uint64_t>::max(),placementFilter)
                    ||placementFilter==0)return fail("Invalid hosted placement ID");
            }
            std::vector<std::uint64_t> removeIds;
            for(const auto& placement:hostedPlacements){
                if(!aion::sameHostedPluginIdentity(placement.state.plugin,entry->plugin))continue;
                if(placement.state.libraryKey!=0&&entry->key!=0
                    &&placement.state.libraryKey!=entry->key)continue;
                if(placementFilter&&placement.state.placementId!=placementFilter)continue;
                removeIds.push_back(placement.state.placementId);
            }
            if(removeIds.empty())return fail("Hosted effect is not loaded for this key");
            if(removeIds.size()==hostedPlacements.size()){
                juce::String unloadError;
                if(!unloadHostedEffectLocked(unloadError))
                    return fail(unloadError.isNotEmpty()?unloadError:juce::String("Hosted effect unload failed"));
            }else{
                HostedChainStage stage;
                stage.nextPlacementId=hostedNextPlacementId;
                stage.legacyMode=!hostedChainMode;
                stage.legacyViewId=hostedLegacyViewId;
                for(const auto& placement:hostedPlacements){
                    if(std::find(removeIds.begin(),removeIds.end(),placement.state.placementId)!=removeIds.end())continue;
                    stage.placements.push_back(placement);
                    stage.runtimes.emplace_back();
                    stage.replaceRuntime.push_back(false);
                }
                stage.order={};
                for(std::size_t i=0;i<mixerSettings.input.order.size;++i){
                    const auto& step=mixerSettings.input.order.steps[i];
                    if(step.hosted){
                        bool kept=false;
                        for(const auto& placement:stage.placements)
                            if(placement.slot==static_cast<int>(step.hostSlot)){kept=true;break;}
                        if(!kept)continue;
                    }
                    stage.order.steps[stage.order.size++]=step;
                }
                if(stage.legacyViewId&&std::find(removeIds.begin(),removeIds.end(),stage.legacyViewId)!=removeIds.end())
                    stage.legacyViewId=stage.placements.size()==1?stage.placements[0].state.placementId:0;
                aion::MixerSettings nextMixer=mixerSettings;
                juce::String reason;
                if(!commitHostedChainStageLocked(stage,nextMixer,reason))
                    return fail(reason.isNotEmpty()?reason:"Hosted effect unload failed");
            }
        }else{
            if(hostedPlacements.empty())return fail("No hosted effect loaded");
            juce::String unloadError;
            if(!unloadHostedEffectLocked(unloadError))
                return fail(unloadError.isNotEmpty()?unloadError:juce::String("Hosted effect unload failed"));
        }
        pluginLibraryStatus="Hosted effect unloaded";
        result.setProperty("hostedEffect",hostedEffectSnapshot(false));
        result.setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
        result.setProperty("pluginLibrary",pluginLibrarySnapshot());
        if(hasKey)result.setProperty("key",static_cast<juce::int64>(unloadKey));
        return true;
    }
    return fail("Unsupported plugin library action");
}
