// SPDX-License-Identifier: AGPL-3.0-only
#include "FullPresetCatalog.h"
#include "core/ArpSettings.h"
#include "core/MusicalPresetCatalog.h"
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
namespace {
struct MusicalExtras {
 std::array<std::size_t,32> indices{};
 std::size_t count=0;
};
const MusicalExtras& musicalExtras() noexcept {
 static const MusicalExtras extras=[] {
  MusicalExtras result{};
  const auto* infos=musicalPresets();
  for(std::size_t i=0;i<musicalPresetCount();++i){
   bool legacy=false;
   for(const auto& record:full_preset_data::records)
    if(record.name==infos[i].name){legacy=true;break;}
   if(!legacy&&result.count<result.indices.size())result.indices[result.count++]=i;
  }
  return result;
 }();
 return extras;
}
}
std::size_t legacyFullPresetCount() noexcept {return full_preset_data::recordCount;}
std::size_t fullPresetCount() noexcept {return full_preset_data::recordCount+musicalExtras().count;}
const FullPresetRecord& fullPresetAt(std::size_t index) noexcept {
 static const FullPresetRecord empty{};
 if(index<full_preset_data::recordCount)return full_preset_data::records[index];
 const auto& extras=musicalExtras();
 const auto extraIndex=index-full_preset_data::recordCount;
 if(extraIndex>=extras.count)return empty;
 static const std::array<FullPresetRecord,32> musicalRecords=[] {
  std::array<FullPresetRecord,32> result{};
  const auto* infos=musicalPresets();
  for(std::size_t i=0;i<musicalPresetCount()&&i<result.size();++i)
   result[i]=FullPresetRecord{infos[i].name,infos[i].order,0u,{},nullptr,0};
  return result;
 }();
 const auto musicalIndex=extras.indices[extraIndex];
 if(musicalIndex>=32)return empty;
 return musicalRecords[musicalIndex];
}
const FullPresetRecord* findFullPreset(std::string_view name) noexcept {
 for(std::size_t i=0;i<fullPresetCount();++i){
  const auto& record=fullPresetAt(i);
  if(record.name==name)return &record;
 }
 return nullptr;
}
std::string_view fullPresetGroup(std::string_view name) noexcept {
 if(const auto* info=findMusicalPreset(name))return info->group;
 if(name=="Init / Clean")return "Init/Clean";
 if(name=="Voice (Lead)"||name=="Voice (Radio)")return "Vocal";
 if(name=="Drums (Punch)")return "Drums";
 if(name=="Bass (Solid)")return "Bass";
 if(name.rfind("Guitar ",0)==0)return "Guitar";
 if(name=="Style: Dub"||name=="Style: Noise Rock"||name=="Style: Rock"||name=="Style: Experimental")return "Style";
 if(name=="Lo-Fi Tape")return "Lo-Fi";
 if(name==std::string_view("Ambient Wash")||name=="Ambient Pad"||name=="Cinematic Score")return "Ambient/Drone";
 if(name=="Electronic Pulse")return "Electronic";
 if(name=="Drone (Deep Space)")return "Ambient/Drone";
 if(name=="Exp (Glitch Texture)")return "Experimental";
 if(name=="Master (Glue)")return "Utility/Master";
 return "Factory";
}
FullPresetCompileResult compileLegacyFullPreset(const FullPresetRecord& recordRef,const FullPresetCompileInput& input) noexcept {
 FullPresetCompileResult result{};
 const auto* record=&recordRef;result.source=record;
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
FullPresetCompileResult compileFullPreset(std::string_view name,const FullPresetCompileInput& input) noexcept {
 FullPresetCompileResult result{};
 // Curated musical names take precedence over colliding legacy reference
 // records. "Lo-Fi Tape" is the explicit collision: loop FULL PRESET recall
 // must use the same curated no-V recipe as the curated chain catalog and
 // input/sampler/drone targets. The legacy record and compileLegacyFullPreset
 // remain available for reference parity and existing saved legacy data.
 if(const auto* musical=musicalPresetSettings(name)){
  result.source=findFullPreset(name);
  if(!std::isfinite(input.bpm)||input.bpm<30||input.bpm>300||input.seed==0||!validArpVoicing(input.voicing)){
   result.status=FullPresetStatus::invalid;result.reason="invalid BPM/seed/voicing";return result;
  }
  LoopFxSettings s{};
  s.chain=musicalPresetOrder(name,MusicalPresetTarget::loop);
  s.eq=musical->equalizer;s.compressor=musical->compressor;s.drives=musical->drives;
  s.delay=musical->delay;s.reverb=musical->reverb;s.reverb.engine=ReverbEngine::convolution;
  s.dusk=musical->dusk;s.zigZ=musical->zigZ;s.griz=musical->griz;
  ArpSettings arp=musical->arp;
  if(input.voicing!=arp.voicing&&!arp.enabled)arp.voicing=input.voicing;
  if(!compileArpSettings(arp,input.bpm,input.seed,s.arp)){
   result.status=FullPresetStatus::invalid;result.reason="compiled factory settings fail native validation";return result;
  }
  if(!validEqSettings(s.eq)||!validCompressorSettings(s.compressor)||!validDelaySettings(s.delay)||
     !validReverbSettings(s.reverb)||!validDuskSettings(s.dusk)||!validZigZSettings(s.zigZ)||
     !validGrizSettings(s.griz)||!validDriveBank(s.drives)){
   result.status=FullPresetStatus::invalid;result.reason="compiled factory settings fail native validation";return result;
  }
  result.settings=s;result.arp=arp;result.status=FullPresetStatus::ready;
  result.reason="curated musical preset mapped to native effect values";
  return result;
 }
 const auto* record=findFullPreset(name);
 if(!record){result.status=FullPresetStatus::invalid;result.reason="unknown factory full preset";return result;}
 return compileLegacyFullPreset(*record,input);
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

namespace aion {
namespace {
constexpr std::array<MusicalPresetInfo,11> infos{{
    {"Vocal Air","Vocal","CQATFODBKZG"},
    {"Guitar Crunch","Guitar","OCQATFDBKZG"},
    {"Bass Heavy","Bass","CQOATFDBKZG"},
    {"Dub Echo","Delay/Echo","DQCATFOBKZG"},
    {"Arp Cascade","Ambient/Drone","AKDQCTFOBZG"},
    {"Ethereal","Ambient/Drone","KBAQCTFODZG"},
    {"Drone Void","Ambient/Drone","KDQCATFOBZG"},
    {"Drone Grit","Ambient/Drone","FTQCAODBKZG"},
    {"Lo-Fi Tape","Lo-Fi","ZGCQDATFOBK"},
    {"Industrial Drums","Drums","TCQAFODBKZG"},
    {"Master Glue","Utility/Master","QCAGFODBKZT"}
}};
MusicalPresetSettings neutral() noexcept {
    MusicalPresetSettings s{};
    s.equalizer = EqSettings{};
    s.compressor = CompressorSettings{};
    s.arp = ArpSettings{};
    s.drives = defaultDriveBank();
    s.delay = DelaySettings{};
    s.reverb = ReverbSettings{};
    s.reverb.engine = ReverbEngine::convolution;
    s.reverb.preset = s.reverb.convolutionPreset = s.reverb.machinePreset = 0;
    s.dusk = DuskSettings{};
    s.zigZ = ZigZSettings{};
    s.griz = GrizSettings{};
    return s;
}
void setEqPreset(EqSettings& e,unsigned id) noexcept {
    e.values = eqPresetValues(id);
    e.preset = static_cast<std::uint8_t>(id);
}
void setCompressor(CompressorSettings& c,float threshold,float ratio,float knee,float attack,float release,float gain,float mix) noexcept {
    c.values = {threshold,ratio,knee,attack,release,gain,mix};
    c.preset = 0;
}
void setDelay(DelaySettings& d,double time,double repetitions,double damp,double mix,double panSpeed,double panDepth,double sync=0) noexcept {
    d.values = {time,repetitions,damp,mix,panSpeed,panDepth,sync};
    d.preset = 0;
    d.repeatMode = DelayRepeatMode::feedback;
    d.repeatCount = 1;
}
void setDrive(DriveSettings& d,double amount,double shape,double tone,double volume,double mix) noexcept {
    d.values = {amount,shape,tone,volume,mix};
    d.preset = 0;
}
void setReverb(ReverbSettings& r,double volume,double mix,double duration,double decay,double damp,double predelay) noexcept {
    r.engine = ReverbEngine::convolution;
    r.values = {volume,mix,duration,decay,damp,predelay};
    r.room = ReverbRoom::studio;
    r.preset = 0;
    r.convolutionPreset = 0;
    r.machinePreset = 0;
    r.plate = plateDefaults();
}
void setDusk(DuskSettings& d,unsigned preset) noexcept {
    d.values = duskPresetValues[preset-1];
    d.preset = 0;
}
void setZigZ(ZigZSettings& z,double rate,double depth,double phase) noexcept {
    z.values = {rate,depth,phase};
    z.preset = 0;
}
void setGriz(GrizSettings& g,double rate,double wave,double depth,double bias,double drive,double vcf,double makeup,double slew,double mix) noexcept {
    g.values = {rate,wave,depth,bias,drive,vcf,makeup,slew,mix};
    g.preset = 0;
}
void setArp(ArpSettings& a,double time,double repetitions,double mix,double stay,double scale,double sync,double amplitude,double range,double humanize,double panSpeed,double panDepth) noexcept {
    a.values = {time,repetitions,mix,stay,scale,sync,amplitude,range,humanize,panSpeed,panDepth};
    a.preset = 0;
    a.voicing = ArpVoicing::original;
}
MusicalPresetSettings vocalAir() noexcept {
    auto s=neutral();
    setEqPreset(s.equalizer,3); s.equalizer.enabled=true;
    setCompressor(s.compressor,-18,2.5f,12,0.02f,0.25f,2.0f,1.0f); s.compressor.enabled=true;
    setReverb(s.reverb,1.0,0.22,1.8,1.6,9000,0.02); s.reverb.enabled=true;
    setZigZ(s.zigZ,0.3,0.15,0); s.zigZ.enabled=false;
    return s;
}
MusicalPresetSettings guitarCrunch() noexcept {
    auto s=neutral();
    setEqPreset(s.equalizer,5); s.equalizer.enabled=true;
    setCompressor(s.compressor,-20,3.0f,8,0.01f,0.20f,1.2f,1.0f); s.compressor.enabled=true;
    setDrive(s.drives[1],15,0,4000,0.72,0.85); s.drives[1].enabled=true;
    setReverb(s.reverb,1.0,0.14,1.1,1.4,7500,0.015); s.reverb.enabled=true;
    return s;
}
MusicalPresetSettings bassHeavy() noexcept {
    auto s=neutral();
    setEqPreset(s.equalizer,7); s.equalizer.enabled=true;
    setCompressor(s.compressor,-22,4.0f,8,0.02f,0.30f,2.0f,1.0f); s.compressor.enabled=true;
    setDrive(s.drives[1],25,0,1000,0.82,0.45); s.drives[1].enabled=true;
    return s;
}
MusicalPresetSettings dubEcho() noexcept {
    auto s=neutral();
    setEqPreset(s.equalizer,2); s.equalizer.enabled=true;
    setDelay(s.delay,0.45,5,1800,0.35,0.1,0.8,0); s.delay.enabled=true;
    setReverb(s.reverb,1.0,0.24,2.4,1.8,4000,0.04); s.reverb.enabled=true;
    return s;
}
MusicalPresetSettings arpCascade() noexcept {
    auto s=neutral();
    setEqPreset(s.equalizer,9); s.equalizer.enabled=true;
    setArp(s.arp,0.33,7,0.45,0,4,1,0.9,1.5,0.35,0.8,0.6); s.arp.enabled=true;
    setDelay(s.delay,0.375,5,3500,0.32,0.5,0.8,0); s.delay.enabled=true;
    setReverb(s.reverb,1.0,0.30,2.2,1.8,7000,0.03); s.reverb.enabled=true;
    return s;
}
MusicalPresetSettings ethereal() noexcept {
    auto s=neutral();
    setEqPreset(s.equalizer,9); s.equalizer.enabled=true;
    setArp(s.arp,0.4,4,0.4,0,0,0,0.85,1.0,0.35,0.4,0.8); s.arp.enabled=true;
    setDusk(s.dusk,2); s.dusk.enabled=true;
    setReverb(s.reverb,1.05,0.40,3.2,2.0,4500,0.06); s.reverb.enabled=true;
    return s;
}
MusicalPresetSettings droneVoid() noexcept {
    auto s=neutral();
    setEqPreset(s.equalizer,2); s.equalizer.enabled=true;
    setDusk(s.dusk,6); s.dusk.enabled=true;
    setDelay(s.delay,0.5,4,2500,0.30,0,0.7,0); s.delay.enabled=true;
    setReverb(s.reverb,1.05,0.46,3.5,2.1,4000,0.07); s.reverb.enabled=true;
    return s;
}
MusicalPresetSettings droneGrit() noexcept {
    auto s=neutral();
    setEqPreset(s.equalizer,1); s.equalizer.enabled=true;
    setCompressor(s.compressor,-18,3.0f,10,0.01f,0.18f,1.6f,1.0f); s.compressor.enabled=true;
    setDrive(s.drives[0],25,0.5,3500,0.78,0.40); s.drives[0].enabled=true;
    setDrive(s.drives[2],35,-0.2,2200,0.60,0.45); s.drives[2].enabled=true;
    setReverb(s.reverb,1.0,0.22,1.7,1.6,5000,0.02); s.reverb.enabled=true;
    return s;
}
MusicalPresetSettings loFiTape() noexcept {
    auto s=neutral();
    setEqPreset(s.equalizer,2); s.equalizer.enabled=true;
    setCompressor(s.compressor,-18,3.5f,10,0.06f,0.35f,1.5f,1.0f); s.compressor.enabled=true;
    setDelay(s.delay,0.07,1,3000,0.20,0,0.8,0); s.delay.enabled=true;
    setDrive(s.drives[1],10,0,3500,0.75,0.30); s.drives[1].enabled=true;
    setZigZ(s.zigZ,0.08,0.12,0); s.zigZ.enabled=true;
    setGriz(s.griz,4,1,0.8,0.5,10,0,1,0,0.15); s.griz.enabled=true;
    return s;
}
MusicalPresetSettings industrialDrums() noexcept {
    auto s=neutral();
    setEqPreset(s.equalizer,1); s.equalizer.enabled=true;
    setCompressor(s.compressor,-18,4.0f,6,0.005f,0.12f,2.0f,1.0f); s.compressor.enabled=true;
    setDrive(s.drives[0],20,0.4,4000,0.8,0.35); s.drives[0].enabled=true;
    setDelay(s.delay,0.08,2,6000,0.18,0,0.6,0); s.delay.enabled=true;
    setReverb(s.reverb,1.0,0.22,0.6,0.9,9000,0.005); s.reverb.enabled=true;
    return s;
}
MusicalPresetSettings masterGlue() noexcept {
    auto s=neutral();
    setEqPreset(s.equalizer,6); s.equalizer.enabled=true;
    setCompressor(s.compressor,-14,2.0f,12,0.03f,0.30f,1.6f,1.0f); s.compressor.enabled=true;
    setGriz(s.griz,4,1,0.4,0.5,3,0,1,0,0.12); s.griz.enabled=true;
    return s;
}
std::array<MusicalPresetSettings,11> buildSettings() noexcept {
    return {vocalAir(),guitarCrunch(),bassHeavy(),dubEcho(),arpCascade(),ethereal(),
            droneVoid(),droneGrit(),loFiTape(),industrialDrums(),masterGlue()};
}
bool targetSupportsLetter(MusicalPresetTarget target,char code) noexcept {
    switch(target){
        case MusicalPresetTarget::loop:
        case MusicalPresetTarget::input:return std::string_view("QCATFODBKZG").find(code)!=std::string_view::npos;
        case MusicalPresetTarget::drone:
        case MusicalPresetTarget::sampler:return std::string_view("QCTFODBKZG").find(code)!=std::string_view::npos;
    }
    return false;
}
} // namespace
std::size_t musicalPresetCount() noexcept {return infos.size();}
const MusicalPresetInfo* musicalPresets() noexcept {return infos.data();}
const MusicalPresetInfo* findMusicalPreset(std::string_view name) noexcept {
    for(const auto& i:infos)if(i.name==name)return &i;
    return nullptr;
}
const MusicalPresetSettings* musicalPresetSettings(std::string_view name) noexcept {
    static const auto settings=buildSettings();
    for(std::size_t i=0;i<infos.size();++i)if(infos[i].name==name)return &settings[i];
    return nullptr;
}
bool isMusicalPreset(std::string_view name) noexcept {return findMusicalPreset(name)!=nullptr;}
SignalChain musicalPresetOrder(std::string_view name,MusicalPresetTarget target) noexcept {
    const auto* info=findMusicalPreset(name);
    if(!info)return SignalChain{{},0};
    SignalChain chain{};
    chain.codes={};chain.size=0;
    for(const char code:info->order){
        if(!targetSupportsLetter(target,code))continue;
        chain.codes[chain.size++]=code;
    }
    return chain;
}
InputFxChain defaultInputFxChain() noexcept {
    InputFxChain chain{};
    std::size_t slot=0;
    for(const char letter:inputDefaultChainOrder){
        InputFxBackend backend=InputFxBackend::empty;
        switch(letter){
            case 'Q':backend=InputFxBackend::equalizer;break;
            case 'C':backend=InputFxBackend::compressor;break;
            case 'A':backend=InputFxBackend::arpDelay;break;
            case 'T':backend=InputFxBackend::drive;break;
            case 'F':backend=InputFxBackend::fuzz;break;
            case 'O':backend=InputFxBackend::overdrive;break;
            case 'D':backend=InputFxBackend::delay;break;
            case 'B':backend=InputFxBackend::reverb;break;
            case 'K':backend=InputFxBackend::dusk;break;
            case 'Z':backend=InputFxBackend::zigZ;break;
            case 'G':backend=InputFxBackend::griz;break;
            default:break;
        }
        if(backend==InputFxBackend::empty||slot>=inputFxCapacity)continue;
        chain[slot].backend=backend;
        chain[slot].enabled=false;
        ++slot;
    }
    return chain;
}
InputFxChain musicalPresetInputChain(std::string_view name) noexcept {
    InputFxChain chain{};
    const auto* settings=musicalPresetSettings(name);
    const auto* info=findMusicalPreset(name);
    if(!settings||!info)return chain;
    std::size_t slot=0;
    for(const char letter:info->order){
        if(!targetSupportsLetter(MusicalPresetTarget::input,letter)||slot>=inputFxCapacity)continue;
        auto& fx=chain[slot];
        switch(letter){
            case 'Q':fx.backend=InputFxBackend::equalizer;fx.enabled=settings->equalizer.enabled;
                fx.parameters=settings->equalizer.values;fx.equalizerPreset=settings->equalizer.preset;break;
            case 'C':fx.backend=InputFxBackend::compressor;fx.enabled=settings->compressor.enabled;
                fx.compressor=settings->compressor.values;fx.compressorPreset=settings->compressor.preset;break;
            case 'A':fx.backend=InputFxBackend::arpDelay;fx.enabled=settings->arp.enabled;
                fx.arp=settings->arp;break;
            case 'T':fx.backend=InputFxBackend::drive;fx.enabled=settings->drives[0].enabled;
                fx.drive=settings->drives[0].values;fx.drivePreset=settings->drives[0].preset;break;
            case 'F':fx.backend=InputFxBackend::fuzz;fx.enabled=settings->drives[2].enabled;
                fx.fuzz=settings->drives[2].values;fx.fuzzPreset=settings->drives[2].preset;break;
            case 'O':fx.backend=InputFxBackend::overdrive;fx.enabled=settings->drives[1].enabled;
                fx.overdrive=settings->drives[1].values;fx.overdrivePreset=settings->drives[1].preset;break;
            case 'D':fx.backend=InputFxBackend::delay;fx.enabled=settings->delay.enabled;
                fx.delay=settings->delay.values;fx.delayPreset=settings->delay.preset;break;
            case 'B':fx.backend=InputFxBackend::reverb;fx.enabled=settings->reverb.enabled;
                fx.reverb=settings->reverb.values;fx.reverbPreset=settings->reverb.preset;break;
            case 'K':fx.backend=InputFxBackend::dusk;fx.enabled=settings->dusk.enabled;
                fx.dusk=settings->dusk.values;fx.duskPreset=settings->dusk.preset;break;
            case 'Z':fx.backend=InputFxBackend::zigZ;fx.enabled=settings->zigZ.enabled;
                fx.zigZ=settings->zigZ.values;fx.zigZPreset=settings->zigZ.preset;break;
            case 'G':fx.backend=InputFxBackend::griz;fx.enabled=settings->griz.enabled;
                fx.griz=settings->griz.values;fx.grizPreset=settings->griz.preset;break;
            default:break;
        }
        ++slot;
    }
    return chain;
}
bool buildMusicalPresetSampler(std::string_view name,SamplerFxSettings& out) noexcept {
    const auto* settings=musicalPresetSettings(name);
    if(!settings)return false;
    SamplerFxSettings next{};
    next.chain=musicalPresetOrder(name,MusicalPresetTarget::sampler);
    if(!next.chain.size)return false;
    next.equalizer=settings->equalizer;
    next.compressor=settings->compressor;
    next.drives=settings->drives;
    // Disable drive kinds absent from the adapted chain.
    for(unsigned i=0;i<3;++i)if(!next.chain.contains(driveCodes[i]))next.drives[i].enabled=false;
    next.delay=settings->delay;
    next.reverb=settings->reverb;
    next.reverb.engine=ReverbEngine::convolution;
    next.dusk=settings->dusk;
    next.zigZ=settings->zigZ;
    next.griz=settings->griz;
    next.reverse=false;
    if(!next.chain.contains('Q'))next.equalizer.enabled=false;
    if(!next.chain.contains('C'))next.compressor.enabled=false;
    if(!next.chain.contains('D'))next.delay.enabled=false;
    if(!next.chain.contains('B'))next.reverb.enabled=false;
    if(!next.chain.contains('K'))next.dusk.enabled=false;
    if(!next.chain.contains('Z'))next.zigZ.enabled=false;
    if(!next.chain.contains('G'))next.griz.enabled=false;
    if(!validSamplerFxSettings(next))return false;
    out=next;return true;
}
bool isFactoryInputChainOrder(std::string_view order) noexcept {
    for(std::size_t i=0;i<musicalPresetCount();++i)
        if(musicalPresetOrder(musicalPresets()[i].name,MusicalPresetTarget::input).text()==order)return true;
    for(const auto& preset:factoryChainPresets){
        if(preset.order.size()>inputFxCapacity)continue;
        bool representable=true;
        for(const char letter:preset.order)
            if(std::string_view("QCATFODBKZG").find(letter)==std::string_view::npos){representable=false;break;}
        if(representable&&preset.order==order)return true;
    }
    return false;
}
} // namespace aion
