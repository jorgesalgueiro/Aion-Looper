// SPDX-License-Identifier: AGPL-3.0-only
// The production tap is checked against chronological input, independently of
// ring indexing. Public PCM tests below check its connected use and lifecycle.
#include "../source/core/PlateReverb.cpp"
#include <cstdlib>
#include <iostream>
#include <limits>
static bool watched=false;static unsigned heap=0;
void* operator new(std::size_t n){if(watched)++heap;if(auto p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{if(watched&&p)++heap;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}
void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}
void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
static void chronological(double rate,unsigned block,bool fractional){
 const unsigned fade=static_cast<unsigned>(std::ceil(.02*rate));
 const double maximum=double(static_cast<unsigned>(.1*rate))-(fractional?.25:0.),quarter=fractional?maximum/4:std::floor(maximum/4);
 const unsigned start=17,frames=3*(static_cast<unsigned>(maximum)+4)+6*fade;
 std::array<std::vector<float>,2> history;
 for(unsigned c=0;c<2;++c){history[c].resize(frames);for(unsigned n=0;n<frames;++n)history[c][n]=float(int((n*(c?37:11))%997)-498)/512.f;}
 aion::PlatePredelay p;p.prepare(rate,0);
 for(unsigned base=0;base<frames;base+=block)for(unsigned n=base;n<std::min(frames,base+block);++n){
  watched=true;
  if(n==start)p.set(maximum);
  if(n==start+fade/4||n==start+fade/3)p.set(maximum/2);
  if(n==start+fade/2||n==start+fade+fade/3)p.set(quarter);
  if(n==start+fade+fade/2)p.set(0);
  if(n==start+4*fade||n==start+4*fade+fade/3)p.set(maximum);
  watched=false;
  // Explicit expected tap schedule. Intermediate rapid edits coalesce until
  // the current two-tap fade ends; repeated values cannot postpone that end.
  double a=0,b=0;unsigned origin=0;
  if(n>=start&&n<start+fade){b=maximum;origin=start;}
  else if(n>=start+fade&&n<start+2*fade){a=maximum;b=quarter;origin=start+fade;}
  else if(n>=start+2*fade&&n<start+3*fade){a=quarter;origin=start+2*fade;}
  else if(n>=start+4*fade&&n<start+5*fade){b=maximum;origin=start+4*fade;}
  else if(n>=start+5*fade)a=b=maximum;
  const double blend=a==b?0.:double(n-origin)/fade;
  watched=true;const auto actual=p.tick(history[0][n],history[1][n]);watched=false;
  for(unsigned c=0;c<2;++c){const auto tap=[&](double delay){
    const double at=double(n)-delay;const auto first=static_cast<long long>(std::floor(at));const double f=at-double(first);
    const auto sample=[&](long long i){return i<0?0.:double(history[c][static_cast<std::size_t>(i)]);};
    return f==0?sample(first):sample(first)+f*(sample(first+1)-sample(first));};
   const double expected=tap(a)+blend*(tap(b)-tap(a));
   if(std::abs(double(actual[c])-expected)>2e-6){std::cerr<<"rate="<<rate<<" block="<<block<<" frame="<<n<<" channel="<<c<<" expected="<<expected<<" actual="<<actual[c]<<'\n';check(false,"pre-delay follows independent constant-sum two-tap schedule");}
  }
  check(!heap,"pre-delay edits/reads have zero heap work");
 }
 // Reset invalidates old ring data and pending fades without scanning storage.
 p.set(maximum);(void)p.tick(1,.5f);watched=true;p.reset(quarter);watched=false;
 for(unsigned n=0;n<maximum+8;++n){watched=true;const auto out=p.tick(0,0);watched=false;check(out[0]==0&&out[1]==0&&!heap,"reset cannot revive old tap history or pending edits");}
 // Very small positive settings must not round a wrapped position to capacity.
 // Also cover half-sample and the actual float representation of the UI maximum.
 for(double delay:{double(std::numeric_limits<float>::denorm_min())*rate,.5,double(.1f)*rate}){
  watched=true;p.reset(delay);watched=false;
  for(unsigned n=0;n<static_cast<unsigned>(maximum)+8;++n){
   const auto input=[](long long i,unsigned c){return i<0?0.:double(float(int((static_cast<unsigned>(i)*(c?37:11))%997)-498)/512.f);};
   watched=true;const auto out=p.tick(static_cast<float>(input(n,0)),static_cast<float>(input(n,1)));watched=false;
   const auto first=static_cast<long long>(std::floor(delay));const double f=delay-double(first);
   for(unsigned c=0;c<2;++c){const double a=input(static_cast<long long>(n)-first,c),b=input(static_cast<long long>(n)-first-1,c);
    check(std::isfinite(out[c])&&std::abs(double(out[c])-(a+f*(b-a)))<=2e-6,"fractional endpoint/tiny tap matches chronological history");}
   check(!heap,"fractional endpoint reads have no heap work");
  }
 }
}
static void connected(double rate,unsigned block){
 aion::PlateSettings s;s.enabled=true;s.unmask=.5f;s.predelay=0;s.mix=.7f;
 aion::PlateReverb actual,single,unchanged;check(actual.prepare(rate,s)&&single.prepare(rate,s)&&unchanged.prepare(rate,s),"prepare public pre-delay pair and static oracle");
 const auto frames=static_cast<unsigned>(rate*.3);std::vector<float> l(frames),r(frames),ol(frames),orr(frames),sl(frames),sr(frames),ul(frames),ur(frames);
 for(unsigned n=0;n<frames;++n){l[n]=float(.18*std::sin(double(n)*.071));r[n]=float(.13*std::cos(double(n)*.043));}
 unsigned event=17;bool changedAudio=false;
 for(unsigned n=0;n<frames;){
  if(n==event){s.predelay=(event%3==0)?0.f:(event%3==1)?.1f:.025f;
   watched=true;check(actual.set(s)&&single.set(s),"public rapid pre-delay edit");
   auto bad=s;bad.predelay=std::numeric_limits<float>::quiet_NaN();check(!actual.set(bad),"invalid pre-delay rejected atomically");
   check(actual.process({},{},{},{}),"empty callback does not advance pre-delay fade");watched=false;event+=73;
  }
  const unsigned count=std::min({block,frames-n,event-n});watched=true;
  actual.process(std::span(l).subspan(n,count),std::span(r).subspan(n,count),std::span(ol).subspan(n,count),std::span(orr).subspan(n,count));
  unchanged.process(std::span(l).subspan(n,count),std::span(r).subspan(n,count),std::span(ul).subspan(n,count),std::span(ur).subspan(n,count));
  for(unsigned i=n;i<n+count;++i)single.process(std::span(l).subspan(i,1),std::span(r).subspan(i,1),std::span(sl).subspan(i,1),std::span(sr).subspan(i,1));
  watched=false;
  for(unsigned i=n;i<n+count;++i){check(std::isfinite(ol[i])&&std::isfinite(orr[i])&&ol[i]==sl[i]&&orr[i]==sr[i],"actual stereo PCM is block-partition invariant during rapid edits");
   changedAudio|=std::abs(ol[i]-ul[i])>1e-4f||std::abs(orr[i]-ur[i])>1e-4f;
  }
  check(!heap,"public pre-delay has zero callback heap work");n+=count;
 }
 check(changedAudio,"pre-delay edits affect actual nonzero stereo wet audio");
 // Reset while a new target is pending must agree with a fresh target graph.
 s.predelay=.075f;watched=true;check(actual.set(s),"pending reset target");actual.reset();watched=false;
 aion::PlateReverb fresh;check(fresh.prepare(rate,s),"fresh reset target");
 std::array<float,128> in{},a{},b{},c{},d{};
 for(unsigned n=0;n<static_cast<unsigned>(rate*.2)/block+1;++n){
  for(unsigned i=0;i<block;++i)in[i]=float(.2*std::sin(double(n*block+i)*.041));
  watched=true;actual.process(std::span(in).first(block),std::span(in).first(block),std::span(a).first(block),std::span(b).first(block));fresh.process(std::span(in).first(block),std::span(in).first(block),std::span(c).first(block),std::span(d).first(block));watched=false;
  check(a==c&&b==d&&!heap,"public reset latches latest pre-delay and clears pending fades");
 }
 // Settled bypass plus edits must wake with a clean latest target, not a queued
 // obsolete head. Compare against a clean graph with the same enable ramp.
 s.enabled=false;check(actual.set(s),"disable public delay");
 for(unsigned n=0;n<static_cast<unsigned>(rate*.04)/block+1;++n)actual.process(std::span(in).first(block),std::span(in).first(block),std::span(a).first(block),std::span(b).first(block));
 s.predelay=.1f;check(actual.set(s),"edit while asleep");
 aion::PlateReverb wake;check(wake.prepare(rate,s),"clean asleep oracle");s.enabled=true;
 watched=true;check(actual.set(s)&&wake.set(s),"wake latest pre-delay target");watched=false;
 for(unsigned n=0;n<static_cast<unsigned>(rate*.2)/block+1;++n){
  watched=true;actual.process(std::span(in).first(block),std::span(in).first(block),std::span(a).first(block),std::span(b).first(block));wake.process(std::span(in).first(block),std::span(in).first(block),std::span(c).first(block),std::span(d).first(block));watched=false;
  check(a==c&&b==d&&!heap,"wake uses latest pre-delay without resurrecting history");
 }
}
int main(int argc,char** argv){check(argc==2,"BLOCK required");const auto block=static_cast<unsigned>(std::atoi(argv[1]));check(block==64||block==128,"64/128");
 for(double rate:{8000.,48000.,384000.}){chronological(rate,block,false);chronological(rate,block,true);connected(rate,block);}
 std::cout<<"PASS plate pre-delay "<<block<<": chronological stereo tap oracle, rapid/repeated/coalesced edits, wraps, reset/bypass/wake and exact public block partition PCM at 8/48/384 kHz; zero callback heap\n";
}
