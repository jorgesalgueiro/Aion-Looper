// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
#include "core/MusicalPresetCatalog.h"
#include <charconv>
#include <cmath>
namespace {
juce::String chainText(const aion::SignalChain& c){return juce::String::fromUTF8(c.codes.data(),c.size);}
}
void AionProcessor::saveChains(juce::ValueTree& state){
    std::lock_guard guard(midiSettingsMutex);
    juce::ValueTree bank("LoopSignalChains");bank.setProperty("version",1,nullptr);
    for(unsigned i=0;i<chainSettings.size();++i){juce::ValueTree t("Chain");t.setProperty("track",static_cast<int>(i),nullptr);t.setProperty("order",chainText(chainSettings[i]),nullptr);bank.appendChild(t,nullptr);}
    state.removeChild(state.getChildWithName("LoopSignalChains"),nullptr);state.appendChild(bank,nullptr);
}
bool AionProcessor::readChains(const juce::ValueTree& state,ChainBank& bank,std::uint32_t customLetters){
    bank={};const auto stored=state.getChildWithName("LoopSignalChains");if(!stored.isValid())return true;
    unsigned count=0;for(const auto& child:state)if(child.hasType("LoopSignalChains"))++count;
    if(count!=1||stored.getProperty("version").toString()!="1"||stored.getNumChildren()!=static_cast<int>(bank.size()))return false;
    std::array<bool,aion::LoopBank::trackCount> seen{};
    for(const auto& child:stored){
        if(!child.hasType("Chain"))return false;
        const auto str=child.getProperty("track").toString().toStdString();unsigned id=0;
        const auto [end,error]=std::from_chars(str.data(),str.data()+str.size(),id);
        if(error!=std::errc{}||end!=str.data()+str.size()||id>=bank.size()||seen[id])return false;
        seen[id]=true;
        const auto order=child.getProperty("order");if(!order.isString())return false;
        const auto text=order.toString().toStdString();
        if(text.empty()||text.size()>aion::SignalChain::capacity)return false;
        // A registered file-defined letter is legitimate routing; the restored
        // registry supplies that mask before the chains are validated.
        const auto next=aion::normalizedSignalChain(text,customLetters);
        if(next.text()!=text)return false; // Persisted state is canonical, never silently repaired.
        bank[id]=next;
    }
    return true;
}
void AionProcessor::serviceChains(){
    std::lock_guard guard(midiSettingsMutex);
    if(latest.generation!=engine.generation())return;
    for(unsigned i=0;i<chainSettings.size();++i){
        if(chainPending[i]){
            if(latest.lastRequestId>=chainPending[i]){chainSettings[i]=latest.tracks[i].signalChain;chainPending[i]=0;chainClearing[i]=false;}
        }else chainSettings[i]=latest.tracks[i].signalChain;
    }
}
void AionProcessor::chainCleared(unsigned track,bool all,std::uint32_t request){
    std::lock_guard guard(midiSettingsMutex);
    for(unsigned i=0;i<chainSettings.size();++i)if(all||i==track){chainSettings[i]={};chainPending[i]=request;chainClearing[i]=true;noteAcceptedTargetIntent(i);}
}
void AionProcessor::chainSnapshot(juce::DynamicObject& object,unsigned track){
    std::lock_guard guard(midiSettingsMutex);object.setProperty("signalChain",chainText(chainSettings[track]));
}
bool AionProcessor::chainRequest(const juce::var& request,juce::DynamicObject& result){
    const auto fail=[&](const char* why){result.setProperty("error",why);return false;};
    std::lock_guard guard(midiSettingsMutex);
    const auto id=request.getProperty("track",{});if(!id.isInt()||static_cast<int>(id)<0||static_cast<int>(id)>=static_cast<int>(chainSettings.size()))return fail("Invalid chain track");
    const auto track=static_cast<unsigned>(static_cast<int>(id));auto next=chainSettings[track];
    const auto action=request.getProperty("action","get").toString();
    if(action=="get"){result.setProperty("signalChain",chainText(next));return true;}
    if(action=="presets"){juce::Array<juce::var> list;for(const auto& p:aion::factoryChainPresets){auto* o=new juce::DynamicObject;o->setProperty("name",juce::String::fromUTF8(p.name.data(),static_cast<int>(p.name.size())));o->setProperty("order",juce::String::fromUTF8(p.order.data(),static_cast<int>(p.order.size())));list.add(juce::var(o));}result.setProperty("presets",juce::var(list));return true;}
    const auto expires=request.getProperty("expiresAt",{});const auto now=static_cast<double>(juce::Time::currentTimeMillis());
    if(!(expires.isDouble()||expires.isInt64()||expires.isInt())||!std::isfinite(static_cast<double>(expires))||static_cast<double>(expires)<now||static_cast<double>(expires)>now+5000)return fail("Chain command expired");
    const auto generation=request.getProperty("generation",{});
    if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation())||latest.generation!=engine.generation())return fail("Audio generation changed");
    if(eqRestorePending||compressorRestorePending||chainRestorePending||arpRestorePending||driveRestorePending||chainClearing[track]||afxRestorePending||afxOwner.pending())return fail("Wait for chain restore/clear acknowledgement");
    // A registered file-defined letter survives normalization; unregistered
    // letters are dropped exactly like the original ignored non-catalog values.
    const auto customLetters=afxOwner.letterMask();
    if(action=="reset")next={};
    else if(action=="set"){
        const auto order=request.getProperty("order",{});if(!order.isString()||order.toString().getNumBytesAsUTF8()>256)return fail("Expected bounded chain text");
        // Unicode case conversion stays off audio; built-in codes are ASCII.
        next=aion::normalizedSignalChain(order.toString().toUpperCase().toStdString(),customLetters);
    }else if(action=="preset"||action=="presetById"){
        std::string_view order;
        if(action=="preset"){
            const auto name=request.getProperty("preset",{});if(!name.isString())return fail("Expected factory chain preset name");
            const auto curatedValue=request.getProperty("curated",{});
            if(!curatedValue.isVoid()&&!curatedValue.isBool())return fail("Expected curated chain preset flag");
            const bool curatedRequested=!curatedValue.isVoid()&&static_cast<bool>(curatedValue);
            const auto text=name.toString().toStdString();
            const auto* preset=curatedRequested?nullptr:aion::findChainPreset(text);
            if(preset)order=preset->order;
            else{
                static thread_local std::string musicalOrder;
                const auto musical=aion::musicalPresetOrder(text,aion::MusicalPresetTarget::loop);
                if(!musical.size)return fail("Unknown factory chain preset");
                musicalOrder.assign(musical.text());
                order=musicalOrder;
            }
        }else{
            const auto idValue=request.getProperty("presetId",{});
            if(!(idValue.isInt()||idValue.isInt64()))return fail("Expected chain preset ID");
            const auto number=static_cast<juce::int64>(idValue);
            if(number<1||number>0xfffffffeLL)return fail("Invalid chain preset ID");
            const auto* preset=aion::findUserChainPreset(inputFxLibrary,static_cast<std::uint32_t>(number));
            if(!preset)return fail("Unknown chain preset");
            order=preset->order;
        }
        next=aion::normalizedSignalChain(order,customLetters);
        // A user chain preset is recalled exactly: never truncate or drop an
        // unsupported letter. Factory normalization keeps its historical rule.
        if(action=="presetById"&&next.text()!=order)return fail("Chain preset needs letters this loop does not support");
    }else return fail("Unknown chain action");
    if(nextRequest==UINT32_MAX)return fail("Request IDs exhausted");
    aion::LoopCommand command{aion::LoopAction::signalChain,track,nextRequest+1,engine.generation()};
    command.signalChain=next;command.chainClearEpoch=latest.tracks[track].clearEpoch;
    if(!engine.enqueueLoop(command))return fail("Chain command queue is full");
    chainSettings[track]=next;chainPending[track]=lastOrdinaryRequest=++nextRequest;noteAcceptedTargetIntent(track);
    result.setProperty("queued",true);result.setProperty("requestId",static_cast<juce::int64>(nextRequest));result.setProperty("signalChain",chainText(next));return true;
}
