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
 double sr=48000,phase=0,currentMod=0,transition=1;int previousWave=1,previousMode=0;GrizSettings settings{};Ramp rate,depth,bias,drive,makeup,slew,mix,enable;unsigned rampFrames=1;bool asleep=true;
 struct Filter{double lp=0,bp=0;};
 std::array<Filter,2> filters{};
 void clear(){rate.reset(settings.values[0]);depth.reset(settings.values[2]);bias.reset(settings.values[3]);drive.reset(settings.values[4]);makeup.reset(settings.values[6]);slew.reset(settings.values[7]);mix.reset(settings.values[8]);enable.reset(settings.enabled?1.:0.);phase=0;currentMod=0;filters={};asleep=!settings.enabled;previousWave=static_cast<int>(settings.values[1]);previousMode=static_cast<int>(settings.values[5]);transition=1;}
 void process(float inL,float inR,float& outL,float& outR){
  if(!std::isfinite(inL))inL=0;
  if(!std::isfinite(inR))inR=0;
  if(asleep&&!settings.enabled){outL=inL;outR=inR;return;}
  const double amt=enable.next(),r=rate.next(),d=depth.next(),b=bias.next(),dr=drive.next(),mk=makeup.next(),sl=std::min(1.0,slew.next()),mx=mix.next();
  phase+=r/sr;if(phase>=1)phase-=std::floor(phase);
  if(transition<1)transition=std::min(1.0,transition+1.0/rampFrames);
  const auto waveAt=[](int w,double ph){switch(w){case 0:return 2*std::abs(2*ph-1)-1;case 1:return 1-2*ph;case 2:return 2*ph-1;default:return ph<.5?1.0:-1.0;}};
  const int wave=static_cast<int>(settings.values[1]);double lfo=waveAt(wave,phase);if(transition<1)lfo=waveAt(previousWave,phase)+(lfo-waveAt(previousWave,phase))*transition;
  double target=b+d*lfo*.5;target=std::clamp(target,0.0,1.0);
  const double alpha=1-sl*.999;currentMod+=(target-currentMod)*alpha;if(!std::isfinite(currentMod))currentMod=0;
  const double cutoff=100+currentMod*7900,fc=std::min(1.99,2*std::sin(cutoff*pi/sr));
  const double q=2+dr*.1;const int mode=static_cast<int>(settings.values[5]);
  const float dryL=inL,dryR=inR;float wetL=0,wetR=0;
  const auto modeValue=[](int m,double distorted,double mod,double lp,double bp){return m==0?distorted*mod:(m==1?lp:bp);};
  for(int ch=0;ch<2;++ch){const double x=ch?inR:inL;const double tx=x*dr,tx2=tx*tx;const double distorted=tx*(27+tx2)/(27+9*tx2);
   auto& st=filters[static_cast<std::size_t>(ch)];const double hp=distorted-st.lp-(1.0/q)*st.bp;st.bp+=fc*hp;st.lp+=fc*st.bp;
   if(std::abs(st.lp)<1e-9||!std::isfinite(st.lp))st.lp=0;
   if(std::abs(st.bp)<1e-9||!std::isfinite(st.bp))st.bp=0;
   double y=modeValue(mode,distorted,currentMod,st.lp,st.bp);
   if(transition<1){const double old=modeValue(previousMode,distorted,currentMod,st.lp,st.bp);y=old+(y-old)*transition;}
   y*=mk;y=std::isfinite(y)?y:0;if(ch)wetR=float(y);else wetL=float(y);
  }
  const float outDL=float(dryL*(1-mx)+wetL*mx),outDR=float(dryR*(1-mx)+wetR*mx);
  outL=float(double(inL)+(outDL-inL)*amt);outR=float(double(inR)+(outDR-inR)*amt);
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
 if(old.values[1]!=s.values[1]||old.values[5]!=s.values[5]){state->previousWave=static_cast<int>(old.values[1]);state->previousMode=static_cast<int>(old.values[5]);state->transition=0;}
 return true;
}
bool Griz::process(std::span<const float> left,std::span<const float> right,std::span<float> outLeft,std::span<float> outRight) noexcept{
 if(left.size()!=right.size()||left.size()!=outLeft.size()||left.size()!=outRight.size())return false;
 if(!state){for(std::size_t i=0;i<left.size();++i){outLeft[i]=left[i];outRight[i]=right[i];}return true;}
 for(std::size_t i=0;i<left.size();++i){float l=0,r=0;state->process(left[i],right[i],l,r);outLeft[i]=l;outRight[i]=r;}return true;
}
void Griz::reset() noexcept{if(state)state->clear();}
const GrizSettings& Griz::settings()const noexcept{static const GrizSettings empty{};return state?state->settings:empty;}
double Griz::sampleRate()const noexcept{return state?state->sr:0;}
std::size_t Griz::preparationBytes(double rate)noexcept{return std::isfinite(rate)&&rate>=8000&&rate<=384000?sizeof(State)+1024:0;}
}
