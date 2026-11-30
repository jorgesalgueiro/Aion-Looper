// SPDX-License-Identifier: AGPL-3.0-only
#include "core/Engine.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <thread>
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
static bool admit(aion::Engine& e,unsigned track,const aion::LoopFxSettings& s,unsigned request){
 static aion::EngineView published;while(e.popView(published)){};return e.enqueueLoopFxTransaction(track,s,request,published);
}
static void seed(aion::Engine& e,unsigned block,double rate){
 e.prepare(rate,16384);e.setMonitoring(false);e.setAutoPlay(false);
 check(e.enqueue({0,1})&&e.enqueueLoop({aion::LoopAction::record,0,1,e.generation()}),"seed capture");
 std::array<float,128> l{},r{};float* audio[]{l.data(),r.data()};
 for(unsigned n=0;n<8192/block;++n){for(unsigned i=0;i<block;++i)l[i]=r[i]=float(.08*std::sin((n*block+i)*.071));e.process(audio,2,block);}
 check(e.enqueueLoop({aion::LoopAction::finish,0,2,e.generation()}),"seed finish");
 for(unsigned n=0;n<4000&&e.inspectAudioThread(0).track.state!=aion::LoopState::stopped;++n){e.process(audio,2,block);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
 check(e.inspectAudioThread(0).track.state==aion::LoopState::stopped,"seed stopped");
 check(e.enqueueLoop({aion::LoopAction::play,0,3,e.generation()}),"seed play");e.process(audio,2,block);
}
static bool sameFx(const aion::LoopView& a,const aion::LoopView& b){return a.signalChain==b.signalChain&&a.equalizer==b.equalizer&&a.compressor==b.compressor&&a.drives==b.drives&&a.delay==b.delay&&a.reverb==b.reverb&&a.dusk==b.dusk&&a.zigZ==b.zigZ&&a.griz==b.griz&&a.arp==b.arp;}
static aion::LoopFxSettings candidate(){
 aion::LoopFxSettings s;s.eq.enabled=true;s.eq.values[4]=8;s.compressor.enabled=true;s.compressor.values[0]=-24;s.compressor.values[1]=4;
 s.chain=aion::normalizedSignalChain("GZQCAFODBVK");
 s.drives=aion::defaultDriveBank();s.drives[0].enabled=true;s.drives[0].values[0]=12;
 s.delay.enabled=true;s.reverb.enabled=true;s.reverb.engine=aion::ReverbEngine::convolution;
 s.dusk.enabled=true;s.dusk.values[6]=.2;s.zigZ.enabled=true;s.zigZ.values={2,.5,0};s.griz.enabled=true;s.griz.values={2,1,.5,.5,8,0,1,0,.8};
 return s;
}
static bool drain(aion::Engine& e,unsigned block,aion::ArpBankResult& result){std::array<float,128> l{},r{};float* audio[]{l.data(),r.data()};for(unsigned n=0;n<8000;++n){e.process(audio,2,block);if(e.popArpBank(result))return true;std::this_thread::sleep_for(std::chrono::milliseconds(1));}return false;}
static void supersede(unsigned block,double rate){
 aion::Engine e;seed(e,block,rate);const auto before=e.inspectAudioThread(0).track;const auto s=candidate();
 check(admit(e,0,s,40),"supersede transaction");aion::LoopCommand edit{aion::LoopAction::signalChain,0,41,e.generation()};edit.signalChain=aion::normalizedSignalChain("CQ");check(e.enqueueLoop(edit),"target scalar edit");
 aion::ArpBankResult r{};check(drain(e,block,r),"supersede terminal");check(r.status==aion::ArpPreparationStatus::cancelled||r.status==aion::ArpPreparationStatus::stale,"target edit supersedes transaction");const auto after=e.inspectAudioThread(0).track;check(after.signalChain.text()=="CQ"&&after.equalizer==before.equalizer&&after.compressor==before.compressor,"newer target intent wins, old transaction rejected");
 std::cout<<"PASS single-track FX transaction target supersession "<<rate<<" / "<<block<<'\n';
}
static void aba(unsigned block,double rate){
 aion::Engine e;seed(e,block,rate);const auto before=e.inspectAudioThread(0).track;const auto s=candidate();
 check(admit(e,0,s,50),"ABA transaction");aion::LoopCommand a{aion::LoopAction::signalChain,0,51,e.generation()};a.signalChain=aion::normalizedSignalChain("CQ");check(e.enqueueLoop(a),"ABA edit A");aion::LoopCommand b{aion::LoopAction::signalChain,0,52,e.generation()};b.signalChain=before.signalChain;check(e.enqueueLoop(b),"ABA edit B");
 aion::ArpBankResult r{};check(drain(e,block,r),"ABA terminal");check(r.status==aion::ArpPreparationStatus::cancelled||r.status==aion::ArpPreparationStatus::stale,"ABA supersedes despite restored value");check(e.inspectAudioThread(0).track.signalChain==before.signalChain&&sameFx(e.inspectAudioThread(0).track,before),"ABA leaves original settings");
 std::cout<<"PASS single-track FX transaction ABA supersession "<<rate<<" / "<<block<<'\n';
}
static void targetDelete(unsigned block,double rate){
 aion::Engine e;seed(e,block,rate);const auto s=candidate();check(admit(e,0,s,60),"delete transaction");check(e.enqueueLoop({aion::LoopAction::clear,0,61,e.generation()}),"target DEL");
 aion::ArpBankResult r{};check(drain(e,block,r),"delete terminal");const auto v=e.inspectAudioThread(0).track;check((r.status==aion::ArpPreparationStatus::cancelled||r.status==aion::ArpPreparationStatus::stale)&&v.state==aion::LoopState::empty&&v.signalChain==aion::SignalChain{},"DEL cancels transaction and keeps deletion");
 std::cout<<"PASS single-track FX transaction target DEL "<<rate<<" / "<<block<<'\n';
}
static void cancelBeforeBoundary(unsigned block,double rate){
 aion::Engine e;seed(e,block,rate);const auto before=e.inspectAudioThread(0).track;const auto s=candidate();check(admit(e,0,s,70),"cancel transaction");e.cancelArpBank();
 aion::ArpBankResult r{};check(drain(e,block,r),"cancel terminal");check(r.status==aion::ArpPreparationStatus::cancelled&&sameFx(e.inspectAudioThread(0).track,before),"cancel before boundary preserves old state");
 std::cout<<"PASS single-track FX transaction cancellation "<<rate<<" / "<<block<<'\n';
}
static void success(unsigned block,double rate){
 aion::Engine e;seed(e,block,rate);
 const auto before=e.inspectAudioThread(0).track;const auto otherBefore=e.inspectAudioThread(1).track;
 const auto s=candidate();const std::uint32_t req=10;check(admit(e,0,s,req),"transaction admitted");check(sameFx(e.inspectAudioThread(0).track,before),"pre-boundary state unchanged");
 aion::ArpBankResult result{};bool got=false;std::array<float,128> l{},r{};float* audio[]{l.data(),r.data()};
 for(unsigned n=0;n<8000&&!got;++n){e.process(audio,2,block);got=e.popArpBank(result);if(!got)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
 check(got&&result.requestId==req&&result.status==aion::ArpPreparationStatus::ready,"transaction ready");check(result.trackMask==aion::singleLoopTrack(0)&&!(result.trackMask&aion::singleLoopTrack(1)),"receipt identifies only target track");
 const auto after=e.inspectAudioThread(0).track;
 check(after.signalChain==s.chain&&after.equalizer==s.eq&&after.compressor==s.compressor&&after.drives==s.drives&&after.delay==s.delay&&after.reverb==s.reverb&&after.dusk==s.dusk&&after.zigZ==s.zigZ&&after.griz==s.griz,"all target settings committed");
 check(after.waveformId==before.waveformId&&after.length==before.length&&after.undoCount==before.undoCount,"target PCM/history unchanged");
 const auto other=e.inspectAudioThread(1).track;check(other.signalChain==otherBefore.signalChain&&other.equalizer==otherBefore.equalizer&&other.compressor==otherBefore.compressor,"nonmember untouched");
 std::cout<<"PASS single-track FX transaction success "<<rate<<" / "<<block<<'\n';
}
static void atomicReject(unsigned block,double rate){
 aion::Engine e;seed(e,block,rate);const auto before=e.inspectAudioThread(0).track;
 auto bad=candidate();bad.chain.size=14;check(!admit(e,0,bad,20),"invalid chain rejected");check(sameFx(e.inspectAudioThread(0).track,before),"invalid admission leaves state");
 bad=candidate();bad.eq.values[0]=-1;check(!admit(e,0,bad,21),"invalid eq rejected");check(sameFx(e.inspectAudioThread(0).track,before),"invalid eq leaves state");
 std::cout<<"PASS single-track FX transaction atomic admission "<<rate<<" / "<<block<<'\n';
}
static void nonmemberEditDuringStaging(unsigned block,double rate){
 aion::Engine e;seed(e,block,rate);const auto s=candidate();check(admit(e,0,s,30),"staging transaction");e.enableGrizMidi(true);check(e.applyGrizMidi(1,0,100),"nonmember G MIDI during staging");
 aion::LoopCommand other{aion::LoopAction::signalChain,1,31,e.generation()};other.signalChain=aion::normalizedSignalChain("CQ");check(e.enqueueLoop(other),"nonmember edit admitted");
 aion::ArpBankResult result{};bool got=false;std::array<float,128> l{},r{};float* audio[]{l.data(),r.data()};
 for(unsigned n=0;n<8000&&!got;++n){e.process(audio,2,block);got=e.popArpBank(result);if(!got)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
 check(got&&result.status==aion::ArpPreparationStatus::ready,"transaction completes with nonmember edit");
 check(e.inspectAudioThread(1).track.signalChain.text()=="CQ"&&e.inspectAudioThread(1).track.griz.values[0]==aion::grizMidiValue(0,100),"nonmember edit and MIDI survive");
 std::cout<<"PASS single-track FX transaction nonmember isolation "<<rate<<" / "<<block<<'\n';
}
int main(int argc,char** argv){const int block=argc==2?std::atoi(argv[1]):64;check(block==64||block==128,"64/128");for(double rate:{48000.,96000.}){success(block,rate);atomicReject(block,rate);nonmemberEditDuringStaging(block,rate);supersede(block,rate);aba(block,rate);targetDelete(block,rate);cancelBeforeBoundary(block,rate);}std::cout<<"PASS D1 transaction suite\n";}
