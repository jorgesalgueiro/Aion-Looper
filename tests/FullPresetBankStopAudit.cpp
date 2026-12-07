// SPDX-License-Identifier: AGPL-3.0-only
// Retained independent bank-bridge STOP ownership regression. C++20; link
// aion_core, aion_audiofft and threads. It failed 39b3e5a and must pass the
// D2b6.1 retirement fix.
#include "core/Engine.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <thread>
using namespace aion;
static void require(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
struct Fixture {
 std::unique_ptr<Engine> e=std::make_unique<Engine>();
 unsigned block;std::uint64_t frame=0;std::array<float,128> l{},r{};
 explicit Fixture(unsigned b):block(b){e->prepare(48000,16384);e->setMonitoring(false);e->setAutoPlay(false);require(e->enqueue({0,1}),"master admitted");pump();}
 void pump(bool input=false){for(unsigned n=0;n<block;++n){l[n]=input?float(.40*std::sin((frame+n)*.031)+.05*std::cos((frame+n)*.011)):0;r[n]=input?float(.25*std::cos((frame+n)*.071)-.07*std::sin((frame+n)*.017)):0;}float* channels[]{l.data(),r.data()};e->process(channels,2,static_cast<int>(block));frame+=block;}
 void seed(){require(e->enqueueLoop({LoopAction::record,0,1,e->generation()}),"record admitted");for(unsigned n=0;n<4096;n+=block)pump(true);require(e->enqueueLoop({LoopAction::finish,0,2,e->generation()}),"finish admitted");
  for(unsigned n=0;n<5000;++n){pump();if(e->inspectAudioThread(0).track.state==LoopState::stopped)break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  require(e->inspectAudioThread(0).track.state==LoopState::stopped,"record finalized");
  LoopCommand z{LoopAction::zigZ,0,3,e->generation()};z.zigZ.enabled=true;z.zigZMask=0xf;z.zigZCheckEpoch=true;z.zigZClearEpoch=e->inspectAudioThread(0).track.clearEpoch;require(e->enqueueLoop(z),"stereo route admitted");pump();
  require(e->enqueueLoop({LoopAction::play,0,4,e->generation()}),"play admitted");for(unsigned n=0;n<21;++n)pump();
 }
};
int main(){bool failed=false;for(unsigned block:{64u,128u})for(bool compressor:{false,true})for(bool panic:{false,true}){
 Fixture f(block);f.seed();ArpBankRequest request{};request.generation=f.e->generation();request.requestId=91;request.trackMask=1;request.restoreEffects=true;request.effects.restoreMask=1;
 for(unsigned id=0;id<LoopBank::trackCount;++id){const auto info=f.e->inspectAudioThread(id).track;request.settings[id]=info.arp;request.clearEpochs[id]=info.clearEpoch;request.settingsRevisions[id]=info.arpSettingsRevision;request.effects.equalizers[id]=info.equalizer;request.effects.compressors[id]=info.compressor;request.effects.chains[id]=info.signalChain;request.effects.drives[id]=info.drives;}
 request.effects.chains[0]=normalizedSignalChain(compressor?"QC":"Q");request.effects.compressors[0]={compressorPresetValues(0),compressor,0};
 require(f.e->enqueueArpBank(request),"bank admitted");ArpBankResult result{};bool ready=false;
 for(unsigned n=0;n<5000&&!ready;++n){f.pump();ready=f.e->popArpBank(result);}require(ready&&result.status==ArpPreparationStatus::ready,"own ready bank receipt");
 const std::array<float,2> stoppedFrom{f.l[block-1],f.r[block-1]};
 require(f.e->enqueueLoop({panic?LoopAction::stopAll:LoopAction::stop,0,92,f.e->generation()}),"STOP admitted");
 double latePeak=0,tailError=0;unsigned nonzero=0,lastNonzero=0;
 for(unsigned n=0;n<2048;n+=block){f.pump();for(unsigned j=0;j<block;++j){require(std::isfinite(f.l[j])&&std::isfinite(f.r[j]),"finite stopped output");if(n+j<240){const float gain=float(239-(n+j))/240.f;tailError=std::max({tailError,std::abs(double(f.l[j])-stoppedFrom[0]*gain),std::abs(double(f.r[j])-stoppedFrom[1]*gain)});}if(n+j>=240){const double peak=std::max(std::abs(double(f.l[j])),std::abs(double(f.r[j])));latePeak=std::max(latePeak,peak);if(peak>1e-8){++nonzero;lastNonzero=n+j;}}}}
 std::cout<<"bank-stop block="<<block<<" compressor="<<compressor<<" stopAll="<<panic<<" audibleTailError="<<tailError<<" peakAfter240="<<latePeak<<" nonzeroAfter240="<<nonzero<<" lastNonzero="<<lastNonzero<<'\n';
 if(latePeak>1e-8||tailError>1e-6)failed=true;
}
 if(failed)std::cerr<<"FAIL bank STOP must fade the audible output and be silent after 240 samples\n";
 return failed?2:0;
}
