// SPDX-License-Identifier: AGPL-3.0-only
#include "FullPresetCatalog.h"
#include "core/ArpSettings.h"
#include <bit>
#include <cmath>
namespace aion {
#include "FullPresetCatalogData.inc"
namespace {
template<class Controls>
FullPresetFieldMapping lookup(const Controls& controls,std::string_view name) noexcept {
 for(unsigned i=0;i<controls.size();++i)
  if(controls[i].name==name)return {FullPresetFieldStatus::mapped,i,"same control and units"};
 return {FullPresetFieldStatus::needsDecision,0,"source control has no approved native mapping"};
}
}
FullPresetFieldMapping classifyFullPresetField(const FullPresetField& f) noexcept {
 switch(f.effect){
 case 0:return lookup(eqParameters,f.name);
 case 1:return lookup(compressorParameters,f.name);
 case 2:
  if(f.name=="room")return {FullPresetFieldStatus::mapped,0,"room identity; merged duration/decay remain authoritative"};
  return lookup(reverbControls,f.name);
 case 3:return lookup(duskControls,f.name);
 case 4:return lookup(delayControls,f.name);
 case 5:return lookup(driveControls(DriveKind::distortion),f.name);
 case 6:return lookup(driveControls(DriveKind::fuzz),f.name);
 case 7:return lookup(driveControls(DriveKind::overdrive),f.name);
 case 8:
  if(f.name=="decay"||f.name=="mix"||f.name=="lowCut")return lookup(plateControls,f.name);
  return {FullPresetFieldStatus::needsDecision,0,"legacy Machine feedback/warp/highCut have no approved native plate translation"};
 case 9:return lookup(arpControls,f.name);
 case 10:return lookup(zigZControls,f.name);
 case 11:
  // These stray factory properties never reach LoopGraph._createGriz or its AudioParams.
  if(f.name=="grainSize"||f.name=="density"||f.name=="spread")
   return {FullPresetFieldStatus::unusedByReference,0,"not read by reference Griz graph/worklet"};
  return lookup(grizControls,f.name);
 case 12:return {FullPresetFieldStatus::deferred,0,"Harmony is owner-deferred/disabled"};
 default:return {FullPresetFieldStatus::invalid,0,"unknown source effect"};
 }
}
std::size_t fullPresetCount() noexcept {return full_preset_data::recordCount;}
const FullPresetRecord& fullPresetAt(std::size_t index) noexcept {static const FullPresetRecord empty{};return index<full_preset_data::recordCount?full_preset_data::records[index]:empty;}
const FullPresetRecord* findFullPreset(std::string_view name) noexcept {
 for(const auto& r:full_preset_data::records)if(r.name==name)return &r;
 return nullptr;
}
FullPresetCompileResult compileFullPreset(std::string_view name,const FullPresetCompileInput& input) noexcept {
 FullPresetCompileResult result{};
 const auto* record=findFullPreset(name);result.source=record;
 if(!record){result.status=FullPresetStatus::invalid;result.reason="unknown factory full preset";return result;}
 if(!std::isfinite(input.bpm)||input.bpm<30||input.bpm>300||input.seed==0||!validArpVoicing(input.voicing)){result.status=FullPresetStatus::invalid;result.reason="invalid BPM/seed/voicing";return result;}
 const auto chain=normalizedSignalChain(record->chain);
 if(chain.text()!=record->chain){result.status=FullPresetStatus::invalid;result.reason="factory chain is not canonical";return result;}
 LoopFxSettings s;s.chain=chain;
 const auto active=[&](unsigned index){return (record->activeMask&fullPresetEffectBit(index))!=0;};
 s.eq.enabled=active(0);s.compressor.enabled=active(1);s.dusk.enabled=active(3);s.delay.enabled=active(4);s.zigZ.enabled=active(10);s.griz.enabled=active(11);s.arp.enabled=active(9);
 s.drives[0].enabled=active(5);s.drives[1].enabled=active(7);s.drives[2].enabled=active(6);
 const bool convolution=active(2),machine=active(8),harmony=active(12);
 if(convolution&&machine){result.status=FullPresetStatus::needsDecision;result.reason="factory requests both reverb engines";return result;}
 if(harmony){result.status=FullPresetStatus::needsDecision;result.reason="Harmony is deferred/disabled";return result;}
 s.reverb.enabled=convolution||machine;s.reverb.engine=machine?ReverbEngine::machine:ReverbEngine::convolution;
 bool supported=true;ArpSettings arp;arp.enabled=active(9);arp.voicing=input.voicing;auto& arpValues=arp.values;
 const auto eqField=[&](std::string_view n,double v){for(unsigned i=0;i<eqParameters.size();++i)if(eqParameters[i].name==n){s.eq.values[i]=static_cast<float>(v);return true;}return false;};
 const auto compField=[&](std::string_view n,double v){for(unsigned i=0;i<compressorParameters.size();++i)if(compressorParameters[i].name==n){s.compressor.values[i]=static_cast<float>(v);return true;}return false;};
 const auto delayField=[&](std::string_view n,double v){for(unsigned i=0;i<delayControls.size();++i)if(delayControls[i].name==n){s.delay.values[i]=v;return true;}return false;};
 const auto duskField=[&](std::string_view n,double v){for(unsigned i=0;i<duskControls.size();++i)if(duskControls[i].name==n){s.dusk.values[i]=v;return true;}return false;};
 const auto zigField=[&](std::string_view n,double v){for(unsigned i=0;i<zigZControls.size();++i)if(zigZControls[i].name==n){s.zigZ.values[i]=v;return true;}return false;};
 const auto grizField=[&](std::string_view n,double v){for(unsigned i=0;i<grizControls.size();++i)if(grizControls[i].name==n){s.griz.values[i]=v;return true;}return false;};
 const auto arpField=[&](std::string_view n,double v){for(unsigned i=0;i<arpControls.size();++i)if(arpControls[i].name==n){arpValues[i]=v;return true;}return false;};
 const auto reverbField=[&](std::string_view n,double v){for(unsigned i=0;i<reverbControls.size();++i)if(reverbControls[i].name==n){s.reverb.values[i]=v;return true;}return false;};
 const auto machineField=[&](std::string_view n,double v){for(unsigned i=0;i<plateControls.size();++i)if(plateControls[i].name==n){s.reverb.plate[i]=v;return true;}return false;};
 const auto driveField=[&](unsigned effect,std::string_view n,double v){if(effect!=5&&effect!=6&&effect!=7)return false;const auto kind=effect==5?DriveKind::distortion:effect==7?DriveKind::overdrive:DriveKind::fuzz;for(unsigned i=0;i<5;++i)if(driveControls(kind)[i].name==n){s.drives[static_cast<unsigned>(kind)].values[i]=v;return true;}return false;};
 for(std::size_t field=0;field<record->fieldCount;++field){const auto& f=record->fields[field];
  const auto mapping=classifyFullPresetField(f);
  if(mapping.status!=FullPresetFieldStatus::mapped){
   if(mapping.status==FullPresetFieldStatus::unusedByReference)continue;
   if(!active(f.effect)&&mapping.status!=FullPresetFieldStatus::invalid)continue;
   result.status=mapping.status==FullPresetFieldStatus::invalid?FullPresetStatus::invalid:FullPresetStatus::needsDecision;
   result.reason=mapping.reason;result.blockingField=&f;return result;
  }
  bool ok=false;
  if(f.effect==0)ok=eqField(f.name,f.number);else if(f.effect==1)ok=compField(f.name,f.number);
  else if(f.effect==2){if(f.name=="room"){for(const auto& room:reverbRooms)if(room.name==f.text){s.reverb.room=static_cast<ReverbRoom>(&room-&reverbRooms[0]);ok=true;break;}}else ok=reverbField(f.name,f.number);}
  else if(f.effect==3)ok=duskField(f.name,f.number);else if(f.effect==4)ok=delayField(f.name,f.number);
  else if(f.effect==5||f.effect==6||f.effect==7)ok=driveField(f.effect,f.name,f.number);
  else if(f.effect==8)ok=machineField(f.name,f.number);else if(f.effect==9)ok=arpField(f.name,f.number);
  else if(f.effect==10)ok=zigField(f.name,f.number);else if(f.effect==11)ok=grizField(f.name,f.number);
  else if(f.effect==12)ok=false;
  if(!ok){result.status=FullPresetStatus::needsDecision;result.reason="mapped source control rejected by native domain";result.blockingField=&f;return result;}
 }
 if(supported&&!compileArpSettings(arp,input.bpm,input.seed,s.arp))supported=false;
 if(supported&&(!validEqSettings(s.eq)||!validCompressorSettings(s.compressor)||!validDelaySettings(s.delay)||
    !validReverbSettings(s.reverb)||!validDuskSettings(s.dusk)||!validZigZSettings(s.zigZ)||!validGrizSettings(s.griz)||!validDriveBank(s.drives)))supported=false;
 if(!supported){result.status=FullPresetStatus::invalid;result.reason="compiled factory settings fail native validation";return result;}
 result.settings=s;result.arp=arp;
 result.status=FullPresetStatus::ready;
 result.reason="selected audible controls mapped; inactive/deferred originals retained in source";
 return result;
}
bool FullPresetAvailabilityCache::refresh(const FullPresetCompileInput& input) noexcept {
 // Bitwise BPM identity keeps the cache stable for a repeated value, including a
 // NaN supplied by a malformed caller, without caching a dynamic preset for a
 // different tempo. seed/voicing participate because compileFullPreset consumes
 // them for Arp compilation and validation.
 const bool sameInput=valid_
  &&std::bit_cast<std::uint64_t>(input_.bpm)==std::bit_cast<std::uint64_t>(input.bpm)
  &&input_.seed==input.seed&&input_.voicing==input.voicing;
 if(sameInput)return true;
 const auto count=fullPresetCount();
 if(count>entries_.size()){valid_=false;count_=0;return false;}
 for(std::size_t i=0;i<count;++i){
  const auto& record=fullPresetAt(i);
  const auto compiled=compileFullPreset(record.name,input);
  entries_[i]={&record,compiled.status,compiled.reason};
 }
 input_=input;count_=count;valid_=true;++refreshCount_;
 compileCount_+=static_cast<std::uint64_t>(count);
 return true;
}
}
