// SPDX-License-Identifier: AGPL-3.0-only
#include "core/Engine.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <new>
#include <string>
static thread_local bool watch=false;
static unsigned operations=0;
void* operator new(std::size_t n){if(watch)++operations;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{if(watch)++operations;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}
void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}
void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
static void check(bool b,const char* m){if(!b){std::cerr<<m<<'\n';std::exit(1);}}
static void connected(unsigned block,double rate){
 using namespace aion;
 auto dry=std::make_unique<Engine>(),wet=std::make_unique<Engine>();
 for(auto* e:{dry.get(),wet.get()}){e->prepare(rate,32768);e->setMonitoring(false);check(e->enqueue({0,1})&&e->enqueueLoop({LoopAction::record,0,1,e->generation()}),"seed capture");}
 std::array<float,128> dl{},dr{},wl{},wr{};float* d[]{dl.data(),dr.data()},* w[]{wl.data(),wr.data()};std::uint64_t frame=0;
 auto render=[&](bool capture){
  for(unsigned i=0;i<block;++i)dl[i]=dr[i]=wl[i]=wr[i]=capture?static_cast<float>(.08*std::sin((frame+i)*.131)+.03*std::sin((frame+i)*.027)):0;
  watch=true;dry->process(d,2,block,{},true);wet->process(w,2,block,{},true);watch=false;frame+=block;
 };
 for(unsigned i=0;i<8192/block;++i)render(true);
 for(auto* e:{dry.get(),wet.get()})check(e->enqueueLoop({LoopAction::finish,0,2,e->generation()}),"finish fixture");render(false);
 for(auto* e:{dry.get(),wet.get()})check(e->enqueueLoop({LoopAction::play,0,3,e->generation()}),"play fixture");
 for(unsigned i=0;i<2048/block;++i)render(false);
 EqSettings qs;qs.enabled=true;qs.values[4]=12;
 CompressorSettings cs;cs.enabled=true;cs.values[0]=-30;cs.values[1]=8;cs.values[5]=1;
 LoopCommand q{LoopAction::equalizer,0,4,wet->generation()};q.equalizer=qs;
 LoopCommand c{LoopAction::compressor,0,5,wet->generation()};c.compressor=cs;
 check(wet->enqueueLoop(q)&&wet->enqueueLoop(c),"connected effects");
 SmoothedEqualizer eq;Compressor comp,oppositeComp;SmoothedEqualizer oppositeEq;
 check(eq.prepare(rate,qs.values,frame)&&comp.prepare(rate,cs.values,frame)&&oppositeEq.prepare(rate,qs.values,frame)&&oppositeComp.prepare(rate,cs.values,frame),"independent DSP owners");
 // A live compressor enable uses the accepted short latency dezipper, not an
 // instant steady lookahead. Mirror the public lifecycle call so the independent
 // owners describe production's actual live insertion.
 comp.beginTransitionIn(comp.manualTransitionFrames());oppositeComp.beginTransitionIn(oppositeComp.manualTransitionFrames());
 SignalChain previous;double error=0,difference=0;constexpr float centre=.7071067811865475f;
 const auto original=wet->inspectAudioThread().track;
 for(const auto text:{"QC","CQ","AQC","CQA","QCA","QCATFODBVKZG"}){
  const auto next=normalizedSignalChain(text);const auto at=frame+17;
  LoopCommand command{LoopAction::signalChain,0,6,wet->generation(),at};command.signalChain=next;
  command.chainClearEpoch=original.clearEpoch;check(wet->enqueueLoop(command),"timed chain reorder");
  for(unsigned n=0;n<1024/block;++n){
   const auto begin=frame;render(false);
   for(unsigned i=0;i<block;++i){
    if(begin+i==at){
     if(next.contains('Q')&&!previous.contains('Q'))check(eq.prepare(rate,qs.values,at),"reinsert Q");
     if(next.contains('C')&&!previous.contains('C')){check(comp.prepare(rate,cs.values,at),"reinsert C");comp.beginTransitionIn();}
     else if(next.contains('C')&&previous.contains('C')){
      const auto before=previous.text().substr(0,previous.text().find('C'));
      const auto after=next.text().substr(0,next.text().find('C'));
      // Production glides the pre-C lookahead tap after a pre-stage reorder.
      if(before!=after)comp.beginPreStageHandoff();
     }
     previous=next;
    }
    float l=dl[i]/centre,r=dr[i]/centre,ol=l,orr=r;
    for(char code:previous.text()){
     if(code=='Q')eq.process(&l,&r,&l,&r,1);
     if(code=='C')comp.process(&l,&r,2,&l,&r,1);
    }
    oppositeComp.process(&ol,&orr,2,&ol,&orr,1);oppositeEq.process(&ol,&orr,&ol,&orr,1);
    const float expected=std::clamp((l+r)*.5f*centre,-1.f,1.f);
    error=std::max({error,std::abs(static_cast<double>(wl[i])-expected),std::abs(static_cast<double>(wr[i])-expected)});
    if(std::string_view(text)=="QC")difference=std::max(difference,std::abs(static_cast<double>(expected)-(ol+orr)*.5f*centre));
   }
   const auto v=wet->inspectAudioThread().track;
   check(v.waveformId==original.waveformId&&v.length==original.length&&v.undoCount==original.undoCount&&v.sourceRevision==original.sourceRevision,"routing cannot edit stored PCM/history/source ownership");
   check(v.signalChain==next,"audio-owned chain receipt");
  }
 }
 check(error<=1e-6&&difference>.001,"ordered nonzero connected PCM matches independent persistent stage owners and differs from opposite order");
 // Live removal/reinsertion owns the accepted bounded latency glide; exact
 // sample identity with an instantly steady stage is not the musical contract.
 // Keep the source audible and click-free through removal, require the omission
 // to settle to exact dry bypass (A stays disabled), then require an audible
 // click-free reinsertion with unchanged PCM/history/source ownership.
 for(unsigned n=0;n<unsigned(rate*.55/block);++n)render(false);
 const auto beforeRemoval=wet->inspectAudioThread().track;
 const auto removalAt=frame+17;
 LoopCommand remove{LoopAction::signalChain,0,30,wet->generation(),removalAt};remove.signalChain=normalizedSignalChain("A");remove.chainClearEpoch=original.clearEpoch;
 check(wet->enqueueLoop(remove),"live removal admitted");
 double removalStep=0,removalPeak=0;bool exactDry=true;float lastL=0,lastR=0;bool haveLast=false;
 for(unsigned n=0;n<unsigned(rate*.7/block);++n){
  const auto begin=frame;render(false);
  for(unsigned i=0;i<block;++i){
   check(std::isfinite(wl[i])&&std::isfinite(wr[i]),"removal output remains finite");
   if(haveLast)removalStep=std::max({removalStep,std::abs(static_cast<double>(wl[i])-lastL),std::abs(static_cast<double>(wr[i])-lastR)});
   lastL=wl[i];lastR=wr[i];haveLast=true;
   removalPeak=std::max(removalPeak,std::max(std::abs(static_cast<double>(wl[i])),std::abs(static_cast<double>(wr[i]))));
   if(begin+i>=removalAt+static_cast<std::uint64_t>(rate*.6)&&(wl[i]!=dl[i]||wr[i]!=dr[i]))exactDry=false;
  }
 }
 check(removalPeak>.001,"removal keeps the existing source audible through its glide");
 check(removalStep<=.25,"removal glide is bounded and click-free");
 check(exactDry,"omitted Q/C settle to exact dry bypass; A is not falsely enabled");
 const auto reinsertAt=frame+17;
 LoopCommand reinsert{LoopAction::signalChain,0,31,wet->generation(),reinsertAt};reinsert.signalChain=normalizedSignalChain("QCATFODBVKZG");reinsert.chainClearEpoch=original.clearEpoch;
 check(wet->enqueueLoop(reinsert),"live reinsertion admitted");
 double reinsertStep=0,reinsertPeak=0,reinsertWetDifference=0;haveLast=false;
 for(unsigned n=0;n<unsigned(rate*.7/block);++n){
  const auto begin=frame;render(false);
  for(unsigned i=0;i<block;++i){
   check(std::isfinite(wl[i])&&std::isfinite(wr[i]),"reinsertion output remains finite");
   if(haveLast)reinsertStep=std::max({reinsertStep,std::abs(static_cast<double>(wl[i])-lastL),std::abs(static_cast<double>(wr[i])-lastR)});
   lastL=wl[i];lastR=wr[i];haveLast=true;
   reinsertPeak=std::max(reinsertPeak,std::max(std::abs(static_cast<double>(wl[i])),std::abs(static_cast<double>(wr[i]))));
   if(begin+i>=reinsertAt+static_cast<std::uint64_t>(rate*.6))
    reinsertWetDifference=std::max({reinsertWetDifference,std::abs(static_cast<double>(wl[i])-dl[i]),std::abs(static_cast<double>(wr[i])-dr[i])});
  }
 }
 check(reinsertPeak>.001,"reinserted chain is audible");
 check(reinsertWetDifference>.001,"settled reinsertion changes nonzero PCM, not merely chain metadata");
 check(reinsertStep<=.25,"reinsertion glide is bounded and click-free");
 const auto afterReinsert=wet->inspectAudioThread().track;
 check(afterReinsert.signalChain==SignalChain{},"reinserted default chain reaches the audio owner");
 check(afterReinsert.waveformId==beforeRemoval.waveformId&&afterReinsert.length==beforeRemoval.length&&afterReinsert.undoCount==beforeRemoval.undoCount&&afterReinsert.sourceRevision==beforeRemoval.sourceRevision,"removal/reinsertion cannot edit stored PCM/history/source ownership");
 // Stale clear epoch, invalid structure and a full FIFO cannot overwrite routing.
 LoopCommand bad{LoopAction::signalChain,0,7,wet->generation()};bad.signalChain=normalizedSignalChain("CQ");bad.chainClearEpoch=original.clearEpoch+1;
 check(wet->enqueueLoop(bad),"stale epoch admitted for audio validation");render(false);check(wet->inspectAudioThread().track.signalChain==SignalChain{},"stale clear epoch rejection");
 bad.signalChain.size=14;check(!wet->enqueueLoop(bad),"invalid chain rejected before enqueue");
 for(unsigned i=0;i<255;++i)check(wet->enqueueLoop({LoopAction::volume,0,8,wet->generation(),0,1}),"fill ordinary queue");
 bad.signalChain=normalizedSignalChain("CQ");bad.chainClearEpoch=original.clearEpoch;check(!wet->enqueueLoop(bad),"full queue rejects chain atomically");
 render(false);render(false);render(false);check(wet->inspectAudioThread().track.signalChain==SignalChain{},"rejected reorder cannot leak");
 bad.requestId=9;check(wet->enqueueLoop(bad),"recovery after overflow");render(false);
 check(wet->enqueueLoop({LoopAction::stopAll,0,10,wet->generation()}),"panic");render(false);check(wet->inspectAudioThread().track.signalChain==bad.signalChain,"panic preserves chain");
 wet->prepare(rate,32768);check(wet->inspectAudioThread().track.signalChain==bad.signalChain,"same-rate prepare retains chain");
 check(wet->enqueueLoop({LoopAction::clear,0,11,wet->generation()}),"DEL");render(false);check(wet->inspectAudioThread().track.signalChain==SignalChain{},"DEL resets chain");
 SyncSettings sync;sync.mode=SyncMode::fixed;sync.bpm=999;sync.bars=1;wet->configureSync(sync);
 bad.generation=wet->generation();bad.chainClearEpoch=wet->inspectAudioThread().track.clearEpoch;
 check(wet->enqueueLoop(bad)&&wet->enqueueLoop({LoopAction::record,0,12,wet->generation()}),"configured arm");render(false);
 check(wet->inspectAudioThread().track.state==LoopState::armed,"armed fixture");check(wet->enqueueLoop({LoopAction::finish,0,13,wet->generation()}),"cancel arm");render(false);
 check(wet->inspectAudioThread().track.signalChain==bad.signalChain,"arm cancellation preserves user order");
 std::cout<<"PASS connected chain "<<rate<<" / "<<block<<": peak "<<error<<", opposite-order difference "<<difference<<'\n';
}
static void bankAdmission(){
 using namespace aion;auto e=std::make_unique<Engine>();e->prepare(48000,32768);
 std::array<EqSettings,20> eq{};std::array<CompressorSettings,20> comp{};std::array<SignalChain,20> chain{};
 for(unsigned i=0;i<20;++i){eq[i].enabled=true;comp[i].enabled=true;chain[i]=normalizedSignalChain(i%2?"CQ":"Q");}
 for(unsigned i=0;i<196;++i)check(e->enqueueLoop({LoopAction::volume,0,1,e->generation(),0,1}),"bank capacity fixture");
 check(!e->enqueueEffectsBank(eq,comp,chain,500),"sixty-command bank rejects with only fifty-nine free slots");
 std::array<float,128> l{},r{};float* audio[]{l.data(),r.data()};
 auto render=[&]{watch=true;e->process(audio,2,64);watch=false;};render();render();
 for(unsigned i=0;i<20;++i)check(!e->inspectAudioThread(i).track.equalizer.enabled&&!e->inspectAudioThread(i).track.compressor.enabled&&e->inspectAudioThread(i).track.signalChain==SignalChain{},"failed bank publishes no prefix");
 auto invalid=chain;invalid[19].size=14;check(!e->enqueueEffectsBank(eq,comp,invalid,500),"invalid last track rejects entire bank");render();
 check(e->enqueueEffectsBank(eq,comp,chain,500),"complete bank admitted after drain");render();
 for(unsigned i=0;i<20;++i){const auto t=e->inspectAudioThread(i).track;check(t.equalizer==eq[i]&&t.compressor==comp[i]&&t.signalChain==chain[i],"all settings and routing reach audio together");}
 const auto old=e->inspectAudioThread(19).track;check(e->enqueueLoop({LoopAction::clearAll,0,600,e->generation()}),"clear all");
 LoopCommand stale{LoopAction::signalChain,19,601,e->generation()};stale.signalChain=normalizedSignalChain("CQ");stale.chainClearEpoch=old.clearEpoch;check(e->enqueueLoop(stale),"queued obsolete chain");render();
 for(unsigned i=0;i<20;++i)check(e->inspectAudioThread(i).track.signalChain==SignalChain{},"clear all resets all chains and rejects pre-clear epochs");
 e->prepare(48000,32768);check(!e->enqueueLoop(stale),"old generation rejected before queue");
}
// Owner-approved extension: the original stores chain edits in these states
// without rebuilding. Verify live audio independently of that reference oracle.
static void liveRouting(unsigned block,aion::LoopAction action){
 using namespace aion;
 auto dry=std::make_unique<Engine>(),wet=std::make_unique<Engine>();
 for(auto* e:{dry.get(),wet.get()}){e->prepare(48000,65536);e->setMonitoring(false);check(e->enqueue({0,1})&&e->enqueueLoop({LoopAction::record,0,1,e->generation()}),"live chain seed");}
 std::array<float,128> dl{},dr{},wl{},wr{};float* d[]{dl.data(),dr.data()},* w[]{wl.data(),wr.data()};
 std::uint64_t frame=0,changeAt=UINT64_MAX,deadline=0;double error=0,changed=0;
 SignalChain order,next;
 SmoothedEqualizer eq,frozenEq;Compressor comp,frozenComp;
 EqSettings qs;qs.enabled=true;qs.values[3]=550;qs.values[4]=12;
 CompressorSettings cs;cs.enabled=true;cs.values[0]=-30;cs.values[1]=8;cs.values[5]=1;
 bool comparing=false;constexpr float centre=.7071067811865475f;
 const bool stopping=action==LoopAction::stop;
 auto render=[&](bool capture){
  for(unsigned i=0;i<block;++i)dl[i]=dr[i]=wl[i]=wr[i]=capture?static_cast<float>(.08*std::sin((frame+i)*.073)+.03*std::sin((frame+i)*.027)):0;
  const auto begin=frame;watch=true;dry->process(d,2,block,{},true);wet->process(w,2,block,{},true);watch=false;frame+=block;
  const auto a=dry->inspectAudioThread().track,b=wet->inspectAudioThread().track;
  check(a.state==b.state&&a.position==b.position&&a.length==b.length&&a.undoCount==b.undoCount&&a.redoCount==b.redoCount&&a.scheduledFrame==b.scheduledFrame&&a.sourceRevision==b.sourceRevision,"live chain must preserve transport, capture, history and source ownership");
  if(!comparing)return;
  for(unsigned i=0;i<block;++i){
   const auto at=begin+i;
   if(at==changeAt){
    if(next.contains('Q')&&!order.contains('Q'))check(eq.prepare(48000,qs.values,at),"live chain Q reinsertion");
    if(next.contains('C')&&!order.contains('C')){check(comp.prepare(48000,cs.values,at),"live chain C reinsertion");comp.beginTransitionIn();}
    else if(next.contains('C')&&order.contains('C')){
     const auto before=order.text().substr(0,order.text().find('C'));
     const auto after=next.text().substr(0,next.text().find('C'));
     if(before!=after)comp.beginPreStageHandoff();
    }
    order=next;
   }
   float l=dl[i]/centre,r=dr[i]/centre,fl=l,fr=r;
   for(char code:order.text()){
    if(code=='Q')eq.process(&l,&r,&l,&r,1);
    if(code=='C')comp.process(&l,&r,2,&l,&r,1);
   }
   frozenEq.process(&fl,&fr,&fl,&fr,1);frozenComp.process(&fl,&fr,2,&fl,&fr,1);
   const auto expected=std::clamp((l+r)*.5f*centre,-1.f,1.f);
   if(!deadline||at<deadline){
    error=std::max({error,std::abs(static_cast<double>(wl[i])-expected),std::abs(static_cast<double>(wr[i])-expected)});
    if(order.text()=="CQ")changed=std::max(changed,std::abs(static_cast<double>(wl[i])-(fl+fr)*.5f*centre));
   }
   if(deadline&&at>=deadline+240)check(wl[i]==0&&wr[i]==0&&dl[i]==0&&dr[i]==0,"reordered chain must not revive a stopped source");
  }
 };
 auto paired=[&](LoopAction op,unsigned request){for(auto* e:{dry.get(),wet.get()})check(e->enqueueLoop({op,0,request,e->generation(),0,1}),"live chain paired action");};
 for(unsigned n=0;n<4096/block;++n)render(true);
 paired(LoopAction::finish,2);render(false);paired(LoopAction::play,3);
 for(unsigned n=0;n<1024/block;++n)render(false);
 LoopCommand q{LoopAction::equalizer,0,4,wet->generation()};q.equalizer=qs;
 LoopCommand c{LoopAction::compressor,0,5,wet->generation()};c.compressor=cs;
 check(wet->enqueueLoop(q)&&wet->enqueueLoop(c)&&eq.prepare(48000,qs.values,frame)&&comp.prepare(48000,cs.values,frame)&&frozenEq.prepare(48000,qs.values,frame)&&frozenComp.prepare(48000,cs.values,frame),"live chain persistent owners");
 comp.beginTransitionIn(comp.manualTransitionFrames());frozenComp.beginTransitionIn(frozenComp.manualTransitionFrames());
 comparing=true;for(unsigned n=0;n<1024/block;++n)render(false);
 if(stopping){SyncSettings sync;sync.mode=SyncMode::fixed;sync.bpm=120;sync.bars=1;for(auto* e:{dry.get(),wet.get()})e->configureSync(sync);}
 paired(action,6);
 const auto expectedState=action==LoopAction::overdub?LoopState::overdubbing:action==LoopAction::substitute?LoopState::substituting:action==LoopAction::multiply?LoopState::multiplying:LoopState::stopping;
 unsigned request=7;
 for(const auto text:{"CQ","AQC","CQA","CQ"}){
  next=normalizedSignalChain(text);changeAt=frame+17;
  LoopCommand command{LoopAction::signalChain,0,request++,wet->generation(),changeAt};command.signalChain=next;
  command.chainClearEpoch=wet->inspectAudioThread().track.clearEpoch;check(wet->enqueueLoop(command),"sub-block live chain command");
  for(unsigned n=0;n<512/block;++n){
   render(!stopping);const auto t=wet->inspectAudioThread().track;
   check(t.state==expectedState&&t.signalChain==next&&t.equalizer==qs&&t.compressor==cs,"live routing acknowledged in the actual capture/STOP state");
   if(stopping){if(!deadline)deadline=t.scheduledFrame;check(deadline>frame&&deadline==t.scheduledFrame,"reorder preserves scheduled STOP deadline");}
  }
 }
 check(error<=1e-6&&changed>.001,"live chain order changes nonzero PCM with persistent owners and correct reinsertion");
 if(stopping){while(frame<deadline+512)render(false);check(wet->inspectAudioThread().track.state==LoopState::stopped,"scheduled STOP completes normally");}
 else{
  comparing=false;paired(LoopAction::finish,20);render(false);const auto t=wet->inspectAudioThread().track;
  check(t.state==LoopState::playing&&t.length==(action==LoopAction::multiply?6144u:4096u)&&t.undoCount==1,"live routing adds no capture frames or history");
 }
 check(error<=1e-6,"live routing stays within PCM tolerance through the scheduled STOP deadline");
 for(auto* e:{dry.get(),wet.get()})check(e->enqueueExport({0,e->generation(),e->inspectAudioThread().track.waveformId}),"live chain dry WAV request");
 comparing=false;render(false);WavExport a,b;bool haveA=false,haveB=false;
 for(unsigned n=0;n<5000&&(!haveA||!haveB);++n){if(!haveA)haveA=dry->popExport(a);if(!haveB)haveB=wet->popExport(b);if(!haveA||!haveB)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
 check(haveA&&haveB&&!a.bytes.empty()&&a.bytes==b.bytes,"routing never enters capture/feedback or changes stored WAV bytes");
 std::cout<<"PASS live chain state "<<static_cast<unsigned>(expectedState)<<" / "<<block<<": peak "<<error<<", audible reorder "<<changed<<'\n';
}
static void factoryCatalog(){
 using namespace aion;check(factoryChainPresets.size()==27,"27 factory chain presets");
 struct Expected{std::string_view n,o;};const Expected expected[]={{"Vocal Air","CQATFODBVKZG"},{"Vocal Crunch","CQOTFADBVKZG"},{"Vocal Space","KCQATFODBVGZ"},{"Guitar Clean","CQATFODBVKZG"},{"Guitar Crunch","OCQATFDBVKZG"},{"Guitar Lead","OCQDATFBVKZG"},{"Shoegaze","FDBKQCATVOZG"},{"Metal Lead","OTDQCAFBVKZG"},{"Bass Heavy","CQOATFDBVKZG"},{"Bass Fuzz","FCQOATDBVKZG"},{"Dub Echo","DQCATFBVKZG"},{"Slapback","DCQATFOBVKZG"},{"Arp Cascade","AKDQCTFOBVGZ"},{"Ethereal","KBAQCTFODVZG"},{"Drone Void","KVDQCATFOBZG"},{"Drone Grit","FTVQCAODBKZG"},{"Deep Space","KVDBQCATFOZG"},{"Lo-Fi Tape","ZGCQDATFOVBK"},{"Lo-Fi Vinyl","GZVQCATFODBK"},{"Tape Sludge","FOCQATDBVKZG"},{"Exp Granular","AKZQCTFODBVG"},{"Glitch Storm","ZAFQCTODBVGK"},{"Broken Radio","QTCAFODBVKZG"},{"Width","ZKQCATFODBVG"},{"Crystal Pluck","ACQKFTODBVZG"},{"Techno Kick","TQCAFODBVKZG"},{"Master Glue","QCG"}};
 for(unsigned i=0;i<27;++i){check(factoryChainPresets[i].name==expected[i].n&&factoryChainPresets[i].order==expected[i].o,"factory name/order/position");const auto normalized=normalizedSignalChain(factoryChainPresets[i].order);check(normalized.text()==expected[i].o,"factory canonical order");check(findChainPreset(expected[i].n)!=nullptr,"factory name resolves");}
 check(findChainPreset("Vocal Air")->order==findChainPreset("Guitar Clean")->order,"duplicate order retained");check(findChainPreset("Unknown")==nullptr,"unknown name rejected");check(std::string_view(findChainPreset("Master Glue")->order)=="QCG","Master Glue is QCG");
 std::cout<<"PASS factory chain catalog: 27 exact names/orders, duplicate first-match selection, Master Glue QCG\n";
}
int main(int argc,char** argv){
 if(argc==2&&std::string_view(argv[1])=="catalog"){for(const auto& p:aion::factoryChainPresets)std::cout<<p.name<<'\t'<<p.order<<'\n';return 0;}
 if(argc==2&&std::string_view(argv[1])=="normalize"){std::string s;while(std::getline(std::cin,s))std::cout<<aion::normalizedSignalChain(s).text()<<'\n';return 0;}
 factoryCatalog();
 for(double rate:{32000.,48000.,96000.})for(unsigned block:{64u,128u})connected(block,rate);
 bankAdmission();
 for(unsigned block:{64u,128u})for(auto action:{aion::LoopAction::overdub,aion::LoopAction::substitute,aion::LoopAction::multiply,aion::LoopAction::stop})liveRouting(block,action);
 check(operations==0,"zero callback allocation/deallocation");
}
