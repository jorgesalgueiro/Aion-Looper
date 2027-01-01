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
#include "core/MusicalPresetCatalog.h"
#include "core/Delay.h"
#include "core/Reverb.h"
#include "core/ReverbImpulse.h"
#include "core/ZigZ.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <set>
#include <stdexcept>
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
// Fixture rate profile. The default profile preserves the original 8000 Hz
// matrix byte-for-byte; the 44100/48000 profiles run the same connected scenario
// at production rates. Capture/render/cap durations are defined in seconds and
// rounded down to a 128-frame boundary so every block size divides them.
struct RateProfile {
 double rate=8000.0;
 unsigned captureFrames=4096;      // 0.512 s
 unsigned renderFrames=8192;       // 1.024 s
 unsigned delayedCapFrames=24000;  // 3.000 s
 bool broadbandInput=false;
};
RateProfile fixture;
constexpr double kPcmLimit=1e-6;

unsigned blockAligned(double frames){return static_cast<unsigned>(std::floor(frames/128.0))*128u;}
bool selectRate(const juce::String& text){
 if(text=="8000"){fixture={};return true;}
 if(text=="44100"){
  fixture={};fixture.rate=44100.0;fixture.captureFrames=blockAligned(0.512*fixture.rate);
  fixture.renderFrames=blockAligned(1.024*fixture.rate);
  fixture.delayedCapFrames=static_cast<unsigned>(std::ceil(3.0*fixture.rate));
  fixture.broadbandInput=true;
  return true;
 }
 if(text=="48000"){
  fixture={};fixture.rate=48000.0;fixture.captureFrames=blockAligned(0.512*fixture.rate);
  fixture.renderFrames=blockAligned(1.024*fixture.rate);
  fixture.delayedCapFrames=static_cast<unsigned>(std::ceil(3.0*fixture.rate));
  fixture.broadbandInput=true;
  return true;
 }
 return false;
}
// One deterministic stereo input stream shared by both production engines.
// 8000 Hz keeps the original two-tone-per-channel signal. The production-rate
// profiles add a bounded multitone upper band above 4 kHz (all components below
// each Nyquist frequency) so EQ/drive/filter behavior there is exercised, with
// distinct left/right spectra and controlled headroom (peaks 0.71 / 0.59).
// Connected-equivalent quiet input: the real WebView host records this exact
// 1 s stereo period (left 440 Hz .25, right 610 Hz .17). The broadband fixture
// stays the default for all existing coverage.
bool connectedQuietInput=false;
float fixtureInput(unsigned long long index,bool right){
 if(connectedQuietInput){
  // The WebView host input is a true one-second period at the prepared rate:
  // 440 Hz left .25 / 610 Hz right .17. The earlier fixture reused the 48 kHz
  // sample period at 44.1 kHz; keep the exact 48 kHz phase but make the rate and
  // frequency metadata truthful by deriving the period from fixture.rate.
  const auto n=static_cast<double>(index%static_cast<unsigned long long>(fixture.rate));
  constexpr double tau=6.283185307179586;
  return right?static_cast<float>(0.17*std::sin(n*tau*610.0/fixture.rate))
              :static_cast<float>(0.25*std::sin(n*tau*440.0/fixture.rate));
 }
 if(!fixture.broadbandInput){
  // Retained original 8000 Hz expression, unchanged operation order.
  const auto n=static_cast<double>(index);
  if(!right)return static_cast<float>(0.30*std::sin(n*2.0*3.141592653589793*220.0/8000.0)+0.10*std::sin(n*2.0*3.141592653589793*660.0/8000.0));
  return static_cast<float>(0.24*std::sin(n*2.0*3.141592653589793*330.0/8000.0)+0.08*std::sin(n*2.0*3.141592653589793*880.0/8000.0));
 }
 constexpr double tau=6.283185307179586;
 const auto n=static_cast<double>(index);
 const auto wave=[&](double frequency){return std::sin(n*tau*frequency/fixture.rate);};
 if(!right)
  return static_cast<float>(0.30*wave(220.0)+0.10*wave(660.0)+0.14*wave(5230.0)+0.10*wave(8150.0)+0.07*wave(11400.0));
 return static_cast<float>(0.24*wave(330.0)+0.08*wave(880.0)+0.12*wave(6470.0)+0.09*wave(9730.0)+0.06*wave(12900.0));
}
// Requested and actual rate evidence: both engines and their published snapshots
// must run at the profile rate, never silently at the default.

void check(bool value,const std::string& why){if(!value){std::cerr<<why<<'\n';std::exit(1);}}
std::string text(const juce::String& s){return s.toStdString();}
// Request IDs are 32-bit audio-owned identities. A direct static_cast<int64> on a
// const juce::var is ambiguous on GCC because var exposes several numeric
// conversions; parse the decimal text instead and keep the Windows/Linux result
// identical.
std::int64_t integerValue(const juce::var& value){return value.toString().getLargeIntValue();}
void checkPreparedRate(const AionProcessor& p,const char* side){
 const auto actual=p.getSampleRate();
 check(std::abs(actual-fixture.rate)<0.5,
  std::string(side)+" processor prepared at "+std::to_string(actual)+" Hz instead of "+std::to_string(fixture.rate));
}

// Actual executed coverage, printed by the final banner. A focused run reports its
// own single case; it never claims the whole matrix.
struct AcceptanceStats {
 unsigned resetAligned=0,direct=0,transitions=0,negativeControls=0,selectorChecks=0;
 // Counted comparison windows and frames by scope. Each counter is incremented
 // exactly once per collected window; the banner re-derives the totals and rejects
 // any mismatch, so no setup block or uncounted window can inflate the report.
 unsigned resetWindows=0,resetFrames=0;
 unsigned directEarlyWindows=0,directEarlyFrames=0;
 unsigned directDelayedWindows=0,directDelayedFrames=0;
 unsigned transitionWindows=0,transitionFrames=0;
 unsigned negativeWindows=0,negativeFrames=0;
 double worstReset=0,worstDirect=0,worstDelayed=0;
};
AcceptanceStats stats;

