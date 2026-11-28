// SPDX-License-Identifier: AGPL-3.0-only
#include "core/PlateReverb.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>
static bool watched=false;static unsigned heap=0;
void* operator new(std::size_t n){if(watched)++heap;if(auto p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{if(watched&&p)++heap;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}
void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}
void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
static float clean(float x){return std::isfinite(x)?std::clamp(x,-1e6f,1e6f):0.f;}
static void run(double rate,unsigned block,unsigned mode){
 const auto frames=static_cast<unsigned>(rate*.25)+block;
 std::vector<float> l(frames),r(frames),cl(frames),cr(frames),a(frames),b(frames),c(frames),d(frames);
 for(unsigned n=0;n<frames;++n){l[n]=float(.17*std::sin(double(n)*.071));r[n]=float(.11*std::cos(double(n)*.043));}
 const std::array<float,8> faults{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity(),std::numeric_limits<float>::max(),-std::numeric_limits<float>::max(),2e6f,-2e6f,0.f};
 for(unsigned i=0;i<faults.size();++i){const auto n=(i+1)*block+17;l[n]=faults[i];r[n+block-18]=faults[faults.size()-1-i];}
 for(unsigned n=0;n<frames;++n){cl[n]=clean(l[n]);cr[n]=clean(r[n]);}
 aion::PlateSettings s;s.enabled=mode==0;s.decay=10;s.damping=20000;s.lowCut=20;s.unmask=1;s.mix=.7f;
 aion::PlateReverb actual,oracle;
 if(mode!=2)check(actual.prepare(rate,s)&&oracle.prepare(rate,s),"prepare numerical pair");
 double signal=0,normalLeft=0,normalRight=0;
 for(unsigned n=0;n<frames;){
  const auto count=std::min(block,frames-n);watched=true;
  check(actual.process(std::span(l).subspan(n,count),std::span(r).subspan(n,count),std::span(a).subspan(n,count),std::span(b).subspan(n,count)),"fault-input block");
  check(oracle.process(std::span(cl).subspan(n,count),std::span(cr).subspan(n,count),std::span(c).subspan(n,count),std::span(d).subspan(n,count)),"manually sanitized oracle block");watched=false;
  for(unsigned i=n;i<n+count;++i){
   if(!std::isfinite(a[i])||!std::isfinite(b[i])){std::cerr<<"mode="<<mode<<" rate="<<rate<<" block="<<block<<" frame="<<i<<'\n';check(false,"faults must not produce nonfinite output or poison the tail");}
   check(a[i]==clean(c[i])&&b[i]==clean(d[i]),"stereo PCM matches manually sanitized input through complete recovery");
   check(std::abs(a[i])<=1e6f&&std::abs(b[i])<=1e6f,"extreme output stays bounded");signal+=std::abs(double(a[i]))+std::abs(double(b[i]));
   if(i+block>=frames){normalLeft+=std::abs(double(a[i]));normalRight+=std::abs(double(b[i]));}
  }
  check(!heap,"numerical protection has no callback heap work");n+=count;
 }
 check(signal>1,"numerical oracle contains nonzero stereo audio");
 check(normalLeft>.01&&normalRight>.01,"both channels recover ordinary audio without requiring reset");
 if(mode!=2){
  watched=true;actual.reset();oracle.reset();watched=false;
  std::array<float,128> in{},ao{},bo{},co{},do_{};double recovered=0;
  for(unsigned n=0;n<static_cast<unsigned>(rate*.2)/block+1;++n){
   for(unsigned i=0;i<block;++i)in[i]=float(.12*std::sin(double(n*block+i)*.051));watched=true;
   actual.process(std::span(in).first(block),std::span(in).first(block),std::span(ao).first(block),std::span(bo).first(block));
   oracle.process(std::span(in).first(block),std::span(in).first(block),std::span(co).first(block),std::span(do_).first(block));watched=false;
   check(ao==co&&bo==do_&&!heap,"reset after extreme input restores ordinary stereo PCM");for(unsigned i=0;i<block;++i)recovered+=std::abs(ao[i]);
  }
  check(recovered>.01,"ordinary signal recovers after reset");
 }
 // Save both inputs before either destination, including swapped exact in-place
 // output in prepared, bypassed and unprepared modes.
 aion::PlateReverb aliased,reference;if(mode!=2)check(aliased.prepare(rate,s)&&reference.prepare(rate,s),"prepare swapped pair");
 auto x=l,y=r;watched=true;
 aliased.process(x,y,y,x);reference.process(cl,cr,c,d);watched=false;
 for(unsigned n=0;n<frames;++n)check(y[n]==clean(c[n])&&x[n]==clean(d[n]),"swapped in-place PCM retains independent input channels");
 check(!heap,"swapped numerical processing has no callback heap work");
 std::cout<<"PASS plate numerical mode="<<mode<<" at "<<rate<<'/'<<block<<": finite/bounded output, exact manually sanitized stereo PCM, recovery/reset and swapped alias; zero callback heap\n";
}
int main(int argc,char** argv){check(argc==2,"BLOCK required");const auto block=static_cast<unsigned>(std::atoi(argv[1]));check(block==64||block==128,"64/128");
 for(double rate:{8000.,48000.,384000.})for(unsigned mode:{0u,1u,2u})run(rate,block,mode);
}
