// SPDX-License-Identifier: AGPL-3.0-only
#include "core/ZigZ.h"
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
static void render(aion::ZigZ& z,const std::vector<float>& l,const std::vector<float>& r,std::vector<float>& ol,std::vector<float>& orr,unsigned chunk){
 ol.assign(l.size(),0);orr.assign(r.size(),0);for(std::size_t n=0;n<l.size();){const auto c=std::min<std::size_t>(chunk,l.size()-n);watch=true;
  check(z.process(std::span<const float>(l.data()+n,c),std::span<const float>(r.data()+n,c),std::span<float>(ol.data()+n,c),std::span<float>(orr.data()+n,c)),"process");watch=false;check(!heap,"Z zero callback heap");n+=c;}
}
int main(){
 using namespace aion;
 check(zigZDefaults()==ZigZValues{4,.7,0},"defaults");
 check(zigZPresetValues[3]==ZigZValues{2,1,.5}&&zigZPresetValues[6]==ZigZValues{.2,.6,.25},"exact fractional presets");
 ZigZSettings s;s.enabled=true;s.values={4,1,0};
 for(double rate:{8000.,48000.,96000.,384000.}){
  ZigZ z;check(z.prepare(rate,s),"prepare");z.setBpm(120);
  std::vector<float> l(256,1.f),r(256,.5f),ol,orr;render(z,l,r,ol,orr,64);
  // Analytic first sample: phase advances before the triangle.
  const double freq=1.0/(4.0*0.5),ph=std::fmod(freq/rate,1.0),tri=1.0-4.0*std::abs(ph-.5),pan=tri;
  const double x=(pan+1)*.5,gl=std::cos(x*3.14159265358979323846*.5)*1.4142135623730951,gr=std::sin(x*3.14159265358979323846*.5)*1.4142135623730951;
  check(std::abs(double(ol[0])-gl)<2e-6&&std::abs(double(orr[0])-.5*gr)<2e-6,"analytic first-sample stereo pan");
  for(float v:ol)check(std::isfinite(v),"finite left");for(float v:orr)check(std::isfinite(v),"finite right");
  // Depth zero is centered/unity.
  auto d=s;d.values[1]=0;ZigZ zero;check(zero.prepare(rate,d),"depth zero");render(zero,l,r,ol,orr,64);check(std::abs(ol[0]-1.f)<2e-6&&std::abs(orr[0]-.5f)<2e-6,"depth zero neutral");
  // Phase edit restarts at now (the reference replaces the LFO).
  auto p=s;p.values[2]=.5;ZigZ live;check(live.prepare(rate,s),"phase edit");check(live.set(p),"phase edit set");render(live,l,r,ol,orr,1);
  ZigZ fresh;check(fresh.prepare(rate,s),"fresh phase baseline");fresh.setBpm(120);std::vector<float> fl,fr;render(fresh,l,r,fl,fr,1);
  check(std::abs(ol[0]-fl[0])<2e-6,"live phase edit restarts at now, not stored offset");
  // Bypass is exact dry.
  auto off=s;off.enabled=false;ZigZ bypass;check(bypass.prepare(rate,off),"bypass");render(bypass,l,r,ol,orr,64);
  for(std::size_t i=0;i<ol.size();++i)check(ol[i]==l[i]&&orr[i]==r[i],"bypass exact dry");
 }
 // Tempo/rate period: 120 BPM, 4 beats => 2 s cycle. Measure L-channel peak spacing.
 {const double rate=8000;std::vector<float> l(std::size_t(rate*5),1),r(l.size(),1),ol,orr;ZigZ z;check(z.prepare(rate,s),"period prepare");z.setBpm(120);render(z,l,r,ol,orr,128);
  std::vector<std::size_t> peaks;for(std::size_t i=1;i+1<ol.size();++i)if(ol[i]>ol[i-1]&&ol[i]>=ol[i+1]&&ol[i]>.99*std::sqrt(2.0)&&(peaks.empty()||i-peaks.back()>std::size_t(rate)))peaks.push_back(i);
  check(peaks.size()>=2,"triangle periods");const auto period=double(peaks[1]-peaks[0])/rate;if(std::abs(period-2.0)>0.02){std::cerr<<"period="<<period<<'\n';check(false,"rate beats map to 2 s at 120 BPM");}}
 // Block partition equality and extremes.
 {const double rate=48000;std::vector<float> l(4800),r(4800);for(std::size_t i=0;i<l.size();++i){l[i]=float(.2*std::sin(i*.05));r[i]=float(.15*std::cos(i*.03));}
  std::vector<float> refL,refR;{ZigZ z;check(z.prepare(rate,s),"partition prepare");render(z,l,r,refL,refR,64);}
  for(unsigned c:{1u,7u,127u,128u}){ZigZ z;check(z.prepare(rate,s),"partition");std::vector<float> a,b;render(z,l,r,a,b,c);double err=0;for(std::size_t i=0;i<l.size();++i)err=std::max(err,std::max(std::abs(double(a[i])-refL[i]),std::abs(double(b[i])-refR[i])));check(err<=1e-6,"block partition equality");}
  std::vector<float> el(1024),er(1024),ol,orr;for(std::size_t i=0;i<el.size();++i){el[i]=(i%89==0)?std::numeric_limits<float>::quiet_NaN():1e30f;er[i]=(i%83==0)?std::numeric_limits<float>::infinity():-1e30f;}
  ZigZ z;check(z.prepare(rate,s),"extreme prepare");render(z,el,er,ol,orr,64);for(float v:ol)check(std::isfinite(v),"finite extreme left");for(float v:orr)check(std::isfinite(v),"finite extreme right");
 }
 std::cout<<"PASS ZigZ: exact settings/presets, analytic stereo pan, beats-tempo period, phase restart, depth-zero unity, bypass, block equality, finite extremes and zero heap at 8/48/96/384 kHz 64/128\n";
}
