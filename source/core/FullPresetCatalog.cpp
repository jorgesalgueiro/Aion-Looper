// SPDX-License-Identifier: AGPL-3.0-only
#include "FullPresetCatalog.h"
#include "core/ArpSettings.h"
#include <cmath>
namespace aion {
#include "FullPresetCatalogData.inc"
std::size_t fullPresetCount() noexcept {return full_preset_data::recordCount;}
const FullPresetRecord& fullPresetAt(std::size_t index) noexcept {static const FullPresetRecord empty{};return index<full_preset_data::recordCount?full_preset_data::records[index]:empty;}
const FullPresetRecord* findFullPreset(std::string_view name) noexcept {
 for(const auto& r:full_preset_data::records)if(r.name==name)return &r;
 return nullptr;
}
FullPresetCompileResult compileFullPreset(std::string_view name,const FullPresetCompileInput& input) noexcept {
 FullPresetCompileResult result{};
 const auto* record=findFullPreset(name);
 if(!record){result.status=FullPresetStatus::invalid;result.reason="unknown factory full preset";return result;}
 if(!std::isfinite(input.bpm)||input.bpm<30||input.bpm>300||input.seed==0){result.status=FullPresetStatus::invalid;result.reason="invalid BPM/seed";return result;}
 const auto chain=normalizedSignalChain(record->chain);
 if(chain.text()!=record->chain){result.status=FullPresetStatus::invalid;result.reason="factory chain is not canonical";return result;}
 auto& s=result.settings;s.chain=chain;
 const auto active=[&](unsigned index){return (record->activeMask&fullPresetEffectBit(index))!=0;};
 s.eq.enabled=active(0);s.compressor.enabled=active(1);s.dusk.enabled=active(3);s.delay.enabled=active(4);s.zigZ.enabled=active(10);s.griz.enabled=active(11);s.arp.enabled=active(9);
 s.drives[0].enabled=active(5);s.drives[1].enabled=active(7);s.drives[2].enabled=active(6);
 const bool convolution=active(2),machine=active(8),harmony=active(12);
 if(convolution&&machine){result.status=FullPresetStatus::needsDecision;result.reason="factory requests both reverb engines";return result;}
 if(harmony){result.status=FullPresetStatus::needsDecision;result.reason="Harmony is deferred/disabled";return result;}
 s.reverb.enabled=convolution||machine;s.reverb.engine=machine?ReverbEngine::machine:ReverbEngine::convolution;
 bool supported=true;ArpControlValues arpValues=arpControlDefaults();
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
 for(std::size_t field=0;field<record->fieldCount;++field){const auto& f=record->fields[field];if(!active(f.effect))continue;bool ok=false;
  if(f.effect==0)ok=eqField(f.name,f.number);else if(f.effect==1)ok=compField(f.name,f.number);
  else if(f.effect==2){if(f.name=="room"){for(const auto& room:reverbRooms)if(room.name==f.text){s.reverb.room=static_cast<ReverbRoom>(&room-&reverbRooms[0]);ok=true;break;}}else ok=reverbField(f.name,f.number);}
  else if(f.effect==3)ok=duskField(f.name,f.number);else if(f.effect==4)ok=delayField(f.name,f.number);
  else if(f.effect==5||f.effect==6||f.effect==7)ok=driveField(f.effect,f.name,f.number);
  else if(f.effect==8)ok=machineField(f.name,f.number);else if(f.effect==9)ok=arpField(f.name,f.number);
  else if(f.effect==10)ok=zigField(f.name,f.number);else if(f.effect==11)ok=grizField(f.name,f.number);
  else if(f.effect==12)ok=false;
  if(!ok){supported=false;break;}
 }
 if(supported&&active(9)){ArpSettings arp;arp.enabled=true;arp.values=arpValues; if(!compileArpSettings(arp,input.bpm,input.seed,s.arp))supported=false;}
 if(supported&&s.eq.enabled&&!validEqSettings(s.eq))supported=false;
 if(supported&&s.compressor.enabled&&!validCompressorSettings(s.compressor))supported=false;
 if(supported&&s.delay.enabled&&!validDelaySettings(s.delay))supported=false;
 if(supported&&s.reverb.enabled&&!validReverbSettings(s.reverb))supported=false;
 if(supported&&s.dusk.enabled&&!validDuskSettings(s.dusk))supported=false;
 if(supported&&s.zigZ.enabled&&!validZigZSettings(s.zigZ))supported=false;
 if(supported&&s.griz.enabled&&!validGrizSettings(s.griz))supported=false;
 if(supported&&(s.drives[0].enabled||s.drives[1].enabled||s.drives[2].enabled)&&!validDriveBank(s.drives))supported=false;
 if(!supported){result.status=FullPresetStatus::needsDecision;result.reason="active browser field has no lossless native mapping";return result;}
 result.status=FullPresetStatus::ready;
 result.reason=machine?"Machine reverb mapped to native plate controls":"all selected fields mapped";
 return result;
}
}
