// SPDX-License-Identifier: AGPL-3.0-only
#include "core/Engine.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
static std::vector<float> render(bool kEnabled){
 auto e=std::make_unique<aion::Engine>();const double rate=8000;const unsigned block=64;
 e->prepare(rate,16384);e->setMonitoring(false);e->setAutoPlay(false);
 check(e->enqueue({0,1})&&e->enqueueLoop({aion::LoopAction::record,0,1,e->generation()}),"capture");
 std::array<float,64> l{},r{};float* ch[]{l.data(),r.data()};
 for(unsigned n=0;n<40;++n){for(unsigned i=0;i<block;++i){const auto f=n*block+i;l[i]=float(.2*std::sin(f*.05));r[i]=float(.15*std::cos(f*.03));}e->process(ch,2,block);}
 check(e->enqueueLoop({aion::LoopAction::finish,0,2,e->generation()}),"finish");
 aion::EngineView v;for(unsigned n=0;n<4000;++n){e->process(ch,2,block);while(e->popView(v)){}if(v.tracks[0].state==aion::LoopState::stopped)break;if(n==3999)check(false,"finalize");}
 aion::LoopCommand chain;chain.action=aion::LoopAction::signalChain;chain.track=0;chain.requestId=3;chain.generation=e->generation();chain.signalChain=aion::normalizedSignalChain("K");chain.chainCheckEpoch=false;
 check(e->enqueueLoop(chain),"chain K");
 aion::DuskSettings ds;ds.enabled=kEnabled;ds.values={2000,.3,.5,100,.25,.8,.3,.8};
 aion::LoopCommand dusk;dusk.action=aion::LoopAction::dusk;dusk.track=0;dusk.requestId=4;dusk.generation=e->generation();dusk.dusk=ds;dusk.duskCheckEpoch=false;
 check(e->enqueueLoop(dusk),"dusk settings");check(e->enqueueLoop({aion::LoopAction::play,0,5,e->generation()}),"play");
 std::vector<float> out;
 for(unsigned n=0;n<40;++n){e->process(ch,2,block);for(unsigned i=0;i<block;++i)out.push_back(l[i]);while(e->popView(v)){}}
 return out;
}
int main(){
 const auto dry=render(false),wet=render(true);check(dry.size()==wet.size(),"paired lengths");
 double maxDiff=0,peak=0;for(std::size_t i=0;i<dry.size();++i){maxDiff=std::max(maxDiff,std::abs(double(dry[i])-wet[i]));peak=std::max(peak,std::abs(double(wet[i])));check(std::isfinite(wet[i]),"finite K PCM");}
 check(peak>1e-4,"K produced audible PCM");check(maxDiff>1e-4,"K changed the chain PCM");
 std::cout<<"PASS Dusk Engine chain: K stage before/after chain processing produces finite stereo PCM, peak="<<peak<<" maxDiff="<<maxDiff<<"\n";
}