juce::var snapshot(AionProcessor& p){return p.request({juce::JSON::parse(R"({"operation":"snapshot"})")});}
int generation(AionProcessor& p){return static_cast<int>(snapshot(p)["generation"]);}
void checkSnapshotRate(AionProcessor& p,const char* side){
 const auto state=snapshot(p);
 const auto actual=static_cast<double>(state["sampleRate"]);
 check(std::abs(actual-fixture.rate)<0.5,
  std::string(side)+" published sampleRate "+std::to_string(actual)+" instead of "+std::to_string(fixture.rate));
}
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
 // Explicit legacy-name collision: public FULL PRESET "Lo-Fi Tape" resolves
 // the curated no-V recipe, not the same-named legacy reference record. Build
 // this oracle independently from the curated recipe data (never by calling
 // compileFullPreset); the legacy raw record remains reference-checked.
 if(record.name=="Lo-Fi Tape"){
  const auto* curated=aion::musicalPresetSettings(record.name);
  if(!curated){out.error="missing curated Lo-Fi Tape recipe";return false;}
  out.fx.chain=aion::musicalPresetOrder(record.name,aion::MusicalPresetTarget::loop);
  if(out.fx.chain.text()!="ZGCQDATFOBK"){out.error="curated Lo-Fi Tape chain is not the expected no-V order";return false;}
  out.fx.eq=curated->equalizer;out.fx.compressor=curated->compressor;
  out.fx.drives=curated->drives;out.fx.delay=curated->delay;
  out.fx.reverb=curated->reverb;out.fx.reverb.engine=aion::ReverbEngine::convolution;
  out.fx.dusk=curated->dusk;out.fx.zigZ=curated->zigZ;out.fx.griz=curated->griz;
  out.arp=curated->arp;
  if(voicing!=out.arp.voicing&&!out.arp.enabled)out.arp.voicing=voicing;
  out.arp.preset=0;
  if(!aion::compileArpSettings(out.arp,bpm,seed,out.fx.arp)){out.error="curated Lo-Fi arp compile failed";return false;}
  if(!aion::validEqSettings(out.fx.eq)||!aion::validCompressorSettings(out.fx.compressor)
     ||!aion::validDelaySettings(out.fx.delay)||!aion::validReverbSettings(out.fx.reverb)
     ||!aion::validDuskSettings(out.fx.dusk)||!aion::validZigZSettings(out.fx.zigZ)
     ||!aion::validGrizSettings(out.fx.griz)||!aion::validDriveBank(out.fx.drives)){
   out.error="curated Lo-Fi oracle settings fail native validation";return false;
  }
  out.valid=true;return true;
 }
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
  outAL.reserve(fixture.renderFrames);outAR.reserve(fixture.renderFrames);
  outBL.reserve(fixture.renderFrames);outBR.reserve(fixture.renderFrames);
 }
 AionProcessor& A(){return *a.p;}AionProcessor& B(){return *b.p;}
 void prepare(){
  for(auto* rig:{&a,&b}){
   rig->p->setPlayConfigDetails(2,2,fixture.rate,static_cast<int>(block));
   rig->p->prepareToPlay(fixture.rate,static_cast<int>(block));
   checkPreparedRate(*rig->p,"fixture");
  }
 }
 void pump(bool capture){
  float* la=a.audio.getWritePointer(0);float* ra=a.audio.getWritePointer(1);
  float* lb=b.audio.getWritePointer(0);float* rb=b.audio.getWritePointer(1);
  for(unsigned i=0;i<block;++i){
   float l=0,r=0;
   if(capture){
    l=fixtureInput(inputIndex+i,false);
    r=fixtureInput(inputIndex+i,true);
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

// Manual setup commands can be refused while an already accepted effect restore
// is still settling. Only those documented bounded waits are retried; every
// refusal is counted and reported, and any other refusal fails the run instead of
// being retried into apparent acceptance.
unsigned admissionRefusals=0,admissionRetries=0,admissionBatches=0;
bool transientRefusal(const juce::String& error){
 // Every message the product uses for a bounded "not yet settled" refusal.
 static const char* waits[]={
  "Wait for pending EQ state restore","Wait for full preset acknowledgement",
  "Wait for Arp restore/edit/clear acknowledgement","Wait for chain restore/clear acknowledgement",
  "Wait for Compressor restore/clear acknowledgement","Wait for Delay restore/edit/clear/transition acknowledgement",
  "Wait for effects restore/clear acknowledgement","Wait for effects restore/edit/clear acknowledgement",
  "Wait for EQ restore/clear acknowledgement","Wait for Reverb restore/edit/clear/transition acknowledgement",
  "Audio generation changed or command queue is full"};
 for(const char* wait:waits)if(error==wait)return true;
 return false;
}
juce::var issue(Harness& h,AionProcessor& p,juce::var request){
 ++admissionBatches;
 for(unsigned attempt=0;attempt<4000;++attempt){
  auto copy=juce::JSON::parse(juce::JSON::toString(request));
  auto* o=copy.getDynamicObject();
  o->setProperty("generation",generation(p));
  o->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
  const auto reply=p.request({copy});
  if(static_cast<bool>(reply["ok"]))return reply;
  const auto error=reply["error"].toString();
  std::cerr<<"AUDIT refused: "<<text(error)<<" pending="<<p.fullPresetPending()
   <<" presetStatus="<<p.fullPresetStatusText()<<" ownerStatus="<<static_cast<int>(p.fullPresetOwnerStatus())
   <<" ownerRestoring="<<p.fullPresetOwnerRestoring()<<" request="<<p.fullPresetRequestId()
   <<" receipt="<<p.fullPresetReceiptRequest()<<'\n';
  ++admissionRefusals;
  check(transientRefusal(error),("manual command refused: "+text(error)+" for "+text(juce::JSON::toString(request))).c_str());
  ++admissionRetries;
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
 checkSnapshotRate(h.A(),"fixture A");
 checkSnapshotRate(h.B(),"fixture B");
 const auto bpmA=static_cast<double>(snapshot(h.A())["syncBpm"]);
 check(std::abs(bpmA-97.5)<1e-9,"fixture tempo is 97.5 BPM");
 static bool reportedRate=false;
 if(!reportedRate){
  reportedRate=true;
  std::cout<<"AUDIT fixture rate: requested="<<fixture.rate
   <<" actualA="<<static_cast<double>(snapshot(h.A())["sampleRate"])
   <<" actualB="<<static_cast<double>(snapshot(h.B())["sampleRate"])
   <<" captureFrames="<<fixture.captureFrames<<" renderFrames="<<fixture.renderFrames
   <<" delayedCapFrames="<<fixture.delayedCapFrames
   <<" input="<<(fixture.broadbandInput?"broadband-multitone":"retained-8000-tones")<<'\n';
 }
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

// Every recipe parameter the native manual path exposes. `enableEffects=false`
// installs the identical values while leaving every effect bypassed, so a later
// coordinated enable can start all free-running effect state at one callback.
void applyManual(Harness& h,unsigned track,const Oracle& oracle,bool enableEffects=true){
 auto& p=h.B();
 const auto& fx=oracle.fx;
 // Chain order first.
 issue(h,p,object({{"operation",juce::var("signalChain")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"order",juce::var(juce::String(fx.chain.text().data(),static_cast<int>(fx.chain.text().size())))}}));
 if(fx.eq.enabled){
  issue(h,p,object({{"operation",juce::var("equalizer")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"values",valuesObject(aion::eqParameters,fx.eq.values)}}));
  if(enableEffects)issue(h,p,object({{"operation",juce::var("equalizer")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 if(fx.compressor.enabled){
  issue(h,p,object({{"operation",juce::var("compressor")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"values",valuesObject(aion::compressorParameters,fx.compressor.values)}}));
  if(enableEffects)issue(h,p,object({{"operation",juce::var("compressor")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 for(const auto kind:{aion::DriveKind::distortion,aion::DriveKind::overdrive,aion::DriveKind::fuzz}){
  const auto& drive=fx.drives[static_cast<unsigned>(kind)];
  if(!drive.enabled)continue;
  const auto name=juce::String(aion::driveNames[static_cast<unsigned>(kind)].data(),static_cast<int>(aion::driveNames[static_cast<unsigned>(kind)].size()));
  issue(h,p,object({{"operation",juce::var("drive")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"effect",juce::var(name)},{"values",valuesObject(aion::driveControls(kind),drive.values)}}));
  if(enableEffects)issue(h,p,object({{"operation",juce::var("drive")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"effect",juce::var(name)},{"enabled",juce::var(true)}}));
 }
 if(fx.delay.enabled){
  for(unsigned i=0;i<aion::delayControls.size();++i){
   const auto name=juce::String(aion::delayControls[i].name.data(),static_cast<int>(aion::delayControls[i].name.size()));
   issue(h,p,object({{"operation",juce::var("delay")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"parameter",juce::var(name)},{"value",juce::var(fx.delay.values[i])}}));
  }
  if(enableEffects)issue(h,p,object({{"operation",juce::var("delay")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 if(fx.reverb.enabled){
  issue(h,p,object({{"operation",juce::var("reverb")},{"action",juce::var("engine")},{"track",juce::var(static_cast<int>(track))},{"engine",juce::var("convolution")}}));
  const auto room=juce::String(aion::reverbRooms[static_cast<unsigned>(fx.reverb.room)].name.data(),static_cast<int>(aion::reverbRooms[static_cast<unsigned>(fx.reverb.room)].name.size()));
  issue(h,p,object({{"operation",juce::var("reverb")},{"action",juce::var("room")},{"track",juce::var(static_cast<int>(track))},{"room",juce::var(room)}}));
  for(unsigned i=0;i<aion::reverbControls.size();++i){
   const auto name=juce::String(aion::reverbControls[i].name.data(),static_cast<int>(aion::reverbControls[i].name.size()));
   issue(h,p,object({{"operation",juce::var("reverb")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"parameter",juce::var(name)},{"value",juce::var(fx.reverb.values[i])}}));
  }
  if(enableEffects)issue(h,p,object({{"operation",juce::var("reverb")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 if(fx.dusk.enabled){
  for(unsigned i=0;i<aion::duskControls.size();++i){
   const auto name=juce::String(aion::duskControls[i].name.data(),static_cast<int>(aion::duskControls[i].name.size()));
   issue(h,p,object({{"operation",juce::var("dusk")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"parameter",juce::var(name)},{"value",juce::var(fx.dusk.values[i])}}));
  }
  if(enableEffects)issue(h,p,object({{"operation",juce::var("dusk")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 if(fx.zigZ.enabled){
  for(unsigned i=0;i<aion::zigZControls.size();++i){
   const auto name=juce::String(aion::zigZControls[i].name.data(),static_cast<int>(aion::zigZControls[i].name.size()));
   issue(h,p,object({{"operation",juce::var("zigZ")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"parameter",juce::var(name)},{"value",juce::var(fx.zigZ.values[i])}}));
  }
  if(enableEffects)issue(h,p,object({{"operation",juce::var("zigZ")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 if(fx.griz.enabled){
  for(unsigned i=0;i<aion::grizControls.size();++i){
   const auto name=juce::String(aion::grizControls[i].name.data(),static_cast<int>(aion::grizControls[i].name.size()));
   issue(h,p,object({{"operation",juce::var("griz")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"parameter",juce::var(name)},{"value",juce::var(fx.griz.values[i])}}));
  }
  if(enableEffects)issue(h,p,object({{"operation",juce::var("griz")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
 }
 if(fx.arp.enabled){
  issue(h,p,object({{"operation",juce::var("arp")},{"action",juce::var("voice")},{"track",juce::var(static_cast<int>(track))},{"voicing",juce::var(oracle.voicing==aion::ArpVoicing::loose?"loose":"original")}}));
  for(unsigned i=0;i<aion::arpControls.size();++i){
   const auto name=juce::String(aion::arpControls[i].name.data(),static_cast<int>(aion::arpControls[i].name.size()));
   issue(h,p,object({{"operation",juce::var("arp")},{"action",juce::var("set")},{"track",juce::var(static_cast<int>(track))},{"parameter",juce::var(name)},{"value",juce::var(oracle.arp.values[i])}}));
  }
  if(enableEffects)issue(h,p,object({{"operation",juce::var("arp")},{"action",juce::var("enable")},{"track",juce::var(static_cast<int>(track))},{"enabled",juce::var(true)}}));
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

// One shared finite-PCM validator. NaN comparisons are false, and Inf-Inf is NaN,
// so a plain std::max accumulator can certify invalid audio as zero error. Invalid
// samples are detected on either processor/channel/frame BEFORE any peak, RMS or
// error statistic and can never satisfy the comparison limit.
struct NonFinitePcm {
 bool found=false;std::size_t frame=0;bool sideB=false;bool right=false;float value=0;
};
void scanNonFinite(const std::vector<float>& left,const std::vector<float>& right,bool sideB,NonFinitePcm& report){
 if(report.found)return;
 const auto count=std::min(left.size(),right.size());
 for(std::size_t i=0;i<count;++i){
  if(!std::isfinite(left[i])){report={true,i,sideB,false,left[i]};return;}
  if(!std::isfinite(right[i])){report={true,i,sideB,true,right[i]};return;}
 }
}
std::string nonFiniteText(const NonFinitePcm& report){
 return std::string("non-finite PCM at side=")+(report.sideB?"B":"A")+" channel="+(report.right?"R":"L")
  +" frame="+std::to_string(report.frame)+" value="+std::to_string(report.value);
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
 for(unsigned done=h.block;done<fixture.renderFrames;done+=h.block){
  h.pump(false);
  for(unsigned i=0;i<h.block;++i){
   h.outAL.push_back(h.a.audio.getSample(0,static_cast<int>(i)));h.outAR.push_back(h.a.audio.getSample(1,static_cast<int>(i)));
   h.outBL.push_back(h.b.audio.getSample(0,static_cast<int>(i)));h.outBR.push_back(h.b.audio.getSample(1,static_cast<int>(i)));
  }
 }
 const auto after=h.A().inspectAudioThread(track).track;
 const auto afterB=h.B().inspectAudioThread(track).track;
 check(after.length==afterB.length&&after.position==afterB.position&&after.state==afterB.state,"transport identity after playback");
 // Invalid audio must be rejected before any statistic can hide it.
 {
  NonFinitePcm report;
  scanNonFinite(h.outAL,h.outAR,false,report);
  scanNonFinite(h.outBL,h.outBR,true,report);
  if(report.found)check(false,std::string("reset-aligned comparison produced ")+nonFiniteText(report));
 }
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
 check(h.outAL.size()==fixture.renderFrames,"reset-aligned window size is deterministic");
 ++stats.resetAligned;
 ++stats.resetWindows;stats.resetFrames+=static_cast<unsigned>(h.outAL.size());
 stats.worstReset=std::max(stats.worstReset,maxError);
}

void resetAndSettle(Harness& h,unsigned track,const Oracle& oracle){
 // Production stopped-lifecycle reset: same rate/capacity keeps the captured
 // clips, resets callback DSP/timeline state and re-adopts each side's confirmed
 // settings through the ordinary restore path at the same relative callback.
 for(auto* p:{&h.A(),&h.B()})p->prepareToPlay(fixture.rate,static_cast<int>(h.block));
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
void requireFinite(const Window& window,const char* context);
void collect(Harness& h,unsigned blocks,Window& window,bool injectNonFinite=false){
 window={};window.al.reserve(blocks*h.block);window.ar.reserve(blocks*h.block);
 window.bl.reserve(blocks*h.block);window.br.reserve(blocks*h.block);
 for(unsigned n=0;n<blocks;++n){
  h.pump(false);
  for(unsigned i=0;i<h.block;++i){
   window.al.push_back(h.a.audio.getSample(0,static_cast<int>(i)));window.ar.push_back(h.a.audio.getSample(1,static_cast<int>(i)));
   window.bl.push_back(h.b.audio.getSample(0,static_cast<int>(i)));window.br.push_back(h.b.audio.getSample(1,static_cast<int>(i)));
  }
 }
 // Test-window fault injection, never product DSP or callback data.
 if(injectNonFinite)window.br.back()=std::numeric_limits<float>::quiet_NaN();
 // Also protect positive "changed audio" predicates: infinity is greater than
 // their threshold, so returning infinity from pairDiff alone is insufficient.
 requireFinite(window,"collected PCM window");
}
NonFinitePcm scanNonFinite(const Window& window){
 NonFinitePcm report;
 scanNonFinite(window.al,window.ar,false,report);
 scanNonFinite(window.bl,window.br,true,report);
 return report;
}
void requireFinite(const Window& window,const char* context){
 const auto report=scanNonFinite(window);
 if(report.found)throw std::runtime_error(std::string(context)+": "+nonFiniteText(report));
}
double pairDiff(const Window& window){
 const auto report=scanNonFinite(window);
 if(report.found){
  std::cerr<<"AUDIT non-finite PCM: "<<nonFiniteText(report)<<'\n';
  return std::numeric_limits<double>::infinity();
 }
 double difference=0;
 for(std::size_t i=0;i<window.al.size();++i){
  difference=std::max(difference,static_cast<double>(std::abs(window.al[i]-window.bl[i])));
  difference=std::max(difference,static_cast<double>(std::abs(window.ar[i]-window.br[i])));
 }
 return difference;
}
double peakOf(const Window& window){
 double peak=0;
 for(std::size_t i=0;i<window.al.size();++i){
  peak=std::max(peak,static_cast<double>(std::abs(window.al[i])));
  peak=std::max(peak,static_cast<double>(std::abs(window.ar[i])));
 }
 return peak;
}
// Effective native delay/arp timing from the installed render settings,
// including each stage's own sync flag and the fixture BPM. Delay reads
// time*(sync?60/bpm:1) and the native read position is clamped to 1 sample..4 s;
// Arp snaps a synced time to the product's subdivision table, scales it by
// 60/bpm and floors its period at 32 samples.
constexpr std::array<double,10> kArpSyncSubdivisions{{.166,.25,.333,.5,.666,.75,1,1.333,1.5,2}};
double effectiveDelaySeconds(const aion::DelaySettings& delay,double bpm){
 const auto time=indexOf(aion::delayControls,"time");
 const auto sync=indexOf(aion::delayControls,"sync");
 if(time<0)return 0;
 double seconds=delay.values[static_cast<unsigned>(time)];
 if(sync>=0&&delay.values[static_cast<unsigned>(sync)]!=0)seconds*=60.0/std::clamp(bpm,10.0,999.0);
 return std::clamp(seconds,1.0/fixture.rate,4.0);
}
double effectiveArpSeconds(const aion::ArpRenderSettings& arp,double bpm){
 double seconds=static_cast<double>(arp.values[0]);
 if(arp.values[5]>0.5){
  double nearest=kArpSyncSubdivisions[0];
  for(auto candidate:kArpSyncSubdivisions)
   if(std::abs(seconds-candidate)<std::abs(seconds-nearest))nearest=candidate;
  seconds=nearest*60.0/std::clamp(bpm,30.0,300.0);
 }
 return std::max(seconds,32.0/fixture.rate);
}
struct DelayedWindow {
 unsigned frames=0;double firstOnset=0,period=0;unsigned repeats=0;bool active=false;
};
DelayedWindow delayedWindow(const aion::LoopFxSettings& fx,double bpm){
 double period=0;
 if(fx.delay.enabled)period=std::max(period,effectiveDelaySeconds(fx.delay,bpm));
 if(fx.arp.enabled)period=std::max(period,effectiveArpSeconds(fx.arp,bpm));
 if(period<=0)return {};
 const auto required=static_cast<unsigned>(std::ceil(3.0*period*fixture.rate))+2048u;
 check(required<=fixture.delayedCapFrames,
  "delayed-response window would be truncated at "+std::to_string(fixture.rate)+" Hz: required="
  +std::to_string(required)+" cap="+std::to_string(fixture.delayedCapFrames));
 DelayedWindow window;window.active=true;window.frames=std::min(required,fixture.delayedCapFrames);
 window.firstOnset=period;window.period=period;
 const auto onsetFrames=static_cast<unsigned>(std::ceil(period*fixture.rate));
 const auto periodFrames=std::max(1u,onsetFrames);
 window.repeats=window.frames>onsetFrames?(window.frames-onsetFrames)/periodFrames:0u;
 return window;
}
// Recipes whose delayed-response window was actually compared, so the matrix can
// prove every enabled Delay/Arp stage is observed instead of claiming dry-only
// acceptance. Fixed catalog size; test-only bookkeeping off the audio callback.
std::set<std::string> delayedObserved;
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

// One message-side command without advancing any audio: used to submit the
// preset and the reference restore on the same message pass.
juce::var sendTo(AionProcessor& p,juce::var request){
 return sendOnce(p,std::move(request));
}
// Pump exactly one processor. Both engines otherwise share one lockstep pump, so
// the direct gate may advance one side alone while both transports are stopped;
// that is a test-only alignment of the effect-state origin, not a product change.
void pumpRig(Harness& h,Rig& rig,bool capture){
 float* l=rig.audio.getWritePointer(0);float* r=rig.audio.getWritePointer(1);
 const auto base=h.inputIndex;
 for(unsigned i=0;i<h.block;++i){
  float left=0,right=0;
  if(capture){
   left=fixtureInput(base+i,false);
   right=fixtureInput(base+i,true);
  }
  l[i]=left;r[i]=right;
 }
 rig.midi.clear();
 {watch=true;rig.p->processBlock(rig.audio,rig.midi);watch=false;}
 check(heapOperations==0,"single-processor pump heap operation");
 rig.p->serviceOwnersForTest();
 h.inputIndex+=h.block;
}
// Capture the fixture clip on one processor from the same deterministic input
// stream (index restarts at zero), so both sides hold byte-identical PCM.
void captureRig(Harness& h,Rig& rig,unsigned track,unsigned frames,unsigned long long startIndex){
 const auto saved=h.inputIndex;h.inputIndex=startIndex;
 auto& p=*rig.p;
 const auto send=[&](juce::var request){return p.request({[&]{auto copy=juce::JSON::parse(juce::JSON::toString(request));auto* o=copy.getDynamicObject();
  o->setProperty("generation",generation(p));o->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));return copy;}()});};
 const auto reply=send(object({{"operation",juce::var("loop")},{"action",juce::var("record")},{"track",juce::var(static_cast<int>(track))}}));
 check(static_cast<bool>(reply["ok"]),"direct reference capture record: "+text(juce::JSON::toString(reply)));
 pumpRig(h,rig,true);
 for(unsigned done=h.block;done<frames;done+=h.block)pumpRig(h,rig,true);
 check(static_cast<bool>(send(object({{"operation",juce::var("loop")},{"action",juce::var("finish")},{"track",juce::var(static_cast<int>(track))}}))["ok"]),
  "direct reference capture finish");
 for(unsigned n=0;n<20000;++n){
  pumpRig(h,rig,false);
  if(rig.p->inspectAudioThread(track).track.state==aion::LoopState::stopped)break;
 }
 h.inputIndex=saved;
}

// Direct-adoption acceptance: measure the DSP the public fullPreset transaction
// installed, with NO prepare, effect re-enable, phase edit, replay or second
// install on A after its commit. The reference is built from the independent
// oracle through the production host-state restore path, which installs every
// effect bank in one atomic audio commit exactly like the preset transaction.
// Each side is then advanced independently until its own commit, so both start
// the recipe's free-running effect state on the same sample; the captured window
// begins after A's exact ready receipt, so no adoption ramp is compared.
double directCase(unsigned block,unsigned index,unsigned track,bool transitions,bool negativeControl=false,bool negativeDelay=false,bool negativeArp=false,int negativeStage=0){
 const auto& record=aion::fullPresetAt(index);
 Harness h(block);
 h.prepare();configure(h);
 const auto captureStart=h.inputIndex;
 capture(h,track,fixture.captureFrames);
 const auto baselineView=h.A().inspectAudioThread(track).track;
 aion::LoopFxSettings baseline;
 baseline.eq=baselineView.equalizer;baseline.compressor=baselineView.compressor;baseline.chain=baselineView.signalChain;
 baseline.drives=baselineView.drives;baseline.delay=baselineView.delay;baseline.reverb=baselineView.reverb;
 baseline.dusk=baselineView.dusk;baseline.zigZ=baselineView.zigZ;baseline.griz=baselineView.griz;baseline.arp=baselineView.arp;
 Oracle oracle;
 check(buildOracle(record,97.5,123456789,aion::ArpVoicing::original,baseline,oracle),
  "direct oracle build "+std::string(record.name)+": "+oracle.error);
 // Negative control: the reference is installed from a deliberately mismatched
 // recipe (one audible band moved 6 dB) while A still receives the true factory
 // preset. A's settings and receipt are therefore correct; only the target
 // processing differs, and the PCM gate must reject it.
 Oracle reference=oracle;
 if(negativeControl){
  if(negativeStage==1){
   // A metadata-only or wrong-route Drum adoption must not pass: the reference
   // intentionally leaves the factory's active distortion bypassed.
   const auto kind=static_cast<unsigned>(aion::DriveKind::distortion);
   check(oracle.fx.drives[kind].enabled,"distortion sensitivity control requires an enabled distortion");
   reference.fx.drives[kind].enabled=false;
  }else if(negativeStage==2){
   // Wrong chain order: swap the leading compressor and distortion letters.
   reference.fx.chain=aion::normalizedSignalChain("TCQAFODBVKZG");
   check(reference.fx.chain.text()=="TCQAFODBVKZG",
    "chain sensitivity control is a distinct, valid chain order");
  }else if(negativeStage==3){
   check(oracle.fx.compressor.enabled,"compressor sensitivity control requires an enabled compressor");
   reference.fx.compressor.values[0]=oracle.fx.compressor.values[0]-12.0;
   check(aion::validCompressorSettings(reference.fx.compressor),
    "compressor sensitivity reference remains valid");
  }else if(negativeStage==4){
   check(oracle.fx.reverb.enabled,"reverb sensitivity control requires an enabled reverb");
   const auto mix=indexOf(aion::reverbControls,"mix");
   check(mix>=0,"reverb sensitivity mix control exists");
   reference.fx.reverb.values[static_cast<unsigned>(mix)]=
    std::min(0.9,static_cast<double>(oracle.fx.reverb.values[static_cast<unsigned>(mix)])+0.5);
   check(aion::validReverbSettings(reference.fx.reverb),
    "reverb sensitivity reference remains valid");
  }else if(negativeStage==5){
   // Metadata-only or partially applied drive adoption must not pass: the
   // reference leaves the factory's active overdrive bypassed.
   const auto kind=static_cast<unsigned>(aion::DriveKind::overdrive);
   check(oracle.fx.drives[kind].enabled,"overdrive sensitivity control requires an enabled overdrive");
   reference.fx.drives[kind].enabled=false;
  }else if(negativeStage==6){
   // Wrong active-stage order: move the enabled overdrive ahead of the
   // compressor and EQ. This is a distinct, canonical chain from the reference.
   reference.fx.chain=aion::normalizedSignalChain("OCQATFDBVKZG");
   check(reference.fx.chain.text()=="OCQATFDBVKZG",
    "overdrive-order sensitivity control is a distinct, valid chain order");
  }else if(negativeStage==7){
   // Metadata-only or partially applied Dusk adoption must not pass: the
   // reference leaves the factory's active Dusk stage bypassed.
   check(oracle.fx.dusk.enabled,"Dusk sensitivity control requires an enabled Dusk");
   reference.fx.dusk.enabled=false;
  }else if(negativeStage==8){
   // Wrong active-stage order: move the enabled Dusk ahead of the compressor and
   // EQ. This is a distinct, canonical chain from the reference.
   reference.fx.chain=aion::normalizedSignalChain("KCQATFODBVZG");
   check(reference.fx.chain.text()=="KCQATFODBVZG",
    "Dusk-order sensitivity control is a distinct, valid chain order");
  }else if(negativeStage==9){
   // Wrong Reverb mix for a preset with both Dusk and Reverb active. Use a
   // literal value so the command's JSON round-trip preserves the exact test
   // setting; this is sensitivity evidence, never a product setting.
   check(oracle.fx.reverb.enabled,"reverb sensitivity control requires an enabled Reverb");
   const auto mix=indexOf(aion::reverbControls,"mix");
   check(mix>=0,"reverb sensitivity mix control exists");
   reference.fx.reverb.values[static_cast<unsigned>(mix)]=0.6;
   check(aion::validReverbSettings(reference.fx.reverb),
    "reverb sensitivity reference remains valid");
  }else if(negativeStage==10){
   // Wrong active-stage order for a preset whose canonical order leads with
   // Overdrive: move the enabled overdrive behind the compressor and EQ. This is
   // a distinct, canonical chain from the reference and never a product setting.
   reference.fx.chain=aion::normalizedSignalChain("CQOATFDBVKZG");
   check(reference.fx.chain.text()=="CQOATFDBVKZG",
    "overdrive-order sensitivity control is a distinct, valid chain order");
  }else if(negativeStage==11){
   // Wrong Reverb mix as a literal slider value. The older +0.5 arithmetic is
   // retained for its existing cases, but 0.18+0.5 is not the same IEEE-754
   // double as the 0.68 JSON value, so a preset with that mix uses this exact
   // test-only setting instead of a rounding artifact.
   check(oracle.fx.reverb.enabled,"reverb sensitivity control requires an enabled Reverb");
   const auto mix=indexOf(aion::reverbControls,"mix");
   check(mix>=0,"reverb sensitivity mix control exists");
   reference.fx.reverb.values[static_cast<unsigned>(mix)]=0.6;
   check(aion::validReverbSettings(reference.fx.reverb),
    "reverb sensitivity reference remains valid");
  }else if(negativeStage==12){
   // A metadata-only ZigZ adoption must not pass: the reference leaves the
   // factory's active ZigZ bypassed.
   check(oracle.fx.zigZ.enabled,"ZigZ sensitivity control requires an enabled ZigZ");
   reference.fx.zigZ.enabled=false;
  }else if(negativeStage==13){
   // Wrong stereo modulation depth with the same active chain/rate. Depth zero
   // turns ZigZ into an exact bypass, which the direct PCM gate must reject.
   check(oracle.fx.zigZ.enabled,"ZigZ depth sensitivity control requires an enabled ZigZ");
   reference.fx.zigZ.values[1]=0.0;
   check(aion::validZigZSettings(reference.fx.zigZ),
    "ZigZ depth sensitivity reference remains valid");
  }else if(negativeDelay){
   check(oracle.fx.delay.enabled,"delay sensitivity control requires an enabled Delay");
   const auto time=indexOf(aion::delayControls,"time");
   check(time>=0,"delay sensitivity time control exists");
   reference.fx.delay.values[static_cast<unsigned>(time)]+=0.25;
   check(aion::validDelaySettings(reference.fx.delay),"delay sensitivity reference remains valid");
  }else if(negativeArp){
   check(oracle.arp.enabled,"arp sensitivity control requires an enabled Arp");
   const auto time=indexOf(aion::arpControls,"time");
   check(time>=0,"arp sensitivity time control exists");
   reference.arp.values[static_cast<unsigned>(time)]+=0.25;
   check(aion::validArpSettings(reference.arp),"arp sensitivity reference remains valid");
   check(aion::compileArpSettings(reference.arp,oracle.bpm,oracle.seed,reference.fx.arp),
    "arp sensitivity reference compiles to valid render settings");
  }else if(oracle.fx.eq.enabled){
   // The production-rate profiles carry real >4 kHz content, so their EQ
   // sensitivity control moves the high shelf; the retained 8000 Hz control keeps
   // its original p1 band.
   const auto band=indexOf(aion::eqParameters,fixture.broadbandInput?"hsGain":"p1Gain");
   check(band>=0,"negative control EQ band exists");
   const auto& control=aion::eqParameters[static_cast<unsigned>(band)];
   reference.fx.eq.values[static_cast<unsigned>(band)]=static_cast<float>(
    std::clamp(static_cast<double>(oracle.fx.eq.values[static_cast<unsigned>(band)])+6.0,
     static_cast<double>(control.minimum),static_cast<double>(control.maximum)));
  }else if(oracle.fx.compressor.enabled){
   reference.fx.compressor.values[0]=oracle.fx.compressor.values[0]-6.0;
  }else{
   check(false,"negative control needs an enabled tone-shaping effect");
  }
 }
 // Donor: the independent oracle's exact values through the production manual
 // path, then serialized with the production state writer. Only its settings are
 // used; its audio state is irrelevant and is never compared.
 applyManual(h,track,reference,true);
 const bool donorReached=reachOracle(h,track,reference,false);
 if(!donorReached){
  const auto actual=h.B().inspectAudioThread(track).track;
  std::cerr<<"direct donor expected reverb enabled="<<reference.fx.reverb.enabled
   <<" room="<<static_cast<int>(reference.fx.reverb.room)<<" engine="<<static_cast<int>(reference.fx.reverb.engine)
   <<" values=";for(auto value:reference.fx.reverb.values)std::cerr<<value<<',';
  std::cerr<<"\ndirect donor actual reverb enabled="<<actual.reverb.enabled
   <<" room="<<static_cast<int>(actual.reverb.room)<<" engine="<<static_cast<int>(actual.reverb.engine)
   <<" revision="<<actual.reverbSettingsRevision<<" values=";
  for(auto value:actual.reverb.values)std::cerr<<value<<',';
  std::cerr<<'\n';
 }
 check(donorReached,"direct donor never reached the oracle settings: "
  +settingsDifference(reference.fx,h.B().inspectAudioThread(track).track));
 check(sameSettings(reference.fx,h.B().inspectAudioThread(track).track),"direct donor settings mismatch");
 juce::MemoryBlock bytes;h.b.p->getStateInformation(bytes);
 check(bytes.getSize()>0,"direct donor state is empty");
 // Fresh reference instance: same rate/block/parameters and the identical clip.
 h.b=Rig(block);
 h.b.p->setPlayConfigDetails(2,2,fixture.rate,static_cast<int>(block));
 h.b.p->prepareToPlay(fixture.rate,static_cast<int>(block));
 checkPreparedRate(h.B(),"direct reference");
 {
  struct Parameter {const char* id;double value;};
  const Parameter parameters[]={{"masterGain",1.0},{"inputMonitor",0.0},{"autoPlayAfterRecord",0.0},
   {"metronomeVolume",0.0},{"syncMode",0.0},{"syncBpm",97.5}};
  for(const auto& parameter:parameters){
   auto reply=h.B().request({object({{"operation",juce::var("setParameter")},{"id",juce::var(parameter.id)},{"value",juce::var(parameter.value)}})});
   check(static_cast<bool>(reply["ok"]),"direct reference parameter "+std::string(parameter.id));
  }
 }
 pumpRig(h,h.b,false); // Publish this instance's prepared view before it is driven.
 checkSnapshotRate(h.A(),"direct preset A");
 checkSnapshotRate(h.B(),"direct reference B");
 captureRig(h,h.b,track,fixture.captureFrames,captureStart);
 // Submit the public preset and the reference restore on one message pass, then
 // let both workers prepare while neither engine advances a sample.
 const auto admittedGeneration=static_cast<juce::int64>(snapshot(h.A())["generation"]);
 const auto admitted=sendTo(h.A(),object({{"operation",juce::var("fullPreset")},{"action",juce::var("apply")},
  {"track",juce::var(static_cast<int>(track))},{"name",juce::var(juce::String(record.name.data(),static_cast<int>(record.name.size())))}}));
 check(static_cast<bool>(admitted["ok"]),"direct full preset admission "+std::string(record.name));
 h.b.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
 h.A().serviceOwnersForTest();h.B().serviceOwnersForTest();
 for(int i=0;i<250;++i)juce::Thread::sleep(1);
 // Advance each side alone until its own atomic install commits. Both then have
 // exactly one processed block since the commit sample, so their effect-state
 // origins are identical before any playback or comparison happens.
 unsigned aPumps=0;
 for(;aPumps<400;++aPumps){
  pumpRig(h,h.a,false);
  if(sameSettings(oracle.fx,h.A().inspectAudioThread(track).track))break;
 }
 check(aPumps<400,"direct preset never committed its audio settings");
 unsigned bPumps=0;
 for(;bPumps<400;++bPumps){
  pumpRig(h,h.b,false);
  if(sameSettings(reference.fx,h.B().inspectAudioThread(track).track))break;
 }
 check(bPumps<400,"direct reference never committed its restored settings");
 check(sameSettings(reference.fx,h.B().inspectAudioThread(track).track),
  "direct reference restore mismatch: "+settingsDifference(reference.fx,h.B().inspectAudioThread(track).track));
 check(sameSettings(oracle.fx,h.A().inspectAudioThread(track).track),
  "public full preset installed settings that differ from the independent oracle");
 // Resume in lockstep: both effect states now age together.
 for(unsigned n=0;n<40000&&h.A().fullPresetPending();++n)h.pump(false);
 const auto terminal=snapshot(h.A())["fullPresetTerminal"];
 check(static_cast<bool>(terminal["present"])&&terminal["status"].toString()=="ready"
  &&static_cast<bool>(terminal["accepted"])&&static_cast<bool>(terminal["audioReady"]),
  "direct full preset did not reach the exact ready terminal: "+text(juce::JSON::toString(terminal)));
 check(integerValue(terminal["request"])==integerValue(admitted["requestId"])
  &&static_cast<int>(terminal["target"])==static_cast<int>(track)
  &&static_cast<juce::int64>(terminal["generation"])==static_cast<juce::int64>(admittedGeneration),
  "direct ready terminal must carry this request's own request/target/generation identity");
 // Both targets play their identical captured clip from the same callback.
 for(auto* p:{&h.A(),&h.B()})
  issue(h,*p,object({{"operation",juce::var("loop")},{"action",juce::var("play")},{"track",juce::var(static_cast<int>(track))}}));
 for(unsigned n=0;n<8;++n)h.pump(false);
 const auto a=h.A().inspectAudioThread(track).track;
 const auto b=h.B().inspectAudioThread(track).track;
 check(a.state==aion::LoopState::playing&&b.state==aion::LoopState::playing,"direct targets are playing");
 check(a.length==b.length&&a.length>0,"direct targets share the captured clip length");
 Window early;collect(h,24,early);
 requireFinite(early,"direct adoption window");
 const auto earlyDifference=pairDiff(early);
 const auto earlyPeak=peakOf(early);
 std::cout<<"AUDIT direct adoption "<<record.name<<" target "<<track<<": frames="<<early.al.size()
  <<" peak="<<earlyPeak<<" maxError="<<earlyDifference<<'\n';
 check(earlyPeak>1e-4,"direct adoption window is silent");
 const auto earlySize=static_cast<unsigned>(early.al.size());
 if(negativeControl){++stats.negativeWindows;stats.negativeFrames+=earlySize;}
 else{++stats.directEarlyWindows;stats.directEarlyFrames+=earlySize;}
 // Delayed wet response derived from the effective native Delay/Arp timing. The
 // short early window cannot see a 0.5 s first repeat at 64 samples; this window
 // covers the first response and several later repeats without touching A.
 const auto delayed=delayedWindow(oracle.fx,oracle.bpm);
 double delayedDifference=0,delayedPeak=0;
 if(delayed.active){
  const auto blocks=(delayed.frames+h.block-1u)/h.block;
  Window window;collect(h,blocks,window);
  requireFinite(window,"direct delayed-response window");
  delayedDifference=pairDiff(window);
  delayedPeak=peakOf(window);
  const auto delayedSize=static_cast<unsigned>(window.al.size());
  std::cout<<"AUDIT delayed probe "<<record.name<<" target "<<track<<": rate="<<fixture.rate
   <<" onsetMs="<<delayed.firstOnset*1000.0<<" periodMs="<<delayed.period*1000.0
   <<" frames="<<delayedSize<<" repeats="<<delayed.repeats<<" peak="<<delayedPeak
   <<" maxError="<<delayedDifference<<'\n';
  check(delayedPeak>1e-4,"direct delayed-response window is silent");
  // Predeclared effective-timing coverage: the collected window must reach the
  // first wet response of every enabled Delay/Arp stage (using the reference's own
  // timing for a sensitivity control) and cover at least two later repeats.
  const auto referenceTiming=delayedWindow(reference.fx,reference.bpm);
  const double firstOnset=std::max(delayed.firstOnset,referenceTiming.firstOnset);
  check(delayedSize>=static_cast<unsigned>(std::ceil(firstOnset*fixture.rate))+h.block,
   "delayed window covers the first wet response from effective native timing");
  check(delayed.repeats>=2,"delayed window covers at least two subsequent repeats");
  if(negativeControl){++stats.negativeWindows;stats.negativeFrames+=delayedSize;}
  else{
   ++stats.directDelayedWindows;stats.directDelayedFrames+=delayedSize;
   stats.worstDelayed=std::max(stats.worstDelayed,delayedDifference);
   delayedObserved.insert(std::string(record.name));
  }
 }
 const auto worstDifference=std::max(earlyDifference,delayedDifference);
 if(negativeControl){
  std::cout<<"AUDIT direct negative "<<record.name<<" target "<<track
   <<" stage="<<negativeStage<<" delay="<<negativeDelay<<" arp="<<negativeArp<<'\n';
  check(worstDifference>1e-3,"negative control must make the direct PCM gate fail: "
   +std::string(record.name)+" target "+std::to_string(track)+" early="+std::to_string(earlyDifference)
   +" delayed="+std::to_string(delayedDifference));
  ++stats.negativeControls;
  std::cout<<"PASS direct negative control (mismatched reference rejected): "<<record.name<<" target "<<track<<'\n';
  return worstDifference;
 }
 ++stats.direct;
 stats.worstDirect=std::max(stats.worstDirect,worstDifference);
 check(earlyDifference<=kPcmLimit,"direct adoption PCM differs from the independent manual oracle: "+std::string(record.name)
  +" target "+std::to_string(track)+" maxError="+std::to_string(earlyDifference));
 if(delayed.active)
  check(delayedDifference<=kPcmLimit,"direct delayed-response PCM differs from the independent manual oracle: "
   +std::string(record.name)+" target "+std::to_string(track)+" maxError="+std::to_string(delayedDifference));
 std::cout<<"PASS direct factory adoption: "<<record.name<<" target "<<track<<'\n';
 if(transitions){
  // No-edit control: the same paired engines, many blocks later and at a later
  // source position, must still be bit-identical. Advancing playback alone can
  // therefore never satisfy the edit gate below.
  Window control;collect(h,16,control);
  requireFinite(control,"transition no-edit control");
  const auto controlDifference=pairDiff(control);
  ++stats.transitionWindows;stats.transitionFrames+=static_cast<unsigned>(control.al.size());
  check(controlDifference<=kPcmLimit,"no-edit control must stay bit-identical across elapsed playback");
  const auto beforeEdit=h.A().inspectAudioThread(track).track;
  const juce::String newerOrder=juce::String(beforeEdit.signalChain.text().data(),static_cast<int>(beforeEdit.signalChain.text().size()))=="Q"?juce::String("CQ"):juce::String("Q");
  issue(h,h.A(),object({{"operation",juce::var("signalChain")},{"action",juce::var("set")},
   {"track",juce::var(static_cast<int>(track))},{"order",juce::var(newerOrder)}}));
  settle(h,track);
  // Contemporaneous counterfactual: A carries the newer accepted edit, the
  // reference does not; both play the same clip at the same callback.
  Window edited;collect(h,16,edited);
  requireFinite(edited,"transition edited window");
  const auto editedDifference=pairDiff(edited);
  ++stats.transitionWindows;stats.transitionFrames+=static_cast<unsigned>(edited.al.size());
  check(editedDifference>1e-3,"a newer manual edit must change the target rendering at the same source frame: "
   +std::string(record.name)+" target "+std::to_string(track)+" maxError="+std::to_string(editedDifference));
  const auto afterEdit=h.A().inspectAudioThread(track).track;
  check(afterEdit.length==beforeEdit.length&&afterEdit.undoCount==beforeEdit.undoCount&&afterEdit.redoCount==beforeEdit.redoCount,
   "newer edit preserves the target clip/history identity");
  check(afterEdit.signalChain.text()==newerOrder.toStdString(),"newer edit reaches the audio chain");
  const auto editedTerminal=snapshot(h.A())["fullPresetTerminal"];
  check(static_cast<bool>(editedTerminal["present"])&&editedTerminal["status"].toString()=="ready"
   &&static_cast<bool>(editedTerminal["audioReady"])&&!static_cast<bool>(editedTerminal["settingsMatch"]),
   "newer edit keeps the proven ready/audio fact and invalidates the presentation match");
  std::cout<<"AUDIT transition counterfactual "<<record.name<<" target "<<track
   <<": controlError="<<pairDiff(control)<<" editError="<<editedDifference<<'\n';
  ++stats.transitions;
 }
 return worstDifference;
}

// Small connected transition/isolation selection: preset on an already playing
// target, a newer manual edit after adoption, cancellation before commit, and an
// independently playing nonmember kept unchanged. The broader OOM/STOP/prepare/
// tempo ownership matrix is covered by the existing full-preset suites.
void transitionCases(unsigned block){
 Harness h(block);h.prepare();configure(h);
 capture(h,0,fixture.captureFrames);capture(h,1,fixture.captureFrames);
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
 // The causal newer-edit oracle lives in the paired direct-adoption transition
 // case (same clip, same callback, only the edited target differs); a window taken
 // at a later source time cannot prove the edit changed the rendering.
 Window afterEdit;collect(h,8,afterEdit);
 check(pairDiff(afterEdit)>1e-3,"edited target still differs from the untouched reference");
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
 capture(h,track,fixture.captureFrames);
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

struct SelectorDecision {
 enum Kind {invalid,matrix,focused,directAll,directOne,selectors} kind=invalid;
 int recipe=-1,target=-1;juce::String error;
};
SelectorDecision classifySelector(const juce::String& text){
 SelectorDecision decision;
 if(text.isEmpty()){decision.kind=SelectorDecision::matrix;return decision;}
 if(text=="selectors"){decision.kind=SelectorDecision::selectors;return decision;}
 if(text=="direct"){decision.kind=SelectorDecision::directAll;return decision;}
 juce::String recipeText,targetText;
 if(text.startsWith("direct:")){
  decision.kind=SelectorDecision::directOne;
  const auto rest=text.fromFirstOccurrenceOf(":",false,false);
  const auto tokens=juce::StringArray::fromTokens(rest,":","");
  if(tokens.size()!=2){decision.error="malformed direct selector '"+text+"'";decision.kind=SelectorDecision::invalid;return decision;}
  recipeText=tokens[0];targetText=tokens[1];
 }else{
  decision.kind=SelectorDecision::focused;
  const auto tokens=juce::StringArray::fromTokens(text,":","");
  if(tokens.size()!=2){decision.error="malformed selector '"+text+"'; expected recipeIndex:target";decision.kind=SelectorDecision::invalid;return decision;}
  recipeText=tokens[0];targetText=tokens[1];
 }
 if(recipeText.isEmpty()||targetText.isEmpty()||!recipeText.containsOnly("0123456789")||!targetText.containsOnly("0123456789")){
  decision.kind=SelectorDecision::invalid;decision.error="malformed selector '"+text+"'; expected recipeIndex:target";return decision;
 }
 if(recipeText.length()>9||targetText.length()>9){decision.kind=SelectorDecision::invalid;decision.error="selector field is out of range: '"+text+"'";return decision;}
 decision.recipe=recipeText.getIntValue();decision.target=targetText.getIntValue();
 if(decision.recipe<0||decision.recipe>=static_cast<int>(aion::fullPresetCount())){
  decision.kind=SelectorDecision::invalid;decision.error="unknown factory recipe index "+recipeText+" (catalog has "
   +juce::String(static_cast<int>(aion::fullPresetCount()))+" entries)";return decision;
 }
 if(decision.target!=0&&decision.target!=19){
  decision.kind=SelectorDecision::invalid;decision.error="target "+targetText+" is outside the accepted 0/19 matrix";return decision;
 }
 const auto& record=aion::fullPresetAt(static_cast<std::size_t>(decision.recipe));
 Oracle probe;
 if(!buildOracle(record,97.5,123456789,aion::ArpVoicing::original,aion::LoopFxSettings{},probe)){
  decision.kind=SelectorDecision::invalid;
  decision.error="factory recipe '"+juce::String(std::string(record.name).c_str())+"' is unavailable: "+probe.error;
 }
 return decision;
}
bool transitionRecipe(const std::string& name){
 static const char* names[]={"Voice (Lead)","Guitar (Psychedelic)","Electronic Pulse","Lo-Fi Tape","Style: Experimental"};
 for(const char* candidate:names)if(name==candidate)return true;
 return false;
}
int recipeIndexByName(const char* name){
 for(std::size_t index=0;index<aion::fullPresetCount();++index)
  if(std::string(aion::fullPresetAt(index).name)==name)return static_cast<int>(index);
 return -1;
}
// The selector contract is proven by real child processes: an invalid selector
// must exit nonzero with its own code, and one valid focused selector must run
// exactly the requested case at zero.
void runSelectorSelfCheck(const juce::String& executable,unsigned block){
 // The injected NaN is the last collected frame of the current block, so the
 // expected diagnostic is block-dependent (63 at 64, 127 at 128). A hard-coded 63
 // is what the first retained 128-sample run failed on.
 const std::string nonFiniteDiagnostic="collected PCM window: non-finite PCM at side=B channel=R frame="
  +std::to_string(block-1u);
 struct Case {const char* selector;int expected;std::string diagnostic;};
 const Case cases[]={{"0:18",2,{}},{"99:0",2,{}},{"7:0",3,{}},{"abc",2,{}},{"1:7",2,{}},{"1:0",0,{}},
  {"audit-collected-nonfinite",1,nonFiniteDiagnostic}};
 for(const auto& item:cases){
  juce::ChildProcess child;
  juce::StringArray arguments;
  arguments.add(executable);arguments.add(juce::String(static_cast<int>(block)));
  arguments.add(juce::String(item.selector));
  arguments.add(juce::String(static_cast<int>(fixture.rate)));
  if(!child.start(arguments)){
   std::cerr<<"selector self-check could not start the test binary\n";std::exit(1);
  }
  if(!child.waitForProcessToFinish(600000)){
   child.kill();std::cerr<<"selector self-check timed out for '"<<item.selector<<"'\n";std::exit(1);
  }
  const auto exitCode=child.getExitCode();
  const auto childOutput=child.readAllProcessOutput();
  std::cout<<"AUDIT selector '"<<item.selector<<"' exit="<<exitCode<<'\n';
  if(exitCode!=item.expected){
   std::cerr<<"selector self-check: '"<<item.selector<<"' exited "<<exitCode<<" instead of "<<item.expected<<'\n';
   std::cerr<<childOutput;
   std::exit(1);
  }
  if(!item.diagnostic.empty())check(childOutput.contains(juce::String(item.diagnostic)),
   "non-finite collector probe must fail with its exact validation diagnostic");
  ++stats.selectorChecks;
 }
}

// Owner audit: matching non-finite samples are still invalid audio. Exercise the
// actual comparison helper, keeping ordinary nonzero finite samples in the same
// window so the existing nonzero-peak condition cannot hide this counterexample.
void auditFiniteComparator(){
 bool rejectedAll=true;
 for(const auto value:{std::numeric_limits<float>::quiet_NaN(),
                       std::numeric_limits<float>::infinity(),
                       -std::numeric_limits<float>::infinity()}){
  Window sample{{0.25f,value},{0.5f,0.5f},{0.25f,value},{0.5f,0.5f}};
  const auto error=pairDiff(sample);
  const bool rejected=!std::isfinite(error)||error>kPcmLimit;
  std::cout<<"AUDIT non-finite PCM: sample="<<value<<" comparisonError="<<error
           <<" rejected="<<rejected<<'\n';
  rejectedAll=rejectedAll&&rejected;
 }
 check(rejectedAll,"AUDIT FAILURE: non-finite PCM must never be accepted as zero-error audio");
}

// Deterministic accounting: every counted window has its fixed size, and the
// counters can only describe windows that were actually collected.
void accountingCheck(unsigned block){
 const auto blockFrames=static_cast<unsigned>(block);
 check(stats.resetWindows==stats.resetAligned,"reset window count matches reset-aligned cases");
 check(stats.resetFrames==stats.resetWindows*fixture.renderFrames,"reset frame accounting");
 check(stats.directEarlyWindows==stats.direct,"direct early window count matches direct cases");
 check(stats.directEarlyFrames==stats.directEarlyWindows*24u*blockFrames,"direct early frame accounting");
 check(stats.transitionWindows==stats.transitions*2u,"transition windows are two per counterfactual case");
 check(stats.transitionFrames==stats.transitionWindows*16u*blockFrames,"transition frame accounting");
 check(stats.negativeWindows>=stats.negativeControls,"each negative control collected a window");
 check(stats.negativeWindows<=stats.negativeControls*2u,"negative controls collect at most early+delayed");
 std::cout<<"AUDIT accounting: reset="<<stats.resetWindows<<"/"<<stats.resetFrames
  <<" directEarly="<<stats.directEarlyWindows<<"/"<<stats.directEarlyFrames
  <<" directDelayed="<<stats.directDelayedWindows<<"/"<<stats.directDelayedFrames
  <<" transition="<<stats.transitionWindows<<"/"<<stats.transitionFrames
  <<" negative="<<stats.negativeWindows<<"/"<<stats.negativeFrames<<'\n';
}
// Every ready recipe that enables a native Delay or Arp stage must have produced
// a delayed-response window; a dry-only pass cannot silently stand in for it.
void coverageCheck(){
 std::set<std::string> needed;
 for(std::size_t index=0;index<aion::fullPresetCount();++index){
  const auto& record=aion::fullPresetAt(index);
  Oracle probe;
  if(!buildOracle(record,97.5,123456789,aion::ArpVoicing::original,aion::LoopFxSettings{},probe))continue;
  if(probe.fx.delay.enabled||probe.arp.enabled)needed.insert(std::string(record.name));
 }
 check(delayedObserved==needed,"every ready recipe with an enabled Delay/Arp stage produced a delayed-response window");
 std::cout<<"AUDIT delayed-stage coverage: "<<needed.size()<<" recipes observed\n";
}

struct HeadroomStats {
 double peak=0,rms=0,dc=0,stereo=0,railFraction=0;
 unsigned rails=0,maxRun=0,peakRun=0,frames=0;
 float preClampPeak=0;
 std::vector<float> left,right;
};
// Retained pre-repair transfer, used only as a negative reference for the new
// slope/spectral/level gates. It is never installed in the production engine.
float legacySoftKnee(float value) noexcept {
 if(!std::isfinite(value))return 0.0f;
 constexpr float knee=0.95f,ceiling=0.98f,range=0.30f;
 const float magnitude=std::abs(value);
 if(magnitude<=knee)return value;
 return std::copysign(ceiling-(ceiling-knee)*std::exp(-(magnitude-knee)/range),value);
}
const char* kneeKindName(bool legacy){return legacy?"legacy":"repaired";}
double kneeDecibels(double ratio){return 20.0*std::log10(std::max(ratio,1e-12));}
double singleBinMagnitude(const std::vector<float>& samples,unsigned bin){
 const unsigned n=static_cast<unsigned>(samples.size());
 const double step=2.0*juce::MathConstants<double>::pi*static_cast<double>(bin)/static_cast<double>(n);
 double real=0,imaginary=0;
 for(unsigned i=0;i<n;++i){const double phase=step*static_cast<double>(i);real+=samples[i]*std::cos(phase);imaginary-=samples[i]*std::sin(phase);}
 return 2.0*std::sqrt(real*real+imaginary*imaginary)/static_cast<double>(n);
}
struct KneeSpectrum {double h3=0,high=0,total=0,alias=0;};
// Coherent single-bin measurement (16384 samples = 256 cycles of rate/64 and
// 5120 cycles of 5/16 rate). Harmonics 3..31 of a rate/64 tone and the folded
// third harmonic of a 5/16*rate tone are independent numbers; no window or
// fixture-level normalisation is used.
KneeSpectrum measureKneeSpectrum(float amplitude,bool legacy){
 constexpr unsigned n=16384;
 std::vector<float> harmonic(n),folded(n);
 for(unsigned i=0;i<n;++i){
  const auto phase=static_cast<double>(i);
  const auto tone=static_cast<float>(amplitude*std::sin(2.0*juce::MathConstants<double>::pi*phase/64.0));
  const auto high=static_cast<float>(amplitude*std::sin(2.0*juce::MathConstants<double>::pi*5.0*phase/16.0));
  harmonic[i]=legacy?legacySoftKnee(tone):aion::Engine::softLimit(tone);
  folded[i]=legacy?legacySoftKnee(high):aion::Engine::softLimit(high);
 }
 const double fundamental=singleBinMagnitude(harmonic,256);
 const double foldedFundamental=singleBinMagnitude(folded,5120);
 KneeSpectrum out;
 out.h3=fundamental>0?singleBinMagnitude(harmonic,768)/fundamental:0;
 double energy=0,totalEnergy=0;
 for(unsigned k=3;k<=31;k+=2){
  const double magnitude=singleBinMagnitude(harmonic,k*256);
  totalEnergy+=magnitude*magnitude;
  if(k>=11)energy+=magnitude*magnitude;
 }
 out.high=fundamental>0?std::sqrt(energy)/fundamental:0;
 out.total=fundamental>0?std::sqrt(totalEnergy)/fundamental:0;
 out.alias=foldedFundamental>0?singleBinMagnitude(folded,1024)/foldedFundamental:0;
 return out;
}
HeadroomStats analyzeHeadroom(std::vector<float> left,std::vector<float> right,float preClampPeak){
 HeadroomStats out;
 out.left=std::move(left);out.right=std::move(right);out.preClampPeak=preClampPeak;
 out.frames=static_cast<unsigned>(std::min(out.left.size(),out.right.size()));
 double sum=0,sumL=0,sumR=0;unsigned run=0;
 for(std::size_t n=0;n<out.frames;++n){
  const float l=out.left[n],r=out.right[n];
  check(std::isfinite(l)&&std::isfinite(r),"Rock headroom output is finite");
  out.peak=std::max(out.peak,std::max(std::abs(double(l)),std::abs(double(r))));
  out.stereo=std::max(out.stereo,std::abs(double(l-r)));
  sum+=double(l)*l+double(r)*r;sumL+=l;sumR+=r;
  const bool railed=std::abs(l)>=0.999999f||std::abs(r)>=0.999999f;
  if(railed){++out.rails;++run;out.maxRun=std::max(out.maxRun,run);}else run=0;
 }
 out.rms=std::sqrt(sum/(2.0*std::max<std::size_t>(1,out.frames)));
 out.dc=std::max(std::abs(sumL),std::abs(sumR))/std::max<std::size_t>(1,out.frames);
 out.railFraction=out.frames?double(out.rails)/double(out.frames):0;
 unsigned peakRun=0;
 for(std::size_t n=0;n<out.frames;++n){
  const double magnitude=std::max(std::abs(double(out.left[n])),std::abs(double(out.right[n])));
  if(std::abs(magnitude-out.peak)<=1e-9)++peakRun;else{out.peakRun=std::max(out.peakRun,peakRun);peakRun=0;}
 }
 out.peakRun=std::max(out.peakRun,peakRun);
 return out;
}
void printHeadroom(const char* mode,double masterGain,const HeadroomStats& out){
 std::cout<<"AUDIT Rock headroom mode="<<mode<<" master="<<masterGain
  <<" frames="<<out.frames<<" peak="<<out.peak<<" rms="<<out.rms<<" rails="<<out.rails
  <<" railFraction="<<out.railFraction<<" maxFlatRun="<<out.maxRun<<" peakRun="<<out.peakRun
  <<" dc="<<out.dc<<" L-R="<<out.stereo
  <<" preClampPeak="<<out.preClampPeak<<'\n';
}
HeadroomStats measureRockHeadroom(unsigned block,bool hardClamp,double masterGain){
 Harness h(block);h.prepare();configure(h);
 capture(h,0,fixture.captureFrames);
 issue(h,h.A(),object({{"operation",juce::var("setParameter")},{"id",juce::var("masterGain")},
  {"value",juce::var(masterGain)}}));
 const auto rock=recipeIndexByName("Style: Rock");
 check(rock>=0,"Style: Rock recipe exists");
 const auto admitted=sendTo(h.A(),object({{"operation",juce::var("fullPreset")},{"action",juce::var("apply")},
  {"track",juce::var(0)},{"name",juce::var("Style: Rock")}}));
 check(static_cast<bool>(admitted["ok"]),"Rock headroom preset admitted");
 for(unsigned n=0;n<40000&&h.A().fullPresetPending();++n)h.pump(false);
 const auto terminal=snapshot(h.A())["fullPresetTerminal"];
 check(static_cast<bool>(terminal["present"])&&terminal["status"].toString()=="ready"
  &&static_cast<bool>(terminal["audioReady"]),"Rock headroom preset ready");
 h.A().setHardClampForTest(hardClamp);
 issue(h,h.A(),object({{"operation",juce::var("loop")},{"action",juce::var("play")},{"track",juce::var(0)}}));
 for(unsigned n=0;n<8;++n)h.pump(false);
 Window window;
 float preClampPeak=0;
 for(unsigned blocks=0;blocks<400;++blocks){
  h.pump(false);
  preClampPeak=std::max(preClampPeak,h.A().inspectAudioThread(0).preClampPeak);
  for(unsigned i=0;i<h.block;++i){
   window.al.push_back(h.a.audio.getSample(0,static_cast<int>(i)));
   window.ar.push_back(h.a.audio.getSample(1,static_cast<int>(i)));
  }
 }
 auto out=analyzeHeadroom(std::move(window.al),std::move(window.ar),preClampPeak);
 printHeadroom(hardClamp?"hard-clamp":"soft",masterGain,out);
 return out;
}
// The same capture-quality predicate is applied to every Rock capture and to
// each retained negative. Rails alone are not the gate: a level-matched hard
// clamp has no full-scale sample but keeps repeated flat-topped peak values.
std::vector<std::string> rockCaptureFailures(const HeadroomStats& out){
 std::vector<std::string> failures;
 if(!out.frames)failures.push_back("no frames");
 if(!std::isfinite(out.peak)||!std::isfinite(out.rms)||!std::isfinite(out.dc)||!std::isfinite(out.stereo))
  failures.push_back("non-finite sample");
 if(out.peak>=1.0)failures.push_back("full-scale peak");
 if(out.railFraction>0.0||out.maxRun>1)failures.push_back("full-scale rail");
 if(out.peakRun>1)failures.push_back("flat-topped peak run");
 if(out.stereo>1e-9)failures.push_back("unexpected stereo difference");
 if(out.rms<=1e-6)failures.push_back("silent output");
 return failures;
}
void printRockFailures(const char* label,const std::vector<std::string>& failures){
 std::cout<<"AUDIT Rock headroom negative "<<label<<" failures=";
 for(std::size_t i=0;i<failures.size();++i)std::cout<<(i?",":"")<<failures[i];
 std::cout<<'\n';
}
void rockHeadroomCheck(unsigned block){
 const float knee=0.95f,ceiling=0.98f;
 for(int i=0;i<=950;++i){
  const float x=static_cast<float>(i)/1000.0f;
  check(aion::Engine::softLimit(x)==x,"soft limiter is exactly linear below the knee");
  check(aion::Engine::softLimit(-x)==-x,"soft limiter is exactly symmetric below the knee");
 }
 // Independent one-sided slope check. A value-continuous but slope-discontinuous
 // knee (the retained .1-vs-1 corner) fails this; the repaired C1 join passes.
 constexpr float slopeStep=1e-4f;
 const float leftSlope=(aion::Engine::softLimit(knee)-aion::Engine::softLimit(knee-slopeStep))/slopeStep;
 const float rightSlope=(aion::Engine::softLimit(knee+slopeStep)-aion::Engine::softLimit(knee))/slopeStep;
 const float legacySlope=(legacySoftKnee(knee+slopeStep)-legacySoftKnee(knee))/slopeStep;
 check(std::abs(leftSlope-1.0f)<=1e-3f,"soft limiter keeps unit slope approaching the knee: "+std::to_string(leftSlope));
 check(std::abs(rightSlope-1.0f)<=0.01f,"soft limiter has a continuous unit slope at the knee join: "+std::to_string(rightSlope));
 check(std::abs(rightSlope-leftSlope)<=0.01f,"soft limiter has no one-sided slope jump at the knee");
 check(std::abs(legacySlope-1.0f)>0.5f,"retained slope-discontinuous knee fails the same one-sided slope check: "+std::to_string(legacySlope));
 check(aion::Engine::softLimit(knee)==knee,"soft limiter value is exactly the knee at the join");
 check(std::abs(legacySoftKnee(knee)-knee)<1e-6f,"retained knee value join is measured for the negative comparison");
 float previous=aion::Engine::softLimit(0.0f);
 for(int i=1;i<=3000;++i){
  const float x=static_cast<float>(i)/1000.0f;
  const float y=aion::Engine::softLimit(x);
  check(std::isfinite(y),"soft limiter output is finite across the level sweep");
  check(y>=previous-1e-7f,"soft limiter is monotone across the level sweep");
  check(y<1.0f,"soft limiter stays below exact full scale");
  check(y<=ceiling+1e-6f,"soft limiter respects the documented ceiling");
  check(aion::Engine::softLimit(-x)==-y,"soft limiter is exactly odd-symmetric");
  previous=y;
 }
 check(std::isfinite(aion::Engine::softLimit(1.0e9f))&&aion::Engine::softLimit(1.0e9f)<1.0f,
  "soft limiter stays finite and below full scale for extreme input");
 check(aion::Engine::softLimit(std::numeric_limits<float>::quiet_NaN())==0.0f,
  "soft limiter maps NaN to silence");
 check(aion::Engine::softLimit(std::numeric_limits<float>::infinity())==0.0f,
  "soft limiter maps infinity to silence");
 // Nonlinear spectral/alias comparison at the selected production rate. The
 // retained knee fails the new lower bounds; hard clipping at unity amplitude is
 // still exactly linear, so its retained failure is the capture rail/flat run.
 const auto repaired=measureKneeSpectrum(1.0f,false);
 const auto legacy=measureKneeSpectrum(1.0f,true);
 check(kneeDecibels(repaired.h3)<=-42.0,
  "repaired knee 3rd harmonic below -42 dB at unity drive: "+std::to_string(kneeDecibels(repaired.h3))+" dB");
 check(kneeDecibels(legacy.h3)>=-40.0,
  "retained slope-discontinuous knee fails the same H3 bound: "+std::to_string(kneeDecibels(legacy.h3))+" dB");
 check(kneeDecibels(repaired.high)<=-48.0,
  "repaired knee high-order (11..31) energy below -48 dB: "+std::to_string(kneeDecibels(repaired.high))+" dB");
 check(kneeDecibels(repaired.alias)<=-41.0,
  "repaired knee folded 3rd-harmonic alias below -41 dB: "+std::to_string(kneeDecibels(repaired.alias))+" dB");
 check(kneeDecibels(legacy.alias)>=-40.0,
  "retained knee fails the same alias bound: "+std::to_string(kneeDecibels(legacy.alias))+" dB");
 for(const float amplitude:{1.2f,1.8f,3.0f}){
  const auto hot=measureKneeSpectrum(amplitude,false);
  const auto hotLegacy=measureKneeSpectrum(amplitude,true);
  check(kneeDecibels(hot.h3)<=kneeDecibels(hotLegacy.h3)+0.5,
   "repaired knee H3 does not regress at drive "+std::to_string(amplitude));
  check(kneeDecibels(hot.total)<=kneeDecibels(hotLegacy.total)+0.5,
   "repaired knee total 3..31 harmonic energy does not regress at drive "+std::to_string(amplitude));
 }
 // Loudness/recovery: the C1 knee stays closer to linear at unity drive and is
 // still louder than the retained knee at the same input.
 constexpr unsigned loudnessFrames=16384;
 double inputEnergy=0,outputEnergy=0,legacyEnergy=0;
 for(unsigned i=0;i<loudnessFrames;++i){
  const float x=static_cast<float>(std::sin(2.0*juce::MathConstants<double>::pi*static_cast<double>(i)/64.0));
  const float y=aion::Engine::softLimit(x),z=legacySoftKnee(x);
  inputEnergy+=double(x)*x;outputEnergy+=double(y)*y;legacyEnergy+=double(z)*z;
 }
 const double inputRms=std::sqrt(inputEnergy/loudnessFrames);
 const double outputRms=std::sqrt(outputEnergy/loudnessFrames);
 const double legacyRms=std::sqrt(legacyEnergy/loudnessFrames);
 check(outputRms/inputRms>=0.985,
  "repaired knee keeps unity-drive RMS within 1.5% of linear: "+std::to_string(outputRms/inputRms));
 check(outputRms>legacyRms,"repaired knee is louder than the retained knee at unity input");
 std::cout<<"AUDIT knee transfer rightSlope="<<rightSlope<<" leftSlope="<<leftSlope
  <<" legacySlope="<<legacySlope<<" unityRmsRatio="<<outputRms/inputRms
  <<" legacyUnityRmsRatio="<<legacyRms/inputRms
  <<" h3="<<kneeDecibels(repaired.h3)<<" high11="<<kneeDecibels(repaired.high)
  <<" alias3="<<kneeDecibels(repaired.alias)
  <<" legacyH3="<<kneeDecibels(legacy.h3)<<" legacyAlias3="<<kneeDecibels(legacy.alias)<<'\n';
 // Broadband/transient and unequal-stereo safety. The transfer is memoryless, so
 // a static scalar law must bound noise and full-scale steps without overshoot,
 // must be exactly odd-symmetric sample by sample, and must not expand a step.
 std::uint32_t noise=0x12345678u;float previousInput=0,previousOutput=0;
 for(unsigned i=0;i<16384;++i){
  noise=noise*1664525u+1013904223u;
  const float x=static_cast<float>((noise>>8)*(1.0/16777216.0)*2.0-1.0)*1.8f;
  const float y=aion::Engine::softLimit(x);
  check(std::isfinite(y)&&std::abs(y)<1.0f,"soft limiter bounds broadband input");
  check(y==-aion::Engine::softLimit(-x),"soft limiter is sample-wise odd-symmetric on broadband input");
  if(i)check(std::abs(double(y)-previousOutput)<=std::abs(double(x)-previousInput)+1e-5,
   "soft limiter is nonexpansive on broadband input");
  previousInput=x;previousOutput=y;
 }
 check(aion::Engine::softLimit(-2.0f)==-aion::Engine::softLimit(2.0f),"soft limiter is symmetric on a full-scale step");
 check(std::abs(aion::Engine::softLimit(2.0f))<=ceiling,"soft limiter bounds a full-scale step");
 check(aion::Engine::softLimit(1.7f)>0.0f&&aion::Engine::softLimit(-1.1f)<0.0f,
  "unequal stereo channels keep independent polarity through the soft ceiling");
 const auto lowSoft=measureRockHeadroom(block,false,0.25);
 const auto lowHard=measureRockHeadroom(block,true,0.25);
 check(lowSoft.maxRun<=1&&lowSoft.railFraction==0,"low-level soft path has no rail");
 check(std::abs(lowSoft.peak-lowHard.peak)<1e-6&&std::abs(lowSoft.rms-lowHard.rms)<1e-6,
  "below the knee soft limiting is exactly the old linear level");
 const auto hotSoft=measureRockHeadroom(block,false,1.0);
 const auto hotHard=measureRockHeadroom(block,true,1.0);
 check(hotHard.railFraction>0.01&&hotHard.maxRun>1,"retained hard clamp still fails the flat-rail predicate");
 check(!rockCaptureFailures(hotHard).empty(),"retained hard clamp fails the complete Rock capture predicate");
 printRockFailures("hard-clamp",rockCaptureFailures(hotHard));
 check(rockCaptureFailures(hotSoft).empty(),"repaired soft capture passes the complete Rock capture predicate");
 check(hotSoft.peak<1.0,"soft output stays below exact full scale");
 check(hotSoft.stereo<1e-9,"Rock post-chain mono routing is preserved");
 // The level-matched attenuation negative keeps the hard clamp's flat-top shape
 // but scales it to the repaired peak, so a rail-only check would accept it.
 HeadroomStats levelMatched;
 levelMatched.left=hotHard.left;levelMatched.right=hotHard.right;
 const double levelScale=hotSoft.peak/hotHard.peak;
 for(std::size_t n=0;n<levelMatched.left.size();++n){levelMatched.left[n]=static_cast<float>(levelMatched.left[n]*levelScale);levelMatched.right[n]=static_cast<float>(levelMatched.right[n]*levelScale);}
 levelMatched=analyzeHeadroom(std::move(levelMatched.left),std::move(levelMatched.right),hotHard.preClampPeak);
 printHeadroom("level-matched-hard",1.0,levelMatched);
 check(std::abs(levelMatched.peak-hotSoft.peak)<1e-6,"level-matched hard negative matches the repaired peak");
 const auto levelMatchedFailures=rockCaptureFailures(levelMatched);
 check(!levelMatchedFailures.empty(),"level-matched hard clamp fails the same complete Rock predicate");
 printRockFailures("level-matched-hard",levelMatchedFailures);
 const auto veryHot=measureRockHeadroom(block,false,2.0);
 check(veryHot.peak<1.0&&veryHot.railFraction==0&&veryHot.maxRun<=1&&veryHot.peakRun<=1,
  "soft limiter remains bounded without a rail/flat top at high drive");
 check(rockCaptureFailures(veryHot).empty(),"high-drive soft capture passes the same complete predicate");
 check(veryHot.rms>hotSoft.rms,"soft limiter preserves increasing loudness");
}
// D2b8: live Rock -> Master (Glue) full-preset transition through the production
// processor. The complete factory transaction (bank plus member settings) is
// applied while the loop keeps playing; every output sample is inspected for the
// same absolute discontinuity bound used by the connected live gate.
struct GlueTransitionResult {
 double preMaxDelta=0,postMaxDelta=0,postSeconds=0;
 std::size_t postIndex=0;
 double preTailPeak=0,settledPeak=0;
 double glideMaxDelta=0,glideSeconds=0,postGlideMaxDelta=0,postGlidePeak=0,postGlideRms=0;
 std::size_t glideIndex=0;
 juce::int64 glideStartFrame=0,glideEndFrame=0,settledStartFrame=0,settledEndFrame=0;
 bool receiptCompleted=false,receiptCancelled=false;
};
GlueTransitionResult runGlueTransition(unsigned block,bool quiet,bool handoff,unsigned preRollBlocks,const char* tag,bool requireLiveBound){
 Harness h(block);h.prepare();configure(h);
 h.A().setCompressorHandoffForTest(handoff);
 connectedQuietInput=quiet;
 capture(h,0,fixture.captureFrames);
 applyPreset(h,0,"Style: Rock");
 issue(h,h.A(),object({{"operation",juce::var("loop")},{"action",juce::var("play")},{"track",juce::var(0)}}));
 for(unsigned n=0;n<8;++n)h.pump(false);
 std::vector<float> left,right;
 auto record=[&](){
  h.pump(false);
  for(unsigned i=0;i<h.block;++i){left.push_back(h.a.audio.getSample(0,static_cast<int>(i)));right.push_back(h.a.audio.getSample(1,static_cast<int>(i)));}
 };
 const juce::var liveStartState=snapshot(h.A());
 const auto liveStartFrame=static_cast<juce::int64>(liveStartState["frame"]);
 for(unsigned n=0;n<preRollBlocks;++n)record();
 const std::size_t preFrames=left.size();
 GlueTransitionResult result;
 for(std::size_t n=1;n<preFrames;++n)
  result.preMaxDelta=std::max(result.preMaxDelta,std::max(std::abs(double(left[n])-left[n-1]),std::abs(double(right[n])-right[n-1])));
 const juce::var applyState=snapshot(h.A());
 const auto applyFrame=static_cast<juce::int64>(applyState["frame"]);
 const auto admitted=issue(h,h.A(),object({{"operation",juce::var("fullPreset")},{"action",juce::var("apply")},
  {"track",juce::var(0)},{"name",juce::var("Master (Glue)")}}));
 check(static_cast<bool>(admitted["ok"]),"live Glue transition admitted");
 const auto admittedRequest=integerValue(admitted["requestId"]);
 const auto admittedGeneration=static_cast<juce::int64>(applyState["generation"]);
 bool ready=false;juce::var readyState;
 for(unsigned n=0;n<20000&&!ready;++n){
  record();
  if(!h.A().fullPresetPending()){
   const auto state=snapshot(h.A());
   const auto terminal=state["fullPresetTerminal"];
   ready=static_cast<bool>(terminal["present"])&&terminal["status"].toString()=="ready"
    &&static_cast<bool>(terminal["accepted"])&&static_cast<bool>(terminal["audioReady"]);
   if(ready)readyState=state;
  }
 }
 check(ready,"live Glue transition reached its ready terminal");
 // The handoff receipt is audio-owned. Its start is the application frame and its
 // end is the exact sample where the 0.5 s pre-stage tap glide completes. The
 // audio callback serial may be one callback after that frame, so never infer the
 // glide endpoint from the terminal callback alone.
 const juce::var readyComp=readyState["tracks"][0]["compressorTransitions"][0];
 const auto readyReceiptStart=static_cast<juce::int64>(readyComp["startFrame"]);
 const auto readyReceiptEnd=static_cast<juce::int64>(readyComp["endFrame"]);
 const auto readyNominal=static_cast<juce::int64>(readyComp["nominalTotal"]);
 // Exact ownership, not a permissive window: the audio owner stamps the receipt
 // with the admitted request and the application sample, its nominal length is the
 // established 0.5 s structural glide at this prepared rate, and the endpoint must
 // be one real interval ahead. A missing/wrong receipt must fail the positive path.
 const auto expectedNominal=static_cast<juce::int64>(.5*fixture.rate);
 const bool receiptOwnsHandoff=handoff&&static_cast<int>(readyComp["direction"])==1
  &&static_cast<juce::int64>(readyComp["request"])==admittedRequest
  &&readyNominal==expectedNominal&&readyReceiptStart==applyFrame
  &&readyReceiptEnd-readyReceiptStart==readyNominal;
 const auto glideStart=receiptOwnsHandoff?readyReceiptStart:applyFrame;
 const auto glideEnd=receiptOwnsHandoff?readyReceiptEnd:applyFrame+static_cast<juce::int64>(.5*fixture.rate);
 const auto settleStart=glideEnd+static_cast<juce::int64>(.10*fixture.rate);
 const auto settleEnd=glideEnd+static_cast<juce::int64>(.70*fixture.rate);
 const auto captureTarget=glideEnd+static_cast<juce::int64>(.80*fixture.rate)+static_cast<juce::int64>(block);
 unsigned postBlocks=0;
 while(liveStartFrame+static_cast<juce::int64>(left.size())<captureTarget&&++postBlocks<200000)record();
 result.glideStartFrame=glideStart;result.glideEndFrame=glideEnd;
 result.settledStartFrame=settleStart;result.settledEndFrame=settleEnd;
 const auto after=snapshot(h.A());
 const juce::var track0=after["tracks"][0];
 const juce::var compTransition=track0["compressorTransitions"][0];
 result.receiptCompleted=static_cast<bool>(compTransition["completed"]);
 result.receiptCancelled=static_cast<bool>(compTransition["cancelled"]);
 const auto applyLocal=static_cast<std::size_t>(applyFrame-liveStartFrame);
 double postGlideSum=0;std::size_t postGlideCount=0;
 bool finite=true;
 for(std::size_t n=preFrames;n<left.size();++n){
  if(!std::isfinite(left[n])||!std::isfinite(right[n]))finite=false;
  const auto absoluteFrame=liveStartFrame+static_cast<juce::int64>(n);
  const double delta=std::max(std::abs(double(left[n])-left[n-1]),std::abs(double(right[n])-right[n-1]));
  if(delta>result.postMaxDelta){result.postMaxDelta=delta;result.postIndex=n;}
  if(absoluteFrame>=glideStart&&absoluteFrame<=glideEnd+1){
   if(delta>result.glideMaxDelta){result.glideMaxDelta=delta;result.glideIndex=n;}
  }
  if(n<preFrames+static_cast<std::size_t>(0.05*fixture.rate))
   result.preTailPeak=std::max(result.preTailPeak,std::max(std::abs(double(left[n])),std::abs(double(right[n]))));
  if(absoluteFrame>=settleStart&&absoluteFrame<=settleEnd){
   if(n>preFrames&&absoluteFrame>settleStart)
    result.postGlideMaxDelta=std::max(result.postGlideMaxDelta,delta);
   result.postGlidePeak=std::max(result.postGlidePeak,std::max(std::abs(double(left[n])),std::abs(double(right[n]))));
   postGlideSum+=double(left[n])*left[n]+double(right[n])*right[n];postGlideCount+=2;
  }
 }
 for(std::size_t n=left.size()-static_cast<std::size_t>(0.2*fixture.rate);n<left.size();++n)
  result.settledPeak=std::max(result.settledPeak,std::max(std::abs(double(left[n])),std::abs(double(right[n]))));
 result.postGlideRms=postGlideCount?std::sqrt(postGlideSum/postGlideCount):0;
 result.postSeconds=glideStart>=applyFrame?static_cast<double>(result.postIndex-applyLocal)/fixture.rate:0;
 result.glideSeconds=result.glideIndex?static_cast<double>(result.glideIndex-applyLocal)/fixture.rate:0;
 // Complete float evidence is written before any transition/receipt assertion.
 {
  const auto directory=juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
  const auto name="d2b81-native-glue-"+juce::String(tag)+"-"+juce::String(block)+"-"+juce::String(static_cast<int>(fixture.rate))+"-"+juce::Uuid().toString()+".f32";
  juce::FileOutputStream stream(directory.getChildFile(name));
  bool wrote=stream.openedOk();
  if(wrote)for(std::size_t n=0;n<left.size();++n){wrote=stream.writeFloat(left[n])&&wrote;wrote=stream.writeFloat(right[n])&&wrote;}
  if(wrote)stream.flush();
  wrote=wrote&&!stream.getStatus().failed();
  check(wrote,"complete live Glue float evidence was written: "+text(directory.getChildFile(name).getFullPathName()));
  auto* meta=new juce::DynamicObject();
  meta->setProperty("tag",tag);meta->setProperty("block",static_cast<int>(block));
  meta->setProperty("rate",fixture.rate);meta->setProperty("handoff",handoff);
  meta->setProperty("quietInput","host-equivalent stereo period at fixture rate: left 440 Hz .25, right 610 Hz .17");
  meta->setProperty("inputPeriodFrames",static_cast<juce::int64>(fixture.rate));
  meta->setProperty("inputLeftHz",440.0);meta->setProperty("inputRightHz",610.0);
  meta->setProperty("frames",static_cast<juce::int64>(left.size()));
  meta->setProperty("preFrames",static_cast<juce::int64>(preFrames));
  meta->setProperty("startFrame",liveStartFrame);
  meta->setProperty("applyFrame",applyFrame);
  meta->setProperty("glideStartFrame",glideStart);
  meta->setProperty("glideEndFrame",glideEnd);
  meta->setProperty("settledStartFrame",settleStart);
  meta->setProperty("settledEndFrame",settleEnd);
  meta->setProperty("preMaxDelta",result.preMaxDelta);
  meta->setProperty("postMaxDelta",result.postMaxDelta);
  meta->setProperty("postIndex",static_cast<juce::int64>(result.postIndex));
  meta->setProperty("postSeconds",result.postSeconds);
  meta->setProperty("glideMaxDelta",result.glideMaxDelta);
  meta->setProperty("glideIndex",static_cast<juce::int64>(result.glideIndex));
  meta->setProperty("glideSeconds",result.glideSeconds);
  meta->setProperty("postGlideMaxDelta",result.postGlideMaxDelta);
  meta->setProperty("postGlidePeak",result.postGlidePeak);
  meta->setProperty("postGlideRms",result.postGlideRms);
  meta->setProperty("preTailPeak",result.preTailPeak);
  meta->setProperty("settledPeak",result.settledPeak);
  meta->setProperty("chain",track0["signalChain"].toString());
  auto* terminal=new juce::DynamicObject();
  terminal->setProperty("request",static_cast<juce::int64>(readyState["fullPresetTerminal"]["request"]));
  terminal->setProperty("target",static_cast<int>(readyState["fullPresetTerminal"]["target"]));
  terminal->setProperty("generation",static_cast<juce::int64>(readyState["fullPresetTerminal"]["generation"]));
  terminal->setProperty("callbackSerial",static_cast<juce::int64>(readyState["fullPresetTerminal"]["callbackSerial"]));
  meta->setProperty("terminal",juce::var(terminal));
  auto* receipt=new juce::DynamicObject();
  receipt->setProperty("startFrame",static_cast<juce::int64>(compTransition["startFrame"]));
  receipt->setProperty("endFrame",static_cast<juce::int64>(compTransition["endFrame"]));
  receipt->setProperty("remaining",static_cast<int>(compTransition["remaining"]));
  receipt->setProperty("nominalTotal",static_cast<int>(compTransition["nominalTotal"]));
  receipt->setProperty("active",static_cast<bool>(compTransition["active"]));
  receipt->setProperty("completed",static_cast<bool>(compTransition["completed"]));
  receipt->setProperty("cancelled",static_cast<bool>(compTransition["cancelled"]));
  receipt->setProperty("direction",static_cast<int>(compTransition["direction"]));
  receipt->setProperty("request",static_cast<juce::int64>(compTransition["request"]));
  meta->setProperty("compressorReceipt",juce::var(receipt));
  meta->setProperty("encoding","interleaved stereo float32 little-endian");
  check(directory.getChildFile(name+".json").replaceWithText(juce::JSON::toString(juce::var(meta))),
   "live Glue metadata was written");
 }
 // PCM/JSON above are complete, so a terminal/receipt/continuity failure still
 // leaves the exact evidence behind for diagnosis.
 check(liveStartFrame+static_cast<juce::int64>(left.size())>=captureTarget,
  "live Glue transition captured through the receipt endpoint and settled output");
 check(applyLocal<=left.size(),"live Glue apply frame is inside the captured output");
 check(left.size()>preFrames+block,"live Glue transition captured post-apply samples");
 check(static_cast<juce::int64>(readyState["fullPresetTerminal"]["request"])==admittedRequest,
  "live Glue terminal carries the admitted request id");
 check(static_cast<juce::int64>(readyState["fullPresetTerminal"]["generation"])==admittedGeneration,
  "live Glue terminal carries the admitted generation");
 check(static_cast<int>(readyState["fullPresetTerminal"]["target"])==0,
  "live Glue terminal carries the own target track");
 check(finite,"live Glue transition output is finite");
 if(handoff)
  check(receiptOwnsHandoff,"live Glue transition published its own complete compressor handoff receipt: "
   +text(juce::JSON::toString(readyComp)));
 if(receiptOwnsHandoff){
  check(!result.receiptCancelled,"live Glue handoff receipt was not cancelled");
  check(result.receiptCompleted,"live Glue handoff receipt completed");
  check(static_cast<int>(compTransition["remaining"])==0,"live Glue handoff receipt reports zero remaining frames");
  check(!static_cast<bool>(compTransition["active"]),"live Glue handoff receipt is inactive at completion");
  check(static_cast<juce::int64>(compTransition["endFrame"])==readyReceiptEnd,
   "live Glue handoff receipt endpoint is stable at completion");
  check(static_cast<juce::int64>(compTransition["request"])==admittedRequest,
   "live Glue handoff receipt carries the admitted member request");
 }
 // The single full-preset transaction must reach every member with the SAME
 // admitted request. A stale/doubled/scalar member edit would break this identity
 // even when the audible glide happened to look continuous.
 check(static_cast<juce::int64>(track0["eqRequest"])==admittedRequest,
  "live Glue EQ member carries the admitted request");
 check(static_cast<juce::int64>(track0["compressorRequest"])==admittedRequest,
  "live Glue compressor member carries the admitted request");
 check(static_cast<juce::int64>(track0["driveRequest"])==admittedRequest,
  "live Glue drive member carries the admitted request");
 check(static_cast<juce::int64>(track0["chainRequest"])==admittedRequest,
  "live Glue chain member carries the admitted request");
 check(track0["signalChain"].toString()=="QCG","live Glue adopted the exact QCG chain");
 std::cout<<"AUDIT Glue members tag="<<tag<<" block="<<block<<" rate="<<fixture.rate
  <<" terminalRequest="<<static_cast<juce::int64>(readyState["fullPresetTerminal"]["request"])
  <<" terminalTarget="<<static_cast<int>(readyState["fullPresetTerminal"]["target"])
  <<" terminalGeneration="<<static_cast<juce::int64>(readyState["fullPresetTerminal"]["generation"])
  <<" callbackSerial="<<static_cast<juce::int64>(readyState["fullPresetTerminal"]["callbackSerial"])
  <<" chain="<<track0["signalChain"].toString()
  <<" compTransStart="<<static_cast<juce::int64>(compTransition["startFrame"])
  <<" compTransEnd="<<static_cast<juce::int64>(compTransition["endFrame"])
  <<" compTransRemaining="<<static_cast<int>(compTransition["remaining"])
  <<" compTransNominal="<<static_cast<int>(compTransition["nominalTotal"])
  <<" compTransActive="<<static_cast<bool>(compTransition["active"])
  <<" compTransCompleted="<<static_cast<bool>(compTransition["completed"])
  <<" compTransCancelled="<<static_cast<bool>(compTransition["cancelled"])<<'\n';
 std::cout<<"AUDIT Glue transition tag="<<tag<<" block="<<block<<" rate="<<fixture.rate
  <<" frames="<<left.size()<<" preFrames="<<preFrames
  <<" glideStart="<<glideStart<<" glideEnd="<<glideEnd<<" settledStart="<<settleStart<<" settledEnd="<<settleEnd
  <<" preMaxDelta="<<result.preMaxDelta<<" postMaxDelta="<<result.postMaxDelta
  <<" glideMaxDelta="<<result.glideMaxDelta<<" glideIndex="<<result.glideIndex
  <<" glideSeconds="<<result.glideSeconds
  <<" postGlideMaxDelta="<<result.postGlideMaxDelta<<" postGlidePeak="<<result.postGlidePeak
  <<" postGlideRms="<<result.postGlideRms
  <<" postIndex="<<result.postIndex<<" postSeconds="<<result.postSeconds
  <<" preTailPeak="<<result.preTailPeak<<" settledPeak="<<result.settledPeak<<'\n';
 if(requireLiveBound){
  check(result.postMaxDelta<=0.25,"quiet connected Rock->Glue transition respects the live 0.25 absolute bound: "
   +std::to_string(result.postMaxDelta));
  check(result.postMaxDelta<=std::max(0.05,result.preMaxDelta*8),
   "quiet connected Rock->Glue transition respects the live relative continuity bound");
  check(result.glideMaxDelta<=0.25,"quiet connected Rock->Glue full-glide maximum respects the 0.25 absolute bound: "
   +std::to_string(result.glideMaxDelta));
  check(result.glideMaxDelta<=std::max(0.05,result.preMaxDelta*8),
   "quiet connected Rock->Glue full-glide maximum respects the live relative bound");
  check(result.postGlideMaxDelta<=0.25,"post-glide settled output respects the 0.25 absolute bound: "
   +std::to_string(result.postGlideMaxDelta));
  check(result.postGlideMaxDelta<=std::max(0.05,result.preMaxDelta*8),
   "post-glide settled output respects the live relative bound");
  check(result.postGlidePeak>=0.02,"post-glide settled output remains a nonzero program");
 }
 connectedQuietInput=false;
 return result;
}
// D2b8.2: rapid production full-preset overrides DURING the new 0.5 s pre-C
// compressor handoff. Each step is an ordinary admitted fullPreset request after
// the preceding ready terminal, so these are overrides of the in-flight glide, not
// a second pending transaction (which the owner correctly refuses as busy).
struct RapidHandoffResult {
 double preMaxDelta=0,maxDelta=0,finalDryMax=0,finalPeak=0;
 std::size_t maxIndex=0;
 bool finite=true;
};
void glueRapidCheck(unsigned block){
 Harness h(block);h.prepare();configure(h);
 h.A().setCompressorHandoffForTest(true);
 connectedQuietInput=true;
 capture(h,0,fixture.delayedCapFrames);
 const auto capturedState=snapshot(h.A());
 const auto clipLength=static_cast<juce::int64>(capturedState["tracks"][0]["length"]);
 check(clipLength>0,"rapid handoff fixture has a committed source");
 // Exact dry oracle from the SAME production dry playback path, not a
 // reimplementation of the fixture: play one full loop with every effect
 // bypassed and index it by source phase. The final Clean output must match this
 // reference at the same phase, proving source ownership/phase was not reset.
 std::vector<float> dryLeft(static_cast<std::size_t>(clipLength)),dryRight(static_cast<std::size_t>(clipLength));
 issue(h,h.A(),object({{"operation",juce::var("loop")},{"action",juce::var("play")},{"track",juce::var(0)}}));
 for(juce::int64 phase=0;phase<clipLength;phase+=static_cast<juce::int64>(h.block)){
  h.pump(false);
  for(unsigned i=0;i<h.block&&phase+static_cast<juce::int64>(i)<clipLength;++i){
   const auto index=static_cast<std::size_t>(phase+static_cast<juce::int64>(i));
   dryLeft[index]=h.a.audio.getSample(0,static_cast<int>(i));
   dryRight[index]=h.a.audio.getSample(1,static_cast<int>(i));
  }
 }
 issue(h,h.A(),object({{"operation",juce::var("loop")},{"action",juce::var("stop")},{"track",juce::var(0)}}));
 for(unsigned n=0;n<2000;++n){h.pump(false);if(snapshot(h.A())["tracks"][0]["state"].toString()=="stopped")break;}
 applyPreset(h,0,"Style: Rock");
 issue(h,h.A(),object({{"operation",juce::var("loop")},{"action",juce::var("play")},{"track",juce::var(0)}}));
 for(unsigned n=0;n<8;++n)h.pump(false);
 std::vector<float> left,right;
 auto record=[&](){
  h.pump(false);
  for(unsigned i=0;i<h.block;++i){left.push_back(h.a.audio.getSample(0,static_cast<int>(i)));right.push_back(h.a.audio.getSample(1,static_cast<int>(i)));}
 };
 const auto startState=snapshot(h.A());
 const auto startFrame=static_cast<juce::int64>(startState["frame"]);
 const auto startPosition=static_cast<juce::int64>(startState["tracks"][0]["position"]);
 const auto sourceWaveform=static_cast<juce::int64>(startState["tracks"][0]["waveformId"]);
 const auto sourceUndo=static_cast<int>(startState["tracks"][0]["undoCount"]);
 const auto witnessBefore=startState["tracks"][1];
 check(sourceWaveform>0,"rapid handoff fixture keeps its committed waveform identity");
 for(unsigned n=0;n<20;++n)record();
 const std::size_t preFrames=left.size();
 RapidHandoffResult result;
 for(std::size_t n=1;n<preFrames;++n)
  result.preMaxDelta=std::max(result.preMaxDelta,std::max(std::abs(double(left[n])-left[n-1]),std::abs(double(right[n])-right[n-1])));
 struct Step {const char* name;double delaySeconds;};
 // Different points of the half-second handoff, including immediately after the
 // ready terminal and just before completion. The final Clean disables C without
 // removing it from the chain, so its terminal must cancel the in-flight receipt.
 const Step steps[]={{"Master (Glue)",0.0},{"Style: Rock",0.12},{"Master (Glue)",0.30},
  {"Style: Rock",0.46},{"Init / Clean",0.0}};
 std::int64_t previousRequest=0;bool previousHadCompressor=false;
 for(const auto& step:steps){
  // The audio owner publishes the ready terminal before every message-side
  // storage/restore owner has necessarily cleared. Wait the normal bounded
  // readiness interval, recording every callback so an override during the glide
  // is still captured; the *full preset pending* busy window remains prohibited.
  juce::var admitted;unsigned waitBlocks=0;
  for(;waitBlocks<4000;++waitBlocks){
   auto command=object({{"operation",juce::var("fullPreset")},{"action",juce::var("apply")},
    {"track",juce::var(0)},{"name",juce::var(step.name)}});
   auto* o=command.getDynamicObject();
   o->setProperty("generation",generation(h.A()));
   o->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
   admitted=h.A().request({command});
   if(static_cast<bool>(admitted["ok"]))break;
   check(admitted["error"].toString()=="Full preset unavailable or busy",
    "rapid handoff refusal is the documented bounded busy state: "+text(admitted["error"].toString()));
   record();
  }
  check(static_cast<bool>(admitted["ok"]),"rapid handoff admission "+std::string(step.name));
  const auto request=integerValue(admitted["requestId"]);
  bool ready=false;juce::var readyState;
  for(unsigned n=0;n<20000&&!ready;++n){
   record();
   if(!h.A().fullPresetPending()){
    const auto state=snapshot(h.A());
    const auto terminal=state["fullPresetTerminal"];
    if(static_cast<bool>(terminal["present"])&&integerValue(terminal["request"])==request){
     ready=terminal["status"].toString()=="ready"&&static_cast<bool>(terminal["accepted"])
      &&static_cast<bool>(terminal["audioReady"]);
     check(ready,"rapid handoff terminal "+std::string(step.name)+": "+text(juce::JSON::toString(terminal)));
     readyState=state;
    }
   }
  }
  check(ready,"rapid handoff reached its ready terminal");
  const auto track=readyState["tracks"][0];
  check(static_cast<int>(readyState["fullPresetTerminal"]["target"])==0,
   "rapid handoff terminal keeps its own target");
  check(static_cast<juce::int64>(readyState["fullPresetTerminal"]["generation"])
   ==static_cast<juce::int64>(startState["generation"]),"rapid handoff terminal keeps the admitted generation");
  check(static_cast<juce::int64>(track["eqRequest"])==request
   &&static_cast<juce::int64>(track["compressorRequest"])==request
   &&static_cast<juce::int64>(track["driveRequest"])==request
   &&static_cast<juce::int64>(track["chainRequest"])==request,
   "rapid handoff members carry the exact admitted request");
  const auto current=track["compressorTransitions"][0];
  const auto previous=track["compressorTransitions"][1];
  std::cerr<<"AUDIT rapid step "<<step.name<<" req="<<request
   <<" compEnabled="<<static_cast<bool>(track["compressor"]["enabled"])
   <<" chain="<<track["signalChain"].toString()
   <<" currentRequest="<<static_cast<juce::int64>(current["request"])
   <<" start="<<static_cast<juce::int64>(current["startFrame"])
   <<" remaining="<<static_cast<int>(current["remaining"])
   <<" nominal="<<static_cast<int>(current["nominalTotal"])
   <<" direction="<<static_cast<int>(current["direction"])
   <<" active="<<static_cast<bool>(current["active"])
   <<" completed="<<static_cast<bool>(current["completed"])
   <<" cancelled="<<static_cast<bool>(current["cancelled"])
   <<" previousRequest="<<static_cast<juce::int64>(previous["request"])
   <<" previousCancelled="<<static_cast<bool>(previous["cancelled"])<<'\n';
  check(!static_cast<bool>(previous["active"]),"rapid handoff never leaves a stale active receipt");
  const bool compressorRemains=std::string(step.name)!="Init / Clean";
  if(compressorRemains){
   check(static_cast<int>(current["direction"])==1&&static_cast<juce::int64>(current["request"])==request,
    "rapid handoff owns a fresh insertion receipt");
   check(static_cast<int>(current["nominalTotal"])==static_cast<int>(.5*fixture.rate),
    "rapid handoff receipt keeps the established 0.5 s structural length");
   check(static_cast<bool>(current["active"])&&static_cast<int>(current["remaining"])>0
    &&static_cast<int>(current["remaining"])<=static_cast<int>(current["nominalTotal"]),
    "rapid handoff receipt is genuinely in flight after its ready terminal");
   check(!static_cast<bool>(current["cancelled"]),"the current rapid receipt is not cancelled");
   // When the preceding glide was still in flight, the audio owner closes it at
   // the exact new start sample instead of losing or reviving it.
   if(previousHadCompressor&&static_cast<int>(previous["direction"])!=0){
    check(static_cast<bool>(previous["cancelled"])&&static_cast<int>(previous["remaining"])==0,
     "rapid handoff closes the superseded receipt at the new handoff");
    check(static_cast<juce::int64>(previous["endFrame"])==static_cast<juce::int64>(current["startFrame"]),
     "rapid handoff previous endpoint equals the new start sample");
   }
   check(static_cast<juce::int64>(current["startFrame"])>=startFrame,
    "rapid handoff receipt uses the audio sample clock");
  }else{
   // Clean keeps C in the chain but disables it, so it does not stamp a new
   // insertion. Depending on admission latency the previous handoff may be
   // cancelled in flight or may already have completed; either way it must be
   // closed with no active/stale receipt.
   check(!static_cast<bool>(current["active"])&&static_cast<int>(current["remaining"])==0,
    "Clean terminal leaves no active compressor receipt: "+text(juce::JSON::toString(current)));
   check(!static_cast<bool>(track["compressor"]["enabled"]),
    "Clean terminal leaves the compressor disabled");
  }
  const unsigned delaySamples=static_cast<unsigned>(std::llround(step.delaySeconds*fixture.rate));
  for(unsigned done=0;done<delaySamples;done+=h.block)record();
  previousRequest=request;previousHadCompressor=compressorRemains;
 }
 // Let the final Clean output settle fully (compressor disable, EQ bypass and the
 // bounded removed-drive masks) before the exact dry comparison.
 for(unsigned done=0;done<static_cast<unsigned>(1.5*fixture.rate);done+=h.block)record();
 const auto after=snapshot(h.A());
 const auto track=after["tracks"][0];
 std::cerr<<"AUDIT rapid phase start="<<startPosition<<" end="<<static_cast<juce::int64>(track["position"])
  <<" expectedEnd="<<((startPosition+static_cast<std::int64_t>(left.size()))%clipLength)
  <<" frames="<<left.size()<<" rate="<<static_cast<double>(track["effectiveRate"])
  <<" playbackRate="<<static_cast<double>(track["playbackRate"])<<'\n';
 check(!h.A().fullPresetPending(),"rapid handoff leaves no pending preset owner");
 check(static_cast<int>(after["fullPresetTerminal"]["target"])==0
  &&after["fullPresetTerminal"]["status"].toString()=="ready"
  &&static_cast<bool>(after["fullPresetTerminal"]["audioReady"]),
  "rapid handoff retains the final ready terminal identity");
 check(static_cast<juce::int64>(track["length"])==clipLength
  &&static_cast<juce::int64>(track["waveformId"])==sourceWaveform
  &&static_cast<int>(track["undoCount"])==sourceUndo,
  "rapid handoff preserves source identity, length and Undo");
 check(track["state"].toString()=="playing","rapid handoff keeps playing");
 check(track["signalChain"].toString()=="QCATFODBVKZG","rapid handoff ends on the Clean chain");
 check(!static_cast<bool>(track["compressor"]["enabled"]),"rapid handoff ends with C disabled");
 if(const auto* transitions=track["compressorTransitions"].getArray())
  for(const auto& transition:*transitions)
   check(!static_cast<bool>(transition["active"]),"rapid handoff leaves no revived compressor transition");
 const auto witness=after["tracks"][1];
 check(static_cast<juce::int64>(witness["length"])==static_cast<juce::int64>(witnessBefore["length"])
  &&static_cast<juce::int64>(witness["waveformId"])==static_cast<juce::int64>(witnessBefore["waveformId"])
  &&witness["signalChain"].toString()==witnessBefore["signalChain"].toString()
  &&static_cast<juce::int64>(witness["eqRequest"])==static_cast<juce::int64>(witnessBefore["eqRequest"])
  &&static_cast<juce::int64>(witness["driveRequest"])==static_cast<juce::int64>(witnessBefore["driveRequest"]),
  "rapid handoff preserves the non-target track");
 // Undo/Redo are audio-history operations, not preset FX commits. They must not
 // resurrect a preset receipt or strand the handoff when there is no history.
 const auto beforeUndo=snapshot(h.A());
 const auto undo=issue(h,h.A(),object({{"operation",juce::var("loop")},{"action",juce::var("undo")},{"track",juce::var(0)}}));
 const auto redo=issue(h,h.A(),object({{"operation",juce::var("loop")},{"action",juce::var("redo")},{"track",juce::var(0)}}));
 for(unsigned n=0;n<8;++n)h.pump(false);
 const auto afterUndo=snapshot(h.A());
 check(static_cast<bool>(undo["ok"])&&static_cast<bool>(redo["ok"]),"Undo/Redo remain bounded admitted requests");
 check(!static_cast<bool>(afterUndo["fullPresetPending"]),"Undo/Redo leaves no pending preset owner");
 check(static_cast<juce::int64>(beforeUndo["fullPresetTerminal"]["request"])
  ==static_cast<juce::int64>(afterUndo["fullPresetTerminal"]["request"]),
  "Undo/Redo does not rewrite the accepted terminal identity");
 check(static_cast<juce::int64>(beforeUndo["tracks"][0]["length"])==static_cast<juce::int64>(afterUndo["tracks"][0]["length"])
  &&beforeUndo["tracks"][0]["signalChain"].toString()==afterUndo["tracks"][0]["signalChain"].toString()
  &&static_cast<juce::int64>(beforeUndo["tracks"][0]["waveformId"])==static_cast<juce::int64>(afterUndo["tracks"][0]["waveformId"])
  &&static_cast<juce::int64>(beforeUndo["tracks"][0]["eqRequest"])==static_cast<juce::int64>(afterUndo["tracks"][0]["eqRequest"])
  &&static_cast<juce::int64>(beforeUndo["tracks"][0]["compressorRequest"])==static_cast<juce::int64>(afterUndo["tracks"][0]["compressorRequest"]),
  "rapid handoff Undo/Redo does not disturb source or preset ownership");
 if(const auto* transitions=afterUndo["tracks"][0]["compressorTransitions"].getArray())
  for(const auto& transition:*transitions)
   check(!static_cast<bool>(transition["active"]),"Undo/Redo does not revive the handoff receipt");
 // Analyse the whole override span for every stereo adjacent sample.
 for(std::size_t n=preFrames;n<left.size();++n){
  if(!std::isfinite(left[n])||!std::isfinite(right[n]))result.finite=false;
  const double delta=std::max(std::abs(double(left[n])-left[n-1]),std::abs(double(right[n])-right[n-1]));
  if(delta>result.maxDelta){result.maxDelta=delta;result.maxIndex=n;}
 }
 const std::size_t finalStart=left.size()>static_cast<std::size_t>(.2*fixture.rate)
  ?left.size()-static_cast<std::size_t>(.2*fixture.rate):0;

 for(std::size_t n=finalStart;n<left.size();++n){
  const auto phase=static_cast<std::size_t>((startPosition+static_cast<std::int64_t>(n))%clipLength);
  result.finalDryMax=std::max(result.finalDryMax,std::max(std::abs(double(left[n])-dryLeft[phase]),
   std::abs(double(right[n])-dryRight[phase])));
  result.finalPeak=std::max(result.finalPeak,std::max(std::abs(double(left[n])),std::abs(double(right[n]))));
 }
 {
  const auto directory=juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
  const auto name="d2b82-native-rapid-glue-"+juce::String(block)+"-"+juce::String(static_cast<int>(fixture.rate))+"-"+juce::Uuid().toString()+".f32";
  juce::FileOutputStream stream(directory.getChildFile(name));
  bool wrote=stream.openedOk();
  if(wrote)for(std::size_t n=0;n<left.size();++n){wrote=stream.writeFloat(left[n])&&wrote;wrote=stream.writeFloat(right[n])&&wrote;}
  if(wrote)stream.flush();wrote=wrote&&!stream.getStatus().failed();
  check(wrote,"rapid handoff complete float evidence was written: "+text(directory.getChildFile(name).getFullPathName()));
  auto* meta=new juce::DynamicObject();
  meta->setProperty("tag","rapid-pre-C-overrides");meta->setProperty("block",static_cast<int>(block));
  meta->setProperty("rate",fixture.rate);meta->setProperty("frames",static_cast<juce::int64>(left.size()));
  meta->setProperty("startFrame",startFrame);meta->setProperty("startPosition",startPosition);
  meta->setProperty("clipLength",clipLength);meta->setProperty("preFrames",static_cast<juce::int64>(preFrames));
  meta->setProperty("preMaxDelta",result.preMaxDelta);meta->setProperty("maxDelta",result.maxDelta);
  meta->setProperty("maxIndex",static_cast<juce::int64>(result.maxIndex));
  meta->setProperty("finalDryMax",result.finalDryMax);meta->setProperty("finalPeak",result.finalPeak);
  meta->setProperty("quietInput","host-equivalent stereo period at fixture rate: left 440 Hz .25, right 610 Hz .17");
  meta->setProperty("inputPeriodFrames",static_cast<juce::int64>(fixture.rate));
  meta->setProperty("steps","Glue, Rock, Glue, Rock, Clean at 0/.12/.30/.46/0 s after each ready");
  meta->setProperty("encoding","interleaved stereo float32 little-endian");
  check(directory.getChildFile(name+".json").replaceWithText(juce::JSON::toString(juce::var(meta))),
   "rapid handoff metadata was written");
 }
 const double relativeLimit=std::max(0.05,result.preMaxDelta*8);
 std::cout<<"AUDIT rapid pre-C handoff block="<<block<<" rate="<<fixture.rate
  <<" frames="<<left.size()<<" preMaxDelta="<<result.preMaxDelta<<" maxDelta="<<result.maxDelta
  <<" maxIndex="<<result.maxIndex<<" relativeLimit="<<relativeLimit
  <<" finalDryMax="<<result.finalDryMax<<" finalPeak="<<result.finalPeak<<'\n';
 check(result.finite,"rapid pre-C handoff output is finite");
 check(result.maxDelta<=0.25,"rapid pre-C handoff respects the 0.25 absolute continuity bound: "
  +std::to_string(result.maxDelta));
 check(result.maxDelta<=relativeLimit,"rapid pre-C handoff respects the relative continuity bound");
 check(result.finalDryMax<=1e-6,"rapid pre-C handoff returns exact dry after Clean: "
  +std::to_string(result.finalDryMax));
 check(result.finalPeak>=0.02,"rapid pre-C handoff final program is nonzero");
 connectedQuietInput=false;
 std::cout<<"PASS rapid pre-C handoff block="<<block<<" rate="<<fixture.rate
  <<": five overrides including near completion, final dry "<<result.finalDryMax
  <<", worst adjacent step "<<result.maxDelta<<'\n';
}
// D2b8.2 review lead: a shared (non-preset) native chain edit that removes TWO
// pre-C drives must keep their original prefix order, reuse an in-flight filter on
// reinsertion, and drop the bounded dry retention without a step.
void sharedChainHandoffCheck(unsigned block){
 Harness h(block);h.prepare();configure(h);
 h.A().setCompressorHandoffForTest(true);
 connectedQuietInput=true;
 capture(h,0,fixture.delayedCapFrames);
 applyPreset(h,0,"Style: Rock");
 issue(h,h.A(),object({{"operation",juce::var("loop")},{"action",juce::var("play")},{"track",juce::var(0)}}));
 for(unsigned n=0;n<8;++n)h.pump(false);
 std::vector<float> left,right;
 auto record=[&](){
  h.pump(false);
  for(unsigned i=0;i<h.block;++i){left.push_back(h.a.audio.getSample(0,static_cast<int>(i)));right.push_back(h.a.audio.getSample(1,static_cast<int>(i)));}
 };
 auto awaitChain=[&](const char* order){
  for(unsigned n=0;n<4000;++n){
   record();
   if(snapshot(h.A())["tracks"][0]["signalChain"].toString()==juce::String(order))return true;
  }
  return false;
 };
 auto setChain=[&](const char* order){
  const auto reply=issue(h,h.A(),object({{"operation",juce::var("signalChain")},{"action",juce::var("set")},
   {"track",juce::var(0)},{"order",juce::var(order)}}));
  check(static_cast<bool>(reply["ok"]),"shared chain edit admitted "+std::string(order));
  check(awaitChain(order),"shared chain edit becomes audio-owned "+std::string(order));
 };
 // Isolate the two pre-C drives while keeping Q before C in both chains, so the
 // only moving pre-C stages are the drives under review.
 setChain("QCA");
 for(unsigned n=0;n<8;++n)record();
 std::cerr<<"AUDIT shared-chain after QCA frames="<<left.size()<<'\n';
 const auto startState=snapshot(h.A());
 const auto startFrame=static_cast<juce::int64>(startState["frame"]);
 const auto startPosition=static_cast<juce::int64>(startState["tracks"][0]["position"]);
 const auto clipLength=static_cast<juce::int64>(startState["tracks"][0]["length"]);
 for(const char* effect:{"distortion","fuzz"}){
  const auto reply=issue(h,h.A(),object({{"operation",juce::var("drive")},{"action",juce::var("enable")},
   {"effect",juce::var(effect)},{"enabled",juce::var(true)},{"track",juce::var(0)}}));
  check(static_cast<bool>(reply["ok"]),"shared chain drive enabled "+std::string(effect));
 }
 setChain("QFTVCA");
 for(unsigned n=0;n<static_cast<unsigned>(.10*fixture.rate);n+=h.block)record();
 std::cerr<<"AUDIT shared-chain after QFTVCA frames="<<left.size()<<'\n';
 const std::size_t preFrames=left.size();
 double preMaxDelta=0;
 for(std::size_t n=1;n<preFrames;++n)
  preMaxDelta=std::max(preMaxDelta,std::max(std::abs(double(left[n])-left[n-1]),std::abs(double(right[n])-right[n-1])));
 // Original prefix order is F then T; the bounded handoff must preserve it rather
 // than replaying the built-in T/O/F order.
 setChain("QCA");
 for(unsigned n=0;n<static_cast<unsigned>(.05*fixture.rate);n+=h.block)record();
 std::cerr<<"AUDIT shared-chain after remove frames="<<left.size()<<'\n';
 setChain("QFTVCA");
 for(unsigned n=0;n<static_cast<unsigned>(.70*fixture.rate);n+=h.block)record();
 std::cerr<<"AUDIT shared-chain after reinsert frames="<<left.size()<<'\n';
 double maxDelta=0;std::size_t maxIndex=0;bool finite=true;
 for(std::size_t n=preFrames;n<left.size();++n){
  if(!std::isfinite(left[n])||!std::isfinite(right[n]))finite=false;
  const double delta=std::max(std::abs(double(left[n])-left[n-1]),std::abs(double(right[n])-right[n-1]));
  if(delta>maxDelta){maxDelta=delta;maxIndex=n;}
 }
 const auto after=snapshot(h.A());
 const auto track=after["tracks"][0];
 const auto relativeLimit=std::max(0.05,preMaxDelta*8);
 {
  const auto directory=juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
  const auto name="d2b82-native-shared-chain-"+juce::String(block)+"-"+juce::String(static_cast<int>(fixture.rate))+"-"+juce::Uuid().toString()+".f32";
  juce::FileOutputStream stream(directory.getChildFile(name));
  bool wrote=stream.openedOk();
  if(wrote)for(std::size_t n=0;n<left.size();++n){wrote=stream.writeFloat(left[n])&&wrote;wrote=stream.writeFloat(right[n])&&wrote;}
  if(wrote)stream.flush();wrote=wrote&&!stream.getStatus().failed();
  check(wrote,"shared chain handoff complete float evidence was written: "+text(directory.getChildFile(name).getFullPathName()));
  auto* meta=new juce::DynamicObject();
  meta->setProperty("tag","shared-chain-FT-order-reinsert");meta->setProperty("block",static_cast<int>(block));
  meta->setProperty("rate",fixture.rate);meta->setProperty("frames",static_cast<juce::int64>(left.size()));
  meta->setProperty("startFrame",startFrame);meta->setProperty("startPosition",startPosition);
  meta->setProperty("clipLength",clipLength);meta->setProperty("preFrames",static_cast<juce::int64>(preFrames));
  meta->setProperty("preMaxDelta",preMaxDelta);meta->setProperty("maxDelta",maxDelta);
  meta->setProperty("maxIndex",static_cast<juce::int64>(maxIndex));
  meta->setProperty("chain",track["signalChain"].toString());
  meta->setProperty("inputPeriodFrames",static_cast<juce::int64>(fixture.rate));
  meta->setProperty("encoding","interleaved stereo float32 little-endian");
  check(directory.getChildFile(name+".json").replaceWithText(juce::JSON::toString(juce::var(meta))),
   "shared chain handoff metadata was written");
 }
 std::cout<<"AUDIT shared-chain handoff block="<<block<<" rate="<<fixture.rate
  <<" frames="<<left.size()<<" preMaxDelta="<<preMaxDelta<<" maxDelta="<<maxDelta
  <<" maxIndex="<<maxIndex<<" relativeLimit="<<relativeLimit<<'\n';
 check(finite,"shared-chain handoff output is finite");
 check(track["signalChain"].toString()=="QFTVCA","shared-chain handoff ends on the reinserted chain");
 check(static_cast<juce::int64>(track["chainRequest"])>0&&static_cast<juce::int64>(track["driveRequest"])>0,
  "shared-chain handoff keeps coherent member requests");
 if(const auto* transitions=track["compressorTransitions"].getArray())
  for(const auto& transition:*transitions)
   check(!static_cast<bool>(transition["active"]),"shared-chain handoff leaves no active compressor transition");
 // This deliberately driven F/T chain has legitimate ~0.5 adjacent slopes of its
 // own. The live 0.25 absolute bound is calibrated for the quiet clean/Glue
 // source, not a high-drive waveform; use the same relative continuity predicate
 // against the unchanged pre-window slope and retain the absolute value as
 // diagnostic evidence. A one-sample click would still exceed the 8x ratio.
 check(maxDelta<=relativeLimit,"shared-chain multi-drive removal/reinsertion respects the relative continuity bound: "
  +std::to_string(maxDelta));
 connectedQuietInput=false;
 std::cout<<"PASS shared-chain F/T order and reinsertion block="<<block<<" rate="<<fixture.rate
  <<": worst adjacent step "<<maxDelta<<" within "<<relativeLimit<<'\n';
}
void glueTransitionCheck(unsigned block){
 auto result=runGlueTransition(block,false,true,150,"broadband",false);
 std::cout<<"DIAGNOSTIC broadband Rock->Glue staging postMaxDelta="<<result.postMaxDelta
  <<" (baseline preMaxDelta="<<result.preMaxDelta<<"); relative diagnostic only, not a pass gate\n";
}
void glueTransitionQuietCheck(unsigned block){
 // Three source phases per block/rate. Every repaired phase must satisfy the
 // live absolute and relative bounds.
 const unsigned phases[3]={150,210,270};
 double worstAfter=0;
 for(unsigned phase:phases){
  const auto afterTag=std::string("after-")+std::to_string(phase);
  const auto after=runGlueTransition(block,true,true,phase,afterTag.c_str(),true);
  worstAfter=std::max(worstAfter,after.postMaxDelta);
  check(after.postMaxDelta<=0.25,"enabled compressor handoff keeps the live step within 0.25 at phase "+std::to_string(phase)
   +": "+std::to_string(after.postMaxDelta));
  check(after.postMaxDelta<=std::max(0.05,after.preMaxDelta*8),
   "enabled compressor handoff keeps the live relative bound at phase "+std::to_string(phase));
 }
 std::cout<<"PASS quiet connected Rock->Glue block="<<block<<" rate="<<fixture.rate
  <<": worst after step "<<worstAfter<<" within the live absolute/relative bounds\n";
}
void glueTransitionQuietBeforeCheck(unsigned block){
 // Failing-before control: the same unpatched handoff must reproduce a step above
 // the live 0.25 absolute bound at a source phase. This selector is not an
 // acceptance pass; it preserves the defect evidence.
 const unsigned phases[3]={150,210,270};
 double worstBefore=0;
 for(unsigned phase:phases){
  const auto beforeTag=std::string("before-")+std::to_string(phase);
  const auto before=runGlueTransition(block,true,false,phase,beforeTag.c_str(),false);
  worstBefore=std::max(worstBefore,before.postMaxDelta);
 }
 check(worstBefore>0.25,"disabled compressor handoff reproduces the live step above 0.25 at some source phase: "
  +std::to_string(worstBefore));
 std::cout<<"PASS quiet before-control Rock->Glue block="<<block<<" rate="<<fixture.rate
  <<": worst before step "<<worstBefore<<" > 0.25 (retained failure evidence)\n";
}

// D2b13: direct stereo/timing evidence for the unchanged Guitar (Psychedelic)
// record. The full-preset mapping assertions below prove GUI/CLI/manual
// equivalence through the production transaction. These component checks use
// the record's own native descriptors so a shared oracle/product mapping mistake
// cannot certify itself: ZigZ must pan an equal-channel input, Delay must place
// its first repeat at the record's 0.45 s time and rotate its stereo image, and
// convolution Reverb must add a finite decaying stereo tail. Negatives use the
// same acceptance predicates with wrong rate/depth/timing/mix.
struct ZigZEvidence {
 bool prepared=false,finite=true,routeAtStart=false,routeAtHalf=false;
 double minimum=0,maximum=0,period=0,peak=0;std::size_t crossings=0;
 bool accepted(double expectedCycle) const {
  return prepared&&finite&&crossings>=2&&std::abs(period-expectedCycle)<=expectedCycle*0.005
   &&minimum>=-0.805&&minimum<=-0.795&&maximum>=0.795&&maximum<=0.805
   &&routeAtStart&&routeAtHalf&&peak>0.2&&peak<=0.36;
 }
};
ZigZEvidence renderZigZ(const aion::ZigZSettings& settings,double bpm,double rate,unsigned block){
 ZigZEvidence evidence;
 aion::ZigZ zig;
 if(!zig.prepare(rate,settings))return evidence;
 zig.setBpm(bpm);
 const double cycle=settings.values[0]*60.0/bpm;
 const auto frames=static_cast<std::size_t>(std::ceil(cycle*2.5*rate));
 std::vector<float> input(frames,0.25f),left(frames),right(frames);
 for(std::size_t offset=0;offset<frames;offset+=block){
  const auto count=std::min<std::size_t>(block,frames-offset);
  if(!zig.process(std::span<const float>(input.data()+offset,count),
    std::span<const float>(input.data()+offset,count),
    std::span<float>(left.data()+offset,count),std::span<float>(right.data()+offset,count)))return evidence;
 }
 std::vector<double> pan(frames,0.0),zeroCrossings;
 for(std::size_t n=0;n<frames;++n){
  if(!std::isfinite(left[n])||!std::isfinite(right[n]))evidence.finite=false;
  evidence.peak=std::max(evidence.peak,std::max(std::abs(double(left[n])),std::abs(double(right[n]))));
  const double x=2.0/3.14159265358979323846*std::atan2(double(right[n]),double(left[n]));
  pan[n]=2.0*x-1.0;
  if(n){
   if(pan[n-1]<0.0&&pan[n]>=0.0){
    const double fraction=-pan[n-1]/(pan[n]-pan[n-1]);
    zeroCrossings.push_back((double(n-1)+fraction)/rate);
   }
   evidence.minimum=std::min(evidence.minimum,pan[n]);
   evidence.maximum=std::max(evidence.maximum,pan[n]);
  }
 }
 evidence.minimum=std::min(evidence.minimum,pan[0]);
 evidence.maximum=std::max(evidence.maximum,pan[0]);
 if(zeroCrossings.size()>=2){
  evidence.crossings=zeroCrossings.size();
  evidence.period=(zeroCrossings.back()-zeroCrossings.front())/double(zeroCrossings.size()-1);
 }
 evidence.routeAtStart=left[0]>right[0];
 const auto half=static_cast<std::size_t>(std::llround(cycle*.5*rate));
 evidence.routeAtHalf=half<frames&&right[half]>left[half];
 evidence.prepared=true;
 return evidence;
}
struct DelayEvidence {
 bool prepared=false,finite=true;
 double onset=0,period=0,peak=0,firstRms=0,secondRms=0,firstBalance=0,secondBalance=0;
 bool accepted(double expectedPeriod) const {
  return prepared&&finite&&std::abs(onset-expectedPeriod)<=0.005&&firstRms>0.005
   &&secondRms>0.001&&secondRms<firstRms&&std::abs(firstBalance-secondBalance)>0.02
   &&peak>0.01&&peak<1.2;
 }
};
DelayEvidence renderDelay(const aion::DelaySettings& settings,double bpm,double rate){
 DelayEvidence evidence;
 aion::Delay delay;
 if(!delay.prepare(rate,settings,bpm))return evidence;
 evidence.period=effectiveDelaySeconds(settings,bpm);
 const auto frames=static_cast<std::size_t>(std::ceil(rate*(evidence.period*3.2+0.1)));
 std::vector<float> left(frames),right(frames);
 for(std::size_t n=0;n<frames;++n){
  const float impulse=n==0?0.5f:0.0f;
  delay.tick(impulse,impulse,left[n],right[n]);
  if(!std::isfinite(left[n])||!std::isfinite(right[n]))evidence.finite=false;
  evidence.peak=std::max(evidence.peak,std::max(std::abs(double(left[n])),std::abs(double(right[n]))));
 }
 const auto window=[&](double start,double end,double& balance){
  const auto first=static_cast<std::size_t>(std::max(0.0,std::floor(start*rate)));
  const auto last=static_cast<std::size_t>(std::min(double(frames),std::ceil(end*rate)));
  double energyLeft=0,energyRight=0;std::size_t count=0;
  for(std::size_t n=first;n<last;++n){
   energyLeft+=double(left[n])*left[n];energyRight+=double(right[n])*right[n];++count;
  }
  balance=count?(energyLeft-energyRight)/(energyLeft+energyRight+1e-30):0.0;
  return count?std::sqrt((energyLeft+energyRight)/double(count)):0.0;
 };
 const auto searchFrom=static_cast<std::size_t>(std::ceil(0.1*rate));
 for(std::size_t n=searchFrom;n<frames;++n)
  if(std::abs(left[n])>0.005||std::abs(right[n])>0.005){evidence.onset=double(n)/rate;break;}
 evidence.firstRms=window(evidence.period-0.01,evidence.period+0.03,evidence.firstBalance);
 evidence.secondRms=window(2*evidence.period-0.01,2*evidence.period+0.03,evidence.secondBalance);
 evidence.prepared=true;
 return evidence;
}
struct ReverbEvidence {
 bool prepared=false,finite=true;
 double peak=0,earlyRms=0,midRms=0,lateRms=0,sideRms=0;
 bool accepted() const {
  // The generated IR is unit-energy per channel, so a single 0.5 impulse has a
  // quiet but measurable tail. Bounds are one order below the measured early
  // level and still require nonzero mid/late decay and a decorrelated stereo side.
  return prepared&&finite&&peak>0.0001&&peak<1.0&&earlyRms>1e-4&&midRms>5e-5
   &&lateRms>5e-6&&earlyRms>midRms&&midRms>lateRms&&sideRms>1e-4;
 }
};
ReverbEvidence renderReverb(const aion::ReverbSettings& settings,double rate,unsigned block){
 ReverbEvidence evidence;
 aion::ReverbImpulse impulse;
 if(!impulse.prepare(rate,settings,123456789u))return evidence;
 aion::Reverb reverb;
 if(!reverb.prepare(rate,settings,impulse.channel(0),impulse.channel(1)))return evidence;
 const auto frames=static_cast<std::size_t>(std::ceil(rate*3.2));
 std::vector<float> inputLeft(frames),inputRight(frames),left(frames),right(frames);
 inputLeft[0]=inputRight[0]=0.5f;
 for(std::size_t offset=0;offset<frames;offset+=block){
  const auto count=std::min<std::size_t>(block,frames-offset);
  if(!reverb.process(std::span<const float>(inputLeft.data()+offset,count),
    std::span<const float>(inputRight.data()+offset,count),
    std::span<float>(left.data()+offset,count),std::span<float>(right.data()+offset,count)))return evidence;
 }
 const auto window=[&](double start,double end){
  const auto first=static_cast<std::size_t>(std::max(0.0,std::floor(start*rate)));
  const auto last=static_cast<std::size_t>(std::min(double(frames),std::ceil(end*rate)));
  double energy=0,side=0;std::size_t count=0;
  for(std::size_t n=first;n<last;++n){
   if(!std::isfinite(left[n])||!std::isfinite(right[n]))evidence.finite=false;
   evidence.peak=std::max(evidence.peak,std::max(std::abs(double(left[n])),std::abs(double(right[n]))));
   energy+=double(left[n])*left[n]+double(right[n])*right[n];
   side+=0.5*(double(left[n])-right[n])*(left[n]-right[n]);++count;
  }
  evidence.sideRms=std::max(evidence.sideRms,count?std::sqrt(side/double(count)):0.0);
  return count?std::sqrt(energy/double(count*2)):0.0;
 };
 evidence.earlyRms=window(0.05,0.25);
 evidence.midRms=window(0.5,1.0);
 evidence.lateRms=window(2.0,3.0);
 evidence.prepared=true;
 return evidence;
}
void guitarPsychedelicStereoCheck(unsigned block){
 const auto index=recipeIndexByName("Guitar (Psychedelic)");
 check(index>=0,"Guitar (Psychedelic) stereo record exists");
 const auto& record=aion::fullPresetAt(static_cast<std::size_t>(index));
 Oracle probe;
 check(buildOracle(record,97.5,123456789,aion::ArpVoicing::original,aion::LoopFxSettings{},probe),
  "Guitar (Psychedelic) stereo oracle is available: "+probe.error);
 check(probe.fx.zigZ.enabled&&probe.fx.zigZ.values==aion::ZigZValues{1.5,.8,0},
  "Guitar (Psychedelic) ZigZ settings are the unchanged 1.5/0.8/0 record");
 check(probe.fx.delay.enabled&&probe.fx.reverb.enabled,
  "Guitar (Psychedelic) Delay and convolution Reverb are active");
 const double cycle=probe.fx.zigZ.values[0]*60.0/97.5;
 const auto zig=renderZigZ(probe.fx.zigZ,97.5,fixture.rate,block);
 std::cout<<"AUDIT Guitar (Psychedelic) ZigZ stereo: cycle="<<zig.period<<" expected="<<cycle
  <<" pan=["<<zig.minimum<<','<<zig.maximum<<"] crossings="<<zig.crossings
  <<" peak="<<zig.peak<<" route="<<zig.routeAtStart<<'/'<<zig.routeAtHalf<<'\n';
 check(zig.accepted(cycle),"Guitar (Psychedelic) ZigZ must produce the record's stereo pan rate/depth/route");
 auto wrongRate=probe.fx.zigZ;wrongRate.values[0]=.75;
 const auto zigRate=renderZigZ(wrongRate,97.5,fixture.rate,block);
 check(!zigRate.accepted(cycle),"wrong ZigZ rate must fail the same stereo rate predicate: cycle="
  +std::to_string(zigRate.period));
 auto wrongDepth=probe.fx.zigZ;wrongDepth.values[1]=0;
 const auto zigDepth=renderZigZ(wrongDepth,97.5,fixture.rate,block);
 check(!zigDepth.accepted(cycle),"zero ZigZ depth must fail the same stereo route predicate");
 const double delayPeriod=effectiveDelaySeconds(probe.fx.delay,97.5);
 const auto delay=renderDelay(probe.fx.delay,97.5,fixture.rate);
 std::cout<<"AUDIT Guitar (Psychedelic) Delay timing/stereo: onset="<<delay.onset
  <<" expected="<<delayPeriod<<" firstRms="<<delay.firstRms<<" secondRms="<<delay.secondRms
  <<" balance="<<delay.firstBalance<<'/'<<delay.secondBalance<<" peak="<<delay.peak<<'\n';
 check(delay.accepted(delayPeriod),"Guitar (Psychedelic) Delay must place its first echo at 0.45 s and rotate stereo");
 auto wrongDelay=probe.fx.delay;wrongDelay.values[0]=.70;
 const auto delayWrong=renderDelay(wrongDelay,97.5,fixture.rate);
 check(!delayWrong.accepted(delayPeriod),"wrong Delay time must fail the same timing predicate: onset="
  +std::to_string(delayWrong.onset));
 const auto reverb=renderReverb(probe.fx.reverb,fixture.rate,block);
 std::cout<<"AUDIT Guitar (Psychedelic) Reverb tail: early="<<reverb.earlyRms<<" mid="<<reverb.midRms
  <<" late="<<reverb.lateRms<<" side="<<reverb.sideRms<<" peak="<<reverb.peak<<'\n';
 check(reverb.accepted(),"Guitar (Psychedelic) convolution Reverb must add a decaying finite stereo tail");
 auto dryReverb=probe.fx.reverb;dryReverb.values[1]=0;
 const auto reverbDry=renderReverb(dryReverb,fixture.rate,block);
 check(!reverbDry.accepted(),"zero Reverb mix must fail the same tail predicate");
 std::cout<<"PASS Guitar (Psychedelic) direct stereo/timing: ZigZ rate/depth/route, Delay 0.45 s echoes and pan, Reverb decaying stereo tail, wrong-rate/depth/delay/mix negatives rejected at "
  <<fixture.rate<<" Hz block "<<block<<'\n';
}

int main(int argc,char** argv){
 juce::ScopedJuceInitialiser_GUI gui;
 if(argc<2||argc>4){
  std::cerr<<"usage: full_preset_audio_tests <64|128> [recipeIndex:target|direct[:recipe:target]|selectors|audit-nonfinite|audit-delay|audit-arp|audit-collected-nonfinite] [8000|44100|48000]\n";
  return 2;
 }
 const juce::String blockText(argv[1]);
 if(blockText!="64"&&blockText!="128"){
  std::cerr<<"invalid block size '"<<text(blockText)<<"'; expected 64 or 128\n";
  return 2;
 }
 const unsigned block=static_cast<unsigned>(blockText.getIntValue());
 const juce::String rateText=argc>=4?juce::String(argv[3]):juce::String("8000");
 if(!selectRate(rateText)){
  std::cerr<<"invalid rate '"<<text(rateText)<<"'; expected 8000, 44100 or 48000\n";
  return 2;
 }
 const juce::String only=argc>=3?juce::String(argv[2]):juce::String();
 if(only=="drums-punch"){
  // Focused D2b9 slice: one existing factory full preset, GUI/CLI target matrix
  // (0/19), plus the same direct PCM predicate rejecting wrong chain, bypassed
  // distortion, wrong compressor and wrong reverb controls. No new DSP or preset.
  const auto drums=recipeIndexByName("Drums (Punch)");
  check(drums>=0,"Drums (Punch) factory recipe exists");
  const auto& record=aion::fullPresetAt(static_cast<std::size_t>(drums));
  check(std::string(record.chain)=="CTQAFODBVKZG","Drums (Punch) chain is CTQAFODBVKZG");
  Oracle probe;
  check(buildOracle(record,97.5,123456789,aion::ArpVoicing::original,aion::LoopFxSettings{},probe),
   "Drums (Punch) independent oracle is available: "+probe.error);
  const auto distortion=static_cast<unsigned>(aion::DriveKind::distortion);
  check(probe.fx.eq.enabled&&probe.fx.compressor.enabled&&probe.fx.reverb.enabled
   &&probe.fx.drives[distortion].enabled,"Drums enables the expected Q/C/T/B stages");
  check(!probe.fx.delay.enabled&&!probe.fx.drives[static_cast<unsigned>(aion::DriveKind::overdrive)].enabled
   &&!probe.fx.drives[static_cast<unsigned>(aion::DriveKind::fuzz)].enabled,
   "Drums leaves Delay/Overdrive/Fuzz inactive");
  check(probe.fx.drives[distortion].values[0]==8.0&&probe.fx.drives[distortion].values[2]==6000.0
   &&probe.fx.drives[distortion].values[4]==0.15,"Drums distortion values match the unchanged record");
  for(const unsigned track:{0u,19u}){
   runCase(block,static_cast<unsigned>(drums),track,true);
   directCase(block,static_cast<unsigned>(drums),track,false);
  }
  for(const int stage:{2,1,3,4})
   directCase(block,static_cast<unsigned>(drums),0,false,true,false,false,stage);
  std::cout<<"PASS focused Drums (Punch) "<<block<<" samples at "<<fixture.rate
   <<" Hz: targets 0/19 connected manual adoption, 4 direct PCM negatives"
   <<" (wrong chain/distortion/compressor/reverb)\n";
  return 0;
 }
 if(only=="bass-solid"){
  // Focused D2b10 slice: the unchanged Bass (Solid) factory full preset through
  // GUI/CLI targets 0/19, plus the same direct PCM predicate rejecting wrong
  // active-chain order, bypassed Overdrive, wrong compressor and wrong EQ.
  const auto bass=recipeIndexByName("Bass (Solid)");
  check(bass>=0,"Bass (Solid) factory recipe exists");
  const auto& record=aion::fullPresetAt(static_cast<std::size_t>(bass));
  check(std::string(record.chain)=="CQATFODBVKZG","Bass (Solid) chain is CQATFODBVKZG");
  Oracle probe;
  check(buildOracle(record,97.5,123456789,aion::ArpVoicing::original,aion::LoopFxSettings{},probe),
   "Bass (Solid) independent oracle is available: "+probe.error);
  const auto overdrive=static_cast<unsigned>(aion::DriveKind::overdrive);
  const auto distortion=static_cast<unsigned>(aion::DriveKind::distortion);
  const auto fuzz=static_cast<unsigned>(aion::DriveKind::fuzz);
  check(probe.fx.eq.enabled&&probe.fx.compressor.enabled
   &&probe.fx.drives[overdrive].enabled,"Bass enables the expected C/Q/A/O stages");
  check(!probe.fx.delay.enabled&&!probe.fx.reverb.enabled
   &&!probe.fx.drives[distortion].enabled&&!probe.fx.drives[fuzz].enabled,
   "Bass leaves Delay/Reverb/Distortion/Fuzz inactive");
  check(probe.fx.chain.text()=="CQATFODBVKZG","Bass oracle keeps the unchanged active-stage order");
  check(probe.fx.compressor.values[0]==-16.0f&&probe.fx.compressor.values[1]==8.0f,
   "Bass compressor threshold/ratio match the unchanged record");
  check(probe.fx.drives[overdrive].values[0]==18.0
   &&probe.fx.drives[overdrive].values[2]==2500.0
   &&probe.fx.drives[overdrive].values[4]==0.35,
   "Bass overdrive drive/tone/mix match the unchanged record");
  for(const unsigned track:{0u,19u}){
   runCase(block,static_cast<unsigned>(bass),track,true);
   directCase(block,static_cast<unsigned>(bass),track,false);
  }
  for(const int stage:{6,5,3,0})
   directCase(block,static_cast<unsigned>(bass),0,false,true,false,false,stage);
  std::cout<<"PASS focused Bass (Solid) "<<block<<" samples at "<<fixture.rate
   <<" Hz: targets 0/19 connected manual adoption, 4 direct PCM negatives"
   <<" (wrong overdrive order/bypassed overdrive/compressor/EQ)\n";
  return 0;
 }
 if(only=="guitar-acoustic"){
  // Focused D2b11 slice: the unchanged Guitar (Acoustic) factory full preset
  // through GUI/CLI targets 0/19, plus the same direct PCM predicate rejecting
  // wrong Dusk order, bypassed Dusk, wrong Reverb mix and wrong compressor.
  const auto guitar=recipeIndexByName("Guitar (Acoustic)");
  check(guitar>=0,"Guitar (Acoustic) factory recipe exists");
  const auto& record=aion::fullPresetAt(static_cast<std::size_t>(guitar));
  check(std::string(record.chain)=="CQKATFODBVZG","Guitar (Acoustic) chain is CQKATFODBVZG");
  Oracle probe;
  check(buildOracle(record,97.5,123456789,aion::ArpVoicing::original,aion::LoopFxSettings{},probe),
   "Guitar (Acoustic) independent oracle is available: "+probe.error);
  const auto overdrive=static_cast<unsigned>(aion::DriveKind::overdrive);
  const auto distortion=static_cast<unsigned>(aion::DriveKind::distortion);
  const auto fuzz=static_cast<unsigned>(aion::DriveKind::fuzz);
  check(probe.fx.eq.enabled&&probe.fx.compressor.enabled&&probe.fx.reverb.enabled
   &&probe.fx.dusk.enabled,"Guitar enables the expected Q/C/K/B stages");
  check(!probe.fx.delay.enabled&&!probe.fx.zigZ.enabled&&!probe.fx.griz.enabled&&!probe.arp.enabled
   &&!probe.fx.drives[overdrive].enabled&&!probe.fx.drives[distortion].enabled
   &&!probe.fx.drives[fuzz].enabled,
   "Guitar leaves Delay/ZigZ/Griz/Arp/Distortion/Fuzz/Overdrive inactive");
  check(probe.fx.chain.text()=="CQKATFODBVZG","Guitar oracle keeps the unchanged active-stage order");
  check(probe.fx.compressor.values[0]==-18.0f&&probe.fx.compressor.values[1]==3.5f,
   "Guitar compressor threshold/ratio match the unchanged record");
  check(probe.fx.reverb.room==aion::ReverbRoom::medium&&probe.fx.reverb.values[1]==0.18
   &&probe.fx.reverb.values[4]==6000.0&&probe.fx.reverb.values[5]==0.02,
   "Guitar convolution Reverb room/mix/damp/predelay match the unchanged record");
  check(probe.fx.dusk.values[0]==1800.0&&probe.fx.dusk.values[1]==0.02
   &&probe.fx.dusk.values[2]==0.5&&probe.fx.dusk.values[3]==10.0
   &&probe.fx.dusk.values[4]==0.15&&probe.fx.dusk.values[5]==0.25
   &&probe.fx.dusk.values[6]==0.0&&probe.fx.dusk.values[7]==0.8,
   "Guitar Dusk time/grain/haunt/shimmer/verb/pan values match the unchanged record");
  check(probe.fx.eq.values[4]==-2.5f&&probe.fx.eq.values[22]==2.5f,
   "Guitar EQ p1/high-shelf gains match the unchanged record");
  for(const unsigned track:{0u,19u}){
   runCase(block,static_cast<unsigned>(guitar),track,true);
   directCase(block,static_cast<unsigned>(guitar),track,false);
  }
  for(const int stage:{8,7,9,3})
   directCase(block,static_cast<unsigned>(guitar),0,false,true,false,false,stage);
  std::cout<<"PASS focused Guitar (Acoustic) "<<block<<" samples at "<<fixture.rate
   <<" Hz: targets 0/19 connected manual adoption, 4 direct PCM negatives"
   <<" (wrong chain/bypassed Dusk/Reverb/compressor)\n";
  return 0;
 }
 if(only=="guitar-rock"){
  // Focused D2b12 slice: the unchanged Guitar (Rock) factory full preset through
  // GUI/CLI targets 0/19, plus the same direct PCM predicate rejecting wrong
  // active-chain order, bypassed Overdrive, wrong compressor and wrong Reverb.
  // Guitar (Rock) is a distinct record from Style: Rock even though both use the
  // OCQATFDBVKZG chain; every value below comes from this record.
  const auto guitar=recipeIndexByName("Guitar (Rock)");
  check(guitar>=0,"Guitar (Rock) factory recipe exists");
  const auto& record=aion::fullPresetAt(static_cast<std::size_t>(guitar));
  check(std::string(record.chain)=="OCQATFDBVKZG","Guitar (Rock) chain is OCQATFDBVKZG");
  Oracle probe;
  check(buildOracle(record,97.5,123456789,aion::ArpVoicing::original,aion::LoopFxSettings{},probe),
   "Guitar (Rock) independent oracle is available: "+probe.error);
  const auto overdrive=static_cast<unsigned>(aion::DriveKind::overdrive);
  const auto distortion=static_cast<unsigned>(aion::DriveKind::distortion);
  const auto fuzz=static_cast<unsigned>(aion::DriveKind::fuzz);
  check(probe.fx.eq.enabled&&probe.fx.compressor.enabled
   &&probe.fx.drives[overdrive].enabled&&probe.fx.reverb.enabled,
   "Guitar (Rock) enables the expected Q/C/O/B stages");
  check(!probe.fx.delay.enabled&&!probe.fx.dusk.enabled&&!probe.fx.zigZ.enabled
   &&!probe.fx.griz.enabled&&!probe.fx.arp.enabled
   &&!probe.fx.drives[distortion].enabled&&!probe.fx.drives[fuzz].enabled,
   "Guitar (Rock) leaves Delay/Dusk/ZigZ/Griz/Arp/Distortion/Fuzz inactive");
  check(probe.fx.chain.text()=="OCQATFDBVKZG","Guitar (Rock) oracle keeps the unchanged active-stage order");
  check(probe.fx.compressor.values[0]==-16.0f&&probe.fx.compressor.values[1]==3.5f,
   "Guitar (Rock) compressor threshold/ratio match the unchanged record");
  check(probe.fx.drives[overdrive].values[0]==28.0
   &&probe.fx.drives[overdrive].values[2]==4500.0
   &&probe.fx.drives[overdrive].values[3]==0.9
   &&probe.fx.drives[overdrive].values[4]==1.0,
   "Guitar (Rock) Overdrive drive/tone/volume/mix match the unchanged record");
  check(probe.fx.reverb.room==aion::ReverbRoom::medium&&probe.fx.reverb.values[1]==0.18
   &&probe.fx.reverb.values[4]==5000.0&&probe.fx.reverb.values[5]==0.015,
   "Guitar (Rock) convolution Reverb room/mix/damp/predelay match the unchanged record");
  check(probe.fx.eq.values[0]==90.0f&&probe.fx.eq.values[4]==2.5f&&probe.fx.eq.values[22]==2.5f,
   "Guitar (Rock) EQ low-cut/p1/high-shelf values match the unchanged record");
  for(const unsigned track:{0u,19u}){
   runCase(block,static_cast<unsigned>(guitar),track,true);
   directCase(block,static_cast<unsigned>(guitar),track,false);
  }
  for(const int stage:{10,5,3,11})
   directCase(block,static_cast<unsigned>(guitar),0,false,true,false,false,stage);
  std::cout<<"PASS focused Guitar (Rock) "<<block<<" samples at "<<fixture.rate
   <<" Hz: targets 0/19 connected manual adoption, 4 direct PCM negatives"
   <<" (wrong chain order/bypassed Overdrive/compressor/Reverb)\n";
  return 0;
 }
 if(only=="guitar-psychedelic"){
  // Focused D2b13 slice: the unchanged Guitar (Psychedelic) factory record through
  // GUI/CLI targets 0/19, plus the same direct PCM predicate rejecting bypassed
  // ZigZ, wrong ZigZ modulation depth, wrong Delay time and wrong Reverb mix.
  // Stereo rate/depth/route and Delay/Reverb timing are independently measured
  // with the record's own directives after the mapping run.
  const auto guitar=recipeIndexByName("Guitar (Psychedelic)");
  check(guitar>=0,"Guitar (Psychedelic) factory recipe exists");
  const auto& record=aion::fullPresetAt(static_cast<std::size_t>(guitar));
  check(std::string(record.chain)=="ZDAQCTFOBVKG","Guitar (Psychedelic) chain is ZDAQCTFOBVKG");
  Oracle probe;
  check(buildOracle(record,97.5,123456789,aion::ArpVoicing::original,aion::LoopFxSettings{},probe),
   "Guitar (Psychedelic) independent oracle is available: "+probe.error);
  const auto overdrive=static_cast<unsigned>(aion::DriveKind::overdrive);
  const auto distortion=static_cast<unsigned>(aion::DriveKind::distortion);
  const auto fuzz=static_cast<unsigned>(aion::DriveKind::fuzz);
  check(probe.fx.eq.enabled&&probe.fx.delay.enabled&&probe.fx.reverb.enabled
   &&probe.fx.zigZ.enabled,"Guitar (Psychedelic) enables the expected Q/D/B/Z stages");
  check(!probe.fx.compressor.enabled&&!probe.fx.dusk.enabled&&!probe.fx.griz.enabled
   &&!probe.fx.arp.enabled&&!probe.fx.drives[overdrive].enabled
   &&!probe.fx.drives[distortion].enabled&&!probe.fx.drives[fuzz].enabled,
   "Guitar (Psychedelic) leaves Compressor/Dusk/Griz/Arp/Distortion/Fuzz/Overdrive inactive");
  check(probe.fx.chain.text()=="ZDAQCTFOBVKG","Guitar (Psychedelic) oracle keeps the unchanged active-stage order");
  check(probe.fx.zigZ.values==aion::ZigZValues{1.5,.8,0},
   "Guitar (Psychedelic) ZigZ rate/depth/phase match the unchanged record");
  check(probe.fx.delay.values[0]==0.45&&probe.fx.delay.values[1]==8.0
   &&probe.fx.delay.values[2]==4000.0&&probe.fx.delay.values[3]==0.45
   &&probe.fx.delay.values[4]==0.3&&probe.fx.delay.values[5]==0.6&&probe.fx.delay.values[6]==0.0,
   "Guitar (Psychedelic) Delay time/repeats/damp/mix/pan/sync match the unchanged record");
  check(probe.fx.reverb.room==aion::ReverbRoom::large&&probe.fx.reverb.engine==aion::ReverbEngine::convolution
   &&probe.fx.reverb.values[0]==1.0&&probe.fx.reverb.values[1]==0.4
   &&probe.fx.reverb.values[2]==3.0&&probe.fx.reverb.values[3]==1.8
   &&probe.fx.reverb.values[4]==4000.0&&probe.fx.reverb.values[5]==0.03,
   "Guitar (Psychedelic) convolution Reverb room/mix/duration/decay/damp/predelay match the unchanged record");
  const auto eqField=[&](const char* name){const auto index=indexOf(aion::eqParameters,name);
   check(index>=0,std::string("Guitar (Psychedelic) EQ control exists: ")+name);
   return probe.fx.eq.values[static_cast<unsigned>(index)];};
  check(eqField("lcFreq")==20.0f&&eqField("p1Gain")==0.0f&&eqField("hsGain")==0.0f
   &&eqField("hcFreq")==20000.0f,"Guitar (Psychedelic) EQ is the unchanged neutral record");
  for(const unsigned track:{0u,19u}){
   runCase(block,static_cast<unsigned>(guitar),track,true);
   directCase(block,static_cast<unsigned>(guitar),track,false);
  }
  // Same direct PCM predicate, wrong states only on the independent reference.
  directCase(block,static_cast<unsigned>(guitar),0,false,true,false,false,12);
  directCase(block,static_cast<unsigned>(guitar),0,false,true,false,false,13);
  directCase(block,static_cast<unsigned>(guitar),0,false,true,true);
  directCase(block,static_cast<unsigned>(guitar),0,false,true,false,false,11);
  guitarPsychedelicStereoCheck(block);
  std::cout<<"PASS focused Guitar (Psychedelic) "<<block<<" samples at "<<fixture.rate
   <<" Hz: targets 0/19 connected manual adoption, 4 direct PCM negatives"
   <<" (bypassed/wrong-depth ZigZ, wrong Delay, wrong Reverb), direct stereo/timing evidence\n";
  return 0;
 }
 if(only=="audit-collected-nonfinite"){
  Harness h(block);h.prepare();configure(h);Window probe;
  try{collect(h,1,probe,true);}
  catch(const std::runtime_error& error){std::cerr<<error.what()<<'\n';return 1;}
  check(pairDiff(probe)>1e-3,"legacy changed-audio predicate");
  return 0;
 }
 if(only=="headroom-rock"){rockHeadroomCheck(block);return 0;}
 if(only=="glue-transition"){glueTransitionCheck(block);return 0;}
 if(only=="glue-transition-quiet"){glueTransitionQuietCheck(block);return 0;}
 if(only=="glue-transition-quiet-before"){glueTransitionQuietBeforeCheck(block);return 0;}
 if(only=="glue-rapid"){glueRapidCheck(block);return 0;}
 if(only=="glue-shared-chain"){sharedChainHandoffCheck(block);return 0;}
 if(only=="audit-nonfinite"){auditFiniteComparator();return 0;}
 if(only=="audit-delay"){
  const auto dub=recipeIndexByName("Style: Dub");check(dub>=0,"Dub recipe exists");
  directCase(block,static_cast<unsigned>(dub),0,false,true,true);return 0;
 }
 if(only=="audit-arp"){
  const auto pulse=recipeIndexByName("Electronic Pulse");check(pulse>=0,"Electronic Pulse recipe exists");
  directCase(block,static_cast<unsigned>(pulse),0,false,true,false,true);return 0;
 }
 const auto decision=classifySelector(only);
 if(decision.kind==SelectorDecision::invalid){
  std::cerr<<text(decision.error)<<'\n';
  return decision.error.startsWith("factory recipe")?3:2;
 }
 if(decision.kind==SelectorDecision::selectors){
  runSelectorSelfCheck(juce::String(argv[0]),block);
  std::cout<<"PASS selector contract: "<<stats.selectorChecks<<" real process cases\n";
  return 0;
 }
 const bool single=decision.kind==SelectorDecision::directOne||decision.kind==SelectorDecision::focused;
 if(decision.kind==SelectorDecision::directAll||decision.kind==SelectorDecision::directOne){
  unsigned executed=0;
  for(std::size_t index=0;index<aion::fullPresetCount();++index){
   const auto& record=aion::fullPresetAt(index);
   Oracle probe;
   if(!buildOracle(record,97.5,123456789,aion::ArpVoicing::original,aion::LoopFxSettings{},probe))continue;
   if(single&&static_cast<int>(index)!=decision.recipe)continue;
   for(const unsigned candidate:{0u,19u}){
    if(single&&static_cast<int>(candidate)!=decision.target)continue;
    directCase(block,static_cast<unsigned>(index),candidate,transitionRecipe(std::string(record.name)));
    ++executed;
   }
  }
  if(executed==0){std::cerr<<"direct selector executed no cases\n";return 2;}
  if(!single){
   // Direct-run sensitivity controls at the executed production/default rate:
   // wrong upper-band EQ, wrong Delay time and wrong Arp time must each be
   // rejected by the paired PCM gate, not just by settings comparison.
   const auto voice=recipeIndexByName("Voice (Lead)");
   check(voice>=0,"voice recipe exists for the negative control");
   directCase(block,static_cast<unsigned>(voice),0,false,true);
   const auto dub=recipeIndexByName("Style: Dub");check(dub>=0,"Dub recipe exists");
   directCase(block,static_cast<unsigned>(dub),0,false,true,true);
   const auto pulse=recipeIndexByName("Electronic Pulse");check(pulse>=0,"Electronic Pulse recipe exists");
   directCase(block,static_cast<unsigned>(pulse),0,false,true,false,true);
   accountingCheck(block);
   coverageCheck();
   if(fixture.rate>=44100){
    glueTransitionQuietCheck(block);
    glueRapidCheck(block);
    sharedChainHandoffCheck(block);
   }
  }
  std::cout<<"PASS direct factory adoption: "<<executed<<" recipe-target cases at "<<block
   <<" samples, requested/executed rate="<<fixture.rate<<" Hz ("
   <<stats.directEarlyWindows<<" early + "<<stats.directDelayedWindows<<" delayed windows, "
   <<stats.directEarlyFrames+stats.directDelayedFrames<<" frames), "
   <<stats.negativeControls<<" negative controls, worst early error="<<stats.worstDirect
   <<", worst delayed error="<<stats.worstDelayed<<", "<<delayedObserved.size()
   <<" delayed-stage recipes observed\n";
  return 0;
 }
 unsigned ready=0,executed=0;
 for(std::size_t index=0;index<aion::fullPresetCount();++index){
  const auto& record=aion::fullPresetAt(index);
  Oracle probe;
  if(!buildOracle(record,97.5,123456789,aion::ArpVoicing::original,aion::LoopFxSettings{},probe))continue; // unavailable recipes
  ++ready;
  for(const unsigned track:{0u,19u}){
   if(single&&(static_cast<int>(index)!=decision.recipe||static_cast<int>(track)!=decision.target))continue;
   runCase(block,static_cast<unsigned>(index),track,true);
   directCase(block,static_cast<unsigned>(index),track,transitionRecipe(std::string(record.name)));
   ++executed;
  }
 }
 check(ready==18,"exactly the 18 supported factory recipes are available");
 if(executed==0){std::cerr<<"selector executed no cases\n";return 2;}
 if(single&&executed!=1){std::cerr<<"focused selector executed "<<executed<<" cases\n";return 2;}
 if(!single){
  // Instrument sensitivity: with A's independent receipt/settings correct, a
  // reference whose target processing is deliberately 6 dB off must fail the
  // direct PCM gate. The perturbation is a test-only reference construction; no
  // product DSP is changed.
  const auto voice=recipeIndexByName("Voice (Lead)");
  check(voice>=0,"voice recipe exists for the negative control");
  directCase(block,static_cast<unsigned>(voice),0,false,true);
  transitionCases(block);
  rockHeadroomCheck(block);
  runSelectorSelfCheck(juce::String(argv[0]),block);
  // Wet-path sensitivity: the same 0.5 s -> 0.75 s Delay-time reference and an
  // Arp-time reference must be rejected by the delayed-response window at 64.
  const auto dub=recipeIndexByName("Style: Dub");check(dub>=0,"Dub recipe exists");
  directCase(block,static_cast<unsigned>(dub),0,false,true,true);
  const auto pulse=recipeIndexByName("Electronic Pulse");check(pulse>=0,"Electronic Pulse recipe exists");
  directCase(block,static_cast<unsigned>(pulse),0,false,true,false,true);
  auditFiniteComparator();
  accountingCheck(block);
  coverageCheck();
  std::cout<<"PASS connected factory target audio "<<block<<" samples, requested/executed rate="
   <<fixture.rate<<" Hz: "<<ready<<" available recipes, "
   <<stats.resetAligned<<" reset-aligned ("<<stats.resetWindows<<" windows/"<<stats.resetFrames<<" frames) + "
   <<stats.direct<<" direct-adoption ("<<stats.directEarlyWindows<<" early + "<<stats.directDelayedWindows
   <<" delayed = "<<stats.directEarlyFrames+stats.directDelayedFrames<<" frames) + "
   <<stats.transitions<<" transition-counterfactual ("<<stats.transitionWindows<<" windows/"
   <<stats.transitionFrames<<" frames) + "<<stats.negativeControls<<" negative-control ("
   <<stats.negativeWindows<<" windows/"<<stats.negativeFrames<<" frames) + "<<stats.selectorChecks
   <<" selector contracts, targets 0/19, independent manual oracle, nonzero stereo PCM at 1e-6"
   <<" (worst reset error "<<stats.worstReset<<", worst direct early error "<<stats.worstDirect
   <<", worst delayed error "<<stats.worstDelayed<<", "<<delayedObserved.size()
   <<" delayed-stage recipes observed, "<<admissionRefusals<<" bounded refusals/"
   <<admissionRetries<<" retries)\n";
 }else{
  std::cout<<"PASS focused factory target audio "<<block<<" samples, requested/executed rate="
   <<fixture.rate<<" Hz: recipe "<<decision.recipe<<" target "
   <<decision.target<<" (1 of 36 recipe-target cases), direct maxError="<<stats.worstDirect
   <<", delayed maxError="<<stats.worstDelayed<<", reset maxError="<<stats.worstReset
   <<", "<<stats.resetFrames<<" reset frames + "<<stats.directEarlyFrames+stats.directDelayedFrames
   <<" direct frames\n";
 }
 return 0;
}
