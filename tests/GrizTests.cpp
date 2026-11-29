// SPDX-License-Identifier: AGPL-3.0-only
#include "core/Griz.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>
static thread_local bool watch=false;static unsigned heap=0;
void* operator new(std::size_t n){if(watch)++heap;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}void operator delete(void* p)noexcept{if(watch&&p)++heap;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
static void render(aion::Griz& g,const std::vector<float>& l,const std::vector<float>& r,std::vector<float>& ol,std::vector<float>& orr,unsigned chunk){
 ol.assign(l.size(),0);orr.assign(r.size(),0);for(std::size_t n=0;n<l.size();){const auto c=std::min<std::size_t>(chunk,l.size()-n);watch=true;check(g.process(std::span<const float>(l.data()+n,c),std::span<const float>(r.data()+n,c),std::span<float>(ol.data()+n,c),std::span<float>(orr.data()+n,c)),"process");watch=false;check(!heap,"G zero callback heap");n+=c;}
}
static aion::GrizSettings vca(){aion::GrizSettings s;s.enabled=true;s.values={4,1,1,.5,1,0,1,0,1};return s;}
int main(){
 using namespace aion;
 check(grizDefaults()==GrizValues{4,1,.8,.5,10,0,1,0,1},"defaults");
 check(grizPresetValues[5]==GrizValues{16,1,.4,.3,8,1,1.2,5,.7},"vinyl preset stores slew 5");
 check(grizPresetNames[5]=="vinyl-crackle"&&grizPresetValues[3]==GrizValues{2,0,.9,.5,20,2,1,0,.8},"exact presets");
 GrizSettings p;p.enabled=true;check(applyGrizPreset(p,6)&&p.values[7]==5&&validGrizSettings(p),"stored out-of-panel slew accepted only via stored domain");
 check(!setGrizControl(p,7,2)&&p.values[7]==5,"panel slew edit rejects >1 without corrupting stored preset");
 for(double rate:{8000.,48000.,96000.,384000.}){
  auto s=vca();Griz g;check(g.prepare(rate,s),"prepare");
  std::vector<float> l(256,1.f),r(256,.5f),ol,orr;render(g,l,r,ol,orr,64);
  const double ph=std::fmod(4.0/rate,1.0),lfo=1-2*ph,mod=std::clamp(.5+.5*lfo,0.0,1.0);
  const double d=1.0*(27+1)/(27+9),dR=.5*(27+.25)/(27+9*.25);check(std::abs(double(ol[0])-mod*d)<2e-6&&std::abs(double(orr[0])-mod*dR)<2e-6,"analytic saw VCA stereo");
  for(float v:ol)check(std::isfinite(v),"finite left");for(float v:orr)check(std::isfinite(v),"finite right");
  auto dry=s;dry.values[8]=0;Griz gd;check(gd.prepare(rate,dry),"mix zero");render(gd,l,r,ol,orr,64);check(ol[0]==l[0]&&orr[0]==r[0],"mix zero dry");
  auto off=s;off.enabled=false;Griz go;check(go.prepare(rate,off),"bypass");render(go,l,r,ol,orr,64);check(ol[0]==l[0]&&orr[0]==r[0],"bypass exact dry");
 }
 // Modes/finite extremes/stereo ownership.
 {auto s=vca();s.values[5]=1;s.values[7]=5;Griz g;check(g.prepare(48000,s),"LP");std::vector<float> l(4096),r(4096),ol,orr;for(std::size_t i=0;i<l.size();++i){l[i]=float(.8*std::sin(i*.03));r[i]=-l[i];}
  render(g,l,r,ol,orr,64);double diff=0,peak=0;for(std::size_t i=0;i<l.size();++i){check(std::isfinite(ol[i]),"LP finite");diff=std::max(diff,std::abs(double(ol[i])+orr[i]));peak=std::max(peak,std::abs(double(ol[i])));}check(diff<1e-3&&peak>1e-3,"stereo filter states preserve anti-phase and nonzero output");}
 // Block partition equality.
 {auto s=vca();std::vector<float> l(4096),r(4096);for(std::size_t i=0;i<l.size();++i){l[i]=float(.2*std::sin(i*.05));r[i]=float(.15*std::cos(i*.03));}
  std::vector<float> refL,refR;{Griz g;check(g.prepare(48000,s),"partition base");render(g,l,r,refL,refR,64);}
  for(unsigned c:{1u,7u,127u,128u}){Griz g;check(g.prepare(48000,s),"partition");std::vector<float> a,b;render(g,l,r,a,b,c);double err=0;for(std::size_t i=0;i<l.size();++i)err=std::max(err,std::max(std::abs(double(a[i])-refL[i]),std::abs(double(b[i])-refR[i])));check(err<=1e-6,"block partition equality");}}
 // Finite extremes and overload.
 {auto s=vca();Griz g;check(g.prepare(48000,s),"extreme");std::vector<float> l(1024,1e30f),r(1024,-1e30f),ol,orr;l[0]=std::numeric_limits<float>::quiet_NaN();r[0]=std::numeric_limits<float>::infinity();render(g,l,r,ol,orr,64);for(float v:ol)check(std::isfinite(v),"extreme finite L");for(float v:orr)check(std::isfinite(v),"extreme finite R");}
 std::cout<<"PASS Griz: exact presets/stored slew, analytic VCA, dry/wet, bypass, VCA/LP/BP, anti-phase stereo, partitions, finite extremes and zero heap\n";
}
