// SPDX-License-Identifier: AGPL-3.0-only
#include "core/Engine.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <vector>
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
static std::vector<float> render(bool enabled,const char* order,std::vector<float>& left,std::vector<float>& right,unsigned block){
 auto e=std::make_unique<aion::Engine>();const double rate=8000;
 e->prepare(rate,16384);e->setMonitoring(false);e->setAutoPlay(false);
 check(e->enqueue({0,1})&&e->enqueueLoop({aion::LoopAction::record,0,1,e->generation()}),"capture");
 std::array<float,128> l{},r{};float* ch[]{l.data(),r.data()};
 for(unsigned n=0;n<40;++n){for(unsigned i=0;i<block;++i){const auto f=n*block+i;l[i]=float(.2*std::sin(f*.05));r[i]=float(.15*std::cos(f*.03));}e->process(ch,2,block);}
 check(e->enqueueLoop({aion::LoopAction::finish,0,2,e->generation()}),"finish");aion::EngineView v;
 for(unsigned n=0;n<4000;++n){e->process(ch,2,block);while(e->popView(v)){}if(v.tracks[0].state==aion::LoopState::stopped)break;if(n==3999)check(false,"finalize");}
 aion::LoopCommand chain;chain.action=aion::LoopAction::signalChain;chain.track=0;chain.requestId=3;chain.generation=e->generation();chain.signalChain=aion::normalizedSignalChain(order);chain.chainCheckEpoch=false;check(e->enqueueLoop(chain),"chain");
 aion::GrizSettings gs;gs.enabled=enabled;gs.values={4,1,1,.5,10,0,1,0,1};
 aion::LoopCommand g;g.action=aion::LoopAction::griz;g.track=0;g.requestId=4;g.generation=e->generation();g.griz=gs;g.grizCheckEpoch=false;g.grizMask=0x3ff;check(e->enqueueLoop(g),"griz settings");
 if(std::string_view(order).find('Z')!=std::string_view::npos){aion::ZigZSettings zs;zs.enabled=true;zs.values={4,1,0};aion::LoopCommand z;z.action=aion::LoopAction::zigZ;z.track=0;z.requestId=5;z.generation=e->generation();z.zigZ=zs;z.zigZCheckEpoch=false;z.zigZMask=0xf;check(e->enqueueLoop(z),"Z settings");}
 check(e->enqueueLoop({aion::LoopAction::play,0,6,e->generation()}),"play");
 for(unsigned n=0;n<80;++n){e->process(ch,2,block);for(unsigned i=0;i<block;++i){left.push_back(l[i]);right.push_back(r[i]);}while(e->popView(v)){}}
 return {};
}
int main(){
 for(unsigned block:{64u,128u}){
 std::vector<float> al,ar,bl,br;render(true,"G",al,ar,block);render(false,"G",bl,br,block);check(ar.size()==br.size(),"paired");
 double diff=0,peak=0,balance=0;for(std::size_t i=0;i<ar.size();++i){diff=std::max(diff,std::abs(double(al[i])-bl[i]));peak=std::max(peak,std::abs(double(al[i])));balance=std::max(balance,std::abs(double(al[i])-ar[i]));check(std::isfinite(al[i])&&std::isfinite(ar[i]),"finite G PCM");}
 check(peak>1e-4&&diff>1e-4,"G produces audible difference in the real chain");
 std::vector<float> zl,zr;render(true,"GZ",zl,zr,block);double zStereo=0,zDiff=0;for(std::size_t i=0;i<zl.size();++i){zStereo=std::max(zStereo,std::abs(double(zl[i])-zr[i]));zDiff=std::max(zDiff,std::abs(double(zl[i])-al[i]));check(std::isfinite(zl[i])&&std::isfinite(zr[i]),"finite G+Z");}
 check(zStereo>1e-3&&zDiff>1e-4,"G before Z preserves Z stereo route and ordering");
 std::vector<float> wzL,wzR;render(true,"ZG",wzL,wzR,block);double wzStereo=0,wzDiff=0;for(std::size_t i=0;i<wzL.size();++i){wzStereo=std::max(wzStereo,std::abs(double(wzL[i])-wzR[i]));wzDiff=std::max(wzDiff,std::abs(double(wzL[i])-zl[i]));check(std::isfinite(wzL[i])&&std::isfinite(wzR[i]),"finite Z+G");}
 check(wzStereo>1e-3&&wzDiff>1e-4,"Z before G preserves stereo and order-dependent result");
 std::cout<<"PASS Griz Engine "<<block<<": real chain G, bypass difference, G+Z ordering/stereo; peak="<<peak<<" diff="<<diff<<" zStereo="<<zStereo<<'\n';
 }
}
