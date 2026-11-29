// SPDX-License-Identifier: AGPL-3.0-only
#include "Griz.h"
#include <algorithm>
#include <cmath>
#include <new>
namespace aion {
namespace {
constexpr double pi=3.14159265358979323846;
struct Ramp{double value=0,target=0,step=0;unsigned remaining=0;void reset(double x)noexcept{value=target=x;step=0;remaining=0;}void set(double x,unsigned n)noexcept{if(x==target)return;target=x;remaining=std::max(1u,n);step=(target-value)/remaining;}double next()noexcept{const double o=value;if(remaining){if(!--remaining)value=target;else value+=step;}return o;}};
}
struct Griz::State{
 double sr=48000,phase=0,currentMod=0,lastCutoff=-1,filterCoefficient=0;GrizSettings settings{};Ramp rate,depth,bias,drive,makeup,slew,mix,enable;unsigned rampFrames=1;bool asleep=true;
 std::array<Ramp,4> waves{};std::array<Ramp,3> modes{};
 struct Filter{double lp=0,bp=0;};
 std::array<Filter,2> filters{};
 void clear(){rate.reset(settings.values[0]);depth.reset(settings.values[2]);bias.reset(settings.values[3]);drive.reset(settings.values[4]);makeup.reset(settings.values[6]);slew.reset(settings.values[7]);mix.reset(settings.values[8]);enable.reset(settings.enabled?1.:0.);phase=0;currentMod=0;filters={};asleep=!settings.enabled;lastCutoff=-1;
  for(unsigned i=0;i<waves.size();++i)waves[i].reset(i==static_cast<unsigned>(settings.values[1])?1:0);
  for(unsigned i=0;i<modes.size();++i)modes[i].reset(i==static_cast<unsigned>(settings.values[5])?1:0);
 }
 void process(float inL,float inR,float& outL,float& outR){
  if(!std::isfinite(inL))inL=0;
  if(!std::isfinite(inR))inR=0;
  inL=std::clamp(inL,-1e6f,1e6f);inR=std::clamp(inR,-1e6f,1e6f);
  if(asleep&&!settings.enabled){outL=inL;outR=inR;return;}
  const double amt=enable.next(),r=rate.next(),d=depth.next(),b=bias.next(),dr=drive.next(),mk=makeup.next(),sl=std::min(1.0,slew.next()),mx=mix.next();
  phase+=r/sr;if(phase>=1)phase-=std::floor(phase);
  const auto waveAt=[](int w,double ph){switch(w){case 0:return 2*std::abs(2*ph-1)-1;case 1:return 1-2*ph;case 2:return 2*ph-1;default:return ph<.5?1.0:-1.0;}};
  double lfo=0;for(unsigned i=0;i<waves.size();++i)lfo+=waves[i].next()*waveAt(static_cast<int>(i),phase);
  double target=b+d*lfo*.5;target=std::clamp(target,0.0,1.0);
  const double alpha=1-sl*.999;currentMod+=(target-currentMod)*alpha;if(!std::isfinite(currentMod))currentMod=0;
  // The reference Chamberlin update is stable only below a damping-dependent
  // coefficient bound. f <= 2*sin(pi*.2) stays below that bound for Q=2.1..7,
  // and prevents cutoff foldback at low rates. At >=40 kHz retain its equation.
  const double cutoff=std::min(100+currentMod*7900,.2*sr);
  if(cutoff!=lastCutoff){lastCutoff=cutoff;filterCoefficient=2*std::sin(cutoff*pi/sr);}
  const double fc=filterCoefficient,q=2+dr*.1;
  std::array<double,3> modeWeights{};for(unsigned i=0;i<modes.size();++i)modeWeights[i]=modes[i].next();
  double wetL=0,wetR=0;
  for(int ch=0;ch<2;++ch){const double x=ch?inR:inL;const double tx=x*dr,tx2=tx*tx;const double distorted=tx*(27+tx2)/(27+9*tx2);
   auto& st=filters[static_cast<std::size_t>(ch)];const double hp=distorted-st.lp-(1.0/q)*st.bp;st.bp+=fc*hp;st.lp+=fc*st.bp;
   if(!std::isfinite(st.lp)||!std::isfinite(st.bp)||std::abs(st.lp)>1e9||std::abs(st.bp)>1e9)st={};
   if(std::abs(st.lp)<1e-9)st.lp=0;
   if(std::abs(st.bp)<1e-9)st.bp=0;
   const double y=(modeWeights[0]*distorted*currentMod+modeWeights[1]*st.lp+modeWeights[2]*st.bp)*mk;
   if(ch)wetR=y;else wetL=y;
  }
  const auto output=[&](double dry,double wet){const double value=dry+((dry*(1-mx)+wet*mx)-dry)*amt;return static_cast<float>(std::isfinite(value)?std::clamp(value,-1e6,1e6):0);};
  outL=output(inL,wetL);outR=output(inR,wetR);
  if(!settings.enabled&&enable.value==0)asleep=true;
 }
};
Griz::Griz() noexcept=default;Griz::~Griz()=default;
bool Griz::prepare(double rate,const GrizSettings& s,const std::atomic<bool>* cancelled) noexcept{
 if(!std::isfinite(rate)||rate<8000||rate>384000||!validGrizSettings(s)||(cancelled&&cancelled->load(std::memory_order_acquire)))return false;
 try{auto next=std::make_unique<State>();next->sr=rate;next->settings=s;next->rampFrames=static_cast<unsigned>(std::ceil(.02*rate));next->clear();state=std::move(next);return true;}catch(const std::bad_alloc&){return false;}
}
bool Griz::set(const GrizSettings& s) noexcept{
 if(!state||!validGrizSettings(s))return false;
 const auto old=state->settings;state->settings=s;
 auto ramp=[&](Ramp& r,double value){if(value!=r.target)r.set(value,state->rampFrames);};
 ramp(state->rate,s.values[0]);ramp(state->depth,s.values[2]);ramp(state->bias,s.values[3]);ramp(state->drive,s.values[4]);ramp(state->makeup,s.values[6]);ramp(state->slew,s.values[7]);ramp(state->mix,s.values[8]);
 if(old.enabled!=s.enabled){if(s.enabled&&state->asleep){state->enable.reset(0);state->asleep=false;}ramp(state->enable,s.enabled?1.:0.);}
 if(old.values[1]!=s.values[1])for(unsigned i=0;i<state->waves.size();++i)ramp(state->waves[i],i==static_cast<unsigned>(s.values[1])?1:0);
 if(old.values[5]!=s.values[5])for(unsigned i=0;i<state->modes.size();++i)ramp(state->modes[i],i==static_cast<unsigned>(s.values[5])?1:0);
 return true;
}
bool Griz::process(std::span<const float> left,std::span<const float> right,std::span<float> outLeft,std::span<float> outRight) noexcept{
 if(left.size()!=right.size()||left.size()!=outLeft.size()||left.size()!=outRight.size())return false;
 if(!state){for(std::size_t i=0;i<left.size();++i){const float l=left[i],r=right[i];outLeft[i]=l;outRight[i]=r;}return true;}
 for(std::size_t i=0;i<left.size();++i){float l=0,r=0;state->process(left[i],right[i],l,r);outLeft[i]=l;outRight[i]=r;}return true;
}
void Griz::reset() noexcept{if(state)state->clear();}
const GrizSettings& Griz::settings()const noexcept{static const GrizSettings empty{};return state?state->settings:empty;}
double Griz::sampleRate()const noexcept{return state?state->sr:0;}
std::size_t Griz::preparationBytes(double rate)noexcept{return std::isfinite(rate)&&rate>=8000&&rate<=384000?sizeof(State)+1024:0;}
}
