// SPDX-License-Identifier: AGPL-3.0-only
#include "core/Griz.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>
static thread_local bool watch=false;static unsigned heap=0;
void* operator new(std::size_t n){if(watch)++heap;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}void operator delete(void* p)noexcept{if(watch&&p)++heap;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
static std::array<float,2> tick(aion::Griz& g,float l,float r){std::array<float,2> out{};watch=true;check(g.process({&l,1},{&r,1},{&out[0],1},{&out[1],1}),"process");watch=false;check(!heap,"callback heap");return out;}
int main(int argc,char** argv){
 check(argc==2,"case required");const std::string_view test=argv[1];
 if(test=="mask"){
  aion::GrizSettings base,source;source.enabled=true;source.values[0]=7;
  check(aion::patchGrizSettings(base,source,0x200)&&base.enabled&&base.values==aion::grizDefaults(),"enable-only mask preserves controls");
  check(aion::patchGrizSettings(base,source,0x3ff)&&base==source,"full settings mask");
  const auto before=base;check(!aion::patchGrizSettings(base,source,0x400)&&base==before,"unknown masks reject atomically");
 }else if(test=="filter"){
  for(double sr:{8000.,12000.,16000.,22050.,32000.,48000.,96000.,384000.})for(int mode:{1,2})for(double drive:{1.,50.}){
   aion::GrizSettings s;s.enabled=true;s.values={4,1,0,1,drive,static_cast<double>(mode),1,0,1};aion::Griz g;check(g.prepare(sr,s),"prepare");
   double tail=0,peak=0;const unsigned frames=static_cast<unsigned>(sr/2);
   for(unsigned i=0;i<frames;++i){const auto out=tick(g,.01f,-.01f);check(std::isfinite(out[0])&&std::isfinite(out[1]),"VCF finite at every supported rate");peak=std::max(peak,std::abs(double(out[0])));if(i>frames-128)tail+=out[0];}
   const double x=double(.01f)*drive,want=mode==1?x*(27+x*x)/(27+9*x*x):0;
   if(peak>=2||std::abs(tail/127-want)>1e-5)std::cerr<<"sr="<<sr<<" mode="<<mode<<" drive="<<drive<<" peak="<<peak<<" dc="<<tail/127<<" want="<<want<<'\n';
   check(peak<2&&std::abs(tail/127-want)<1e-5,"VCF bounded DC response: LP unity, BP zero");
  }
 }else if(test=="numeric"){
  // The unprepared identity path must also read both channels before either
  // write: swapped channel pointers are legal in-place stereo routing.
  {aion::Griz g;float l=.25f,r=-.5f;check(g.process({&l,1},{&r,1},{&r,1},{&l,1}),"unprepared swapped process");check(l==-.5f&&r==.25f,"unprepared swapped stereo identity");}
  for(int mode:{0,1,2}){aion::GrizSettings s;s.enabled=true;s.values[5]=mode;s.values[4]=50;s.values[6]=4;aion::Griz g,reference;check(g.prepare(48000,s)&&reference.prepare(48000,s),"prepare");
   for(unsigned i=0;i<8192;++i){float l=i<16?std::numeric_limits<float>::max():.1f,r=-l;if(i==0)l=std::numeric_limits<float>::quiet_NaN();if(i==1)r=std::numeric_limits<float>::infinity();
    const auto clean=[](float v){return std::isfinite(v)?std::clamp(v,-1e6f,1e6f):0.f;};const auto a=tick(g,l,r),b=tick(reference,clean(l),clean(r));
    check(std::isfinite(a[0])&&std::isfinite(a[1])&&std::abs(a[0])<=1e6&&std::abs(a[1])<=1e6,"bounded finite output through overload/recovery");check(a==b,"faults equal explicitly sanitized input");
   }
  }
 }else if(test=="retarget"){
  aion::GrizSettings s;s.enabled=true;s.values={.1,3,1,.5,1,0,1,0,1};aion::Griz g;check(g.prepare(48000,s),"prepare");for(unsigned i=0;i<100;++i)(void)tick(g,.2f,-.2f);
  s.values[1]=2;check(g.set(s),"first wave edit");float previous=0;for(unsigned i=0;i<10;++i)previous=tick(g,.2f,-.2f)[0];
  s.values[1]=0;check(g.set(s),"retarget during fade");check(std::abs(tick(g,.2f,-.2f)[0]-previous)<.002,"rapid wave retarget continues from audible mixture");
  s.values[2]=0;s.values[3]=.5;s.values[5]=0;check(g.prepare(48000,s),"mode prepare");for(unsigned i=0;i<1000;++i)(void)tick(g,.2f,-.2f);
  s.values[5]=1;check(g.set(s),"first mode edit");for(unsigned i=0;i<10;++i)previous=tick(g,.2f,-.2f)[0];
  s.values[5]=2;check(g.set(s),"retarget mode during fade");check(std::abs(tick(g,.2f,-.2f)[0]-previous)<.002,"rapid mode retarget continues from audible mixture");
 }else check(false,"unknown case");
 std::cout<<"PASS Griz audit "<<test<<'\n';
}
