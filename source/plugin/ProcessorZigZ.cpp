// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
#include <charconv>
#include <cmath>
#include <limits>
#include <type_traits>
namespace {
juce::String name(std::string_view s){return juce::String::fromUTF8(s.data(),static_cast<int>(s.size()));}
template<class T> bool number(const juce::var& v,T& result){if constexpr(std::is_floating_point_v<T>){if(v.isDouble()||v.isInt()||v.isInt64()){result=static_cast<T>(static_cast<double>(v));return true;}}const auto s=v.toString().toStdString();T value{};const auto r=std::from_chars(s.data(),s.data()+s.size(),value);if(r.ec!=std::errc{}||r.ptr!=s.data()+s.size())return false;result=value;return true;}
juce::String exact(double x){char b[64];const auto r=std::to_chars(b,b+sizeof(b),x,std::chars_format::general,std::numeric_limits<double>::max_digits10);return juce::String::fromUTF8(b,static_cast<int>(r.ptr-b));}
juce::var value(const aion::ZigZSettings& s){auto* o=new juce::DynamicObject;o->setProperty("enabled",s.enabled);o->setProperty("preset",s.preset?name(aion::zigZPresetNames[s.preset-1]):juce::String());auto* v=new juce::DynamicObject;for(unsigned p=0;p<3;++p)v->setProperty(name(aion::zigZControls[p].name),s.values[p]);o->setProperty("values",juce::var(v));return juce::var(o);}
}
void AionProcessor::serviceZigZ(){
 if(latest.generation!=engine.generation())return;
 for(unsigned id=0;id<zigZSettings.size();++id){
  auto& p=zigZPending[id];const auto& audio=latest.tracks[id];
  if(p.request){
   if(p.generation!=engine.generation()||audio.clearEpoch>p.epoch||latest.lastRequestId>=p.request||(audio.zigZRequest==p.request&&audio.zigZSettingsRevision>p.revision)){
    zigZAccepted[id]=p.generation==engine.generation()&&(p.clearing?audio.clearEpoch>p.epoch:audio.clearEpoch==p.epoch&&audio.zigZRequest==p.request&&audio.zigZSettingsRevision>p.revision);
    if(!zigZRestorePending&&!effectsRestore.active&&!zigZRestoreFailed)zigZSettings[id]=audio.zigZ;
    p={};
   }else if(!p.clearing&&!zigZRestorePending&&!effectsRestore.active){auto merged=audio.zigZ;if(aion::patchZigZSettings(merged,zigZSettings[id],p.mask))zigZSettings[id]=merged;}
  }else if(!zigZRestorePending&&!effectsRestore.active&&!zigZRestoreFailed){zigZSettings[id]=audio.zigZ;zigZAccepted[id]=true;}
 }
}
void AionProcessor::zigZCleared(unsigned track,bool all,std::uint32_t request){
 for(unsigned id=0;id<zigZSettings.size();++id)if(all||id==track){zigZSettings[id]={};zigZLastRequest[id]=request;zigZAccepted[id]=false;zigZPending[id]={request,engine.generation(),latest.tracks[id].clearEpoch,latest.tracks[id].zigZSettingsRevision,0,true};noteAcceptedTargetIntent(id);}
 zigZRestoreFailed=false;
}
void AionProcessor::zigZSnapshot(juce::DynamicObject& out,unsigned id){
 std::lock_guard guard(midiSettingsMutex);out.setProperty("zigZ",value(zigZSettings[id]));
 const bool pending=zigZPending[id].request||zigZRestorePending||effectsRestore.active;
 out.setProperty("zigZBusy",pending);out.setProperty("zigZPending",pending);out.setProperty("zigZRequestId",static_cast<juce::int64>(zigZLastRequest[id]));out.setProperty("zigZFailed",zigZRestoreFailed);
 out.setProperty("zigZReady",meterPrepared()&&!pending&&!zigZRestoreFailed&&zigZAccepted[id]);
}
bool AionProcessor::zigZRequest(const juce::var& request,juce::DynamicObject& out){
 const auto fail=[&](const char* why){out.setProperty("error",why);return false;};
 std::lock_guard guard(midiSettingsMutex);serviceZigZ();
 const auto raw=request.getProperty("track",{});if(!raw.isInt()||static_cast<int>(raw)<0||static_cast<unsigned>(static_cast<int>(raw))>=zigZSettings.size())return fail("Invalid ZigZ track");
 const auto id=static_cast<unsigned>(static_cast<int>(raw));const auto action=request.getProperty("action","get").toString();
 if(action=="get"){zigZSnapshot(out,id);return true;}
 const auto gen=request.getProperty("generation",{}),expires=request.getProperty("expiresAt",{});double deadline=0;const double now=static_cast<double>(juce::Time::currentTimeMillis());
 if(!(expires.isInt()||expires.isInt64()||expires.isDouble())||!number(expires,deadline)||!std::isfinite(deadline)||deadline<now||deadline>now+5000)return fail("ZigZ command expired");
 if(!gen.isInt()||static_cast<int>(gen)!=static_cast<int>(engine.generation())||latest.generation!=engine.generation()||!meterPrepared())return fail("Audio generation changed");
 if(effectsRestore.active||zigZRestorePending||eqRestorePending||compressorRestorePending||chainRestorePending||arpRestorePending||driveRestorePending||delayRestorePending||reverbRestorePending||duskRestorePending||zigZPending[id].request)return fail("Wait for effects restore/edit/clear acknowledgement");
 if(zigZRestoreFailed&&action!="reset")return fail("ZigZ restore failed; load a valid state or Reset to recover");
 auto next=zigZRestoreFailed?latest.tracks[id].zigZ:zigZSettings[id];std::uint16_t mask=0;
 if(action=="enable"||action=="toggle"){const auto b=request.getProperty("enabled",{});if(action=="enable"&&!b.isBool())return fail("Expected ZigZ boolean");next.enabled=action=="toggle"?!next.enabled:static_cast<bool>(b);mask=8;}
 else if(action=="reset"){const bool enabled=next.enabled;next={};next.enabled=enabled;mask=7;}
 else if(action=="preset"){const auto preset=request.getProperty("preset",{});if(!preset.isString())return fail("Expected ZigZ preset name");unsigned p=0;for(;p<aion::zigZPresetNames.size()&&preset.toString()!=name(aion::zigZPresetNames[p]);++p){}if(!aion::applyZigZPreset(next,p+1))return fail("Unknown ZigZ preset");mask=7;}
 else if(action=="set"){const auto parameter=request.getProperty("parameter",{}),v=request.getProperty("value",{});double n=0;if(!parameter.isString()||!number(v,n))return fail("Expected ZigZ numeric parameter/value");unsigned p=0;for(;p<3&&parameter.toString()!=name(aion::zigZControls[p].name);++p){}if(!aion::setZigZControl(next,p,n))return fail("Invalid ZigZ parameter/value");mask=static_cast<std::uint16_t>(1u<<p);}
 else return fail("Unknown ZigZ action");
 if(nextRequest==UINT32_MAX)return fail("ZigZ request IDs exhausted");
 aion::LoopCommand command{aion::LoopAction::zigZ,id,nextRequest+1,engine.generation()};command.zigZ=next;command.zigZClearEpoch=latest.tracks[id].clearEpoch;command.zigZMask=mask;
 if(!engine.enqueueLoop(command))return fail("ZigZ command queue is full");
 zigZSettings[id]=next;zigZRestoreFailed=false;zigZLastRequest[id]=lastOrdinaryRequest=++nextRequest;zigZAccepted[id]=false;noteAcceptedTargetIntent(id);
 zigZPending[id]={nextRequest,engine.generation(),command.zigZClearEpoch,latest.tracks[id].zigZSettingsRevision,mask,false};
 out.setProperty("queued",true);out.setProperty("requestId",static_cast<juce::int64>(nextRequest));zigZSnapshot(out,id);return true;
}
void AionProcessor::saveZigZs(juce::ValueTree& state){
 std::lock_guard guard(midiSettingsMutex);serviceZigZ();juce::ValueTree bank("LoopZigZs");bank.setProperty("version",1,nullptr);
 for(unsigned id=0;id<zigZSettings.size();++id){const auto& s=zigZSettings[id];juce::ValueTree row("ZigZ");row.setProperty("track",static_cast<int>(id),nullptr);row.setProperty("enabled",s.enabled,nullptr);row.setProperty("preset",static_cast<int>(s.preset),nullptr);
  for(unsigned p=0;p<3;++p)row.setProperty(name(aion::zigZControls[p].name),exact(s.values[p]),nullptr);bank.appendChild(row,nullptr);}
 state.removeChild(state.getChildWithName("LoopZigZs"),nullptr);state.appendChild(bank,nullptr);
}
bool AionProcessor::readZigZs(const juce::ValueTree& state,ZigZBank& out){
 ZigZBank bank{};const auto stored=state.getChildWithName("LoopZigZs");if(!stored.isValid()){out=bank;return true;}unsigned count=0;for(const auto& child:state)if(child.hasType("LoopZigZs"))++count;
 if(count!=1||stored.getProperty("version").toString()!="1"||stored.getNumChildren()!=static_cast<int>(bank.size()))return false;
 std::array<bool,aion::LoopBank::trackCount> seen{};
 for(const auto& row:stored){unsigned id=0,preset=0;if(!row.hasType("ZigZ")||row.getNumChildren()||!number(row.getProperty("track"),id)||id>=bank.size()||seen[id]||!number(row.getProperty("preset"),preset)||preset>7)return false;seen[id]=true;auto& s=bank[id];const auto b=row.getProperty("enabled").toString();if(b!="0"&&b!="1")return false;s.enabled=b=="1";s.preset=static_cast<std::uint8_t>(preset);for(unsigned p=0;p<3;++p)if(!number(row.getProperty(name(aion::zigZControls[p].name)),s.values[p]))return false;if(!aion::validZigZSettings(s))return false;}
 out=bank;return true;
}
