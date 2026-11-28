// SPDX-License-Identifier: AGPL-3.0-only
#include "PlateReverb.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <new>
#include <vector>
namespace aion {
namespace {
constexpr float pi=3.14159265358979323846f;
constexpr unsigned bandCount=8;
constexpr std::array<float,bandCount> bandHz{125,250,500,1000,2000,4000,8000,12000};
constexpr std::array<float,8> lineMs{31.7f,37.1f,41.3f,43.7f,47.9f,53.3f,59.9f,67.1f};
constexpr std::array<float,2> diffuseMs{4.7f,12.7f};
constexpr float modulationSeconds=.0002f;
// Match the sibling convolution processor's numerical guard, far above normal
// audio levels. Sanitize before stateful filters, not only at the final output.
float cleanAudio(float x) noexcept {return std::isfinite(x)?std::clamp(x,-1e6f,1e6f):0.f;}
unsigned tankFrames(unsigned length,double rate) noexcept {
 // The interpolated tap must retain the oldest positive modulation excursion.
 // Two interpolation guards alone let that delay wrap into recent history.
 return length+static_cast<unsigned>(std::ceil(modulationSeconds*float(rate)))+2;
}
float fractionalTap(std::span<const float> data,unsigned pos,unsigned valid,double delay) noexcept {
 // Both pos and the prepared delay are below capacity: at most one wrap.
 // Split integer age/fraction before wrapping. Adding a tiny negative tap to
 // capacity can round to capacity itself, producing an invalid array index.
 const auto age=static_cast<unsigned>(delay),capacity=static_cast<unsigned>(data.size());
 const auto at=pos>=age?pos-age:pos+capacity-age,older=at?at-1:capacity-1;
 const double a=at<valid?data[at]:0.,b=older<valid?data[older]:0.;
 return static_cast<float>(a+(delay-double(age))*(b-a));
}
struct Biquad {
 float b0=1,b1=0,b2=0,a1=0,a2=0,z1=0,z2=0;
 float process(float x) noexcept {const float y=b0*x+z1;z1=b1*x-a1*y+z2;z2=b2*x-a2*y;return y;}
 void clear() noexcept {z1=z2=0;}
 void bandpass(float f,float sr) noexcept {const float w=2*pi*f/sr,alpha=std::sin(w)/(2*1.4f),a0=1+alpha;
  b0=alpha/a0;b1=0;b2=-alpha/a0;a1=-2*std::cos(w)/a0;a2=(1-alpha)/a0;}
};
struct Peak {
 float b0=1,b1=0,b2=0,a1=0,a2=0;
 std::array<float,2> z1{},z2{};
 float cosw=0,alpha=0;bool active=false;
 float process(float x,unsigned channel) noexcept {const float y=b0*x+z1[channel];z1[channel]=b1*x-a1*y+z2[channel];z2[channel]=b2*x-a2*y;return y;}
 void clear() noexcept {z1={};z2={};}
 void identity() noexcept {clear();b0=1;b1=b2=a1=a2=0;}
 void setup(float f,float sr,float q) noexcept {const float w=2*pi*f/sr;cosw=std::cos(w);alpha=std::sin(w)/(2*q);active=f<sr*.45f;}
 void gainDb(float db) noexcept {if(!active){b0=1;b1=b2=a1=a2=0;return;}const float A=std::pow(10.f,db/40.f),a0=1+alpha/A;
  b0=(1+alpha*A)/a0;b1=-2*cosw/a0;b2=(1-alpha*A)/a0;a1=-2*cosw/a0;a2=(1-alpha/A)/a0;}
};
struct OnePole {float z=0,prevIn=0,prevOut=0;float lp(float x,float a) noexcept {z=a*z+(1-a)*x;return z;}float hp(float x,float a) noexcept {const float y=a*(prevOut+x-prevIn);prevIn=x;prevOut=y;return y;}};
struct LinearRamp {
 double value=0,target=0,step=0;unsigned remaining=0;
 void reset(double x) noexcept {value=target=x;step=0;remaining=0;}
 void set(double x,unsigned frames) noexcept {
  if(x==target)return; // Repeated MIDI values must not postpone completion.
  target=x;remaining=frames;step=(target-value)/double(frames);
 }
 double next() noexcept {
  const double result=value;
  if(remaining){if(!--remaining)value=target;else value+=step;}
  return result;
 }
};
struct PlatePredelay {
 std::array<std::vector<float>,2> data;
 unsigned write=0,valid=0,remaining=0,fadeFrames=1;
 double wanted=0,current=0,next=0;
 void reset(double delay) noexcept {write=valid=remaining=0;current=next=wanted=delay;}
 void prepare(double rate,double delay) {
  const auto frames=static_cast<std::size_t>(.1*rate)+4;
  for(auto& channel:data)channel.assign(frames,0.f);
  fadeFrames=static_cast<unsigned>(std::ceil(.02*rate));
  reset(delay);
 }
 // Keep only the latest intent during a fade. Complete its two fixed taps
 // before starting the next fade; no growing queue, moving tap or pitch bend.
 void set(double delay) noexcept {wanted=delay;}
 std::array<float,2> tick(float l,float r) noexcept {
  data[0][write]=l;data[1][write]=r;if(valid<data[0].size())++valid;
  if(!remaining&&current!=wanted){next=wanted;remaining=fadeFrames;}
  const auto read=[&](unsigned channel,double delay){return fractionalTap(data[channel],write,valid,delay);};
  const double blend=remaining?1.-double(remaining)/fadeFrames:0.;
  std::array<float,2> result{};
  for(unsigned c=0;c<2;++c){const double a=read(c,current);result[c]=remaining?static_cast<float>(a+blend*(double(read(c,next))-a)):static_cast<float>(a);}
  if(remaining&&!--remaining)current=next;
  if(++write==data[0].size())write=0;
  return result;
 }
};
}
struct PlateReverb::State {
 double sr=48000;PlateSettings settings{};
 struct Line {std::vector<float> data;unsigned pos=0,len=1,valid=0;float gain=0;LinearRamp feedback;OnePole damp,low;};
 std::array<Line,8> lines;
 std::array<std::array<std::vector<float>,2>,2> diffusion; // [channel][stage]
 std::array<std::array<unsigned,2>,2> diffusionPos{};
 std::array<std::array<unsigned,2>,2> diffusionValid{};
 PlatePredelay predelay;
 std::array<Peak,bandCount> peaks;
 std::array<Biquad,bandCount> analysis;
 std::array<float,bandCount> env{};
 std::array<bool,bandCount> bandActive{};
 float dampCoef=.5f,lowCoef=.1f,attCoef=.9f,relCoef=.999f;
 LinearRamp damping,lowCut;
 LinearRamp mix,enable,unmask;unsigned rampFrames=1;bool asleep=true,carverActive=false;
 double predelaySamples=0;unsigned unmaskCounter=0;float modPhase=0;
 void setCoefficients(const PlateSettings* previous=nullptr) noexcept {
  // Derive finite, stable targets only at accepted control edits. The render
  // path interpolates coefficients; no powers/trigonometry per ramp sample.
  if(!previous||previous->decay!=settings.decay)for(auto& l:lines){const float sec=float(l.len)/float(sr);
   const float target=std::min(.9995f,std::pow(10.f,-3.f*sec/std::max(.1f,settings.decay)));
   if(previous)l.feedback.set(target,rampFrames);else {l.feedback.reset(target);l.gain=target;}}
  if(!previous||previous->damping!=settings.damping){const float target=std::exp(-2*pi*std::min(settings.damping,float(sr*.45))/float(sr));
   if(previous)damping.set(target,rampFrames);else {damping.reset(target);dampCoef=target;}}
  if(!previous||previous->lowCut!=settings.lowCut){const float target=std::exp(-2*pi*std::max(20.f,settings.lowCut)/float(sr));
   if(previous)lowCut.set(target,rampFrames);else {lowCut.reset(target);lowCoef=target;}}
  if(!previous||previous->predelay!=settings.predelay)predelaySamples=double(settings.predelay)*sr;
  if(!previous){
   attCoef=std::exp(-1.f/(.002f*float(sr)));relCoef=std::exp(-1.f/(.15f*float(sr)));
   for(unsigned b=0;b<bandCount;++b){bandActive[b]=bandHz[b]<float(sr)*.45f;peaks[b].setup(bandHz[b],float(sr),1.2f);
    if(bandActive[b])analysis[b].bandpass(bandHz[b],float(sr));else analysis[b]={};}
  }
 }
 void clear() noexcept {
  // Sequential writes make [0,valid) the complete readable prefix after a
  // reset. Old samples remain inaccessible without scanning any delay memory.
  for(auto& l:lines){l.pos=l.valid=0;l.damp={};l.low={};l.feedback.reset(l.feedback.target);l.gain=static_cast<float>(l.feedback.value);}
  damping.reset(damping.target);lowCut.reset(lowCut.target);dampCoef=static_cast<float>(damping.value);lowCoef=static_cast<float>(lowCut.value);
  diffusionPos={};diffusionValid={};predelay.reset(predelaySamples);
  for(auto& p:peaks)p.identity();
  for(auto& a:analysis)a.clear();
  env={};unmaskCounter=0;modPhase=0;
  unmask.reset(settings.unmask);carverActive=settings.unmask>0.f;
  mix.reset(settings.mix);enable.reset(settings.enabled?1.:0.);asleep=!settings.enabled;
 }
 float readLine(unsigned i,float modSamples) noexcept {
  const auto& l=lines[i];return fractionalTap(l.data,l.pos,l.valid,float(l.len)+modSamples);
 }
 void writeLine(unsigned i,float x) noexcept {auto& l=lines[i];l.data[l.pos]=std::isfinite(x)?x:0.f;l.pos=(l.pos+1)%l.data.size();if(l.valid<l.data.size())++l.valid;}
 float allpass(unsigned channel,unsigned stage,float x) noexcept {
  auto& d=diffusion[channel][stage];auto& p=diffusionPos[channel][stage];const auto len=static_cast<unsigned>(d.size());
  auto& valid=diffusionValid[channel][stage];const float y=-.6f*x+(p<valid?d[p]:0.f);d[p]=x+.6f*y;p=(p+1)%len;if(valid<len)++valid;return y;
 }
 void prepare(double rate) {
  sr=rate;rampFrames=static_cast<unsigned>(std::ceil(.02*sr));
  for(unsigned i=0;i<8;++i){const auto n=std::max(8u,static_cast<unsigned>(lineMs[i]*.001f*float(sr)));lines[i].data.assign(tankFrames(n,sr),0.f);lines[i].pos=0;lines[i].len=n;}
  for(unsigned c=0;c<2;++c)for(unsigned s=0;s<2;++s){const auto n=std::max(4u,static_cast<unsigned>(diffuseMs[s]*.001f*float(sr)));diffusion[c][s].assign(n,0.f);}
  predelay.prepare(sr,0);
  setCoefficients();clear();
 }
 void process(float inL,float inR,float& outL,float& outR) noexcept {
  if(asleep){outL=inL;outR=inR;return;}
  const float dryL=inL,dryR=inR;
  // Dry analysis for the carver (mono sum, pre-reverb).
  const float dryM=(inL+inR)*.5f;
  const double unmaskNow=unmask.next();
  const bool carver=unmaskNow>0.||unmask.remaining||settings.unmask>0.f;
  if(carver){for(unsigned b=0;b<bandCount;++b)if(bandActive[b]){const float v=std::abs(analysis[b].process(dryM));env[b]=v>env[b]?attCoef*env[b]+(1-attCoef)*v:relCoef*env[b]+(1-relCoef)*v;}}
  else if(carverActive){for(auto& p:peaks)p.identity();for(auto& a:analysis)a.clear();env={};unmaskCounter=0;}
  // Input diffusion then pre-delay.
  float xL=allpass(0,0,inL),xR=allpass(1,0,inR);xL=allpass(0,1,xL);xR=allpass(1,1,xR);
  predelay.set(predelaySamples);const auto delayed=predelay.tick(xL,xR);
  const float pL=delayed[0],pR=delayed[1];
  // Tank.
  dampCoef=static_cast<float>(damping.next());lowCoef=static_cast<float>(lowCut.next());
  for(auto& line:lines)line.gain=static_cast<float>(line.feedback.next());
  modPhase+=2*pi*.7f/float(sr);if(modPhase>2*pi)modPhase-=2*pi;
  const float mod=std::sin(modPhase)*modulationSeconds*float(sr);
  std::array<float,8> r{};
  for(unsigned i=0;i<8;++i){const float v=readLine(i,i<4?mod:-mod);r[i]=lines[i].low.hp(lines[i].damp.lp(v,dampCoef),lowCoef);}
  float sum=0;
 for(float v:r)sum+=v;
  const float inv=.25f;
  static constexpr std::array<float,8> signL{1,-1,1,-1,1,-1,1,-1};
  for(unsigned i=0;i<8;++i){const float y=r[i]-inv*sum;const float inject=(i%2?pR:pL)*(signL[i]>0?1.f:-1.f);
   writeLine(i,inject+lines[i].gain*y);}
  // Wet stereo from the two halves.
  float wetL=(r[0]-r[1]+r[2]-r[3])*.25f,wetR=(r[4]-r[5]+r[6]-r[7])*.25f;
  if(carver){if(++unmaskCounter>=32){unmaskCounter=0;
    for(unsigned b=0;b<bandCount;++b){const float db=env[b]>1e-9f?20*std::log10(env[b]):-120.f;
     const float n=std::clamp((db+50.f)/35.f,0.f,1.f);peaks[b].gainDb(-12.f*static_cast<float>(unmaskNow)*n);}}
    for(unsigned b=0;b<bandCount;++b){wetL=peaks[b].process(wetL,0);wetR=peaks[b].process(wetR,1);}}
  carverActive=carver;
  const double blend=mix.next(),amount=enable.next();
  const double effectL=double(dryL)+(double(wetL)-double(dryL))*blend;
  const double effectR=double(dryR)+(double(wetR)-double(dryR))*blend;
  outL=static_cast<float>(double(dryL)+(effectL-double(dryL))*amount);
  outR=static_cast<float>(double(dryR)+(effectR-double(dryR))*amount);
  // Retire history only after the bypass ramp. A quick reversal keeps the
  // current tail/envelope; waking from settled bypass starts a clean tank.
  if(!settings.enabled&&!enable.remaining)clear();
 }
};
bool validPlateSettings(const PlateSettings& s) noexcept {
 return s.decay>=.1f&&s.decay<=10.f&&s.damping>=500.f&&s.damping<=20000.f&&s.lowCut>=20.f&&s.lowCut<=500.f&&
        s.predelay>=0.f&&s.predelay<=.1f&&s.mix>=0.f&&s.mix<=1.f&&s.unmask>=0.f&&s.unmask<=1.f;
}
PlateReverb::PlateReverb() noexcept=default;
PlateReverb::~PlateReverb()=default;
bool PlateReverb::prepare(double sampleRate,const PlateSettings& s,const std::atomic<bool>* cancelled) noexcept {
 if(!std::isfinite(sampleRate)||sampleRate<8000||sampleRate>384000||!validPlateSettings(s)||(cancelled&&cancelled->load(std::memory_order_acquire)))return false;
 try{auto next=std::make_unique<State>();next->settings=s;next->prepare(sampleRate);
  if(cancelled&&cancelled->load(std::memory_order_acquire))return false;
  state=std::move(next);return true;}catch(const std::bad_alloc&){return false;}
}
bool PlateReverb::set(const PlateSettings& s) noexcept {
 if(!state||!validPlateSettings(s))return false;
 const auto previous=state->settings;state->settings=s;state->setCoefficients(&previous);
 if(state->asleep&&s.enabled){state->clear();state->enable.reset(0);state->asleep=false;}
 state->mix.set(s.mix,state->rampFrames);state->enable.set(s.enabled?1.:0.,state->rampFrames);
 if(previous.unmask!=s.unmask)state->unmask.set(s.unmask,state->rampFrames);
 return true;
}
bool PlateReverb::process(std::span<const float> left,std::span<const float> right,std::span<float> outLeft,std::span<float> outRight) noexcept {
 if(left.size()!=right.size()||left.size()!=outLeft.size()||left.size()!=outRight.size())return false;
 for(size_t i=0;i<left.size();++i){
  // Capture BOTH channels before either write, including swapped in-place dry
  // paths. A malformed sample must not poison diffusion/analysis/tank history.
  const float inL=cleanAudio(left[i]),inR=cleanAudio(right[i]);float l=inL,r=inR;
  if(state)state->process(inL,inR,l,r);
  outLeft[i]=cleanAudio(l);outRight[i]=cleanAudio(r);
 }
 return true;
}
void PlateReverb::reset() noexcept {if(state)state->clear();}
const PlateSettings& PlateReverb::settings() const noexcept {static const PlateSettings empty{};return state?state->settings:empty;}
double PlateReverb::sampleRate() const noexcept {return state?state->sr:0;}
std::size_t PlateReverb::preparationBytes(double sampleRate,const PlateSettings&) noexcept {
 if(!std::isfinite(sampleRate)||sampleRate<8000||sampleRate>384000)return 0;
 size_t frames=0;
 for(float ms:lineMs)frames+=tankFrames(std::max(8u,static_cast<unsigned>(ms*.001f*float(sampleRate))),sampleRate);
 for(float ms:diffuseMs)frames+=2*(static_cast<size_t>(ms*.001*sampleRate)+4);
 frames+=static_cast<size_t>(.1*sampleRate+4)*2;
 return frames*sizeof(float)+sizeof(State)+1024;
}
}
