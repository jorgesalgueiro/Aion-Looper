// SPDX-License-Identifier: AGPL-3.0-only
#include "core/Dusk.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>
static thread_local bool watch=false;static unsigned heap=0;static bool countBytes=false;static std::size_t allocated=0;
void* operator new(std::size_t n){if(watch)++heap;if(countBytes)allocated+=n;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}void operator delete(void* p)noexcept{if(watch&&p)++heap;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
static aion::DuskSettings baseSettings(){aion::DuskSettings s;s.enabled=true;s.values={1500,.2,.5,200,.2,.4,.3,.8};return s;}
static void render(aion::Dusk& d,const std::vector<float>& l,const std::vector<float>& r,std::vector<float>& outL,std::vector<float>& outR,unsigned chunk){
 outL.assign(l.size(),0);outR.assign(r.size(),0);
 for(std::size_t n=0;n<l.size();){const auto c=std::min<std::size_t>(chunk,l.size()-n);watch=true;
  const bool ok=d.process(std::span<const float>(l.data()+n,c),std::span<const float>(r.data()+n,c),std::span<float>(outL.data()+n,c),std::span<float>(outR.data()+n,c));
  watch=false;check(ok&&!heap,"Dusk callback has zero heap operations");n+=c;}
}
static double tone(const std::vector<float>& x,double f,double sr,std::size_t a,std::size_t b){double re=0,im=0;for(std::size_t i=a;i<b;++i){const double p=2*3.14159265358979323846*f*double(i)/sr;re+=x[i]*std::cos(p);im+=x[i]*std::sin(p);}return 2*std::hypot(re,im)/double(b-a);}
static double rms(const std::vector<float>& x,std::size_t a,std::size_t b){double s=0;for(std::size_t i=a;i<b;++i)s+=double(x[i])*x[i];return std::sqrt(s/double(b-a));}
int main(){
 const auto s=baseSettings();
 for(double rate:{8000.,48000.,384000.})for(unsigned block:{64u,128u}){
  aion::Dusk d;countBytes=true;allocated=0;check(d.prepare(rate,s,1234),"prepare");countBytes=false;
  check(allocated<=aion::Dusk::preparationBytes(rate,s),"preparation reservation covers allocations");
  std::vector<float> l(std::size_t(rate*.2)),r(l.size()),ol,orr;
  for(std::size_t i=0;i<l.size();++i){l[i]=float(.2*std::sin(.071*double(i)));r[i]=float(.1*std::cos(.043*double(i)));}
  render(d,l,r,ol,orr,block);
  for(float x:ol)check(std::isfinite(x),"finite left output");for(float x:orr)check(std::isfinite(x),"finite right output");
  check(rms(ol,ol.size()/2,ol.size())>1e-6,"audible output");
 }
 // Block partition determinism with a constant event timeline.
 {
  const auto rate=48000.;std::vector<float> l(4800),r(4800);
  for(std::size_t i=0;i<l.size();++i){l[i]=float(.15*std::sin(.05*double(i)));r[i]=float(.11*std::cos(.03*double(i)));}
  std::vector<float> refL,refR;{aion::Dusk d;check(d.prepare(rate,s,99),"prepare ref");render(d,l,r,refL,refR,64);}
  for(unsigned chunk:{1u,7u,127u,128u}){aion::Dusk d;check(d.prepare(rate,s,99),"prepare partition");std::vector<float> a,b;render(d,l,r,a,b,chunk);
   double err=0;for(std::size_t i=0;i<l.size();++i)err=std::max(err,std::max(std::abs(double(a[i])-refL[i]),std::abs(double(b[i])-refR[i])));
   if(err>1e-6){std::cerr<<"chunk="<<chunk<<" err="<<err<<'\n';check(false,"Dusk PCM independent of host block partition");}}
 }
 // Extreme/non-finite input cannot poison the feedback; outputs stay finite.
 {
  aion::Dusk d;aion::DuskSettings x=s;x.values[1]=1;x.values[2]=.01;x.values[5]=1;x.values[3]=880;check(d.prepare(48000,x,7),"prepare extreme");
  std::vector<float> l(4096),r(4096),ol,orr;
  for(std::size_t i=0;i<l.size();++i){l[i]=(i%97==0)?std::numeric_limits<float>::quiet_NaN():(i%89==0?1e30f:float(.2*std::sin(i*.2)));r[i]=(i%83==0)?std::numeric_limits<float>::infinity():l[i];}
  render(d,l,r,ol,orr,64);for(float v:ol)check(std::isfinite(v),"finite extreme left");for(float v:orr)check(std::isfinite(v),"finite extreme right");
 }
 // Haunt image rejection at 1 kHz + 300 Hz: report the measured ratio.
 {
  const double rate=48000;for(double r:{44100.,48000.,96000.}){
   aion::Dusk d;aion::DuskSettings x=s;x.values[0]=5000;x.values[1]=0;x.values[2]=.5;x.values[3]=300;x.values[4]=0;x.values[5]=1;x.values[6]=0;x.values[7]=0;
   check(d.prepare(r,x,1),"prepare haunt");std::vector<float> l(std::size_t(r),0),rr(l.size()),ol,orr;
   for(std::size_t i=0;i<l.size();++i){l[i]=rr[i]=float(.25*std::sin(2*3.14159265358979323846*1000*double(i)/r));}
   render(d,l,rr,ol,orr,128);const std::size_t a=std::size_t(r*.55),b=std::size_t(r*.95);
   const auto lo=tone(ol,700,r,a,b),hi=tone(ol,1300,r,a,b);const double db=20*std::log10((hi+1e-15)/(lo+1e-15));
   std::cout<<"HAUNT rate="<<r<<" 700="<<lo<<" 1300="<<hi<<" ratio_db="<<db<<'\n';
   check(std::max(lo,hi)>1e-4,"shifted component present");check(std::abs(db)>=30,"Haunt image rejection >=30 dB");
  }
 }
 // Pan: speed zero is centered/neutral for a duplicated mono input; a live speed
 // produces unequal channels. Bypass is exact dry after its ramp.
 {
  aion::Dusk d;aion::DuskSettings x=s;x.values[1]=0;x.values[5]=0;x.values[6]=0;x.values[7]=1;check(d.prepare(48000,x,3),"prepare pan");
  std::vector<float> l(4800,0),r(4800,0),ol,orr;for(std::size_t i=0;i<l.size();++i)l[i]=r[i]=float(.2*std::sin(.05*double(i)));
  render(d,l,r,ol,orr,64);double diff=0;for(std::size_t i=2400;i<4800;++i)diff=std::max(diff,std::abs(double(ol[i])-orr[i]));check(diff<1e-7,"pan speed zero is neutral/centered");
  aion::DuskSettings y=x;y.values[6]=1.0;check(d.set(y),"enable live pan speed");render(d,l,r,ol,orr,64);diff=0;for(std::size_t i=2400;i<4800;++i)diff=std::max(diff,std::abs(double(ol[i])-double(orr[i])));check(diff>1e-3,"pan speed modulates channels after arming");
  aion::DuskSettings off=x;off.enabled=false;check(d.set(off),"bypass");render(d,l,r,ol,orr,64);for(std::size_t i=ol.size()-100;i<ol.size();++i)check(ol[i]==l[i]&&orr[i]==r[i],"settled bypass is dry");
 }
 // Reset is deterministic and equivalent to a fresh prepared instance.
 {
  aion::Dusk d;aion::DuskSettings x=s;x.values[1]=0;x.values[5]=.4;check(d.prepare(48000,x,42),"prepare reset");
  std::vector<float> l(2048),r(2048),a,b;for(std::size_t i=0;i<l.size();++i)l[i]=r[i]=float(.1*std::sin(i*.03));
  render(d,l,r,a,b,64);d.reset();aion::Dusk fresh;check(fresh.prepare(48000,x,42),"fresh reset");std::vector<float> c,e;render(fresh,l,r,c,e,64);render(d,l,r,a,b,64);
  for(std::size_t i=0;i<l.size();++i)check(a[i]==c[i]&&b[i]==e[i],"reset equals fresh deterministic instance");
 }
 std::cout<<"PASS Dusk DSP: block-independent PCM, finite extremes, Haunt image rejection, neutral/live pan, bypass, deterministic reset, zero callback heap at 8/48/384 kHz 64/128\n";
}
