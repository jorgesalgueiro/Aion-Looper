// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
#include <charconv>
#include <limits>
namespace {
juce::String key(std::string_view s){return juce::String::fromUTF8(s.data(),static_cast<int>(s.size()));}
template<class T> bool number(const juce::var& value,T& out){
 const auto text=value.toString().toStdString();T candidate{};
 const auto parsed=std::from_chars(text.data(),text.data()+text.size(),candidate);
 if(parsed.ec!=std::errc{}||parsed.ptr!=text.data()+text.size())return false;
 out=candidate;return true;
}
juce::String exact(double value){
 char bytes[64];const auto result=std::to_chars(bytes,bytes+sizeof(bytes),value,std::chars_format::general,std::numeric_limits<double>::max_digits10);
 jassert(result.ec==std::errc{});return juce::String::fromUTF8(bytes,static_cast<int>(result.ptr-bytes));
}
}
void AionProcessor::saveReverbs(juce::ValueTree& state){
 std::lock_guard guard(midiSettingsMutex);
 serviceReverb(); // Drain exact edit/bank receipts; protect accepted loads/clear intent.
 juce::ValueTree bank("LoopReverbs");bank.setProperty("version",3,nullptr);
 for(unsigned id=0;id<reverbSettings.size();++id){
  // Serialize the latest still-valid ACCEPTED member intent. A coalesced shape
  // waiting behind the owned prepared edit (or its installation fade) is newer
  // than the cached candidate, so the cached candidate alone would lose it. The
  // intent must still be current, on this owner's clear epoch, not newer than the
  // record the owner already knows, and a convolution shape like the submit path;
  // rejected, cancelled, pre-clear or stale-generation intents are skipped.
  auto settings=reverbSettings[id];
  const auto* record=reverbOwner.track(id);
  if(record!=nullptr)for(unsigned slot=0;slot<2;++slot){
   const auto& pending=pendingReverbShapes[id][slot];
   if(!pending.active)continue;
   const auto& request=pending.request;
   if(!engine.reverbMidiShapeCurrent(request)||request.epoch!=record->clearEpoch
    ||request.revision>record->revision||record->committed.engine!=aion::ReverbEngine::convolution)continue;
   (void)aion::setReverbControl(settings,slot?3:2,request.value);
  }
  juce::ValueTree row("Reverb");
  row.setProperty("track",static_cast<int>(id),nullptr);row.setProperty("enabled",settings.enabled,nullptr);
  row.setProperty("room",key(aion::reverbRooms[static_cast<unsigned>(settings.room)].name),nullptr);
  row.setProperty("engine",settings.engine==aion::ReverbEngine::machine?"machine":"convolution",nullptr);
  row.setProperty("preset",static_cast<int>(settings.preset),nullptr);row.setProperty("convolutionPreset",static_cast<int>(settings.convolutionPreset),nullptr);row.setProperty("machinePreset",static_cast<int>(settings.machinePreset),nullptr);
  for(unsigned p=0;p<aion::reverbControls.size();++p)row.setProperty(key(aion::reverbControls[p].name),exact(settings.values[p]),nullptr);
  for(unsigned p=0;p<aion::plateControls.size();++p)row.setProperty("plate"+juce::String(p),exact(settings.plate[p]),nullptr);
  bank.appendChild(row,nullptr);
 }
 state.removeChild(state.getChildWithName("LoopReverbs"),nullptr);state.appendChild(bank,nullptr);
}
bool AionProcessor::readReverbs(const juce::ValueTree& state,aion::ReverbSettingsOwner::Bank& output){
 aion::ReverbSettingsOwner::Bank candidate{};const auto bank=state.getChildWithName("LoopReverbs");
 if(!bank.isValid()){output=candidate;return true;} // Pre-B native sessions: original defaults, disabled.
 unsigned count=0;for(const auto& child:state)if(child.hasType("LoopReverbs"))++count;
 const auto version=bank.getProperty("version").toString();
 if(count!=1||(version!="1"&&version!="2"&&version!="3")||bank.getNumChildren()!=static_cast<int>(candidate.size()))return false;
 std::array<bool,aion::LoopBank::trackCount> seen{};
 for(const auto& row:bank){unsigned id=0,preset=0;
  if(!row.hasType("Reverb")||row.getNumChildren()!=0||!number(row.getProperty("track"),id)||id>=candidate.size()||seen[id])return false;
  seen[id]=true;auto& settings=candidate[id];const auto enabled=row.getProperty("enabled").toString();
  if(enabled!="0"&&enabled!="1")return false;settings.enabled=enabled=="1";
  const auto room=row.getProperty("room").toString();bool roomFound=false;
  for(unsigned r=0;r<aion::reverbRooms.size();++r)if(room==key(aion::reverbRooms[r].name)){settings.room=static_cast<aion::ReverbRoom>(r);roomFound=true;break;}
  if(!roomFound)return false;
  settings.engine=aion::ReverbEngine::convolution;settings.plate=aion::plateDefaults();
  if(version!="1"){
   const auto engine=row.getProperty("engine").toString();
   if(engine!="convolution"&&engine!="machine")return false;
   if(engine=="machine")settings.engine=aion::ReverbEngine::machine;
  }
  const auto maxPreset=settings.engine==aion::ReverbEngine::machine?aion::platePresetNames.size():aion::reverbPresetNames.size();
  if(!number(row.getProperty("preset"),preset)||preset>maxPreset)return false;
  settings.preset=static_cast<std::uint8_t>(preset);
  for(unsigned p=0;p<aion::reverbControls.size();++p)if(!number(row.getProperty(key(aion::reverbControls[p].name)),settings.values[p]))return false;
  if(version!="1")for(unsigned p=0;p<aion::plateControls.size();++p)if(!number(row.getProperty("plate"+juce::String(p)),settings.plate[p]))return false;
  if(version=="3"){
   unsigned convolutionPreset=0,machinePreset=0;
   if(!number(row.getProperty("convolutionPreset"),convolutionPreset)||!number(row.getProperty("machinePreset"),machinePreset))return false;
   if(convolutionPreset>aion::reverbPresetNames.size()||machinePreset>aion::platePresetNames.size())return false;
   settings.convolutionPreset=static_cast<std::uint8_t>(convolutionPreset);settings.machinePreset=static_cast<std::uint8_t>(machinePreset);
   const auto active=settings.engine==aion::ReverbEngine::machine?machinePreset:convolutionPreset;
   if(preset!=active)return false;
  }else if(settings.engine==aion::ReverbEngine::machine)settings.machinePreset=settings.preset;
  else settings.convolutionPreset=settings.preset;
  if(!aion::validReverbSettings(settings))return false;
 }
 output=candidate;return true; // No state/owner/APVTS mutation until the bank validates.
}
