// SPDX-License-Identifier: AGPL-3.0-only
// Connected factory FULL PRESET target-audio acceptance.
//
// Two real production Processor paths render the same captured/finalized stereo
// loop: (A) public fullPreset/apply, (B) the equivalent native manual controls
// through the public per-effect requests. The expected settings are built by a
// test-local mapper from the unchanged original rawJson embedded in
// FullPresetCatalogData.inc; it never calls compileFullPreset and never copies the
// candidate/get snapshot. This proves native manual equivalence, not original
// browser PCM parity. The harness owns all fixture storage off the audio callback.
#include "plugin/Processor.h"
#include "core/FullPresetCatalog.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace {
thread_local bool watch=false;
thread_local unsigned heapOperations=0;
}
void* operator new(std::size_t n){if(watch)++heapOperations;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{if(watch&&p)++heapOperations;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}
void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}
void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}

namespace {
constexpr double kRate=8000.0;
constexpr unsigned kCaptureFrames=4096;
constexpr unsigned kRenderFrames=8192;
constexpr double kPcmLimit=1e-6;

void check(bool value,const std::string& why){if(!value){std::cerr<<why<<'\n';std::exit(1);}}
std::string text(const juce::String& s){return s.toStdString();}

juce::var snapshot(AionProcessor& p){return p.request({juce::JSON::parse(R"({"operation":"snapshot"})")});}
int generation(AionProcessor& p){return static_cast<int>(snapshot(p)["generation"]);}
juce::var object(std::initializer_list<std::pair<const char*,juce::var>> props){
 auto* o=new juce::DynamicObject;for(const auto& item:props)o->setProperty(item.first,item.second);return juce::var(o);
}
template<class Defs>
int indexOf(const Defs& defs,const juce::String& name){
 for(unsigned i=0;i<defs.size();++i)if(juce::String(defs[i].name.data(),static_cast<int>(defs[i].name.size()))==name)return static_cast<int>(i);
 return -1;
}
template<class Defs,class Values>
juce::var valuesObject(const Defs& defs,const Values& values){
 auto* o=new juce::DynamicObject;
 for(unsigned i=0;i<defs.size();++i){
  const auto name=juce::String(defs[i].name.data(),static_cast<int>(defs[i].name.size()));
  if(name.isEmpty())continue; // Overdrive slot 1 has no original control.
  o->setProperty(name,values[i]);
 }
 return juce::var(o);
}

// Independent oracle: unchanged original rawJson -> approved native descriptors.
struct Oracle {
 aion::LoopFxSettings fx{};
 aion::ArpSettings arp{};
 double bpm=120;std::uint32_t seed=123456789;aion::ArpVoicing voicing=aion::ArpVoicing::original;
 bool valid=false;std::string error;
};

bool buildOracle(const aion::FullPresetRecord& record,double bpm,std::uint32_t seed,aion::ArpVoicing voicing,const aion::LoopFxSettings& baseline,Oracle& out){
 out={};out.bpm=bpm;out.seed=seed;out.voicing=voicing;out.fx=baseline;
 const auto doc=juce::JSON::parse(juce::String::fromUTF8(record.rawJson.data(),static_cast<int>(record.rawJson.size())));
 auto* root=doc.getDynamicObject();if(!root){out.error="raw record is not an object";return false;}
 auto* active=root->getProperty("active").getDynamicObject();
 auto* params=root->getProperty("params").getDynamicObject();
 if(!active||!params){out.error="raw record has no active/params";return false;}
 const auto flag=[&](const char* key){return static_cast<bool>(active->getProperty(key));};
 out.fx.chain=aion::normalizedSignalChain(record.chain);
 if(out.fx.chain.text()!=record.chain){out.error="factory chain is not canonical";return false;}
 out.fx.eq.enabled=flag("eq");out.fx.compressor.enabled=flag("compressor");
 out.fx.dusk.enabled=flag("dusk");out.fx.delay.enabled=flag("delay");
 out.fx.zigZ.enabled=flag("zigZ");out.fx.griz.enabled=flag("griz");
 out.arp.enabled=flag("arpDelay");
 out.fx.drives[static_cast<unsigned>(aion::DriveKind::distortion)].enabled=flag("distortion");
 out.fx.drives[static_cast<unsigned>(aion::DriveKind::overdrive)].enabled=flag("overdrive");
 out.fx.drives[static_cast<unsigned>(aion::DriveKind::fuzz)].enabled=flag("fuzz");
 if(flag("machineReverb")){out.error="Machine reverb is not an available native recipe";return false;}
 if(flag("harmony")){out.error="Harmony is unavailable";return false;}
 out.fx.reverb.enabled=flag("reverb");
 if(out.fx.reverb.enabled)out.fx.reverb.engine=aion::ReverbEngine::convolution;
 const auto map=[&](const char* effect,const auto& defs,auto assign)->bool{
  const auto candidate=params->getProperty(effect);auto* values=candidate.getDynamicObject();
  if(!values)return true;
  for(const auto& property:values->getProperties()){
   const auto name=property.name.toString();
   if(!(property.value.isInt()||property.value.isInt64()||property.value.isDouble()))continue; // room/impulseBuffer
   const auto index=indexOf(defs,name);
   if(index<0){out.error=std::string("unmapped ")+effect+"."+text(name);return false;}
   assign(static_cast<unsigned>(index),static_cast<double>(property.value));
  }
  return true;
 };
 if(out.fx.eq.enabled&&!map("eq",aion::eqParameters,[&](unsigned i,double v){out.fx.eq.values[i]=static_cast<float>(v);}))return false;
 if(out.fx.compressor.enabled&&!map("compressor",aion::compressorParameters,[&](unsigned i,double v){out.fx.compressor.values[i]=static_cast<float>(v);}))return false;
 if(out.fx.delay.enabled&&!map("delay",aion::delayControls,[&](unsigned i,double v){out.fx.delay.values[i]=v;}))return false;
 if(out.fx.dusk.enabled&&!map("dusk",aion::duskControls,[&](unsigned i,double v){out.fx.dusk.values[i]=v;}))return false;
 if(out.fx.zigZ.enabled&&!map("zigZ",aion::zigZControls,[&](unsigned i,double v){out.fx.zigZ.values[i]=v;}))return false;
 if(out.fx.griz.enabled){
  const auto* values=params->getProperty("griz").getDynamicObject();
  if(!values){out.error="missing griz params";return false;}
  for(const auto& property:values->getProperties()){
   const auto name=property.name.toString();
   // Unused stray factory properties never reach the reference graph/worklet.
   if(name=="grainSize"||name=="density"||name=="spread")continue;
   if(!(property.value.isInt()||property.value.isInt64()||property.value.isDouble()))continue;
   const auto index=indexOf(aion::grizControls,name);
   if(index<0){out.error="unmapped griz."+text(name);return false;}
   out.fx.griz.values[static_cast<unsigned>(index)]=static_cast<double>(property.value);
  }
 }
 if(out.arp.enabled&&!map("arpDelay",aion::arpControls,[&](unsigned i,double v){out.arp.values[i]=v;}))return false;
 const auto drive=[&](const char* effect,aion::DriveKind kind){
  auto& drive=out.fx.drives[static_cast<unsigned>(kind)];
  if(!drive.enabled)return true;
  return map(effect,aion::driveControls(kind),[&](unsigned i,double v){drive.values[i]=v;});
 };
 if(!drive("distortion",aion::DriveKind::distortion)||!drive("overdrive",aion::DriveKind::overdrive)||!drive("fuzz",aion::DriveKind::fuzz))return false;
 if(out.fx.reverb.enabled){
  const auto reverb=params->getProperty("reverb").getDynamicObject();
  if(!reverb){out.error="missing reverb params";return false;}
  const auto room=reverb->getProperty("room").toString();
  int roomIndex=-1;
  for(unsigned i=0;i<aion::reverbRooms.size();++i)if(room==juce::String(aion::reverbRooms[i].name.data(),static_cast<int>(aion::reverbRooms[i].name.size())))roomIndex=static_cast<int>(i);
  if(roomIndex<0){out.error="unknown reverb room "+text(room);return false;}
  out.fx.reverb.room=static_cast<aion::ReverbRoom>(roomIndex);
  for(const auto& property:reverb->getProperties()){
   const auto name=property.name.toString();
   if(name=="room"||name=="impulseBuffer")continue;
   const auto index=indexOf(aion::reverbControls,name);
   if(index<0){out.error="unmapped reverb."+text(name);return false;}
   if(property.value.isInt()||property.value.isInt64()||property.value.isDouble())
    out.fx.reverb.values[static_cast<unsigned>(index)]=static_cast<double>(property.value);
  }
 }
 out.arp.preset=0;
 if(!aion::compileArpSettings(out.arp,bpm,seed,out.fx.arp)){out.error="arp compile failed";return false;}
 if(!aion::validEqSettings(out.fx.eq)||!aion::validCompressorSettings(out.fx.compressor)
    ||!aion::validDelaySettings(out.fx.delay)||!aion::validReverbSettings(out.fx.reverb)
    ||!aion::validDuskSettings(out.fx.dusk)||!aion::validZigZSettings(out.fx.zigZ)
    ||!aion::validGrizSettings(out.fx.griz)||!aion::validDriveBank(out.fx.drives)){
  out.error="oracle settings fail native validation";return false;
 }
 out.valid=true;return true;
}

struct Rig {
 std::unique_ptr<AionProcessor> p=std::make_unique<AionProcessor>();
 juce::AudioBuffer<float> audio; juce::MidiBuffer midi;
 explicit Rig(unsigned block):audio(2,static_cast<int>(block)){midi.ensureSize(4096);}
};
struct Harness {
 unsigned block=64;
 Rig a{block},b{block};
 std::vector<float> outAL,outAR,outBL,outBR;
 unsigned long long inputIndex=0;
 explicit Harness(unsigned size):block(size){
  outAL.reserve(kRenderFrames);outAR.reserve(kRenderFrames);outBL.reserve(kRenderFrames);outBR.reserve(kRenderFrames);
 }
 AionProcessor& A(){return *a.p;}AionProcessor& B(){return *b.p;}
 void prepare(){
  for(auto* rig:{&a,&b}){
   rig->p->setPlayConfigDetails(2,2,kRate,static_cast<int>(block));
   rig->p->prepareToPlay(kRate,static_cast<int>(block));
  }
 }
 void pump(bool capture){
  float* la=a.audio.getWritePointer(0);float* ra=a.audio.getWritePointer(1);
  float* lb=b.audio.getWritePointer(0);float* rb=b.audio.getWritePointer(1);
  for(unsigned i=0;i<block;++i){
   float l=0,r=0;
   if(capture){
    const auto n=static_cast<double>(inputIndex+i);
    l=static_cast<float>(0.30*std::sin(n*2.0*3.141592653589793*220.0/kRate)+0.10*std::sin(n*2.0*3.141592653589793*660.0/kRate));
    r=static_cast<float>(0.24*std::sin(n*2.0*3.141592653589793*330.0/kRate)+0.08*std::sin(n*2.0*3.141592653589793*880.0/kRate));
   }
   la[i]=l;ra[i]=r;lb[i]=l;rb[i]=r;
  }
  a.midi.clear();b.midi.clear();
  {watch=true;a.p->processBlock(a.audio,a.midi);b.p->processBlock(b.audio,b.midi);watch=false;}
  check(heapOperations==0,"connected FullPreset callback heap operation");
  a.p->serviceOwnersForTest();b.p->serviceOwnersForTest();
  inputIndex+=block;
 }
 void pumpService(){a.p->serviceOwnersForTest();b.p->serviceOwnersForTest();}
};

juce::var issue(Harness& h,AionProcessor& p,juce::var request){
 for(unsigned attempt=0;attempt<40000;++attempt){
  auto copy=juce::JSON::parse(juce::JSON::toString(request));
  auto* o=copy.getDynamicObject();
  o->setProperty("generation",generation(p));
  o->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
  const auto reply=p.request({copy});
  if(static_cast<bool>(reply["ok"]))return reply;
  h.pump(false);
 }
 check(false,"manual command was never accepted: "+text(juce::JSON::toString(request)));
 return {};
}
void settle(Harness& h,unsigned track){
 for(unsigned attempt=0;attempt<40000;++attempt){
  h.pump(false);
  const auto sa=snapshot(h.A()),sb=snapshot(h.B());
  const auto busy=[&](const juce::var& s){
   const auto row=s["tracks"][static_cast<int>(track)];
   for(const char* key:{"delayBusy","reverbBusy","duskBusy","zigZBusy","grizBusy","arpBusy"})
    if(static_cast<bool>(row[key]))return true;
   return false;
  };
  if(!static_cast<bool>(sa["fullPresetPending"])&&!busy(sa)&&!busy(sb))break;
 }
 for(unsigned n=0;n<300;++n)h.pump(false);
}

void configure(Harness& h){
 struct Parameter {const char* id;double value;};
 const Parameter parameters[]={{"masterGain",1.0},{"inputMonitor",0.0},{"autoPlayAfterRecord",0.0},
  {"metronomeVolume",0.0},{"syncMode",0.0},{"syncBpm",97.5}};
 for(auto* p:{&h.A(),&h.B()}){
  for(const auto& parameter:parameters){
   auto reply=p->request({object({{"operation",juce::var("setParameter")},{"id",juce::var(parameter.id)},{"value",juce::var(parameter.value)}})});
   check(static_cast<bool>(reply["ok"]),"fixture parameter "+std::string(parameter.id));
  }
 }
 h.pump(false);h.pump(false);
}

void capture(Harness& h,unsigned track,unsigned frames){
 for(auto* p:{&h.A(),&h.B()})issue(h,*p,object({{"operation",juce::var("loop")},{"action",juce::var("record")},{"track",juce::var(static_cast<int>(track))}}));
 h.pump(true);
 for(unsigned done=h.block;done<frames;done+=h.block)h.pump(true);
 for(auto* p:{&h.A(),&h.B()})issue(h,*p,object({{"operation",juce::var("loop")},{"action",juce::var("finish")},{"track",juce::var(static_cast<int>(track))}}));
 for(unsigned n=0;n<20000;++n){
  h.pump(false);
  if(h.A().inspectAudioThread(track).track.state==aion::LoopState::stopped
     &&h.B().inspectAudioThread(track).track.state==aion::LoopState::stopped)break;
 }
}

// Compare the recipe-effective state: chain, every enabled flag, and the values
// of enabled effects. Values of disabled effects are not defined by a factory
// recipe (native initial/machine-plate storage can differ) and are bypassed.
bool sameSettings(const aion::LoopFxSettings& s,const aion::LoopView& v){
 if(s.chain.text()!=v.signalChain.text())return false;
 if(s.eq.enabled!=v.equalizer.enabled||(s.eq.enabled&&!(s.eq.values==v.equalizer.values)))return false;
 if(s.compressor.enabled!=v.compressor.enabled||(s.compressor.enabled&&!(s.compressor.values==v.compressor.values)))return false;
 if(s.delay.enabled!=v.delay.enabled||(s.delay.enabled&&!(s.delay==v.delay)))return false;
 if(s.reverb.enabled!=v.reverb.enabled)return false;
 if(s.reverb.enabled&&(s.reverb.engine!=v.reverb.engine||s.reverb.room!=v.reverb.room||!(s.reverb.values==v.reverb.values)))return false;
 if(s.dusk.enabled!=v.dusk.enabled||(s.dusk.enabled&&!(s.dusk==v.dusk)))return false;
 if(s.zigZ.enabled!=v.zigZ.enabled||(s.zigZ.enabled&&!(s.zigZ==v.zigZ)))return false;
 if(s.griz.enabled!=v.griz.enabled||(s.griz.enabled&&!(s.griz==v.griz)))return false;
 for(unsigned kind=0;kind<s.drives.size();++kind){
  if(s.drives[kind].enabled!=v.drives[kind].enabled)return false;
  if(s.drives[kind].enabled&&!(s.drives[kind].values==v.drives[kind].values))return false;
 }
 if(s.arp.enabled!=v.arp.enabled)return false;
 if(s.arp.enabled&&!(s.arp==v.arp))return false;
 return true;
}
std::string settingsDifference(const aion::LoopFxSettings& s,const aion::LoopView& v){
 if(s.chain.text()!=v.signalChain.text())return "chain";
 if(s.eq.enabled!=v.equalizer.enabled||(s.eq.enabled&&!(s.eq.values==v.equalizer.values)))return "eq";
 if(s.compressor.enabled!=v.compressor.enabled||(s.compressor.enabled&&!(s.compressor.values==v.compressor.values)))return "compressor";
 if(s.delay.enabled!=v.delay.enabled||(s.delay.enabled&&!(s.delay==v.delay)))return "delay";
 if(s.reverb.enabled!=v.reverb.enabled)return "reverb.enabled";
 if(s.reverb.enabled&&(s.reverb.engine!=v.reverb.engine||s.reverb.room!=v.reverb.room||!(s.reverb.values==v.reverb.values)))return "reverb";
 if(s.dusk.enabled!=v.dusk.enabled||(s.dusk.enabled&&!(s.dusk==v.dusk)))return "dusk";
 if(s.zigZ.enabled!=v.zigZ.enabled||(s.zigZ.enabled&&!(s.zigZ==v.zigZ)))return "zigZ";
 if(s.griz.enabled!=v.griz.enabled||(s.griz.enabled&&!(s.griz==v.griz)))return "griz";
 for(unsigned kind=0;kind<s.drives.size();++kind){
  if(s.drives[kind].enabled!=v.drives[kind].enabled)return "drive enabled";
  if(s.drives[kind].enabled&&!(s.drives[kind].values==v.drives[kind].values))return "drive values";
 }
 if(s.arp.enabled!=v.arp.enabled)return "arp enabled";
 if(s.arp.enabled&&!(s.arp==v.arp))return "arp";
 return {};
}

void applyManual(Harness& h,unsigned track,const Oracle& oracle){
 auto& p=h.B();
 const auto& fx=oracle.fx;
 // Chain order first.
 issue(h,p,object({{"operation",juce::var("signalChain")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"order",juce::var(juce::String(fx.chain.text().data(),static_cast<int>(fx.chain.text().size())))}}));
 if(fx.eq.enabled){
  issue(h,p,object({{"operation",juce::var("equalizer")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"values",valuesObject(aion::eqParameters,fx.eq.values)}}));
  issue(h,p,object({{"operation",juce::var("equalizer")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 if(fx.compressor.enabled){
  issue(h,p,object({{"operation",juce::var("compressor")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"values",valuesObject(aion::compressorParameters,fx.compressor.values)}}));
  issue(h,p,object({{"operation",juce::var("compressor")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 for(const auto kind:{aion::DriveKind::distortion,aion::DriveKind::overdrive,aion::DriveKind::fuzz}){
  const auto& drive=fx.drives[static_cast<unsigned>(kind)];
  if(!drive.enabled)continue;
  const auto name=juce::String(aion::driveNames[static_cast<unsigned>(kind)].data(),static_cast<int>(aion::driveNames[static_cast<unsigned>(kind)].size()));
  issue(h,p,object({{"operation",juce::var("drive")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"effect",juce::var(name)},{"values",valuesObject(aion::driveControls(kind),drive.values)}}));
  issue(h,p,object({{"operation",juce::var("drive")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"effect",juce::var(name)},{"enabled",juce::var(true)}}));
 }
 if(fx.delay.enabled){
  for(unsigned i=0;i<aion::delayControls.size();++i){
   const auto name=juce::String(aion::delayControls[i].name.data(),static_cast<int>(aion::delayControls[i].name.size()));
   issue(h,p,object({{"operation",juce::var("delay")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"parameter",juce::var(name)},{"value",juce::var(fx.delay.values[i])}}));
  }
  issue(h,p,object({{"operation",juce::var("delay")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 if(fx.reverb.enabled){
  issue(h,p,object({{"operation",juce::var("reverb")},{"action",juce::var("engine")},{"track",juce::var(static_cast<int>(track))},{"engine",juce::var("convolution")}}));
  const auto room=juce::String(aion::reverbRooms[static_cast<unsigned>(fx.reverb.room)].name.data(),static_cast<int>(aion::reverbRooms[static_cast<unsigned>(fx.reverb.room)].name.size()));
  issue(h,p,object({{"operation",juce::var("reverb")},{"action",juce::var("room")},{"track",juce::var(static_cast<int>(track))},{"room",juce::var(room)}}));
  for(unsigned i=0;i<aion::reverbControls.size();++i){
   const auto name=juce::String(aion::reverbControls[i].name.data(),static_cast<int>(aion::reverbControls[i].name.size()));
   issue(h,p,object({{"operation",juce::var("reverb")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"parameter",juce::var(name)},{"value",juce::var(fx.reverb.values[i])}}));
  }
  issue(h,p,object({{"operation",juce::var("reverb")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 if(fx.dusk.enabled){
  for(unsigned i=0;i<aion::duskControls.size();++i){
   const auto name=juce::String(aion::duskControls[i].name.data(),static_cast<int>(aion::duskControls[i].name.size()));
   issue(h,p,object({{"operation",juce::var("dusk")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"parameter",juce::var(name)},{"value",juce::var(fx.dusk.values[i])}}));
  }
  issue(h,p,object({{"operation",juce::var("dusk")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 if(fx.zigZ.enabled){
  for(unsigned i=0;i<aion::zigZControls.size();++i){
   const auto name=juce::String(aion::zigZControls[i].name.data(),static_cast<int>(aion::zigZControls[i].name.size()));
   issue(h,p,object({{"operation",juce::var("zigZ")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"parameter",juce::var(name)},{"value",juce::var(fx.zigZ.values[i])}}));
  }
  issue(h,p,object({{"operation",juce::var("zigZ")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 if(fx.griz.enabled){
  for(unsigned i=0;i<aion::grizControls.size();++i){
   const auto name=juce::String(aion::grizControls[i].name.data(),static_cast<int>(aion::grizControls[i].name.size()));
   issue(h,p,object({{"operation",juce::var("griz")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"parameter",juce::var(name)},{"value",juce::var(fx.griz.values[i])}}));
  }
  issue(h,p,object({{"operation",juce::var("griz")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 if(fx.arp.enabled){
  issue(h,p,object({{"operation",juce::var("arp")},{"action",juce::var("voice")},{"track",juce::var(static_cast<int>(track))},{"voicing",juce::var(oracle.voicing==aion::ArpVoicing::loose?"loose":"original")}}));
  for(unsigned i=0;i<aion::arpControls.size();++i){
   const auto name=juce::String(aion::arpControls[i].name.data(),static_cast<int>(aion::arpControls[i].name.size()));
   issue(h,p,object({{"operation",juce::var("arp")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"parameter",juce::var(name)},{"value",juce::var(oracle.arp.values[i])}}));
  }
  issue(h,p,object({{"operation",juce::var("arp")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 settle(h,track);
}

bool reachOracle(Harness& h,unsigned track,const Oracle& oracle,bool applyAgain){
 for(unsigned attempt=0;attempt<3;++attempt){
  if(applyAgain)applyManual(h,track,oracle);
  for(unsigned n=0;n<20000;++n){
   h.pump(false);
   if(sameSettings(oracle.fx,h.B().inspectAudioThread(track).track))return true;
  }
  applyAgain=true;
 }
 return false;
}

void applyPreset(Harness& h,unsigned track,const char* name){
 auto reply=issue(h,h.A(),object({{"operation",juce::var("fullPreset")},{"action",juce::var("apply")},{"track",juce::var(static_cast<int>(track))},{"name",juce::var(name)}}));
 check(static_cast<bool>(reply["ok"]),"full preset admission "+std::string(name));
 for(unsigned n=0;n<40000&&h.A().fullPresetPending();++n)h.pump(false);
 const auto state=snapshot(h.A());
 const auto terminal=state["fullPresetTerminal"];
 check(static_cast<bool>(terminal["present"])&&terminal["status"].toString()=="ready"
   &&static_cast<bool>(terminal["accepted"])&&static_cast<bool>(terminal["audioReady"]),
   "full preset did not reach the exact ready terminal: "+text(juce::JSON::toString(terminal)));
}

void renderCompare(Harness& h,unsigned track){
 for(auto* p:{&h.A(),&h.B()})
  issue(h,*p,object({{"operation",juce::var("loop")},{"action",juce::var("play")},{"track",juce::var(static_cast<int>(track))}}));
 // First block asserts both sources started with the same identity.
 h.pump(false);
 const auto a=h.A().inspectAudioThread(track).track;
 const auto b=h.B().inspectAudioThread(track).track;
 check(a.state==aion::LoopState::playing&&b.state==aion::LoopState::playing,"both targets are playing");
 check(a.length==b.length&&a.length>0,"captured PCM length is nonzero and equal");
 check(a.waveformId==b.waveformId&&a.waveformId>0,"captured waveform identity is equal and nonzero");
 check(a.undoCount==b.undoCount&&a.redoCount==b.redoCount,"history identity is equal");
 for(unsigned i=0;i<h.block;++i){
  h.outAL.push_back(h.a.audio.getSample(0,static_cast<int>(i)));h.outAR.push_back(h.a.audio.getSample(1,static_cast<int>(i)));
  h.outBL.push_back(h.b.audio.getSample(0,static_cast<int>(i)));h.outBR.push_back(h.b.audio.getSample(1,static_cast<int>(i)));
 }
 for(unsigned done=h.block;done<kRenderFrames;done+=h.block){
  h.pump(false);
  for(unsigned i=0;i<h.block;++i){
   h.outAL.push_back(h.a.audio.getSample(0,static_cast<int>(i)));h.outAR.push_back(h.a.audio.getSample(1,static_cast<int>(i)));
   h.outBL.push_back(h.b.audio.getSample(0,static_cast<int>(i)));h.outBR.push_back(h.b.audio.getSample(1,static_cast<int>(i)));
  }
 }
 const auto after=h.A().inspectAudioThread(track).track;
 const auto afterB=h.B().inspectAudioThread(track).track;
 check(after.length==afterB.length&&after.position==afterB.position&&after.state==afterB.state,"transport identity after playback");
 double peakA=0,rmsA=0,peakB=0,maxError=0,maxRatio=0;
 std::size_t worstIndex=0;
 const auto compareSample=[&](float first,float second,std::size_t index){
  peakA=std::max(peakA,static_cast<double>(std::abs(first)));
  peakB=std::max(peakB,static_cast<double>(std::abs(second)));
  rmsA+=static_cast<double>(first)*static_cast<double>(first);
  const double error=std::abs(static_cast<double>(first)-static_cast<double>(second));
  maxError=std::max(maxError,error);
  const double scale=std::max(1.0,std::max(std::abs(static_cast<double>(first)),std::abs(static_cast<double>(second))));
  const double ratio=error/scale;
  if(ratio>maxRatio){maxRatio=ratio;worstIndex=index;}
 };
 for(std::size_t i=0;i<h.outAL.size();++i){
  compareSample(h.outAL[i],h.outBL[i],i);
  compareSample(h.outAR[i],h.outBR[i],i);
 }
 rmsA=std::sqrt(rmsA/static_cast<double>(h.outAL.size()*2));
 check(peakA>1e-4&&peakB>1e-4,"rendered target audio is nonzero");
 check(maxRatio<=kPcmLimit,"paired stereo PCM differs beyond 1e-6: maxError="+std::to_string(maxError)
  +" ratio="+std::to_string(maxRatio)+" at sample "+std::to_string(worstIndex)+" peak="+std::to_string(peakA));
 std::cout<<"PASS connected factory audio: track "<<track<<" peak="<<peakA<<" rms="<<rmsA<<" maxError="<<maxError<<'\n';
}

void resetAndSettle(Harness& h,unsigned track,const Oracle& oracle){
 // Production stopped-lifecycle reset: same rate/capacity keeps the captured
 // clips, resets callback DSP/timeline state and re-adopts each side's confirmed
 // settings through the ordinary restore path at the same relative callback.
 for(auto* p:{&h.A(),&h.B()})p->prepareToPlay(kRate,static_cast<int>(h.block));
 for(unsigned n=0;n<60000;++n){
  h.pump(false);
  const auto sa=snapshot(h.A()),sb=snapshot(h.B());
  const auto busy=[&](const juce::var& s){
   const auto row=s["tracks"][static_cast<int>(track)];
   for(const char* key:{"delayBusy","reverbBusy","duskBusy","zigZBusy","grizBusy","arpBusy"})
    if(static_cast<bool>(row[key]))return true;
   return static_cast<bool>(s["fullPresetPending"]);
  };
  if(!busy(sa)&&!busy(sb)&&sameSettings(oracle.fx,h.A().inspectAudioThread(track).track)
     &&sameSettings(oracle.fx,h.B().inspectAudioThread(track).track))break;
 }
 for(unsigned n=0;n<300;++n)h.pump(false);
 check(h.A().inspectAudioThread(track).track.length>0&&h.B().inspectAudioThread(track).track.length>0,
  "reprepare preserved the captured target PCM");
}

void alignStatefulEffects(Harness& h,unsigned track,const Oracle& oracle){
 // Prepared/tail effects keep per-instance state histories (delay ring content
 // and pan LFO, reverb convolution tail, granular positions, Arp timeline). The
 // two setup paths reach the same settings at different callbacks, so restarting
 // each enabled effect with the SAME production disable/enable pair on both sides
 // gives both engines an identical zero-input state at the same frame. Settings
 // are re-checked afterwards.
 struct Enabled {const char* operation;bool on;};
 const Enabled effects[]={{"delay",oracle.fx.delay.enabled},{"reverb",oracle.fx.reverb.enabled},
  {"dusk",oracle.fx.dusk.enabled},{"zigZ",oracle.fx.zigZ.enabled},
  {"griz",oracle.fx.griz.enabled},{"arp",oracle.fx.arp.enabled}};
 for(const auto& effect:effects){
  if(!effect.on)continue;
  for(auto* p:{&h.A(),&h.B()})
   issue(h,*p,object({{"operation",juce::var(effect.operation)},{"action",juce::var("enable")},
    {"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(false)}}));
  settle(h,track);
  for(auto* p:{&h.A(),&h.B()})
   issue(h,*p,object({{"operation",juce::var(effect.operation)},{"action",juce::var("enable")},
    {"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
  settle(h,track);
 }
 check(sameSettings(oracle.fx,h.A().inspectAudioThread(track).track)&&sameSettings(oracle.fx,h.B().inspectAudioThread(track).track),
  "state alignment changed the recipe settings");
}

void alignPhaseEffects(Harness& h,unsigned track,const Oracle& oracle){
 // ZigZ keeps a per-instance LFO phase that advances only while enabled. The two
 // setup paths enable it at different callbacks, so the phase histories differ by
 // a few blocks after an otherwise identical commit. A live Phase edit is the
 // production restart gesture; applying the same pair of edits to both sides at
 // the same callback restarts both LFOs and restores the recipe's exact phase.
 if(!oracle.fx.zigZ.enabled)return;
 const double phase=oracle.fx.zigZ.values[2];
 const double alternate=phase<0.5?phase+0.5:phase-0.5;
 for(auto* p:{&h.A(),&h.B()})
  issue(h,*p,object({{"operation",juce::var("zigZ")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},
   {"parameter",juce::var("phase")},{"value",juce::var(alternate)}}));
 settle(h,track);
 for(auto* p:{&h.A(),&h.B()})
  issue(h,*p,object({{"operation",juce::var("zigZ")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},
   {"parameter",juce::var("phase")},{"value",juce::var(phase)}}));
 settle(h,track);
 check(sameSettings(oracle.fx,h.A().inspectAudioThread(track).track)&&sameSettings(oracle.fx,h.B().inspectAudioThread(track).track),
  "phase alignment changed the recipe settings");
}

struct Window {std::vector<float> al,ar,bl,br;};
void collect(Harness& h,unsigned blocks,Window& window){
 window={};window.al.reserve(blocks*h.block);window.ar.reserve(blocks*h.block);
 window.bl.reserve(blocks*h.block);window.br.reserve(blocks*h.block);
 for(unsigned n=0;n<blocks;++n){
  h.pump(false);
  for(unsigned i=0;i<h.block;++i){
   window.al.push_back(h.a.audio.getSample(0,static_cast<int>(i)));window.ar.push_back(h.a.audio.getSample(1,static_cast<int>(i)));
   window.bl.push_back(h.b.audio.getSample(0,static_cast<int>(i)));window.br.push_back(h.b.audio.getSample(1,static_cast<int>(i)));
  }
 }
}
double pairDiff(const Window& window){
 double difference=0;
 for(std::size_t i=0;i<window.al.size();++i){
  difference=std::max(difference,static_cast<double>(std::abs(window.al[i]-window.bl[i])));
  difference=std::max(difference,static_cast<double>(std::abs(window.ar[i]-window.br[i])));
 }
 return difference;
}
double windowDiff(const Window& first,const Window& second){
 check(first.al.size()==second.al.size(),"window sizes match");
 double difference=0;
 for(std::size_t i=0;i<first.al.size();++i){
  difference=std::max(difference,static_cast<double>(std::abs(first.al[i]-second.al[i])));
  difference=std::max(difference,static_cast<double>(std::abs(first.ar[i]-second.ar[i])));
 }
 return difference;
}
void solo(Harness& h,unsigned track,bool on){
 for(auto* p:{&h.A(),&h.B()})
  issue(h,*p,object({{"operation",juce::var("loop")},{"action",juce::var("solo")},
   {"track",juce::var(static_cast<int>(track))},{"value",juce::var(on?1.0:0.0)}}));
 // Both processors are pumped in lockstep; let any mute/solo crossfade finish
 // before the isolation window so the window is a settled comparison.
 for(unsigned n=0;n<300;++n)h.pump(false);
}
juce::var sendOnce(AionProcessor& p,juce::var request){
 auto copy=juce::JSON::parse(juce::JSON::toString(request));
 auto* o=copy.getDynamicObject();
 o->setProperty("generation",generation(p));
 o->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
 return p.request({copy});
}

// Small connected transition/isolation selection: preset on an already playing
// target, a newer manual edit after adoption, cancellation before commit, and an
// independently playing nonmember kept unchanged. The broader OOM/STOP/prepare/
// tempo ownership matrix is covered by the existing full-preset suites.
void transitionCases(unsigned block){
 Harness h(block);h.prepare();configure(h);
 capture(h,0,kCaptureFrames);capture(h,1,kCaptureFrames);
 for(auto* p:{&h.A(),&h.B()})for(const unsigned track:{0u,1u})
  issue(h,*p,object({{"operation",juce::var("loop")},{"action",juce::var("play")},{"track",juce::var(static_cast<int>(track))}}));
 for(unsigned n=0;n<4;++n)h.pump(false);
 Window baseline;collect(h,4,baseline);
 check(pairDiff(baseline)<=kPcmLimit,"paired untouched playback baseline differs");
 check(h.A().inspectAudioThread(0).track.state==aion::LoopState::playing
   &&h.A().inspectAudioThread(1).track.state==aion::LoopState::playing,"both fixture tracks play");
 // Preset applied to the already playing target.
 applyPreset(h,0,"Voice (Lead)");
 settle(h,0);
 const auto listening=h.A().inspectAudioThread(0).track;
 const auto reference=h.B().inspectAudioThread(0).track;
 check(listening.state==aion::LoopState::playing,"target keeps playing after the live preset");
 check(listening.length==reference.length&&listening.waveformId==reference.waveformId
   &&listening.undoCount==reference.undoCount&&listening.redoCount==reference.redoCount,
   "live preset preserves the target clip/history identity");
 Window afterPreset;collect(h,8,afterPreset);
 check(pairDiff(afterPreset)>1e-3,"live preset must change the target rendering");
 // Independent nonmember isolated by solo; the target preset cannot touch it.
 solo(h,1,true);
 Window nonmember;collect(h,4,nonmember);
 check(pairDiff(nonmember)<=kPcmLimit,"independent playing nonmember differs after the target preset: "+std::to_string(pairDiff(nonmember)));
 solo(h,1,false);
 // Newer manual target edit after adoption keeps the ready/audio fact but not
 // the presentation match; the clip and the nonmember stay unchanged.
 issue(h,h.A(),object({{"operation",juce::var("signalChain")},{"action",juce::var("set")},
  {"track",juce::var(0)},{"order",juce::var("Q")}}));
 settle(h,0);
 const auto edited=snapshot(h.A());
 const auto terminal=edited["fullPresetTerminal"];
 check(static_cast<bool>(terminal["present"])&&terminal["status"].toString()=="ready"
   &&static_cast<bool>(terminal["audioReady"]),"newer edit keeps the proven ready/audio fact");
 check(!static_cast<bool>(terminal["settingsMatch"]),"newer edit invalidates the presentation match");
 const auto editedTrack=h.A().inspectAudioThread(0).track;
 check(editedTrack.length==reference.length&&editedTrack.waveformId==reference.waveformId
   &&editedTrack.undoCount==reference.undoCount,"newer edit preserves clip/history identity");
 Window afterEdit;collect(h,8,afterEdit);
 check(windowDiff(afterPreset,afterEdit)>1e-3,"newer chain edit must change the target rendering");
 solo(h,1,true);
 Window nonmemberAfter;collect(h,4,nonmemberAfter);
 check(pairDiff(nonmemberAfter)<=kPcmLimit,"nonmember stays isolated across the newer target edit: "+std::to_string(pairDiff(nonmemberAfter)));
 solo(h,1,false);
 // Cancellation before commit: DEL arrives before the admitted preset can adopt.
 const auto cancelled=sendOnce(h.A(),object({{"operation",juce::var("fullPreset")},{"action",juce::var("apply")},
  {"track",juce::var(0)},{"name",juce::var("Style: Dub")}}));
 check(static_cast<bool>(cancelled["ok"]),"cancellation fixture preset admitted");
 const auto requestId=static_cast<juce::int64>(cancelled["requestId"]);
 const auto cleared=sendOnce(h.A(),object({{"operation",juce::var("loop")},{"action",juce::var("clear")},
  {"track",juce::var(0)}}));
 check(static_cast<bool>(cleared["ok"]),"DEL admitted while the preset is pending");
 for(unsigned n=0;n<40000;++n){
  h.pump(false);
  const auto state=snapshot(h.A());
  if(!static_cast<bool>(state["fullPresetPending"])
     &&static_cast<juce::int64>(state["fullPresetTerminal"]["request"])==requestId)break;
 }
 const auto afterCancel=snapshot(h.A());
 const auto cancelledTerminal=afterCancel["fullPresetTerminal"];
 check(static_cast<juce::int64>(cancelledTerminal["request"])==requestId
   &&cancelledTerminal["status"].toString()!="ready",
   "a DEL before commit must produce a non-ready terminal for its own request");
 check(h.A().inspectAudioThread(0).track.length==0,"the cancelled target was cleared");
 check(h.A().inspectAudioThread(1).track.state==aion::LoopState::playing,
   "the independent nonmember keeps playing after the cancelled target");
 solo(h,1,true);
 Window nonmemberAfterCancel;collect(h,4,nonmemberAfterCancel);
 check(pairDiff(nonmemberAfterCancel)<=kPcmLimit,"nonmember is unchanged by the cancelled preset: "+std::to_string(pairDiff(nonmemberAfterCancel)));
 solo(h,1,false);
 std::cout<<"PASS connected factory transitions: live preset, newer edit, DEL-before-commit and independent nonmember isolation\n";
}

void runCase(unsigned block,unsigned index,unsigned track,bool audio){
 const auto& record=aion::fullPresetAt(index);
 Harness h(block);
 h.prepare();configure(h);
 capture(h,track,kCaptureFrames);
 // The recipe replaces only its active effects. Preserve the target's native
 // pre-apply values for inactive effects so the oracle models the actual
 // "disabled/inactive" state instead of an unrelated zero/default construction.
 const auto baselineView=h.A().inspectAudioThread(track).track;
 aion::LoopFxSettings baseline;
 baseline.eq=baselineView.equalizer;baseline.compressor=baselineView.compressor;baseline.chain=baselineView.signalChain;
 baseline.drives=baselineView.drives;baseline.delay=baselineView.delay;baseline.reverb=baselineView.reverb;
 baseline.dusk=baselineView.dusk;baseline.zigZ=baselineView.zigZ;baseline.griz=baselineView.griz;baseline.arp=baselineView.arp;
 Oracle oracle;
 check(buildOracle(record,97.5,123456789,aion::ArpVoicing::original,baseline,oracle),
  "oracle build "+std::string(record.name)+": "+oracle.error);
 applyPreset(h,track,std::string(record.name).c_str());
 {
  const auto actual=h.A().inspectAudioThread(track).track;
  if(!sameSettings(oracle.fx,actual)){
   const auto& expected=oracle.fx.reverb;
   std::cerr<<"ORACLE reverb enabled="<<expected.enabled<<" room="<<static_cast<int>(expected.room)<<" engine="<<static_cast<int>(expected.engine)
    <<" preset="<<static_cast<int>(expected.preset)<<" conv="<<static_cast<int>(expected.convolutionPreset)<<" machine="<<static_cast<int>(expected.machinePreset)<<" values=";
   for(auto value:expected.values)std::cerr<<value<<',';
   std::cerr<<" plate=";for(auto value:expected.plate)std::cerr<<value<<',';
   std::cerr<<"\nACTUAL reverb enabled="<<actual.reverb.enabled<<" room="<<static_cast<int>(actual.reverb.room)<<" engine="<<static_cast<int>(actual.reverb.engine)
    <<" preset="<<static_cast<int>(actual.reverb.preset)<<" conv="<<static_cast<int>(actual.reverb.convolutionPreset)<<" machine="<<static_cast<int>(actual.reverb.machinePreset)<<" values=";
   for(auto value:actual.reverb.values)std::cerr<<value<<',';
   std::cerr<<" plate=";for(auto value:actual.reverb.plate)std::cerr<<value<<',';
   std::cerr<<'\n';
  }
  check(sameSettings(oracle.fx,actual),
   "factory apply does not equal the independent oracle: "+std::string(record.name)+" differs at "+settingsDifference(oracle.fx,actual));
 }
 applyManual(h,track,oracle);
 check(reachOracle(h,track,oracle,false),"manual settings did not settle to the oracle: "+std::string(record.name));
 check(sameSettings(oracle.fx,h.B().inspectAudioThread(track).track),"manual path does not equal the oracle at "+settingsDifference(oracle.fx,h.B().inspectAudioThread(track).track));
 if(audio){resetAndSettle(h,track,oracle);alignStatefulEffects(h,track,oracle);alignPhaseEffects(h,track,oracle);renderCompare(h,track);}
 std::cout<<"PASS connected factory settings: "<<record.name<<" target "<<track<<'\n';
}
}

int main(int argc,char** argv){
 juce::ScopedJuceInitialiser_GUI gui;
 const auto block=argc>1?static_cast<unsigned>(juce::String(argv[1]).getIntValue()):64;
 check(block==64||block==128,"usage: full_preset_audio_tests [64|128] [recipeIndex:target]");
 const juce::String only=argc>2?juce::String(argv[2]):juce::String();
 unsigned ready=0;
 for(std::size_t index=0;index<aion::fullPresetCount();++index){
  const auto& record=aion::fullPresetAt(index);
  Oracle probe;
  if(!buildOracle(record,97.5,123456789,aion::ArpVoicing::original,aion::LoopFxSettings{},probe))continue; // unavailable recipes
  ++ready;
  for(const unsigned track:{0u,19u}){
   const auto tag=juce::String(static_cast<int>(index))+":"+juce::String(static_cast<int>(track));
   if(only.isNotEmpty()&&only!=tag)continue;
   runCase(block,index,track,true);
  }
 }
 check(ready==18,"exactly the 18 supported factory recipes are available");
 if(only.isEmpty())transitionCases(block);
 std::cout<<"PASS connected factory target audio "<<block<<" samples: "<<ready<<" available recipes, targets 0/19, independent manual oracle, nonzero stereo PCM at 1e-6\n";
 return 0;
}
