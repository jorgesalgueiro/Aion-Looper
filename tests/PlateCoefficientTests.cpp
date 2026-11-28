// SPDX-License-Identifier: AGPL-3.0-only
// Inspect actual audio coefficients against independent event-time envelopes;
// retain public stereo block/single-sample PCM and destructive reset checks.
#include "../source/core/PlateReverb.cpp"
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>
static bool watched=false;static unsigned heap=0;
void* operator new(std::size_t n){if(watched)++heap;if(auto p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{if(watched&&p)++heap;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}
void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}
void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
namespace aion {struct PlateCoefficientTestAccess {
 static std::array<float,10> read(const PlateReverb& p){std::array<float,10> r{};for(unsigned i=0;i<8;++i)r[i]=p.state->lines[i].gain;r[8]=p.state->dampCoef;r[9]=p.state->lowCoef;return r;}
};}
struct Envelope {
 double start=0,target=0;std::size_t origin=0,frames=1;
 double at(std::size_t n)const{return start+(target-start)*std::min(1.,double(n-origin)/double(frames));}
 void edit(double x,std::size_t n){if(x!=target){start=at(n);target=x;origin=n;}}
};
static std::array<float,10> targets(double rate,const aion::PlateSettings& s){
 constexpr std::array<float,8> ms{31.7f,37.1f,41.3f,43.7f,47.9f,53.3f,59.9f,67.1f};
 constexpr float pi=3.14159265358979323846f;std::array<float,10> result{};
 for(unsigned i=0;i<8;++i){const auto length=std::max(8u,static_cast<unsigned>(ms[i]*.001f*float(rate)));const float seconds=float(length)/float(rate);result[i]=std::min(.9995f,std::pow(10.f,-3.f*seconds/std::max(.1f,s.decay)));}
 result[8]=std::exp(-2*pi*std::min(s.damping,float(rate*.45))/float(rate));
 result[9]=std::exp(-2*pi*std::max(20.f,s.lowCut)/float(rate));return result;
}
static void run(std::string_view mode,double rate,unsigned block){
 const auto fade=static_cast<std::size_t>(std::ceil(.02*rate)),warm=static_cast<std::size_t>(rate*.15),frames=warm+4*fade+block;
 aion::PlateSettings s;s.enabled=true;s.unmask=0;s.mix=1;
 aion::PlateReverb actual,scalar;check(actual.prepare(rate,s)&&scalar.prepare(rate,s),"prepare coefficient pair");
 std::array<Envelope,10> model{};const auto initial=targets(rate,s);for(unsigned i=0;i<10;++i){model[i].start=model[i].target=initial[i];model[i].frames=fade;}
 const std::array<std::size_t,5> events{warm+17,warm+fade/3,warm+fade/2,warm+fade+3,warm+2*fade};
 std::array<float,128> l{},r{},ol{},orr{},sl{},sr{};unsigned event=0;double energy=0;
 for(std::size_t n=0;n<frames;){
  if(event<events.size()&&n==events[event]){
   if(event==4)s.mix=.7f; // Unrelated edits must not restart coefficient ramps.
   else {const unsigned choice=event==0?0:event==3?2:1;
    if(mode=="decay"||mode=="all")s.decay=std::array<float,3>{.1f,10.f,3.f}[choice];
    if(mode=="damping"||mode=="all")s.damping=std::array<float,3>{500,20000,1500}[choice];
    if(mode=="lowcut"||mode=="all")s.lowCut=std::array<float,3>{500,20,200}[choice];}
   const auto desired=targets(rate,s);for(unsigned i=0;i<10;++i)model[i].edit(desired[i],n);
   watched=true;check(actual.set(s)&&scalar.set(s),"coefficient edit accepted");
   auto bad=s;bad.damping=std::numeric_limits<float>::quiet_NaN();check(!actual.set(bad),"NaN rejected atomically");check(actual.process({},{},{},{}),"empty span does not advance coefficients");watched=false;
   check(actual.settings().decay==s.decay&&actual.settings().damping==s.damping&&actual.settings().lowCut==s.lowCut,"requested settings remain immediate");++event;
  }
  const auto next=event<events.size()?events[event]:frames;const auto count=std::min<std::size_t>({block,frames-n,next-n,(n%7)?block:1u});
  for(std::size_t i=0;i<count;++i){l[i]=float(.19*std::sin(double(n+i)*.071)+.03);r[i]=float(.13*std::cos(double(n+i)*.039)-.02);}
  watched=true;check(actual.process(std::span(l).first(count),std::span(r).first(count),std::span(ol).first(count),std::span(orr).first(count)),"coefficient block process");
  for(std::size_t i=0;i<count;++i)check(scalar.process(std::span(l).subspan(i,1),std::span(r).subspan(i,1),std::span(sl).subspan(i,1),std::span(sr).subspan(i,1)),"scalar coefficient process");watched=false;check(!heap,"zero callback coefficient heap operations");
  const auto current=aion::PlateCoefficientTestAccess::read(actual);
  for(unsigned i=0;i<10;++i){const double expected=model[i].at(n+count-1);
   if(std::abs(double(current[i])-expected)>2e-7){std::cerr<<mode<<" rate="<<rate<<" block="<<block<<" frame="<<n+count-1<<" coefficient="<<i<<" actual="<<current[i]<<" expected="<<expected<<'\n';check(false,"coefficient follows independent 20ms event-time schedule");}
   check(current[i]>=0&&current[i]<1,"feedback and one-pole coefficients remain stable");}
  for(std::size_t i=0;i<count;++i){check(std::isfinite(ol[i])&&std::isfinite(orr[i])&&ol[i]==sl[i]&&orr[i]==sr[i],"stereo block PCM equals scalar PCM exactly");energy+=std::abs(ol[i])+std::abs(orr[i]);}n+=count;
 }
 check(energy>1,"coefficient edits include nonzero stereo PCM");
 s.decay=7;s.damping=1700;s.lowCut=350;watched=true;check(actual.set(s),"new targets before reset");actual.reset();watched=false;
 check(aion::PlateCoefficientTestAccess::read(actual)==targets(rate,s),"reset latches requested coefficient targets");
 aion::PlateReverb fresh;check(fresh.prepare(rate,s),"fresh reset oracle");
 for(unsigned n=0;n<static_cast<unsigned>(rate*.12)/block+1;++n){for(unsigned i=0;i<block;++i){l[i]=float(.1*std::sin((n*block+i)*.091));r[i]=-l[i];}
  watched=true;actual.process(std::span(l).first(block),std::span(r).first(block),std::span(ol).first(block),std::span(orr).first(block));fresh.process(std::span(l).first(block),std::span(r).first(block),std::span(sl).first(block),std::span(sr).first(block));watched=false;check(ol==sl&&orr==sr&&!heap,"reset cancels coefficient ramps without old stereo audio");}
 // Dormant edits must not require audio to advance a hidden coefficient ramp.
 s.enabled=false;watched=true;check(actual.set(s),"begin bypass");watched=false;
 for(std::size_t n=0;n<fade+block;n+=block){watched=true;actual.process(std::span(l).first(block),std::span(r).first(block),std::span(ol).first(block),std::span(orr).first(block));watched=false;}
 s.decay=.2f;s.damping=19000;s.lowCut=25;watched=true;check(actual.set(s),"coefficient edits during settled bypass");actual.process(std::span(l).first(block),std::span(r).first(block),std::span(ol).first(block),std::span(orr).first(block));watched=false;
 for(unsigned i=0;i<block;++i)check(ol[i]==l[i]&&orr[i]==r[i],"dormant edits remain exact dry");
 s.enabled=true;watched=true;check(actual.set(s),"wake with latest coefficients");watched=false;
 check(aion::PlateCoefficientTestAccess::read(actual)==targets(rate,s),"wake latches the latest dormant coefficient targets");
 aion::PlateReverb wake;check(wake.prepare(rate,s),"fresh wake oracle");
 for(std::size_t n=0;n<static_cast<std::size_t>(rate*.12);n+=block){
  watched=true;actual.process(std::span(l).first(block),std::span(r).first(block),std::span(ol).first(block),std::span(orr).first(block));wake.process(std::span(l).first(block),std::span(r).first(block),std::span(sl).first(block),std::span(sr).first(block));watched=false;check(!heap,"wake and bypass have zero callback heap");
  for(unsigned i=0;i<block;++i){const double enable=std::min(1.,double(n+i)/double(fade));check(std::abs(ol[i]-(double(l[i])+(double(sl[i])-l[i])*enable))<2e-6&&std::abs(orr[i]-(double(r[i])+(double(sr[i])-r[i])*enable))<2e-6,"wake follows fresh coefficient PCM and the existing bypass envelope");}
 }
}
int main(int argc,char** argv){check(argc==3,"MODE BLOCK required");const std::string_view mode=argv[1];const unsigned block=static_cast<unsigned>(std::atoi(argv[2]));check((mode=="decay"||mode=="damping"||mode=="lowcut"||mode=="all")&&(block==64||block==128),"valid coefficient case");for(double rate:{8000.,48000.,384000.})run(mode,rate,block);std::cout<<"PASS plate coefficients "<<mode<<'/'<<block<<": event-time/stability, rapid/repeated/unrelated edits, exact scalar/stereo PCM, reset and zero callback heap\n";}
