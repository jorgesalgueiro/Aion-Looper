// SPDX-License-Identifier: AGPL-3.0-only
#include "core/Engine.h"
#include "core/ArpSettings.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <new>
#include <thread>
namespace {
thread_local bool watched=false;thread_local unsigned operations=0;
std::atomic<unsigned> failAt{0};
void check(bool value,const char* why){if(!value){std::cerr<<why<<'\n';std::exit(1);}}
struct AudioScope {AudioScope(){operations=0;watched=true;}~AudioScope(){watched=false;check(!operations,"heap operation in coordinated B PCM path");}};
}
void* operator new(std::size_t n){if(watched)++operations;
 if(failAt.load()&&failAt.fetch_sub(1)==1)throw std::bad_alloc();
 if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{if(watched&&p)++operations;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}
void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}
void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
using namespace aion;
static void run(double rate,unsigned block){
 auto dry=std::make_unique<Engine>(),wet=std::make_unique<Engine>();
 std::array<float,128> dl{},dr{},wl{},wr{};float* d[]{dl.data(),dr.data()},*w[]{wl.data(),wr.data()};
 for(auto* engine:{dry.get(),wet.get()}){engine->prepare(rate,16384);engine->setMonitoring(false);engine->setAutoPlay(false);
  check(engine->enqueue({0,1})&&engine->enqueueLoop({LoopAction::record,0,1,engine->generation()}),"joint B PCM capture");}
 const auto render=[&](bool capture){const auto begin=dry->clock();
  for(unsigned i=0;i<block;++i)dl[i]=dr[i]=wl[i]=wr[i]=capture?static_cast<float>(.08*std::sin((begin+i)*.071)+.02*std::cos((begin+i)*.019)):0;
  {AudioScope scope;dry->process(d,2,block);wet->process(w,2,block);}
  check(dry->clock()==wet->clock(),"paired B Engine sample clocks");return begin;
 };
 for(unsigned n=0;n<4096/block;++n)render(true);
 for(auto* engine:{dry.get(),wet.get()})check(engine->enqueueLoop({LoopAction::finish,0,2,engine->generation()}),"finish B capture");
 const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
 do{render(false);check(std::chrono::steady_clock::now()<deadline,"B clip finalization timeout");std::this_thread::sleep_for(std::chrono::milliseconds(1));}
 while(dry->inspectAudioThread().track.state!=LoopState::stopped||wet->inspectAudioThread().track.state!=LoopState::stopped);
 for(auto* engine:{dry.get(),wet.get()})check(engine->enqueueLoop({LoopAction::play,0,3,engine->generation()}),"play captured B loop");
 for(unsigned n=0;n<512/block;++n)render(false);
 ReverbStorage oracle;check(oracle.prepareStopped(rate),"independent Reverb storage");
 const auto snapshotView=[&]{EngineView current{},next{};while(wet->popView(next))current=next;return current;};
 const auto target=[&](unsigned variant,bool on){ReverbSettings s;s.enabled=on;s.values[1]=.5;s.values[2]=.1+.1*variant;s.values[3]=1.2+.1*variant;s.values[4]=8000;s.values[5]=0;return s;};
 const auto joint=[&](unsigned id,const ReverbSettings& s){ArpBankRequest q;q.requestId=id;q.generation=wet->generation();q.restoreEffects=true;q.effects.restoreReverbs=true;
  const auto view=snapshotView();
  for(unsigned t=0;t<20;++t){const auto& v=view.tracks[t];
   q.clearEpochs[t]=v.clearEpoch;q.settingsRevisions[t]=v.arpSettingsRevision;q.effects.reverbRevisions[t]=v.reverbSettingsRevision;
   ArpSettings a;a.enabled=false;a.values[0]=.01;check(compileArpSettings(a,120,id+t,q.settings[t]),"B joint Arp descriptor");
   q.effects.equalizers[t]=v.equalizer;q.effects.compressors[t]=v.compressor;q.effects.chains[t]=v.signalChain;
   q.effects.reverbs[t]=(t==0?s:ReverbSettings{});
  }return q;};
 double error=0,audible=0,transitionDeviation=0;double previousWetL=0,previousWetR=0;
 unsigned fadeFrames=std::min(static_cast<unsigned>(rate*.005),1920u)*4u;unsigned fadeSamples=0;
 const auto compare=[&](std::uint64_t begin,bool measure,float fadeFromL,float fadeFromR,
   unsigned fadeRemaining){
  for(unsigned i=0;i<block;++i){constexpr float centre=.7071067811865475f;float l=dl[i]/centre,r=dr[i]/centre;
   {AudioScope scope;check(oracle.tick(0,l,r,l,r),"independent B tick");}
   const float expected=(l+r)*.5f*centre;
   if(measure){
    float modelL=expected,modelR=expected;
    if(fadeRemaining){
     // Independent model of the product's whole-chain preset fade: every
     // output sample is a linear blend from the last pre-commit loop output
     // (`presetFadeFrom`) to the new committed Reverb bank. The product starts
     // the ramp at the first sample after the audio-owned commit and completes
     // it after exactly fadeFrames samples (20 ms at the supported rates).
     --fadeRemaining;
     const float progress=1.f-static_cast<float>(fadeRemaining)/static_cast<float>(fadeFrames);
     modelL=fadeFromL+(expected-fadeFromL)*progress;
     modelR=fadeFromR+(expected-fadeFromR)*progress;
     transitionDeviation=std::max(transitionDeviation,std::abs(double(wl[i])-expected));
     ++fadeSamples;
    }
    error=std::max({error,std::abs(double(wl[i])-modelL),std::abs(double(wr[i])-modelR)});
    audible=std::max(audible,std::abs(double(wl[i])-dl[i]));
   }
  }
  const auto a=dry->inspectAudioThread().track,b=wet->inspectAudioThread().track;
  check(a.length==b.length&&a.position==b.position&&a.state==b.state&&a.undoCount==b.undoCount&&a.waveformId==b.waveformId,"joint B commit preserves PCM/transport/history");
  (void)begin;
  return fadeRemaining;
 };
 const auto applyBank=[&](unsigned id,const ReverbSettings& s){
  ReverbSettings targetSettings=s;ReverbStorage::Bank bank{};for(unsigned t=0;t<20;++t)bank[t]=(t==0?targetSettings:ReverbSettings{});
  check(oracle.requestBank(bank),"prepare independent B bank");
  for(unsigned n=0;n<64&&oracle.bankStatus()!=ReverbStorage::BankStatus::ready;++n)oracle.serviceWorker();
  check(oracle.bankStatus()==ReverbStorage::BankStatus::ready,"independent B bank ready");
  const auto q=joint(id,s);check(wet->enqueueArpBank(q),"coordinated B bank request");
  bool sawReceipt=false,fadeStarted=false;unsigned settled=0,fadeRemaining=0;
  const unsigned settleBlocks=std::max(static_cast<unsigned>(rate*.03)/block+1,
    (fadeFrames+block-1)/block+2);
  const unsigned fadeSamplesBefore=fadeSamples;
  float fadeFromL=0,fadeFromR=0;
  // The Engine intentionally covers a live coordinated bank swap with a bounded
  // 20 ms output crossfade. The independent oracle models the committed Reverb
  // bank; this test independently models the product's whole-chain ramp, timed
  // from the first sample after the audio commit. Every compared sample keeps
  // the retained 2e-6 bound.
  const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(10);
  for(unsigned n=0;!sawReceipt||settled<settleBlocks;++n){
   const auto begin=render(false);ArpBankResult receipt;
   if(wet->popArpBank(receipt)){
    check(!sawReceipt&&receipt.status==ArpPreparationStatus::ready&&receipt.includesReverbs&&receipt.requestId==id,"coordinated B receipt");
    for(unsigned t=0;t<20;++t)check(receipt.reverbSettingsRevisions[t]==q.effects.reverbRevisions[t]+1,"B receipt owns all revisions");
    {AudioScope scope;const auto completion=oracle.poll();check(completion.bankInstalled,"independent B adopts complete bank");}
    fadeFromL=static_cast<float>(previousWetL);fadeFromR=static_cast<float>(previousWetR);
    fadeRemaining=fadeFrames;fadeStarted=true;sawReceipt=true;
   }
   if(sawReceipt)++settled;
   const unsigned remaining=compare(begin,sawReceipt,fadeFromL,fadeFromR,fadeRemaining);
   fadeRemaining=remaining;
   previousWetL=wl[block-1];previousWetR=wr[block-1];
   check(std::chrono::steady_clock::now()<until,"B bank PCM deadline");
   if(!sawReceipt)std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  check(fadeStarted,"B bank transition started");
  check(fadeRemaining==0,"B bank 20 ms transition completed before settle");
  check(fadeSamples-fadeSamplesBefore==fadeFrames,"B bank transition covers exactly the product fade length");
  return targetSettings;
 };
 applyBank(11,target(1,true));
 applyBank(12,target(2,true));
 check(transitionDeviation>1.e-4,"at least one coordinated bank transition is observable in PCM");
 // Worker OOM must fail the joint bank and leave the accepted B owner and audio.
 ReverbStorage::Bank pending{};check(oracle.requestBank(pending),"prepare failing independent bank");
 for(unsigned n=0;n<64&&oracle.bankStatus()!=ReverbStorage::BankStatus::ready;++n)oracle.serviceWorker();
 const auto failed=joint(9000,target(3,true));failAt=1;check(wet->enqueueArpBank(failed),"audible B rollback candidate");
 bool terminal=false;const auto deadline2=std::chrono::steady_clock::now()+std::chrono::seconds(10);
 for(unsigned n=0;!terminal;++n){const auto begin=render(false);ArpBankResult receipt;
  if(wet->popArpBank(receipt)){check(receipt.status==ArpPreparationStatus::failed&&receipt.requestId==9000,"audible B allocation failure");terminal=true;}
  compare(begin,true,0,0,0);check(std::chrono::steady_clock::now()<deadline2,"B rollback deadline");
  if(!terminal)std::this_thread::sleep_for(std::chrono::milliseconds(1));
 }
 check(failAt.exchange(0)==0,"B worker allocation failure consumed");
 {AudioScope scope;oracle.cancelBank();}
 check(wet->inspectAudioThread(0).track.reverb==target(2,true),"failed joint bank retains committed B");
 check(error<2.e-6&&audible>1.e-3,"actual coordinated B Engine audio matches the independent Reverb bank");std::cout<<"PASS coordinated B PCM "<<rate<<" Hz / "<<block<<", maximum error "<<error<<", audible change "<<audible<<'\n';
}
int main(){for(double rate:{8000.,48000.})for(unsigned block:{64u,128u})run(rate,block);}
