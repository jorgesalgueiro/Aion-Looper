// SPDX-License-Identifier: AGPL-3.0-only
#include "ZigZ.h"
#include <algorithm>
#include <cmath>
#include <new>
namespace aion {
namespace {
constexpr double pi=3.14159265358979323846;
struct Ramp {
 double value=0,target=0,step=0;unsigned remaining=0;
 void reset(double x) noexcept {value=target=x;step=0;remaining=0;}
 void set(double x,unsigned frames) noexcept {if(x==target)return;target=x;remaining=std::max(1u,frames);step=(target-value)/double(remaining);}
 double next() noexcept {const double out=value;if(remaining){if(!--remaining)value=target;else value+=step;}return out;}
};
}
struct ZigZ::State {
 double sr=48000,bpm=120,phase=0;ZigZSettings settings{};
 Ramp rate,depth,enable;unsigned rampFrames=1;bool asleep=true;
 double beatSeconds() const noexcept {return bpm>0?60.0/bpm:.5;}
 void resetMod() noexcept {
  rate.reset(settings.values[0]);depth.reset(settings.values[1]);enable.reset(settings.enabled?1.:0.);
  phase=settings.values[2];asleep=!settings.enabled;
 }
 void clear() noexcept {resetMod();}
 void process(float inL,float inR,float& outL,float& outR) noexcept {
  if(!std::isfinite(inL))inL=0;
  if(!std::isfinite(inR))inR=0;
  if(asleep&&!settings.enabled){outL=inL;outR=inR;return;}
  const double amount=enable.next();const double r=rate.next(),d=depth.next();
  const double freq=1.0/(std::max(.05,r)*beatSeconds());
  phase+=freq/sr;if(phase>=1.0)phase-=std::floor(phase);
  const double tri=1.0-4.0*std::abs(phase-.5);const double pan=std::clamp(d*tri,-1.0,1.0);
  const double x=(pan+1.0)*.5,gL=std::cos(x*pi*.5)*1.4142135623730951,gR=std::sin(x*pi*.5)*1.4142135623730951;
  const double pannedL=double(inL)*gL,pannedR=double(inR)*gR;
  outL=float(double(inL)+(pannedL-double(inL))*amount);
  outR=float(double(inR)+(pannedR-double(inR))*amount);
  if(!settings.enabled&&enable.value==0)asleep=true;
 }
};
ZigZ::ZigZ() noexcept=default;ZigZ::~ZigZ()=default;
bool ZigZ::prepare(double rate,const ZigZSettings& s,const std::atomic<bool>* cancelled) noexcept {
 if(!std::isfinite(rate)||rate<8000||rate>384000||!validZigZSettings(s)||(cancelled&&cancelled->load(std::memory_order_acquire)))return false;
 try{auto next=std::make_unique<State>();next->sr=rate;next->settings=s;next->rampFrames=static_cast<unsigned>(std::ceil(.02*rate));next->clear();state=std::move(next);return true;}catch(const std::bad_alloc&){return false;}
}
bool ZigZ::set(const ZigZSettings& s) noexcept {
 if(!state||!validZigZSettings(s))return false;
 const auto previous=state->settings;state->settings=s;
 if(previous.values[0]!=s.values[0])state->rate.set(s.values[0],state->rampFrames);
 if(previous.values[1]!=s.values[1])state->depth.set(s.values[1],state->rampFrames);
 if(previous.values[2]!=s.values[2])state->phase=0; // Reference replaces the LFO at now.
 if(previous.enabled!=s.enabled){if(s.enabled&&state->asleep){state->enable.reset(0);state->asleep=false;}state->enable.set(s.enabled?1.:0.,state->rampFrames);}
 return true;
}
void ZigZ::setBpm(double bpm) noexcept {if(state&&std::isfinite(bpm)&&bpm>=10&&bpm<=999)state->bpm=bpm;}
bool ZigZ::process(std::span<const float> left,std::span<const float> right,std::span<float> outLeft,std::span<float> outRight) noexcept {
 if(left.size()!=right.size()||left.size()!=outLeft.size()||left.size()!=outRight.size())return false;
 if(!state){for(std::size_t i=0;i<left.size();++i){outLeft[i]=left[i];outRight[i]=right[i];}return true;}
 for(std::size_t i=0;i<left.size();++i){float l=0,r=0;state->process(left[i],right[i],l,r);outLeft[i]=l;outRight[i]=r;}
 return true;
}
void ZigZ::reset() noexcept {if(state)state->clear();}
const ZigZSettings& ZigZ::settings() const noexcept {static const ZigZSettings empty{};return state?state->settings:empty;}
double ZigZ::sampleRate() const noexcept {return state?state->sr:0;}
std::size_t ZigZ::preparationBytes(double rate) noexcept {return std::isfinite(rate)&&rate>=8000&&rate<=384000?sizeof(State)+1024:0;}
}
