// SPDX-License-Identifier: AGPL-3.0-only
#include "core/Engine.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
static std::vector<float> render(bool zEnabled,std::vector<float>& left,std::vector<float>& right){
 auto e=std::make_unique<aion::Engine>();const double rate=8000;const unsigned block=64;
 e->prepare(rate,16384);e->setMonitoring(false);e->setAutoPlay(false);
 check(e->enqueue({0,1})&&e->enqueueLoop({aion::LoopAction::record,0,1,e->generation()}),"capture");
 std::array<float,64> l{},r{};float* ch[]{l.data(),r.data()};
 for(unsigned n=0;n<40;++n){for(unsigned i=0;i<block;++i){const auto f=n*block+i;l[i]=float(.2*std::sin(f*.05));r[i]=l[i];}e->process(ch,2,block);}
 check(e->enqueueLoop({aion::LoopAction::finish,0,2,e->generation()}),"finish");
 aion::EngineView v;for(unsigned n=0;n<4000;++n){e->process(ch,2,block);while(e->popView(v)){}if(v.tracks[0].state==aion::LoopState::stopped)break;if(n==3999)check(false,"finalize");}
 aion::LoopCommand chain;chain.action=aion::LoopAction::signalChain;chain.track=0;chain.requestId=3;chain.generation=e->generation();chain.signalChain=aion::normalizedSignalChain("Z");chain.chainCheckEpoch=false;check(e->enqueueLoop(chain),"chain Z");
 aion::ZigZSettings zs;zs.enabled=zEnabled;zs.values={4,1,0};
 aion::LoopCommand z;z.action=aion::LoopAction::zigZ;z.track=0;z.requestId=4;z.generation=e->generation();z.zigZ=zs;z.zigZCheckEpoch=false;z.zigZMask=0xf;check(e->enqueueLoop(z),"zigZ settings");
 check(e->enqueueLoop({aion::LoopAction::play,0,5,e->generation()}),"play");
 for(unsigned n=0;n<80;++n){e->process(ch,2,block);for(unsigned i=0;i<block;++i){left.push_back(l[i]);right.push_back(r[i]);}while(e->popView(v)){}}
 return {};
}
int main(){
 std::vector<float> al,ar,bl,br;render(true,al,ar);render(false,bl,br);
 check(ar.size()==br.size(),"paired");
 double zDiff=0,dryDiff=0;for(std::size_t i=0;i<ar.size();++i){zDiff=std::max(zDiff,std::abs(double(al[i])-ar[i]));dryDiff=std::max(dryDiff,std::abs(double(bl[i])-br[i]));check(std::isfinite(al[i])&&std::isfinite(ar[i]),"finite Z PCM");}
 std::cout<<"Z final stereo max|L-R|="<<zDiff<<" disabled max|L-R|="<<dryDiff<<'\n';
 check(zDiff>1e-3,"Z enabled preserves audible stereo autopan through the final route");
 check(dryDiff<1e-6,"Z disabled retains the previous manual-pan mono behavior");
 std::cout<<"PASS ZigZ Engine final route: stereo modulation survives; disabled path unchanged\n";
}
