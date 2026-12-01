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
juce::var value(const aion::GrizSettings& s){auto* o=new juce::DynamicObject;o->setProperty("enabled",s.enabled);o->setProperty("preset",s.preset?name(aion::grizPresetNames[s.preset-1]):juce::String());auto* v=new juce::DynamicObject;for(unsigned p=0;p<9;++p)v->setProperty(name(aion::grizControls[p].name),s.values[p]);o->setProperty("values",juce::var(v));return juce::var(o);}
}
void AionProcessor::serviceGriz(){
 if(latest.generation!=engine.generation())return;
 for(unsigned id=0;id<grizSettings.size();++id){auto& p=grizPending[id];const auto& audio=latest.tracks[id];
  if(p.request){if(p.generation!=engine.generation()||audio.clearEpoch>p.epoch||latest.lastRequestId>=p.request||(audio.grizRequest==p.request&&audio.grizSettingsRevision>p.revision)){
    grizAccepted[id]=p.generation==engine.generation()&&(p.clearing?audio.clearEpoch>p.epoch:audio.clearEpoch==p.epoch&&audio.grizRequest==p.request&&audio.grizSettingsRevision>p.revision);
    if(!grizRestorePending&&!effectsRestore.active&&!grizRestoreFailed)grizSettings[id]=audio.griz;p={};
   }else if(!p.clearing&&!grizRestorePending&&!effectsRestore.active){auto merged=audio.griz;if(aion::patchGrizSettings(merged,grizSettings[id],p.mask))grizSettings[id]=merged;}
  }else if(!grizRestorePending&&!effectsRestore.active&&!grizRestoreFailed){grizSettings[id]=audio.griz;grizAccepted[id]=true;}
 }
}
void AionProcessor::grizCleared(unsigned track,bool all,std::uint32_t request){
 for(unsigned id=0;id<grizSettings.size();++id)if(all||id==track){grizSettings[id]={};grizLastRequest[id]=request;grizAccepted[id]=false;grizPending[id]={request,engine.generation(),latest.tracks[id].clearEpoch,latest.tracks[id].grizSettingsRevision,0,true};noteAcceptedTargetIntent(id);}
 grizRestoreFailed=false;
}
void AionProcessor::grizSnapshot(juce::DynamicObject& out,unsigned id){
 std::lock_guard guard(midiSettingsMutex);out.setProperty("griz",value(grizSettings[id]));const bool pending=grizPending[id].request||grizRestorePending||effectsRestore.active;
 out.setProperty("grizBusy",pending);out.setProperty("grizPending",pending);out.setProperty("grizRequestId",static_cast<juce::int64>(grizLastRequest[id]));out.setProperty("grizFailed",grizRestoreFailed);out.setProperty("grizReady",meterPrepared()&&!pending&&!grizRestoreFailed&&grizAccepted[id]);
}
bool AionProcessor::grizRequest(const juce::var& request,juce::DynamicObject& out){
 const auto fail=[&](const char* why){out.setProperty("error",why);return false;};std::lock_guard guard(midiSettingsMutex);serviceGriz();
 const auto raw=request.getProperty("track",{});if(!raw.isInt()||static_cast<int>(raw)<0||static_cast<unsigned>(static_cast<int>(raw))>=grizSettings.size())return fail("Invalid Griz track");
 const auto id=static_cast<unsigned>(static_cast<int>(raw));const auto action=request.getProperty("action","get").toString();if(action=="get"){grizSnapshot(out,id);return true;}
 const auto gen=request.getProperty("generation",{}),expires=request.getProperty("expiresAt",{});double deadline=0;const double now=static_cast<double>(juce::Time::currentTimeMillis());
 if(!(expires.isInt()||expires.isInt64()||expires.isDouble())||!number(expires,deadline)||!std::isfinite(deadline)||deadline<now||deadline>now+5000)return fail("Griz command expired");
 if(!gen.isInt()||static_cast<int>(gen)!=static_cast<int>(engine.generation())||latest.generation!=engine.generation()||!meterPrepared())return fail("Audio generation changed");
 if(effectsRestore.active||grizRestorePending||eqRestorePending||compressorRestorePending||chainRestorePending||arpRestorePending||driveRestorePending||delayRestorePending||reverbRestorePending||duskRestorePending||zigZRestorePending||grizPending[id].request)return fail("Wait for effects restore/edit/clear acknowledgement");
 if(grizRestoreFailed&&action!="reset")return fail("Griz restore failed; load a valid state or Reset to recover");
 auto next=grizRestoreFailed?latest.tracks[id].griz:grizSettings[id];std::uint16_t mask=0;
 if(action=="enable"||action=="toggle"){const auto b=request.getProperty("enabled",{});if(action=="enable"&&!b.isBool())return fail("Expected Griz boolean");next.enabled=action=="toggle"?!next.enabled:static_cast<bool>(b);mask=0x200;}
 else if(action=="reset"){const bool enabled=next.enabled;next={};next.enabled=enabled;mask=0x1ff;}
 else if(action=="preset"){const auto preset=request.getProperty("preset",{});if(!preset.isString())return fail("Expected Griz preset name");unsigned p=0;for(;p<aion::grizPresetNames.size()&&preset.toString()!=name(aion::grizPresetNames[p]);++p){}if(!aion::applyGrizPreset(next,p+1))return fail("Unknown Griz preset");mask=0x1ff;}
 else if(action=="set"){const auto parameter=request.getProperty("parameter",{}),v=request.getProperty("value",{});double n=0;if(!parameter.isString()||!number(v,n))return fail("Expected Griz numeric parameter/value");unsigned p=0;for(;p<9&&parameter.toString()!=name(aion::grizControls[p].name);++p){}if(!aion::setGrizControl(next,p,n))return fail("Invalid Griz parameter/value");mask=static_cast<std::uint16_t>(1u<<p);}
 else return fail("Unknown Griz action");
 if(nextRequest==UINT32_MAX)return fail("Griz request IDs exhausted");aion::LoopCommand command{aion::LoopAction::griz,id,nextRequest+1,engine.generation()};
 command.griz=next;command.grizClearEpoch=latest.tracks[id].clearEpoch;command.grizMask=mask;if(!engine.enqueueLoop(command))return fail("Griz command queue is full");
 grizSettings[id]=next;grizRestoreFailed=false;grizLastRequest[id]=lastOrdinaryRequest=++nextRequest;grizAccepted[id]=false;noteAcceptedTargetIntent(id);
 grizPending[id]={nextRequest,engine.generation(),command.grizClearEpoch,latest.tracks[id].grizSettingsRevision,mask,false};out.setProperty("queued",true);out.setProperty("requestId",static_cast<juce::int64>(nextRequest));grizSnapshot(out,id);return true;
}
void AionProcessor::saveGriz(juce::ValueTree& state){
 std::lock_guard guard(midiSettingsMutex);serviceGriz();juce::ValueTree bank("LoopGriz");bank.setProperty("version",1,nullptr);
 for(unsigned id=0;id<grizSettings.size();++id){const auto& s=grizSettings[id];juce::ValueTree row("Griz");row.setProperty("track",static_cast<int>(id),nullptr);row.setProperty("enabled",s.enabled,nullptr);row.setProperty("preset",static_cast<int>(s.preset),nullptr);for(unsigned p=0;p<9;++p)row.setProperty(name(aion::grizControls[p].name),exact(s.values[p]),nullptr);bank.appendChild(row,nullptr);}
 state.removeChild(state.getChildWithName("LoopGriz"),nullptr);state.appendChild(bank,nullptr);
}
bool AionProcessor::readGriz(const juce::ValueTree& state,GrizBank& out){
 GrizBank bank{};const auto stored=state.getChildWithName("LoopGriz");if(!stored.isValid()){out=bank;return true;}unsigned count=0;for(const auto& child:state)if(child.hasType("LoopGriz"))++count;
 if(count!=1||stored.getProperty("version").toString()!="1"||stored.getNumChildren()!=static_cast<int>(bank.size()))return false;
 std::array<bool,aion::LoopBank::trackCount> seen{};
 for(const auto& row:stored){unsigned id=0,preset=0;if(!row.hasType("Griz")||row.getNumChildren()||!number(row.getProperty("track"),id)||id>=bank.size()||seen[id]||!number(row.getProperty("preset"),preset)||preset>6)return false;seen[id]=true;auto& s=bank[id];const auto b=row.getProperty("enabled").toString();if(b!="0"&&b!="1")return false;s.enabled=b=="1";s.preset=static_cast<std::uint8_t>(preset);for(unsigned p=0;p<9;++p)if(!number(row.getProperty(name(aion::grizControls[p].name)),s.values[p]))return false;if(!aion::validGrizSettings(s))return false;}
 out=bank;return true;
}
