// SPDX-License-Identifier: AGPL-3.0-only
#include "core/Engine.h"
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <iomanip>
#include <string_view>
#include <new>
#include <thread>
#include <chrono>
#include <vector>
static thread_local bool watch=false;
static unsigned operations=0;
void* operator new(std::size_t n){if(watch)++operations;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{if(watch)++operations;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}
void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}
void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
static void check(bool b,std::string_view m){if(!b){std::cerr<<m<<'\n';std::exit(1);}}
// Owner-approved extension: original effect controls store values but skip their
// running graph in these states. Keep this separate from the unchanged-JS oracle.
static void liveStateControls(unsigned block,aion::LoopAction action){
    using namespace aion;
    auto dry=std::make_unique<Engine>(),wet=std::make_unique<Engine>();
    for(auto* e:{dry.get(),wet.get()}){
        e->prepare(48000,65536);e->setMonitoring(false);
        check(e->enqueue({0,1})&&e->enqueueLoop({LoopAction::record,0,1,e->generation()}),"live compressor seed record");
    }
    std::array<float,128> dl{},dr{},wl{},wr{};float* d[]{dl.data(),dr.data()},* w[]{wl.data(),wr.data()};
    std::uint64_t frame=0;
    std::array<std::array<float,1024>,2> recent{};unsigned recentWrite=0,recentCount=0;
    auto primeOracle=[&](Compressor& c){if(recentCount)c.primeDelay(recent[0].data(),recent[1].data(),recentWrite,recentCount);};
    auto render=[&](bool input){
        for(unsigned i=0;i<block;++i){dl[i]=wl[i]=input?static_cast<float>(.13*std::sin((frame+i)*.073)):0;dr[i]=wr[i]=input?static_cast<float>(.13*std::sin((frame+i)*.073)):0;}
        watch=true;dry->process(d,2,block,{},true);wet->process(w,2,block,{},true);watch=false;frame+=block;
        constexpr float centre=.7071067811865475f;
        for(unsigned i=0;i<block;++i){const float v=dl[i]/centre;recent[0][recentWrite]=v;recent[1][recentWrite]=v;recentWrite=(recentWrite+1)&1023u;if(recentCount<1024u)++recentCount;}
        const auto a=dry->inspectAudioThread().track,b=wet->inspectAudioThread().track;
        check(a.state==b.state&&a.position==b.position&&a.length==b.length&&a.undoCount==b.undoCount&&a.redoCount==b.redoCount&&a.scheduledFrame==b.scheduledFrame&&a.sourceRevision==b.sourceRevision,
              "live compressor must not alter transport, history, capture length, source or STOP timing");
    };
    auto paired=[&](LoopAction op,unsigned request){for(auto* e:{dry.get(),wet.get()}){LoopCommand command{op,0,request,e->generation()};command.value=1;check(e->enqueueLoop(command),"live compressor paired action");}};
    for(unsigned n=0;n<4096/block;++n)render(true);
    paired(LoopAction::finish,2);render(false);paired(LoopAction::play,3);
    for(unsigned n=0;n<1024/block;++n)render(false);
    if(action==LoopAction::stop){
        SyncSettings sync;sync.mode=SyncMode::fixed;sync.bpm=120;sync.bars=1;
        for(auto* e:{dry.get(),wet.get()})e->configureSync(sync);
    }
    paired(action,4);
    CompressorSettings settings{compressorPresetValues(8),true,8};
    LoopCommand eq{LoopAction::compressor,0,5,wet->generation()};eq.compressor=settings;eq.compressorImmediate=true;
    check(wet->enqueueLoop(eq),"live compressor enabled in special state");
    const auto origin=frame;Compressor oracle,frozen;
    check(oracle.prepare(48000,settings.values,origin)&&frozen.prepare(48000,settings.values,origin),"live compressor independent render oracles");
    primeOracle(oracle);primeOracle(frozen);
    const auto expected=action==LoopAction::overdub?LoopState::overdubbing:action==LoopAction::substitute?LoopState::substituting:action==LoopAction::multiply?LoopState::multiplying:LoopState::stopping;
    double error=0,changed=0;std::uint64_t deadline=0;
    for(unsigned offset=0;offset<2304;offset+=block){
        if(offset==256){settings.preset=0;settings.values[0]=-36;settings.values[5]=6;eq.compressor=settings;eq.compressorMask=(1u<<0)|(1u<<5);eq.requestId=6;check(wet->enqueueLoop(eq)&&oracle.setTarget(0,-36)&&oracle.setTarget(5,6),"live XY controls");}
        if(offset==1024||offset==1280){settings.enabled=offset==1280;eq.compressor=settings;eq.compressorMask=0;eq.requestId=offset;check(wet->enqueueLoop(eq),"live bypass/re-enable");if(settings.enabled){check(oracle.prepare(48000,settings.values,frame),"live re-enable uses current global clock");primeOracle(oracle);}}
        if(offset==1536){settings.values=compressorPresetValues(10);settings.preset=10;eq.compressor=settings;eq.compressorMask=compressorAllParameters;eq.requestId=1536;check(wet->enqueueLoop(eq)&&oracle.setTargets(settings.values),"live original preset");}
        render(action!=LoopAction::stop);
        const auto actual=wet->inspectAudioThread().track;
        check(actual.state==expected&&actual.compressor==settings,"actual audio-owned state and live compressor targets acknowledged");
        if(action==LoopAction::stop){if(!deadline)deadline=actual.scheduledFrame;check(deadline>frame&&actual.scheduledFrame==deadline,"compressor retains pending STOP deadline");}
        std::array<float,128> ol{},orr{},fl{},fr{};
        // The compressor precedes the equal-power centre pan. Recover the mono
        // pre-pan input, then reapply pan to the independent output oracle.
        constexpr float centre=.7071067811865475f;
        std::array<float,128> il{},ir{};for(unsigned i=0;i<block;++i)il[i]=ir[i]=dl[i]/centre;
        frozen.process(il.data(),ir.data(),2,fl.data(),fr.data(),block);
        for(unsigned i=0;i<block;++i){fl[i]=std::clamp(fl[i]*centre,-1.f,1.f);fr[i]=std::clamp(fr[i]*centre,-1.f,1.f);}
        if(settings.enabled){oracle.process(il.data(),ir.data(),2,ol.data(),orr.data(),block);for(unsigned i=0;i<block;++i){ol[i]=std::clamp(ol[i]*centre,-1.f,1.f);orr[i]=std::clamp(orr[i]*centre,-1.f,1.f);}}
        else {ol=dl;orr=dr;}
        for(unsigned i=0;i<block;++i){
            error=std::max({error,std::abs(static_cast<double>(wl[i])-ol[i]),std::abs(static_cast<double>(wr[i])-orr[i])});
            if(!settings.enabled)check(wl[i]==dl[i]&&wr[i]==dr[i],"live bypass is exact, without extra gain dip");
            if(offset>=256&&offset<1024)changed=std::max({changed,std::abs(static_cast<double>(wl[i])-fl[i]),std::abs(static_cast<double>(wr[i])-fr[i])});
        }
    }
    check(error<=1e-6&&changed>.001,"live controls affect nonzero PCM with correct smoothing, not merely metadata");
    if(action==LoopAction::stop){
        while(frame<deadline+512){
            render(false);std::array<float,128> il{},ir{},ol{},orr{};constexpr float centre=.7071067811865475f;for(unsigned i=0;i<block;++i)il[i]=ir[i]=dl[i]/centre;oracle.process(il.data(),ir.data(),2,ol.data(),orr.data(),block);for(unsigned i=0;i<block;++i){ol[i]=std::clamp(ol[i]*centre,-1.f,1.f);orr[i]=std::clamp(orr[i]*centre,-1.f,1.f);}
            for(unsigned i=0;i<block;++i){
                const auto at=frame-block+i;
                if(at<deadline)check(std::abs(wl[i]-ol[i])<=1e-6&&std::abs(wr[i]-orr[i])<=1e-6,"live compressor playback continues until the original scheduled STOP sample");
                if(at>=deadline+240)check(dl[i]==0&&dr[i]==0&&wl[i]==0&&wr[i]==0,"scheduled STOP and bounded tail cannot be revived by compressor");
            }
        }
        check(wet->inspectAudioThread().track.state==LoopState::stopped,"scheduled STOP still completes");
    }else{
        paired(LoopAction::finish,7);render(false);
        check(wet->inspectAudioThread().track.state==LoopState::playing,"live compressor capture finalizes normally");
        const auto track=wet->inspectAudioThread().track;
        check(track.length==(action==LoopAction::multiply?6400u:4096u)&&track.undoCount==1,"live compressor adds no extra history or capture frames");
    }
    auto exported=[&](Engine& engine){
        check(engine.enqueueExport({0,engine.generation(),engine.inspectAudioThread().track.waveformId}),"live compressor dry export request");render(false);
        WavExport out;bool ready=false;
        for(unsigned n=0;n<5000&&!ready;++n){ready=engine.popExport(out);if(!ready)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        check(ready&&!out.bytes.empty(),"live compressor worker export complete");return out.bytes;
    };
    const auto dryBytes=exported(*dry),wetBytes=exported(*wet);
    check(dryBytes==wetBytes,"live compressor edits/toggles/presets never enter stored PCM or capture feedback");
    std::cout<<"live compressor state "<<static_cast<unsigned>(expected)<<" / "<<block<<": peak error "<<error<<", audible edit "<<changed<<'\n';
}
static void midiCompressorControls(unsigned block,unsigned parameter){
    using namespace aion;
    auto gui=std::make_unique<Engine>(),midi=std::make_unique<Engine>();
    for(auto* e:{gui.get(),midi.get()}){e->prepare(48000,32768);e->setMonitoring(false);check(e->enqueue({0,1})&&e->enqueueLoop({LoopAction::record,0,1,e->generation()}),"compressor MIDI capture fixture");}
    std::array<float,128> gl{},gr{},ml{},mr{};float* g[]{gl.data(),gr.data()},* m[]{ml.data(),mr.data()};std::uint64_t frame=0;
    auto render=[&](bool input,std::span<const MidiEvent> events={}){
        for(unsigned i=0;i<block;++i){gl[i]=ml[i]=input?static_cast<float>(.13*std::sin((frame+i)*.073)):0;gr[i]=mr[i]=input?static_cast<float>(.13*std::sin((frame+i)*.073)):0;}
        watch=true;gui->process(g,2,block,{},true);midi->process(m,2,block,events,true);watch=false;frame+=block;
    };
    for(unsigned n=0;n<2048/block;++n)render(true);
    for(auto* e:{gui.get(),midi.get()})check(e->enqueueLoop({LoopAction::finish,0,2,e->generation()}),"compressor MIDI finish fixture");render(false);
    for(auto* e:{gui.get(),midi.get()}){
        check(e->enqueueLoop({LoopAction::play,0,3,e->generation()}),"compressor MIDI play fixture");
        LoopCommand c{LoopAction::compressor,0,4,e->generation()};c.compressor={compressorPresetValues(8),true,8};check(e->enqueueLoop(c),"compressor MIDI initial filter");
    }
    render(false);
    MidiSettings mapping;mapping.enabled=true;mapping.bindings.fill(0);mapping.learnTarget=static_cast<int>(MidiSettings::compressorBase+parameter);mapping.learnToken=1;mapping.learnGeneration=midi->generation();
    check(midi->configureMidi(mapping),"compressor MIDI learn configured");
    std::array<CompressorSettings,20> expected{};expected[0]={compressorPresetValues(8),true,8};
    unsigned request=10;double error=0;float peak=0;
    auto target=[&](unsigned track,unsigned value,unsigned offset){
        auto& settings=expected[track];settings.values[parameter]=compressorMidiValue(parameter,value);settings.preset=0;
        LoopCommand c{LoopAction::compressor,track,request++,gui->generation()};c.frame=frame+offset;c.compressor=settings;c.compressorMask=1u<<parameter;
        check(gui->enqueueLoop(c),"sample-accurate GUI reference for MIDI compressor");
    };
    auto compare=[&]{
        for(unsigned i=0;i<block;++i){error=std::max({error,std::abs(static_cast<double>(gl[i])-ml[i]),std::abs(static_cast<double>(gr[i])-mr[i])});peak=std::max(peak,std::abs(ml[i]));}
        for(unsigned track:{0u,19u})check(midi->inspectAudioThread(track).track.compressor==expected[track],"compressor MIDI updates only selected tab, including preset-to-Custom");
        const auto a=gui->inspectAudioThread().track,b=midi->inspectAudioThread().track;
        check(a.state==b.state&&a.position==b.position&&a.length==b.length&&a.undoCount==b.undoCount,"compressor MIDI cannot enter transport/held/history paths");
    };
    // Learn consumes zero at 17; the following packet at 18 must work before any
    // editor/message acknowledgement, using the same global coefficient clock.
    const std::array<MidiEvent,2> burst{{{17,176,11,0,3},{18,191,11,127,3}}};target(0,127,18);render(false,burst);compare();
    MidiLearnResult learned;check(midi->popMidiLearn(learned)&&learned.target==MidiSettings::compressorBase+parameter&&midi->midiLearnCurrent(learned),"compressor MIDI captured result");
    mapping.bindings[MidiSettings::compressorBase+parameter]=learned.binding;mapping.learnTarget=-1;++mapping.learnToken;check(midi->configureMidi(mapping),"compressor MIDI accepted mapping handoff");
    for(unsigned n=0;n<128;++n){
        if(n==32||n==96){mapping.eqTrack=n==32?19:0;check(midi->configureMidi(mapping),"compressor MIDI selected tab changes");}
        target(mapping.eqTrack,n,3);const MidiEvent event{3,static_cast<std::uint8_t>(176+n%16),11,static_cast<std::uint8_t>(n),3};render(false,{&event,1});compare();
    }
    check(error<=1e-6&&peak>.001f,"learned and preassigned compressor CC PCM matches sample-timed GUI, at 64/128");
    mapping.bindings[MidiSettings::compressorBase+parameter]=midiBinding(2,11,16);check(midi->configureMidi(mapping),"compressor MIDI channel filter");
    const MidiEvent ignored{1,176,11,0,3};render(false,{&ignored,1});compare();
    std::cout<<"compressor MIDI "<<compressorParameters[parameter].name<<" / "<<block<<": same-block learn, all CC values/channels, selected-tab isolation, channel filter, PCM peak error "<<error<<'\n';
}


// Owner-approved persistent envelope: source restarts/history replacements do
// not restart the compressor or EQ clock. Compare the audible output, not flags.
static void persistentChain(unsigned block){
 using namespace aion;
 auto dry=std::make_unique<Engine>(),wet=std::make_unique<Engine>();
 for(auto* e:{dry.get(),wet.get()}){e->prepare(48000,65536);e->setMonitoring(false);check(e->enqueue({0,1})&&e->enqueueLoop({LoopAction::record,0,1,e->generation()}),"persistent chain seed");}
 std::array<float,128> dl{},dr{},wl{},wr{};float* d[]{dl.data(),dr.data()},*w[]{wl.data(),wr.data()};std::uint64_t frame=0;
 constexpr float centre=.7071067811865475f;
 std::array<std::array<float,1024>,2> recent{};unsigned recentWrite=0,recentCount=0;
 auto render=[&](bool input){
  for(unsigned i=0;i<block;++i)dl[i]=dr[i]=wl[i]=wr[i]=input?static_cast<float>(.1*std::sin((frame+i)*.073)):0;
  watch=true;dry->process(d,2,block,{},true);wet->process(w,2,block,{},true);watch=false;frame+=block;
  for(unsigned i=0;i<block;++i){const float v=dl[i]/centre;recent[0][recentWrite]=v;recent[1][recentWrite]=v;recentWrite=(recentWrite+1)&1023u;if(recentCount<1024u)++recentCount;}
 };
 auto action=[&](LoopAction action,float value=1){for(auto*e:{dry.get(),wet.get()}){LoopCommand c{action,0,2,e->generation()};c.value=value;check(e->enqueueLoop(c),"paired restart/history control");}};
 for(unsigned n=0;n<4096/block;++n)render(true);action(LoopAction::finish);render(false);action(LoopAction::play);
 for(auto*e:{dry.get(),wet.get()}){LoopCommand c{LoopAction::equalizer,0,3,e->generation()};c.equalizer={eqPresetValues(8),true,8};check(e->enqueueLoop(c),"EQ before compressor");}
 for(unsigned n=0;n<1024/block;++n)render(false);
 CompressorSettings settings{compressorPresetValues(3),true,3};LoopCommand c{LoopAction::compressor,0,4,wet->generation()};c.compressor=settings;c.compressorImmediate=true;check(wet->enqueueLoop(c),"connect after EQ");
 Compressor oracle;check(oracle.prepare(48000,settings.values,frame),"persistent oracle global clock");if(recentCount)oracle.primeDelay(recent[0].data(),recent[1].data(),recentWrite,recentCount);double error=0;float peak=0;
 for(unsigned offset=0;offset<8192;offset+=block){
  if(offset==512)action(LoopAction::retrigger);
  if(offset==1024)action(LoopAction::reverse);
  if(offset==1536)action(LoopAction::overdub);
  if(offset==2560)action(LoopAction::finish);
  if(offset==3072)action(LoopAction::undo);
  if(offset==3584)action(LoopAction::redo);
  if(offset==4096)action(LoopAction::applyStart,.25f);
  if(offset==5120)action(LoopAction::stopImmediate);
  if(offset==6144)action(LoopAction::play);
  render(offset>=1536&&offset<2560);
  constexpr float centre=.7071067811865475f;std::array<float,128> il{},ir{},ol{},orr{};
  for(unsigned i=0;i<block;++i)il[i]=ir[i]=dl[i]/centre;
  oracle.process(il.data(),ir.data(),2,ol.data(),orr.data(),block);
  for(unsigned i=0;i<block;++i){const bool stoppedGate=offset+i>=5120+240&&offset+i<6144;const float expected=stoppedGate?0:std::clamp(ol[i]*centre,-1.f,1.f);error=std::max(error,std::abs(double(wl[i])-expected));check(wl[i]==wr[i],"mono fixture retains equal stereo output");peak=std::max(peak,std::abs(wl[i]));}
  const auto a=dry->inspectAudioThread().track,b=wet->inspectAudioThread().track;
  check(a.state==b.state&&a.waveformId==b.waveformId&&a.length==b.length&&a.position==b.position&&a.undoCount==b.undoCount&&a.redoCount==b.redoCount,"compressor leaves source/history/clock unchanged");
 }
 std::cout<<"persistent EQ -> compressor "<<block<<": peak error "<<error<<'\n';check(error<=1e-6&&peak>.001f,"restart/reverse/OD/Undo/Redo/phase/STOP/PLAY retain continuous compressor envelope after EQ");
 action(LoopAction::stopAll);for(unsigned n=0;n<1024/block;++n)render(false);
 for(unsigned i=0;i<block;++i)check(wl[i]==0&&wr[i]==0,"panic drains without delayed wet revival");
 action(LoopAction::clear);render(false);for(unsigned n=0;n<1024/block;++n)render(false);
 for(unsigned i=0;i<block;++i)check(wl[i]==0&&wr[i]==0,"DEL clears lookahead without stale output");
}
// Priming must obey the same finite attenuation domain as running DSP.
// A ratio-one signal just above -60 dBFS previously rounded above unity and
// seeded asin(>1), NaN reduction and an invalid startup envelope.
static void primingDomain(){
 using namespace aion;
 std::array<float,1024> l{},r{};std::array<float,32> outL{},outR{};
 unsigned cases=0;
 for(float threshold:{-60.f,-18.f,0.f})for(float knee:{0.f,10.f,40.f})
  for(float ratio:{1.f,1.1f,3.5f,20.f})for(int offset:{-8,-4,-1,0,1,4,8}){
   const float input=std::pow(10.f,threshold/20)*(1+offset*.0001f);
   l.fill(input);r.fill(-input);
   Compressor c;check(c.prepare(48000,{threshold,ratio,knee,.008f,.12f,1.f,1.f}),"prime-domain settings");
   watch=true;c.primeDelay(l.data(),r.data(),0,1024);watch=false;
   check(std::isfinite(c.reductionDb()),"primed detector remains finite at threshold/knee boundaries");
   watch=true;c.process(l.data(),r.data(),2,outL.data(),outR.data(),outL.size());watch=false;
   for(unsigned i=0;i<outL.size();++i)check(std::isfinite(outL[i])&&std::isfinite(outR[i]),"primed output remains finite");
   ++cases;
  }
 std::cout<<"PASS priming attenuation domain: "<<cases<<" threshold/knee/ratio boundary cases\n";
}
// Pure-kernel phase/ stereo matrix: the live enable is compared with a
// continuously running compressor at the same sample, independent of the loop
// mixer's clamp/pan path. This exposes a detector priming that is phase-sensitive.
static void primingPhaseMatrix(){
 using namespace aion;
 const CompressorValues voice{-18,3.5f,10,0.008f,0.12f,3.5f,1};
 constexpr double pi=3.141592653589793;
 const unsigned pre=2048,post=4096;
 const std::array<unsigned,4> offsets{0,32,64,96};
 const std::array<const char*,3> modes{"mono","opposite","quadrature"};
 double worstStartup=0,worstSettled=0,worstStereo=0;
 for(unsigned mode=0;mode<modes.size();++mode)for(unsigned offset:offsets){
  const unsigned enable=pre+offset;
  std::vector<float> left(enable+post),right(enable+post);
  for(unsigned n=0;n<enable+post;++n){
   const double phase=2*pi*375.0*n/48000.0;
   left[n]=static_cast<float>(.5*std::sin(phase));
   right[n]=mode==0?left[n]:(mode==1?-left[n]:static_cast<float>(.5*std::sin(phase+0.5*pi)));
  }
  Compressor steady;check(steady.prepare(48000,voice,0),"phase steady prepare");
  std::vector<float> steadyL(enable+post),steadyR(enable+post);
  steady.process(left.data(),right.data(),2,steadyL.data(),steadyR.data(),enable+post);
  std::array<float,1024> ringL{},ringR{};unsigned ringWrite=0;
  for(unsigned n=0;n<enable;++n){ringL[ringWrite]=left[n];ringR[ringWrite]=right[n];ringWrite=(ringWrite+1)&1023u;}
  Compressor live;check(live.prepare(48000,voice,enable),"phase live prepare");
  live.primeDelay(ringL.data(),ringR.data(),ringWrite,std::min(enable,1024u));
  std::vector<float> liveL(post),liveR(post);
  live.process(left.data()+enable,right.data()+enable,2,liveL.data(),liveR.data(),post);
  // std::max can ignore NaN, so validate the complete startup and settled
  // signals before reducing them to peak/ratio metrics.
  for(unsigned n=0;n<enable+post;++n)
   check(std::isfinite(steadyL[n])&&std::isfinite(steadyR[n]),"phase reference output is finite");
  for(unsigned n=0;n<post;++n)
   check(std::isfinite(liveL[n])&&std::isfinite(liveR[n]),"phase primed output is finite");
  float liveStart=0,steadyStart=0,liveSettled=0,steadySettled=0;
  for(unsigned n=0;n<240;++n){liveStart=std::max({liveStart,std::abs(liveL[n]),std::abs(liveR[n])});steadyStart=std::max({steadyStart,std::abs(steadyL[enable+n]),std::abs(steadyR[enable+n])});}
  for(unsigned n=post-960;n<post;++n){liveSettled=std::max({liveSettled,std::abs(liveL[n]),std::abs(liveR[n])});steadySettled=std::max({steadySettled,std::abs(steadyL[enable+n]),std::abs(steadyR[enable+n])});}
  const double startupRatio=double(liveStart)/std::max(1e-6f,steadyStart);
  const double settledRatio=double(liveSettled)/std::max(1e-6f,steadySettled);
  const unsigned delay=live.latencyFrames();
  double ratioL=0,ratioR=0;
  for(unsigned n=post-960;n<post;++n){
   const unsigned source=enable+n-delay;
   if(std::abs(left[source])>0.05)ratioL=std::max(ratioL,std::abs(double(liveL[n])/double(left[source])));
   if(std::abs(right[source])>0.05)ratioR=std::max(ratioR,std::abs(double(liveR[n])/double(right[source])));
  }
  const double stereoDiff=std::abs(ratioL-ratioR)/std::max({1.0,ratioL,ratioR});
  worstStartup=std::max(worstStartup,startupRatio);
  worstSettled=std::max(worstSettled,std::abs(1-settledRatio));
  worstStereo=std::max(worstStereo,stereoDiff);
  std::cout<<"phase matrix "<<modes[mode]<<" offset "<<offset
           <<": liveStart "<<liveStart<<" steadyStart "<<steadyStart<<" startupRatio "<<startupRatio
           <<" settledRatio "<<settledRatio<<" stereoGainL "<<ratioL<<" stereoGainR "<<ratioR<<'\n';
 }
 check(worstStartup<=1.25,"live priming must not exceed the continuous steady startup level by more than 25%");
 check(worstSettled<=0.05,"live primed compressor must settle to the continuous steady level");
 check(worstStereo<=0.02,"compressor detector/gain must remain stereo-linked");
 std::cout<<"PASS priming phase/stereo matrix: startup ratio <=1.25, settled <=5%, linked stereo\n";
}
static void liveEffectsBank(unsigned block){
 using namespace aion;
 const CompressorValues voice{-18,3.5f,10,0.008f,0.12f,3.5f,1};
 auto e=std::make_unique<Engine>();e->prepare(48000,65536);e->setMonitoring(false);
 std::array<float,128> l{},r{};float* audio[]{l.data(),r.data()};std::uint64_t frame=0;
 auto render=[&](bool input){
  for(unsigned i=0;i<block;++i)l[i]=r[i]=input?static_cast<float>(.2*std::sin(2*3.141592653589793*375.0*(frame+i)/48000.0)):0;
  watch=true;e->process(audio,2,block,{},true);watch=false;frame+=block;
 };
 check(e->enqueue({0,1}),"live bank master gain");
 check(e->enqueueLoop({LoopAction::record,0,1,e->generation()}),"live bank record");
 for(unsigned n=0;n<4096/block;++n)render(true);
 check(e->enqueueLoop({LoopAction::finish,0,2,e->generation()}),"live bank finish");
 render(false);
 for(unsigned n=0;n<20000&&e->inspectAudioThread(0).track.state!=LoopState::stopped;++n)render(false);
 check(e->enqueueLoop({LoopAction::play,0,3,e->generation()}),"live bank play");
 for(unsigned n=0;n<2048/block;++n)render(false);
 std::array<EqSettings,20> eq{};std::array<CompressorSettings,20> comp{};
 comp[0]={voice,true,0};
 // Production coordinated effects-bank restore while the loop is playing. This
 // path uses the same setCompressor/prime machinery as the full preset but has
 // no Arp-bank 5 ms bridge; the connected GUI/CLI fixture owns the bridged case.
 check(e->enqueueEffectsBank(eq,comp,77),"live effects bank accepted");
 std::vector<float> outL,outR;
 for(unsigned n=0;n<4096/block;++n){
  render(false);
  for(unsigned i=0;i<block;++i){outL.push_back(l[i]);outR.push_back(r[i]);}
 }
 const auto committed=e->inspectAudioThread(0).track;
 check(committed.compressor==comp[0],"live effects bank commits the exact compressor settings");
 check(committed.compressorRequest==77+20,"live effects bank commits its own compressor request identity");
 unsigned quiet=0;
 for(std::size_t i=0;i<outL.size();++i){if(std::max(std::abs(outL[i]),std::abs(outR[i]))<1e-4f)++quiet;else break;}
 float startupPeak=0,settledPeak=0;
 for(unsigned i=0;i<240;++i)startupPeak=std::max({startupPeak,std::abs(outL[i]),std::abs(outR[i])});
 const unsigned settledStart=outL.size()>960?static_cast<unsigned>(outL.size())-960:0;
 for(unsigned i=settledStart;i<outL.size();++i)settledPeak=std::max({settledPeak,std::abs(outL[i]),std::abs(outR[i])});
 const double startupRatio=double(startupPeak)/std::max(1e-4f,settledPeak);
 std::cout<<"live effects bank "<<block<<": quiet "<<quiet<<" startupPeak "<<startupPeak
          <<" settledPeak "<<settledPeak<<" startupRatio "<<startupRatio<<" request "
          <<committed.compressorRequest<<'\n';
 check(quiet<=8,"live effects bank activation leaves no startup quiet gap");
 check(startupRatio<=1.25,"live effects bank activation starts near the settled wet level");
}
static void compressorOnset(unsigned block){
 using namespace aion;
 const CompressorValues voice{-18,3.5f,10,0.008f,0.12f,3.5f,1};
 check(validCompressorSettings({voice,true,0}),"voice compressor values valid");
 // 375 Hz at 48 kHz has a 128-sample period. These sample offsets deliberately
 // cover both zero crossings, positive/negative peaks and intermediate magnitudes;
 // whole-block shifts only revisited phase 0/pi or aliased to the same phase.
 const std::array<unsigned,8> offsets{0,16,32,48,64,80,96,112};
 unsigned worstQuiet=0;double worstStep=0,worstStartupRatio=0;
 constexpr float centre=.7071067811865475f;
 for(unsigned phaseIndex=0;phaseIndex<offsets.size();++phaseIndex){
  const unsigned offset=offsets[phaseIndex];
  auto e=std::make_unique<Engine>();e->prepare(48000,65536);e->setMonitoring(false);
  std::array<float,128> l{},r{};float* audio[]{l.data(),r.data()};std::uint64_t frame=0;
  std::array<std::array<float,1024>,2> recent{};unsigned recentWrite=0,recentCount=0;
  auto renderFrames=[&](unsigned frames,bool input){
   for(unsigned i=0;i<frames;++i)l[i]=r[i]=input?static_cast<float>(.1*std::sin(2*3.141592653589793*375.0*(frame+i)/48000.0)):0;
   watch=true;e->process(audio,2,frames,{},true);watch=false;frame+=frames;
   for(unsigned i=0;i<frames;++i){const float v=l[i]/centre;recent[0][recentWrite]=v;recent[1][recentWrite]=v;recentWrite=(recentWrite+1)&1023u;if(recentCount<1024u)++recentCount;}
  };
  auto render=[&](bool input){renderFrames(block,input);};
  check(e->enqueue({0,1}),"onset master gain");
  check(e->enqueueLoop({LoopAction::record,0,1,e->generation()}),"onset record");
  for(unsigned n=0;n<4096/block;++n)render(true);
  check(e->enqueueLoop({LoopAction::finish,0,2,e->generation()}),"onset finish");
  render(false);
  for(unsigned n=0;n<20000&&e->inspectAudioThread(0).track.state!=LoopState::stopped;++n)render(false);
  check(e->enqueueLoop({LoopAction::play,0,3,e->generation()}),"onset play");
  // Sustained 375 Hz loop; 2048 is a whole number of 128-sample periods, then the
  // explicit partial render selects the exact sample phase at the enable.
  for(unsigned n=0;n<2048/block;++n)render(false);
  renderFrames(offset,false);
  const double phaseRad=std::fmod(2*3.141592653589793*375.0*(2048+offset)/48000.0,2*3.141592653589793);
  const float enableSource=static_cast<float>(.1*std::sin(phaseRad));
  const unsigned historyN=std::min(recentCount,288u);
  float historyPeak=0;double historySum=0;
  for(unsigned i=0;i<historyN;++i){
   const unsigned src=(recentWrite+1024u-historyN+i)&1023u;
   const float v=recent[0][src];historyPeak=std::max(historyPeak,std::abs(v));historySum+=double(v)*v;
  }
  const double historyRms=historyN?std::sqrt(historySum/historyN):0;
  const float preLast=recent[0][(recentWrite+1023u)&1023u];
  CompressorSettings settings{voice,true,0};
  LoopCommand command{LoopAction::compressor,0,4,e->generation()};
  command.compressor=settings;command.compressorMask=compressorAllParameters;
  check(e->enqueueLoop(command),"onset live compressor enable");
  std::vector<float> outL,outR;
  for(unsigned n=0;n<4096/block;++n){
   render(false);
   for(unsigned i=0;i<block;++i){outL.push_back(l[i]);outR.push_back(r[i]);}
  }
  if(phaseIndex==0){
   // Mixer/ownership checks for the new prime state: the ring must never bypass
   // gain/mute/solo, and a stopped/re-prepared engine must not revive old audio.
   auto renderPeak=[&](){render(false);float peak=0;for(unsigned i=0;i<block;++i)peak=std::max({peak,std::abs(l[i]),std::abs(r[i])});return peak;};
   auto settledPeak=[&](){float peak=0;for(unsigned n=0;n<2048/block;++n){render(false);peak=0;for(unsigned i=0;i<block;++i)peak=std::max({peak,std::abs(l[i]),std::abs(r[i])});}return peak;};
   auto command=[&](LoopAction action,unsigned track,float value,unsigned request){
    LoopCommand c{action,track,request,e->generation()};c.value=value;check(e->enqueueLoop(c),"onset ownership command");
   };
   auto setComp=[&](bool enabled,unsigned request){
    LoopCommand c{LoopAction::compressor,0,request,e->generation()};
    c.compressor={voice,enabled,0};c.compressorMask=0;check(e->enqueueLoop(c),"onset rapid compressor toggle");
   };
   check(renderPeak()>0.01f,"live compressor target is audible before ownership checks");
   command(LoopAction::volume,0,0,10);check(settledPeak()==0,"volume zero after live compressor enable");
   command(LoopAction::volume,0,1,11);check(settledPeak()>0.01f,"volume unity restores live compressor output");
   command(LoopAction::mute,0,1,12);check(settledPeak()==0,"mute after live compressor enable");
   command(LoopAction::mute,0,0,13);check(settledPeak()>0.01f,"unmute restores live compressor output");
   command(LoopAction::solo,1,1,14);check(settledPeak()==0,"solo of an empty track excludes the compressor target");
   command(LoopAction::solo,1,0,15);check(settledPeak()>0.01f,"solo off restores live compressor output");
   setComp(false,16);check(renderPeak()>0.01f,"rapid disable keeps the dry target audible");
   setComp(true,17);check(renderPeak()>0.01f,"rapid re-enable keeps the target audible");
   command(LoopAction::stopAll,0,1,18);
   for(unsigned n=0;n<8;++n)render(false);
   for(unsigned i=0;i<block;++i)check(l[i]==0&&r[i]==0,"panic drains the primed compressor without revival");
   setComp(true,19);render(false);
   for(unsigned i=0;i<block;++i)check(l[i]==0&&r[i]==0,"re-enable while stopped cannot prime obsolete audio");
   e->prepare(48000,65536);render(false);
   for(unsigned i=0;i<block;++i)check(l[i]==0&&r[i]==0,"same-rate prepare leaves the stopped target silent");
  }
  // Direct-command analysis window: 240 samples is not a bank bridge, just the
  // same window used by the connected gate. The direct command's lookahead gap
  // was 48 frames (288-240) before priming.
  const unsigned analysisWindow=240;
  unsigned quiet=0;
  for(unsigned i=analysisWindow;i<outL.size();++i){
   if(std::max(std::abs(outL[i]),std::abs(outR[i]))<1e-4f)++quiet;else break;
  }
  double step=std::abs(double(outL[0])-double(preLast));
  for(std::size_t i=1;i<outL.size();++i)step=std::max(step,std::abs(double(outL[i])-double(outL[i-1])));
  const unsigned startupN=std::min<unsigned>(240,static_cast<unsigned>(outL.size()));
  const unsigned settledStart=outL.size()>960?static_cast<unsigned>(outL.size())-960:0;
  float startupPeak=0,settledPeak=0;
  for(unsigned i=0;i<startupN;++i)startupPeak=std::max({startupPeak,std::abs(outL[i]),std::abs(outR[i])});
  for(unsigned i=settledStart;i<outL.size();++i)settledPeak=std::max({settledPeak,std::abs(outL[i]),std::abs(outR[i])});
  const double startupRatio=double(startupPeak)/std::max(1e-4f,settledPeak);
  worstQuiet=std::max(worstQuiet,quiet);worstStep=std::max(worstStep,step);
  worstStartupRatio=std::max(worstStartupRatio,startupRatio);
  std::cout<<"compressor onset "<<block<<" phase "<<phaseIndex<<" offset "<<offset
           <<" phaseDeg "<<(phaseRad*180/3.141592653589793)<<" enableSource "<<enableSource
           <<" preLast "<<preLast<<" historyPeak "<<historyPeak<<" historyRms "<<historyRms
           <<" quietAfter240 "<<quiet<<" step "<<step<<" startupPeak "<<startupPeak
           <<" settledPeak "<<settledPeak<<" startupRatio "<<startupRatio<<'\n';
 }
 check(worstQuiet<=8,"live compressor enable leaves no lookahead gap in the direct-command analysis window");
 // The direct compressor command has no 5 ms bank bridge: the remaining step is
 // the intended makeup/level change, so this probe bounds it rather than pretending
 // it is a discontinuity. The connected D2b5 gate owns the bridged 0.25/8x step.
 check(worstStep<=0.6,"live compressor enable transition step stays bounded");
 // The detector must not be primed from one latest sample: a zero-crossing enable
 // with energetic history must not produce a startup peak well above the settled
 // wet level. This is a phase-diversity quality criterion, not a sample-identity one.
 check(worstStartupRatio<=1.5,"live compressor enable startup peak stays near the settled wet level");
 std::cout<<"PASS compressor live-enable onset: real phase matrix, no post-window lookahead gap at 64/128\n";
}
// D2b5.3: recent-input history provenance across compressor chain removal and
// reinsertion. A stage without a valid pre-stage history must not stay silent for
// its lookahead and must never publish pre-removal (stale) audio. The accepted
// present-but-disabled live-enable priming path is retained unchanged.
static constexpr unsigned chainClipFrames=8192,chainBoundary=4096,chainLookahead=288;
// Source: 375 Hz for the first half, 750 Hz for the second. Removing the
// compressor during 375 Hz and reinserting during 750 Hz makes stale history
// unambiguous in the rendered output.
static float chainSource(std::uint64_t f){
 const double t=static_cast<double>(f%chainClipFrames),freq=t<chainBoundary?375.0:750.0;
 return static_cast<float>(.18*std::sin(2*3.141592653589793*freq*static_cast<double>(f)/48000.0));
}
static double chainTone(const std::vector<float>& x,unsigned n,double freq){
 double cr=0,ci=0;for(unsigned i=0;i<n&&i<x.size();++i){const double ph=2*3.141592653589793*freq*i/48000.0;cr+=x[i]*std::cos(ph);ci+=x[i]*std::sin(ph);}
 return n?2*std::sqrt(cr*cr+ci*ci)/n:0.0;
}
static void chainHistoryProvenance(unsigned block){
 using namespace aion;
 constexpr unsigned clipFrames=chainClipFrames,boundary=chainBoundary,lookahead=chainLookahead;
 const CompressorValues unity{-100,1,0,.01f,.15f,1,1};
 const CompressorValues voice{-18,3.5f,10,.008f,.12f,3.5f,1};
 struct Window {
  unsigned quiet=0;double first375=0,first750=0,rms0=0,rms1=0,rmsTail=0,peak=0,step=0;bool finite=true;
 };
 struct Fixture {
  std::unique_ptr<Engine> e=std::make_unique<Engine>();
  std::array<float,128> inL{},inR{};float* channels[2]={inL.data(),inR.data()};
  std::uint64_t frame=0;std::vector<float> capL,capR;bool capture=false;unsigned block;
  std::uint64_t waveform=0,undo=0;LoopState state=LoopState::empty;
  Fixture(unsigned size):block(size){e->prepare(48000,65536);e->setMonitoring(false);}
  // One engine per block: production prepare clears the previous scenario's clip,
  // effects and history before the next recording. Keeping the engine count small
  // keeps this long-running suite's process teardown identical to its original size.
  void reset(const char* chain,std::uint32_t request){
   e->prepare(48000,65536);frame=0;capL.clear();capR.clear();capture=false;waveform=undo=0;state=LoopState::empty;
   check(e->enqueue({0,1}),"chain provenance master gain");
   check(setChain(chain,request),"chain provenance initial chain");
   recordAndPlay();
  }
  void render(unsigned n,bool input){
   for(unsigned done=0;done<n;){
    const unsigned b=std::min(n-done,block);
    for(unsigned i=0;i<b;++i)inL[i]=inR[i]=input?chainSource(frame+i):0.0f;
    watch=true;e->process(channels,2,static_cast<int>(b),{},true);watch=false;
    if(capture)for(unsigned i=0;i<b;++i){capL.push_back(inL[i]);capR.push_back(inR[i]);}
    frame+=b;done+=b;
   }
  }
  std::uint32_t position(){return e->inspectAudioThread(0).track.position;}
  void recordAndPlay(){
   check(e->enqueueLoop({LoopAction::record,0,1,e->generation()}),"chain provenance record");
   render(clipFrames,true);
   check(e->enqueueLoop({LoopAction::finish,0,2,e->generation()}),"chain provenance finish");
   render(block,false);
   for(unsigned i=0;i<2000&&e->inspectAudioThread(0).track.state!=LoopState::stopped&&e->inspectAudioThread(0).track.state!=LoopState::playing;++i)render(block,false);
   check(e->enqueueLoop({LoopAction::play,0,3,e->generation()}),"chain provenance play");
   for(unsigned i=0;i<2000&&e->inspectAudioThread(0).track.state!=LoopState::playing;++i)render(block,false);
   const auto t=e->inspectAudioThread(0).track;
   check(t.state==LoopState::playing&&t.length==clipFrames,"chain provenance clip playing");
   waveform=t.waveformId;undo=t.undoCount;state=t.state;
  }
  bool setChain(const char* order,std::uint32_t request){
   LoopCommand c{LoopAction::signalChain,0,request,e->generation()};c.signalChain=normalizedSignalChain(order);c.chainCheckEpoch=false;
   return e->enqueueLoop(c);
  }
  bool setCompressor(const CompressorValues& values,bool enabled,std::uint32_t request){
   LoopCommand c{LoopAction::compressor,0,request,e->generation()};c.compressor={values,enabled,0};c.compressorMask=compressorAllParameters;c.compressorCheckEpoch=false;
   return e->enqueueLoop(c);
  }
  void moveTo(std::uint32_t target){while(position()<target&&frame<48000ull*8)render(block,false);}
  Window analyze()const{
   Window w;const unsigned n=static_cast<unsigned>(capL.size());
   bool quiet=true;
   for(unsigned i=0;i<n;++i){
    if(!std::isfinite(capL[i])||!std::isfinite(capR[i]))w.finite=false;
    w.peak=std::max({w.peak,std::abs((double)capL[i]),std::abs((double)capR[i])});
    if(quiet){if(std::max(std::abs((double)capL[i]),std::abs((double)capR[i]))<1e-4)++w.quiet;else quiet=false;}
    if(i)w.step=std::max({w.step,std::abs((double)capL[i]-capL[i-1]),std::abs((double)capR[i]-capR[i-1])});
   }
   auto rms=[&](unsigned a,unsigned b){if(b>n)b=n;double s=0;for(unsigned i=a;i<b;++i)s+=(double)capL[i]*capL[i]+(double)capR[i]*capR[i];return b>a?std::sqrt(s/(2.0*(b-a))):0.0;};
   w.rms0=rms(0,lookahead);w.rms1=rms(lookahead,2*lookahead);w.rmsTail=rms(n>960?n-960:0,n);
   w.first375=chainTone(capL,std::min(n,240u),375.0);w.first750=chainTone(capL,std::min(n,240u),750.0);
   return w;
  }
  void clearCapture(){capL.clear();capR.clear();}
  void ownership(const char* label)const{
   const auto t=e->inspectAudioThread(0).track;
   check(t.state==LoopState::playing&&t.length==clipFrames&&t.waveformId==waveform&&t.undoCount==undo,label);
  }
 };
 // Dry reference at the insertion position: the current 750 Hz program and its
 // natural per-sample step. All provenance/no-gap checks are relative to it.
 Window reference;
 Fixture f(block);
 {
  f.reset("QC",1);f.moveTo(5200);f.capture=true;f.render(2048,false);f.capture=false;
  reference=f.analyze();
  check(reference.finite&&reference.quiet<=8&&reference.first750>.05&&reference.first375<.02,"chain provenance dry reference");
 }
 // Manual path: C is present but disabled. The manual toggle now uses the short
 // dezipper (replacement acceptance), so the first 5 ms is a bounded latency
 // transition, not an exact instantaneous prime; after it the current 375 Hz
 // history must be reached with no stale content.
 {
  f.reset("QC",1);f.moveTo(1500);f.capture=true;
  check(f.setCompressor(unity,true,10),"present-disabled live enable");
  f.render(480,false);f.capture=false;const auto w=f.analyze();
  check(w.finite&&w.quiet<=8&&w.peak>.02,"present-disabled live enable keeps a bounded dezipper");
  f.clearCapture();f.capture=true;f.render(2048,false);f.capture=false;const auto settled=f.analyze();
  check(settled.first375>.05,"present-disabled dezipper reaches its real 375 Hz history");
  f.ownership("present-disabled enable leaves source ownership unchanged");
 }
 // Removed while playing, wait beyond the lookahead, reinsert enabled: the new
 // stage has no valid history. It must pass dry for one lookahead (no gap) and
 // settle at the current program, never pre-removal content.
 auto removedThenInserted=[&](Fixture& f,bool insertEnabled,bool delayedEnable,bool bank){
  f.reset("QC",1);f.moveTo(1200);
  check(f.setCompressor(unity,true,10),"warm compressor before removal");f.render(2048,false);
  f.moveTo(3800);check(f.setChain("Q",11),"remove compressor while playing");f.render(1024,false);
  f.moveTo(5200);
  if(bank){
   f.capture=true;
   std::array<EqSettings,LoopBank::trackCount> eq{};std::array<CompressorSettings,LoopBank::trackCount> comp{};std::array<SignalChain,LoopBank::trackCount> chains{};
   for(unsigned i=0;i<LoopBank::trackCount;++i)chains[i]=normalizedSignalChain("Q");
   chains[0]=normalizedSignalChain("QC");comp[0]={unity,insertEnabled,0};
   check(f.e->enqueueEffectsBank(eq,comp,chains,100),"effects bank inserts compressor while playing");
  }else{
   check(f.setChain("QC",12),"reinsert compressor while playing");
   if(!insertEnabled){
    check(f.setCompressor(unity,false,13),"reinserted compressor disabled");
    if(delayedEnable)f.render(block,false);
    check(f.setCompressor(unity,true,14),"enable after reinsertion");
    // The manual enable with C present is the short dezipper; measure after it.
    f.render(480,false);
   }
   f.capture=true;
  }
  const auto pos=f.position();check(pos>=5200&&pos<boundary+clipFrames/2,"reinsertion happens in the 750 Hz program");
  f.render(2048,false);f.capture=false;const auto w=f.analyze();
  f.ownership("compressor reinsertion leaves source ownership unchanged");
  return w;
 };
 {
  const auto w=removedThenInserted(f,true,false,false);
  check(w.finite&&w.quiet<=8,"reinsert-enabled leaves no lookahead silence gap");
  check(w.first750>=.9*reference.first750&&w.first375<=.2*w.first750,"reinsert-enabled publishes current 750 Hz program, never stale 375 Hz history");
  check(w.rmsTail>=.9*reference.rmsTail&&w.rmsTail<=1.1*reference.rmsTail,"reinsert-enabled settles at the dry/steady program level");
  check(w.step<=reference.step*1.5+1e-6,"reinsert-enabled adds no discontinuity beyond the source's own step");
 }
 {
  const auto w=removedThenInserted(f,false,false,false);
  check(w.finite&&w.quiet<=8,"reinsert-disabled immediate enable leaves no gap");
  check(w.first750>=.9*reference.first750&&w.first375<=.2*w.first750,"immediate enable cannot prime from pre-removal history");
  check(w.step<=reference.step*1.5+1e-6,"immediate enable transition step stays bounded");
 }
 {
  const auto w=removedThenInserted(f,false,true,false);
  check(w.finite&&w.quiet<=8,"short-delayed enable leaves no gap");
  check(w.first750>=.9*reference.first750&&w.first375<=.2*w.first750,"short-delayed enable cannot mix stale history");
 }
 {
  const auto w=removedThenInserted(f,true,false,true);
  check(w.finite&&w.quiet<=8,"effects-bank insertion leaves no lookahead gap");
  check(w.first750>=.9*reference.first750&&w.first375<=.2*w.first750,"effects-bank insertion publishes current program, never stale history");
  check(w.rmsTail>=.9*reference.rmsTail&&w.rmsTail<=1.1*reference.rmsTail,"effects-bank insertion settles at the program level");
 }
 // Brand-new insertion (C never present): same bounded warmup, direct command and
 // through the coordinated effects bank.
 for(bool bank:{false,true}){
  f.reset("Q",1);f.moveTo(1200);
  check(f.setCompressor(unity,true,20),"enable compressor while absent");f.render(1024,false);
  f.moveTo(5200);f.capture=true;
  if(bank){
   std::array<EqSettings,LoopBank::trackCount> eq{};std::array<CompressorSettings,LoopBank::trackCount> comp{};std::array<SignalChain,LoopBank::trackCount> chains{};
   for(unsigned i=0;i<LoopBank::trackCount;++i)chains[i]=normalizedSignalChain("Q");
   chains[0]=normalizedSignalChain("QC");comp[0]={unity,true,0};
   check(f.e->enqueueEffectsBank(eq,comp,chains,200),"effects bank first insertion");
  }else check(f.setChain("QC",21),"direct first insertion");
  f.render(2048,false);f.capture=false;const auto w=f.analyze();
  f.ownership("first insertion leaves source ownership unchanged");
  check(w.finite&&w.quiet<=8,bank?"effects-bank first insertion leaves no gap":"direct first insertion leaves no gap");
  check(w.first750>=.9*reference.first750&&w.first375<=.2*w.first750,"first insertion uses the current program only");
  check(w.rmsTail>=.9*reference.rmsTail&&w.rmsTail<=1.1*reference.rmsTail,"first insertion settles at the program level");
 }
 // Real Voice (Lead) settings on the same removed/reinserted route: the bounded
 // warmup must stay finite, audible and within the accepted direct-command step.
 {
  f.reset("QC",1);f.moveTo(1200);
  check(f.setCompressor(voice,true,30),"voice compressor warmup");f.render(2048,false);
  f.moveTo(3800);check(f.setChain("Q",31),"voice compressor removal");f.render(1024,false);
  f.moveTo(5200);f.capture=true;check(f.setChain("QC",32),"voice compressor reinsertion");f.render(2048,false);f.capture=false;
  const auto w=f.analyze();f.ownership("voice reinsertion leaves source ownership unchanged");
  check(w.finite&&w.quiet<=8&&w.peak<=1.0,"voice reinsertion is finite, gap-free and below full scale");
  check(w.rmsTail>.01,"voice reinsertion reaches a nonzero wet level");
  check(w.step<=0.6,"voice reinsertion transition step stays bounded");
 }
 std::cout<<"PASS compressor chain history provenance "<<block
          <<": present-disabled prime, remove/reinsert, immediate/short enable, first insertion and effects bank\n";
}
// D2b5.4: the insertion transition must not cancel opposing dry/wet content.
// The D2b5.3 dry-hold + 5 ms crossfade at unity compression and 750 Hz measured
// a 32-frame RMS of 0.00665488 against 0.0900003 steady (ratio 0.0739, -22.6 dB)
// in frames 392..423. This regression measures the COMPLETE transition envelope
// with half-period windows (phase-independent for a steady tone) over real phase
// offsets at the two frequencies whose 6 ms wet path is opposed (250/750 Hz).
static void chainTransitionEnvelope(unsigned block){
 using namespace aion;
 const CompressorValues unity{-100,1,0,.01f,.15f,1,1};
 constexpr unsigned clipFrames=32768,captureFrames=26000,preRoll=2048;
 struct Rig {
  std::unique_ptr<Engine> e=std::make_unique<Engine>();
  std::array<float,128> inL{},inR{};float* channels[2]={inL.data(),inR.data()};
  std::uint64_t frame=0;double freq=750;std::vector<float> cap;unsigned block;
  Rig(unsigned size,double value,const CompressorValues& settings):freq(value),block(size){
   e->prepare(48000,65536);e->setMonitoring(false);
   check(e->enqueue({0,1}),"transition envelope master gain");
   LoopCommand c{LoopAction::signalChain,0,1,e->generation()};c.signalChain=normalizedSignalChain("Q");c.chainCheckEpoch=false;
   check(e->enqueueLoop(c),"transition envelope initial Q chain");
   LoopCommand k{LoopAction::compressor,0,2,e->generation()};k.compressor={settings,true,0};k.compressorMask=compressorAllParameters;k.compressorCheckEpoch=false;
   check(e->enqueueLoop(k),"transition envelope enable compressor while absent");
  }
  void render(unsigned n,bool input){
   for(unsigned done=0;done<n;){
    const unsigned b=std::min(n-done,block);
    for(unsigned i=0;i<b;++i)inL[i]=inR[i]=input?static_cast<float>(.18*std::sin(2*3.141592653589793*freq*static_cast<double>(frame+i)/48000.0)):0.0f;
    watch=true;e->process(channels,2,static_cast<int>(b),{},true);watch=false;
    frame+=b;done+=b;
   }
  }
  void recordAndPlay(){
   check(e->enqueueLoop({LoopAction::record,0,3,e->generation()}),"transition envelope record");
   render(clipFrames,true);
   check(e->enqueueLoop({LoopAction::finish,0,4,e->generation()}),"transition envelope finish");
   render(block,false);
   for(unsigned i=0;i<2000&&e->inspectAudioThread(0).track.state!=LoopState::stopped&&e->inspectAudioThread(0).track.state!=LoopState::playing;++i)render(block,false);
   check(e->enqueueLoop({LoopAction::play,0,5,e->generation()}),"transition envelope play");
   for(unsigned i=0;i<2000&&e->inspectAudioThread(0).track.state!=LoopState::playing;++i)render(block,false);
   check(e->inspectAudioThread(0).track.state==LoopState::playing,"transition envelope clip playing");
  }
  void insertC(){
   LoopCommand c{LoopAction::signalChain,0,6,e->generation()};c.signalChain=normalizedSignalChain("QC");c.chainCheckEpoch=false;
   check(e->enqueueLoop(c),"transition envelope insert C");
  }
 };
 for(double freq:{250.0,750.0}){
  const unsigned window=static_cast<unsigned>(std::lround(48000.0/(2.0*freq)));
  for(unsigned offset:{0u,8u,16u,24u,32u,40u,48u,56u}){
   Rig f(block,freq,unity);f.recordAndPlay();
   f.render(preRoll+offset,false);
   // Capture exactly from the insertion sample.
   f.cap.reserve(captureFrames);
   f.insertC();
   for(unsigned done=0;done<captureFrames;){
    const unsigned b=std::min(captureFrames-done,block);
    f.render(b,false);
    for(unsigned i=0;i<b;++i)f.cap.push_back(f.inL[i]);
    done+=b;
   }
   for(float v:f.cap)check(std::isfinite(v),"transition envelope output is finite");
   auto rms=[&](unsigned a,unsigned b){double s=0;for(unsigned i=a;i<b;++i)s+=double(f.cap[i])*f.cap[i];return b>a?std::sqrt(s/(b-a)):0.0;};
   const unsigned steadyStart=captureFrames-960;
   const double steady=rms(steadyStart,captureFrames);
   double minimum=1e9;unsigned minimumAt=0;
   for(unsigned first=0;first+window<=captureFrames;++first){
    const double value=rms(first,first+window);
    if(value<minimum){minimum=value;minimumAt=first;}
   }
   const double ratio=steady>1e-9?minimum/steady:0;
   std::cout<<"transition envelope "<<block<<" Hz "<<freq<<" offset "<<offset
            <<" window "<<minimumAt<<".."<<(minimumAt+window-1)<<" minRms "<<minimum
            <<" steady "<<steady<<" ratio "<<ratio
            <<" dB "<<(ratio>0?20*std::log10(ratio):-999)<<'\n';
   check(steady>.02,"transition envelope steady tone is audible");
   check(minimum>=.5*steady,("insertion transition must not cancel the program: ratio "+std::to_string(ratio)).c_str());
  }
 }
 std::cout<<"PASS insertion transition envelope "<<block
          <<": 250/750 Hz half-period windows over real phase offsets stay above half the steady level\n";
}
// Opposed multitone and transient insertion content: every component's 6 ms wet
// path is an odd half-period away (250/750/1250/1750 Hz), so a dry/wet crossfade
// cancels the whole sum at its midpoint. The latency glide must not.
static float chainMultitoneSource(std::uint64_t f){
 const double t=static_cast<double>(f)/48000.0;
 return static_cast<float>(.05*(std::sin(2*3.141592653589793*250.0*t)
     +std::sin(2*3.141592653589793*750.0*t+1.1)
     +std::sin(2*3.141592653589793*1250.0*t+2.3)
     +std::sin(2*3.141592653589793*1750.0*t+3.7)));
}
static float chainTransientSource(std::uint64_t f){
 float value=chainMultitoneSource(f);
 if(f%4096<4)value+=.4f;
 return value;
}
static void chainTransitionContent(unsigned block){
 using namespace aion;
 const CompressorValues unity{-100,1,0,.01f,.15f,1,1};
 constexpr unsigned clipFrames=32768,captureFrames=26000,preRoll=2048,window=32;
 struct Rig {
  std::unique_ptr<Engine> e=std::make_unique<Engine>();
  std::array<float,128> inL{},inR{};float* channels[2]={inL.data(),inR.data()};
  std::uint64_t frame=0;std::vector<float> cap;unsigned block;float(*source)(std::uint64_t);
  Rig(unsigned size,float(*fn)(std::uint64_t),const CompressorValues& settings,bool enableCompressor):block(size),source(fn){
   e->prepare(48000,65536);e->setMonitoring(false);
   check(e->enqueue({0,1}),"transition content master gain");
   LoopCommand c{LoopAction::signalChain,0,1,e->generation()};c.signalChain=normalizedSignalChain("Q");c.chainCheckEpoch=false;
   check(e->enqueueLoop(c),"transition content initial Q chain");
   if(enableCompressor){
    LoopCommand k{LoopAction::compressor,0,2,e->generation()};k.compressor={settings,true,0};k.compressorMask=compressorAllParameters;k.compressorCheckEpoch=false;
    check(e->enqueueLoop(k),"transition content enable compressor while absent");
   }
  }
  void render(unsigned n,bool input){
   for(unsigned done=0;done<n;){
    const unsigned b=std::min(n-done,block);
    for(unsigned i=0;i<b;++i)inL[i]=inR[i]=input?source(frame+i):0.0f;
    watch=true;e->process(channels,2,static_cast<int>(b),{},true);watch=false;
    frame+=b;done+=b;
   }
  }
  void recordAndPlay(){
   check(e->enqueueLoop({LoopAction::record,0,3,e->generation()}),"transition content record");
   render(clipFrames,true);
   check(e->enqueueLoop({LoopAction::finish,0,4,e->generation()}),"transition content finish");
   render(block,false);
   for(unsigned i=0;i<2000&&e->inspectAudioThread(0).track.state!=LoopState::stopped&&e->inspectAudioThread(0).track.state!=LoopState::playing;++i)render(block,false);
   check(e->enqueueLoop({LoopAction::play,0,5,e->generation()}),"transition content play");
   for(unsigned i=0;i<2000&&e->inspectAudioThread(0).track.state!=LoopState::playing;++i)render(block,false);
  }
  void insertC(){
   LoopCommand c{LoopAction::signalChain,0,6,e->generation()};c.signalChain=normalizedSignalChain("QC");c.chainCheckEpoch=false;
   check(e->enqueueLoop(c),"transition content insert C");
  }
 };
 for(float(*source)(std::uint64_t):{chainMultitoneSource,chainTransientSource}){
  const bool transient=source==chainTransientSource;
  // Dry control at the same source positions: the multitone's own short-window
  // envelope varies with the 192-sample fundamental, so the floor is the dry
  // minimum rather than the steady RMS. A dry/wet cancellation notch falls far
  // below that floor; the transparent latency glide does not.
  Rig dry(block,source,unity,false);dry.recordAndPlay();dry.render(preRoll,false);
  std::vector<float> dryCap;dryCap.reserve(captureFrames);
  for(unsigned done=0;done<captureFrames;){
   const unsigned b=std::min(captureFrames-done,block);
   dry.render(b,false);
   for(unsigned i=0;i<b;++i)dryCap.push_back(dry.inL[i]);
   done+=b;
  }
  auto dryRms=[&](unsigned a,unsigned b){double s=0;for(unsigned i=a;i<b;++i)s+=double(dryCap[i])*dryCap[i];return b>a?std::sqrt(s/(b-a)):0.0;};
  double dryMinimum=1e9;
  for(unsigned first=0;first+window<=captureFrames;++first)dryMinimum=std::min(dryMinimum,dryRms(first,first+window));
  check(dryMinimum>.002,"transition content dry control is audible");
  Rig f(block,source,unity,true);f.recordAndPlay();f.render(preRoll,false);
  f.cap.reserve(captureFrames);f.insertC();
  for(unsigned done=0;done<captureFrames;){
   const unsigned b=std::min(captureFrames-done,block);
   f.render(b,false);
   for(unsigned i=0;i<b;++i)f.cap.push_back(f.inL[i]);
   done+=b;
  }
  for(float v:f.cap)check(std::isfinite(v),"transition content output is finite");
  auto rms=[&](unsigned a,unsigned b){double s=0;for(unsigned i=a;i<b;++i)s+=double(f.cap[i])*f.cap[i];return b>a?std::sqrt(s/(b-a)):0.0;};
  const double steady=rms(captureFrames-960,captureFrames);
  double minimum=1e9,peak=0;unsigned quietRun=0,maxQuietRun=0;
  for(unsigned first=0;first+window<=captureFrames;++first){minimum=std::min(minimum,rms(first,first+window));}
  for(float v:f.cap){peak=std::max(peak,std::abs((double)v));quietRun=std::abs((double)v)<1e-4?quietRun+1:0;maxQuietRun=std::max(maxQuietRun,quietRun);}
  std::cout<<"transition content "<<block<<" "<<(transient?"transient":"multitone")
           <<": steady "<<steady<<" dryMin32 "<<dryMinimum<<" min32 "<<minimum
           <<" ratioToDry "<<(dryMinimum>1e-9?minimum/dryMinimum:0)
           <<" peak "<<peak<<" maxQuietRun "<<maxQuietRun<<'\n';
  check(steady>.01&&peak>.05,"transition content program is audible");
  check(maxQuietRun<=8,"transition content must not mute or gap");
  check(minimum>=.5*dryMinimum,("opposed content insertion must not cancel below the dry floor: ratio "+std::to_string(minimum/dryMinimum)).c_str());
 }
}
// Pure-kernel unequal/opposite stereo insertion: the Engine mixer collapses the
// loop to mono, so linked-gain and per-channel cancellation are checked directly.
static void chainTransitionStereo(){
 using namespace aion;
 const CompressorValues unity{-100,1,0,.01f,.15f,1,1};
 constexpr unsigned frames=26000;
 for(double freq:{250.0,750.0}){
  const unsigned window=static_cast<unsigned>(std::lround(48000.0/(2.0*freq)));
  for(int mode:{0,1})for(unsigned offset:{0u,32u,64u,96u}){
  std::vector<float> left(frames+offset),right(frames+offset),outL(frames),outR(frames);
  for(unsigned n=0;n<left.size();++n){
   const double phase=2*3.141592653589793*freq*double(n+offset)/48000.0;
   left[n]=static_cast<float>(.4*std::sin(phase));
   right[n]=mode==0?static_cast<float>(-.2*std::sin(phase)):static_cast<float>(.2*std::sin(phase+1.5707963267948966));
  }
  Compressor c;check(c.prepare(48000,unity),"stereo transition prepare");
  c.beginTransitionIn();
  c.process(left.data(),right.data(),2,outL.data(),outR.data(),frames);
  for(unsigned n=0;n<frames;++n)check(std::isfinite(outL[n])&&std::isfinite(outR[n]),"stereo transition output is finite");
  auto rms=[&](const std::vector<float>& x,unsigned a,unsigned b){double s=0;for(unsigned i=a;i<b;++i)s+=double(x[i])*x[i];return std::sqrt(s/(b-a));};
  double minL=1e9,minR=1e9;
  for(unsigned first=0;first+window<=frames;++first){
   minL=std::min(minL,rms(outL,first,first+window));
   minR=std::min(minR,rms(outR,first,first+window));
  }
  const double steadyL=rms(outL,frames-960,frames),steadyR=rms(outR,frames-960,frames);
  std::cout<<"stereo transition "<<freq<<" mode "<<mode<<" offset "<<offset
           <<": min "<<minL<<"/"<<minR<<" steady "<<steadyL<<"/"<<steadyR<<'\n';
  check(minL>=.5*steadyL&&minR>=.5*steadyR,"stereo transition channels must not cancel");
  check(std::abs(std::abs(steadyR/steadyL)-0.5)<0.02,"stereo transition keeps the linked gain and input ratio");
  }
 }
 std::cout<<"PASS stereo insertion transition: unequal/opposite and quadrature channels stay linked, no cancellation\n";
}
// D2b5.4: removal must not jump latency instantly, and a fresh insertion after a
// completed removal must still glide without cancellation. A 750 Hz clip whose
// 6 ms wet path is opposed is captured through the whole half-second transition.
static void chainRemovalTransition(unsigned block){
 using namespace aion;
 const CompressorValues unity{-100,1,0,.01f,.15f,1,1};
 constexpr unsigned clipFrames=98304,transitionFrames=26000,window=32;
 struct Rig {
  std::unique_ptr<Engine> e=std::make_unique<Engine>();
  std::array<float,128> inL{},inR{};float* channels[2]={inL.data(),inR.data()};
  std::uint64_t frame=0;std::vector<float> cap;unsigned block;
  Rig(unsigned size,const CompressorValues& settings):block(size){
   e->prepare(48000,65536);e->setMonitoring(false);
   check(e->enqueue({0,1}),"removal transition master gain");
   LoopCommand c{LoopAction::signalChain,0,1,e->generation()};c.signalChain=normalizedSignalChain("QC");c.chainCheckEpoch=false;
   check(e->enqueueLoop(c),"removal transition initial QC chain");
   LoopCommand k{LoopAction::compressor,0,2,e->generation()};k.compressor={settings,true,0};k.compressorMask=compressorAllParameters;k.compressorCheckEpoch=false;
   check(e->enqueueLoop(k),"removal transition enable compressor");
  }
  void render(unsigned n,bool input){
   for(unsigned done=0;done<n;){
    const unsigned b=std::min(n-done,block);
    for(unsigned i=0;i<b;++i)inL[i]=inR[i]=input?static_cast<float>(.18*std::sin(2*3.141592653589793*750.0*static_cast<double>(frame+i)/48000.0)):0.0f;
    watch=true;e->process(channels,2,static_cast<int>(b),{},true);watch=false;
    frame+=b;done+=b;
   }
  }
  void recordAndPlay(){
   check(e->enqueueLoop({LoopAction::record,0,3,e->generation()}),"removal transition record");
   render(clipFrames,true);
   check(e->enqueueLoop({LoopAction::finish,0,4,e->generation()}),"removal transition finish");
   render(block,false);
   for(unsigned i=0;i<2000&&e->inspectAudioThread(0).track.state!=LoopState::stopped&&e->inspectAudioThread(0).track.state!=LoopState::playing;++i)render(block,false);
   check(e->enqueueLoop({LoopAction::play,0,5,e->generation()}),"removal transition play");
   for(unsigned i=0;i<2000&&e->inspectAudioThread(0).track.state!=LoopState::playing;++i)render(block,false);
  }
  void setChain(const char* order,std::uint32_t request){
   LoopCommand c{LoopAction::signalChain,0,request,e->generation()};c.signalChain=normalizedSignalChain(order);c.chainCheckEpoch=false;
   check(e->enqueueLoop(c),"removal transition chain");
  }
  std::vector<float> capture(unsigned frames,float& before){
   cap.clear();cap.reserve(frames);
   before=cap.empty()?0:cap.back();
   for(unsigned done=0;done<frames;){
    const unsigned b=std::min(frames-done,block);
    render(b,false);
    for(unsigned i=0;i<b;++i)cap.push_back(inL[i]);
    done+=b;
   }
   return cap;
  }
 };
 Rig f(block,unity);f.recordAndPlay();
 f.render(2048,false);
 // Steady wet reference and the sample immediately before the removal edit.
 std::vector<float> pre;float before=0;
 pre=f.capture(2048,before);
 auto rms=[&](const std::vector<float>& data,unsigned first,unsigned length){double s=0;for(unsigned i=0;i<length;++i)s+=double(data[first+i])*data[first+i];return std::sqrt(s/length);};
 const double steady=rms(pre,pre.size()-960,960);
 check(steady>.02,"removal transition steady wet reference");
 // Full removal glide.
 f.setChain("Q",10);
 float beforeRemoval=pre.back();
 std::vector<float> removed=f.capture(transitionFrames,beforeRemoval);
 check(removed.size()==transitionFrames,"removal transition capture length");
 double removalMin=1e9,removalStep=std::abs(double(removed[0])-double(pre.back()));
 for(unsigned first=0;first+window<=removed.size();++first)removalMin=std::min(removalMin,rms(removed,first,window));
 for(std::size_t i=1;i<removed.size();++i)removalStep=std::max(removalStep,std::abs(double(removed[i])-double(removed[i-1])));
 // Wait past the tail, then insert the stage again as a fresh instance.
 f.render(transitionFrames,false);
 f.render(1,false);float beforeInsertion=f.inL[0];
 f.setChain("QC",11);
 std::vector<float> inserted=f.capture(transitionFrames,beforeInsertion);
 double insertionMin=1e9,insertionStep=std::abs(double(inserted[0])-double(beforeInsertion));unsigned insertionStepAt=0;
 for(unsigned first=0;first+window<=inserted.size();++first)insertionMin=std::min(insertionMin,rms(inserted,first,window));
 for(std::size_t i=1;i<inserted.size();++i){const double d=std::abs(double(inserted[i])-double(inserted[i-1]));if(d>insertionStep){insertionStep=d;insertionStepAt=(unsigned)i;}}
 const auto receipt=f.e->inspectAudioThread(0).track;
 std::cout<<"removal transition "<<block<<": steady "<<steady
          <<" removalMin "<<removalMin<<" removalStep "<<removalStep
          <<" insertionMin "<<insertionMin<<" insertionStep "<<insertionStep<<" at "<<insertionStepAt<<'\n';
 check(std::isfinite(removalMin)&&std::isfinite(insertionMin),"removal transition output is finite");
 check(removalMin>=.5*steady,"removal glide must not cancel or mute the program");
 check(insertionMin>=.5*steady,"fresh insertion after a completed removal must not cancel or mute");
 check(removalStep<=.05,("removal glide must not jump latency: step "+std::to_string(removalStep)).c_str());
 check(insertionStep<=.05,("fresh insertion must not jump latency: step "+std::to_string(insertionStep)).c_str());
}
// D2b5.4 lifecycle: every cancellation/replacement path must stay finite and
// bounded while an insertion or removal glide is in flight, without reviving
// stale output or disturbing source/history ownership.
static void chainTransitionLifecycle(unsigned block){
 using namespace aion;
 const CompressorValues unity{-100,1,0,.01f,.15f,1,1};
 constexpr unsigned clipFrames=32768;
 struct Rig {
  std::unique_ptr<Engine> e=std::make_unique<Engine>();
  std::array<float,128> inL{},inR{};float* channels[2]={inL.data(),inR.data()};
  std::uint64_t frame=0;unsigned block,request=1;
  Rig(unsigned size,const CompressorValues& settings,bool withCompressor=true):block(size){
   e->prepare(48000,65536);e->setMonitoring(false);
   check(e->enqueue({0,1}),"lifecycle master gain");
   LoopCommand c{LoopAction::signalChain,0,1,e->generation()};c.signalChain=normalizedSignalChain("Q");c.chainCheckEpoch=false;
   check(e->enqueueLoop(c),"lifecycle initial Q chain");
   if(withCompressor){LoopCommand k{LoopAction::compressor,0,2,e->generation()};k.compressor={settings,true,0};k.compressorMask=compressorAllParameters;k.compressorCheckEpoch=false;
   check(e->enqueueLoop(k),"lifecycle enable compressor while absent");}
  }
  void render(unsigned n,bool input=true){
   for(unsigned done=0;done<n;){
    const unsigned b=std::min(n-done,block);
    for(unsigned i=0;i<b;++i)inL[i]=inR[i]=input?static_cast<float>(.18*std::sin(2*3.141592653589793*750.0*static_cast<double>(frame+i)/48000.0)):0.0f;
    watch=true;e->process(channels,2,static_cast<int>(b),{},true);watch=false;
    frame+=b;done+=b;
   }
  }
  void recordAndPlay(){
   check(e->enqueueLoop({LoopAction::record,0,3,e->generation()}),"lifecycle record");
   render(clipFrames,true);
   check(e->enqueueLoop({LoopAction::finish,0,4,e->generation()}),"lifecycle finish");
   render(block,false);
   for(unsigned i=0;i<2000&&e->inspectAudioThread(0).track.state!=LoopState::stopped&&e->inspectAudioThread(0).track.state!=LoopState::playing;++i)render(block,false);
   check(e->enqueueLoop({LoopAction::play,0,5,e->generation()}),"lifecycle play");
   for(unsigned i=0;i<2000&&e->inspectAudioThread(0).track.state!=LoopState::playing;++i)render(block,false);
  }
  void chain(const char* order){LoopCommand c{LoopAction::signalChain,0,request++,e->generation()};c.signalChain=normalizedSignalChain(order);c.chainCheckEpoch=false;check(e->enqueueLoop(c),"lifecycle chain");}
  void comp(bool enabled){LoopCommand c{LoopAction::compressor,0,request++,e->generation()};c.compressor={CompressorValues{-100,1,0,.01f,.15f,1,1},enabled,0};c.compressorMask=compressorAllParameters;c.compressorCheckEpoch=false;check(e->enqueueLoop(c),"lifecycle compressor");}
  void action(LoopAction op){check(e->enqueueLoop({op,0,request++,e->generation()}),"lifecycle action");}
  float peak()const{float p=0;for(unsigned i=0;i<block;++i)p=std::max({p,std::abs(inL[i]),std::abs(inR[i])});return p;}
  void finite(const char* label)const{for(unsigned i=0;i<block;++i)check(std::isfinite(inL[i])&&std::isfinite(inR[i]),label);}
  CompressorTransition transition()const{return e->inspectAudioThread(0).track.compressorTransitions[0];}
  CompressorTransition previousTransition()const{return e->inspectAudioThread(0).track.compressorTransitions[1];}
 };
 // Disable during the insertion glide must reach audio: the stage is bypassed
 // after the short dezipper and then matches an independent dry twin.
 {
  Rig wet(block,unity,true),dry(block,unity,false);
  wet.recordAndPlay();dry.recordAndPlay();
  auto both=[&](unsigned n){for(unsigned done=0;done<n;){const unsigned b=std::min(n-done,block);wet.render(b,false);dry.render(b,false);done+=b;}};
  both(2048);wet.chain("QC");both(2048);
  const float before=wet.inL[block-1];
  wet.comp(false);both(1);
  const double step=std::abs(double(wet.inL[0])-double(before));
  both(480+block);both(block);
  for(unsigned i=0;i<block;++i)check(std::abs(wet.inL[i]-dry.inL[i])<1e-6&&std::abs(wet.inR[i]-dry.inR[i])<1e-6,"disable during insertion reaches the dry chain after the dezipper");
  const auto tr=wet.transition();
  check(step<=.06,("disable during insertion boundary step "+std::to_string(step)).c_str());
  check(tr.completed&&!tr.active&&tr.direction<0&&tr.total>0&&tr.total<=480&&tr.nominalTotal==480,"disable during insertion records its completed short dezipper");
  check(tr.endFrame==tr.startFrame+tr.total,"disable during insertion receipt end");
  wet.comp(true);both(2000);
  check(wet.peak()>0.001f,"re-enable keeps the program audible");
  const auto t=wet.e->inspectAudioThread(0).track;check(t.state==LoopState::playing&&t.length==clipFrames,"disable/re-enable owns the same clip");
 }
 // Disable during the removal glide must shorten the retained wet tail and reach
 // the dry chain, not keep a disabled removed effect processing.
 {
  Rig wet(block,unity,true),dry(block,unity,false);
  wet.recordAndPlay();dry.recordAndPlay();
  auto both=[&](unsigned n){for(unsigned done=0;done<n;){const unsigned b=std::min(n-done,block);wet.render(b,false);dry.render(b,false);done+=b;}};
  both(2048);wet.chain("QC");both(26000);wet.chain("Q");both(2048);
  const float before=wet.inL[block-1];
  wet.comp(false);both(1);
  const double step=std::abs(double(wet.inL[0])-double(before));
  both(480+block);both(block);
  for(unsigned i=0;i<block;++i)check(std::abs(wet.inL[i]-dry.inL[i])<1e-6&&std::abs(wet.inR[i]-dry.inR[i])<1e-6,"disable during removal reaches the dry chain after the dezipper");
  const auto tr=wet.transition();
  check(step<=.06,("disable-during-removal boundary step "+std::to_string(step)).c_str());
  check(tr.completed&&!tr.active&&tr.direction<0&&tr.total>0&&tr.total<=480&&tr.nominalTotal==480,"disable during removal records its completed short tail");
  check(tr.endFrame==tr.startFrame+tr.total,"disable during removal receipt end");
  const auto t=wet.e->inspectAudioThread(0).track;
  check(!t.compressor.enabled&&!t.signalChain.contains('C'),"disabled removed effect state is dry and has no C");
 } // Remove during the insertion glide, then reinsert while the removal glide runs:
 // the interrupted removal receipt keeps its actual end, and the reversal reports
 // only the duration it will actually run.
 {
  Rig f(block,unity);f.recordAndPlay();f.render(2048,false);f.chain("QC");f.render(1500,false);
  f.chain("Q");f.render(1200,false);f.chain("QC");f.render(4000,false);
  f.finite("rapid remove/reinsert during transitions");check(f.peak()>0.001f,"rapid remove/reinsert keeps the program audible");
  const auto t=f.e->inspectAudioThread(0).track;check(t.signalChain==normalizedSignalChain("QC")&&t.state==LoopState::playing,"rapid edit reaches audio and keeps playing");
  const auto current=f.transition(),interrupted=f.previousTransition();
  check(interrupted.cancelled&&interrupted.direction<0&&interrupted.endFrame==interrupted.startFrame+1200,"interrupted removal receipt keeps its actual end");
  check(current.active&&current.direction>0&&current.total>0&&current.total<=current.nominalTotal,"reversal insertion receipt reports its actual remaining duration");
 }
 // STOP then replay must not leave the kernel at fake zero latency: removal starts
 // the full glide from the fixed 6 ms wet path, at a nonzero source phase.
 {
  Rig f(block,unity);f.recordAndPlay();f.render(2048,false);f.chain("QC");f.render(26000,false);
  f.action(LoopAction::stop);f.render(2048,false);f.action(LoopAction::play);f.render(2048,false);
  f.render(16,false);const float previous=f.inL[15];
  f.chain("Q");f.render(block,false);
  const double step=std::abs(double(f.inL[0])-double(previous));
  const auto tr=f.transition();
  check(tr.active&&tr.direction<0&&tr.nominalTotal==24000&&tr.total>=23900,"removal after STOP/replay starts the full glide");
  check(step<=0.05,("removal after STOP/replay must not skip the latency glide: step "+std::to_string(step)).c_str());
  std::vector<float> tail;tail.reserve(24000);
  for(unsigned done=0;done<24000;){const unsigned b=std::min(24000-done,block);f.render(b,false);for(unsigned i=0;i<b;++i)tail.push_back(f.inL[i]);done+=b;}
  double minEnvelope=1e9;
  for(unsigned first=0;first+32<=tail.size();++first){double sum=0;for(unsigned i=first;i<first+32;++i)sum+=double(tail[i])*tail[i];minEnvelope=std::min(minEnvelope,std::sqrt(sum/32));}
  check(minEnvelope>=0.045,("removal after STOP/replay must not cancel or gap: min "+std::to_string(minEnvelope)).c_str());
 }
 // Reversing a 1500-sample insertion reports the actual remaining removal duration,
 // not the nominal full glide; [start,end] is therefore a real capture window.
 {
  Rig f(block,unity);f.recordAndPlay();f.render(2048,false);f.chain("QC");f.render(1500,false);
  f.chain("Q");f.render(block,false);
  const auto tr=f.transition();
  check(tr.active&&!tr.cancelled&&!tr.completed&&tr.direction<0,"reversal begins an active removal receipt");
  check(tr.total==1500,("reversal must report its actual remaining duration, got "+std::to_string(tr.total)).c_str());
  check(tr.remaining==tr.total-block,("reversal remaining must match one block, got "+std::to_string(tr.remaining)).c_str());
  check(tr.endFrame==tr.startFrame+tr.total,"reversal end must equal start plus its actual duration");
  check(tr.nominalTotal==24000,"reversal keeps the nominal full glide separate");
 }
 // A new edit retains the completed receipt it replaces, not an older cancellation.
 {
  Rig f(block,unity);f.recordAndPlay();f.render(2048,false);f.chain("QC");f.render(24128,false);
  const auto completed=f.transition();check(completed.completed&&!completed.active,"insertion completion receipt is terminal");
  f.chain("Q");f.render(block,false);const auto previous=f.previousTransition();
  check(previous.request==completed.request&&previous.completed&&!previous.cancelled,"completed receipt survives the next transition");
  check(previous.startFrame==completed.startFrame&&previous.endFrame==completed.endFrame,"completed receipt retains its exact frame interval");
 }
 // STOP ALL and panic during the insertion glide.
 {
  Rig f(block,unity);f.recordAndPlay();f.render(2048,false);f.chain("QC");f.render(1500,false);
  f.action(LoopAction::stopAll);f.render(1024,false);
  for(unsigned i=0;i<block;++i)check(f.inL[i]==0&&f.inR[i]==0,"STOP ALL during transition cannot revive output");
  f.finite("STOP ALL transition output");check(f.e->inspectAudioThread(0).track.state==LoopState::stopped,"STOP ALL transition state");
 }
 // DEL during the insertion glide.
 {
  Rig f(block,unity);f.recordAndPlay();f.render(2048,false);f.chain("QC");f.render(1500,false);
  f.action(LoopAction::clear);f.render(2048,false);
  for(unsigned i=0;i<block;++i)check(f.inL[i]==0&&f.inR[i]==0,"DEL during transition leaves silence");
  f.finite("DEL transition output");check(f.e->inspectAudioThread(0).track.state==LoopState::empty,"DEL transition state");
 }
 // Source restart/retrigger during the insertion glide: persist, finite, still playing.
 {
  Rig f(block,unity);f.recordAndPlay();f.render(2048,false);f.chain("QC");f.render(1500,false);
  f.action(LoopAction::retrigger);f.render(3000,false);
  f.finite("retrigger during insertion glide");const auto t=f.e->inspectAudioThread(0).track;
  check(t.state==LoopState::playing&&t.length==clipFrames,"retrigger keeps the same playing source");
  check(f.peak()>0.001f,"retrigger keeps the program audible through the glide");
 }
 // Production prepare during the insertion glide clears the transition and stops.
 {
  Rig f(block,unity);f.recordAndPlay();f.render(2048,false);f.chain("QC");f.render(1500,false);
  f.e->prepare(48000,65536);f.render(block,false);
  for(unsigned i=0;i<block;++i)check(f.inL[i]==0&&f.inR[i]==0,"prepare during transition leaves silence");
  f.finite("prepare transition output");
 }
 std::cout<<"PASS compressor transition lifecycle "<<block<<": disable/re-enable, rapid remove/reinsert, STOP ALL, DEL, retrigger and prepare during a glide\n";
}
// Transitions and their receipts use an exact audio-sample clock at every rate.
static void transitionSampleClock(){
 using namespace aion;
 for(double rate:{8000.,44100.,48000.,96000.,384000.}){
  const unsigned total=static_cast<unsigned>(rate*.5);
  for(unsigned chunk:{1u,64u,128u}){
   Compressor c;check(c.prepare(rate,compressorDefaults()),"transition clock prepare");
   std::array<float,128> l{},r{};
   auto advance=[&](unsigned count){while(count){const unsigned n=std::min(count,chunk);c.process(l.data(),r.data(),2,l.data(),r.data(),n);count-=n;}};
   c.beginTransitionIn();check(c.transitionRemainingFrames()==total,"insertion announces exact sample duration");
   advance(total-1);check(c.transitioning()&&c.transitionRemainingFrames()==1,"insertion has exactly one final sample");
   advance(1);check(!c.transitioning()&&c.transitionRemainingFrames()==0,"insertion completes at its advertised sample");
   c.beginTransitionOut();advance(total-1);check(c.transitioning()&&c.transitionRemainingFrames()==1,"removal has exactly one final sample");
   advance(1);check(!c.transitioning(),"removal completes at its advertised sample");
   c.beginTransitionIn();advance(1500);c.beginTransitionOut();check(c.transitionRemainingFrames()==1500,"reverse duration is exact");
   advance(1500);check(!c.transitioning(),"reverse completes at exact endpoint");
   c.beginTransitionIn();c.beginTransitionOut();check(!c.transitioning()&&c.transitionRemainingFrames()==0,"zero-length reversal has no phantom audio sample");
  }
 }
 std::cout<<"PASS exact compressor transition sample clock: five rates, 1/64/128 chunks and reversals\n";
}
static void manualCompressorToggle(unsigned block){
 using namespace aion;
 constexpr unsigned clipFrames=32768;
 const std::array<std::pair<const char*,CompressorValues>,2> presets{{{"unity",CompressorValues{-100,1,0,.01f,.15f,1,1}},{"voice",CompressorValues{-18,3.5f,10,.008f,.12f,3.5f,1}}}};
 struct Probe {
  std::unique_ptr<Engine> e=std::make_unique<Engine>();
  std::array<float,128> inL{},inR{};float* channels[2]={inL.data(),inR.data()};
  std::uint64_t frame=0;unsigned block,request=1;bool enabled=false;CompressorValues values{};std::uint32_t lastRequest=0;
  Probe(unsigned b,const CompressorValues& v,bool start):block(b),values(v),enabled(start){
   e->prepare(48000,65536);e->setMonitoring(false);
   check(e->enqueue({0,1}),"manual toggle master gain");
   LoopCommand c{LoopAction::signalChain,0,1,e->generation()};c.signalChain=normalizedSignalChain("QC");c.chainCheckEpoch=false;
   check(e->enqueueLoop(c),"manual toggle QC");
   LoopCommand k{LoopAction::compressor,0,2,e->generation()};k.compressor={v,start,0};k.compressorMask=compressorAllParameters;k.compressorCheckEpoch=false;
   check(e->enqueueLoop(k),"manual toggle initial compressor");
  }
  void render(unsigned n,bool input=true){
   for(unsigned done=0;done<n;){
    const unsigned b=std::min(n-done,block);
    for(unsigned i=0;i<b;++i)inL[i]=inR[i]=input?static_cast<float>(.18*std::cos(2*3.141592653589793*440.0*static_cast<double>(frame+i)/48000.0)):0.0f;
    watch=true;e->process(channels,2,static_cast<int>(b),{},true);watch=false;
    frame+=b;done+=b;
   }
  }
  void renderCapture(unsigned n,std::vector<float>& out){for(unsigned done=0;done<n;){const unsigned b=std::min(n-done,block);render(b,false);out.insert(out.end(),inL.begin(),inL.begin()+b);done+=b;}}
  void recordAndPlay(){
   check(e->enqueueLoop({LoopAction::record,0,3,e->generation()}),"manual toggle record");
   render(clipFrames,true);
   check(e->enqueueLoop({LoopAction::finish,0,4,e->generation()}),"manual toggle finish");
   render(block,false);
   for(unsigned i=0;i<2000&&e->inspectAudioThread(0).track.state!=LoopState::stopped&&e->inspectAudioThread(0).track.state!=LoopState::playing;++i)render(block,false);
   check(e->enqueueLoop({LoopAction::play,0,5,e->generation()}),"manual toggle play");
   for(unsigned i=0;i<2000&&e->inspectAudioThread(0).track.state!=LoopState::playing;++i)render(block,false);
  }
  void chain(const char* order){LoopCommand c{LoopAction::signalChain,0,request++,e->generation()};c.signalChain=normalizedSignalChain(order);c.chainCheckEpoch=false;check(e->enqueueLoop(c),"manual toggle chain");}
  int toggle(){const int dir=enabled?-1:1;lastRequest=request;LoopCommand c{LoopAction::compressor,0,request++,e->generation()};c.compressor={values,!enabled,0};c.compressorMask=compressorAllParameters;c.compressorCheckEpoch=false;check(e->enqueueLoop(c),"manual toggle command");enabled=!enabled;return dir;}
 };
 auto rms=[](const std::vector<float>& v){double sum=0;for(float x:v)sum+=double(x)*x;return std::sqrt(sum/double(v.size()));};
 auto checkReceipt=[&](Probe& f,int dir,const char* label){
  const auto tr=f.e->inspectAudioThread(0).track.compressorTransitions[0];
  check(tr.request==f.lastRequest,std::string(label)+": manual receipt request identity");
  check(tr.request==f.e->inspectAudioThread(0).track.compressorRequest,std::string(label)+": manual receipt matches committed compressor request");
  check(tr.direction==dir,std::string(label)+": manual receipt direction");
  check(tr.nominalTotal==480,std::string(label)+": manual nominal dezipper 480 frames");
  check(tr.total>0&&tr.total<=tr.nominalTotal,std::string(label)+": manual actual duration inside nominal");
  check(tr.completed&&!tr.cancelled&&!tr.active,std::string(label)+": manual dezipper completed");
  check(tr.endFrame==tr.startFrame+tr.total,std::string(label)+": manual receipt end equals start+actual");
 };
 auto checkSmooth=[&](double step,double before,double after,double post,const char* label){
  check(step<=.06,(std::string(label)+": manual boundary step "+std::to_string(step)).c_str());
  check(post>=.5*std::min(before,after),(std::string(label)+": manual post window below dry/steady "+std::to_string(post)).c_str());
  check(post<=1.25*std::max(before,after),(std::string(label)+": manual post window above dry/steady "+std::to_string(post)).c_str());
 };
 // Settled enabled/disabled, both presets, eight genuinely different 440 Hz phases.
 for(const auto& [name,values]:presets)for(bool start:{true,false}){
  Probe f(block,values,start);f.recordAndPlay();f.render(26000,false);
  std::vector<float> pre;f.renderCapture(240,pre);
  double worstStep=0,worstRatio=1e9;
  for(unsigned n=0;n<8;++n){
   const double before=rms(pre);const float last=pre.back();
   const int dir=f.toggle();
   std::vector<float> post;f.renderCapture(240,post);
   const double step=std::abs(double(post[0])-double(last));
   f.render(4096,false);
   std::vector<float> after;f.renderCapture(240,after);
   const double postRms=rms(post);
   checkSmooth(step,before,rms(after),postRms,(std::string("settled ")+name+" toggle "+std::to_string(n)).c_str());
   checkReceipt(f,dir,(std::string("settled ")+name+" toggle "+std::to_string(n)).c_str());
   worstStep=std::max(worstStep,step);worstRatio=std::min(worstRatio,postRms/std::min(before,rms(after)));
   pre=after;
  }
  std::cout<<"manual toggle settled "<<block<<" "<<name<<" start="<<start<<" worstStep="<<worstStep<<" worstRatio="<<worstRatio<<"\n";
 }
 // Manual disable during a live insertion (2400 of the 0.5 s in-glide) and a live
 // removal (2400 of the 0.5 s out-glide). The retarget must preserve the current
 // wet position, report the shorter actual duration and stay continuous.
 auto glideCase=[&](const char* label,bool insertion){
  Probe f(block,presets[1].second,true);f.recordAndPlay();
  if(insertion){f.chain("Q");f.render(26000,false);f.chain("QC");}
  else{f.render(26000,false);f.chain("Q");}
  f.render(2400,false);
  std::vector<float> pre;f.renderCapture(240,pre);const float last=pre.back();
  f.toggle();
  std::vector<float> post;f.renderCapture(240,post);
  const double step=std::abs(double(post[0])-double(last));
  f.render(4096,false);std::vector<float> after;f.renderCapture(240,after);
  checkSmooth(step,rms(pre),rms(after),rms(post),label);
  const auto tr=f.e->inspectAudioThread(0).track.compressorTransitions[0];
  check(tr.request==f.lastRequest&&tr.direction==-1&&tr.nominalTotal==480,std::string(label)+": manual glide receipt identity");
  check(tr.completed&&!tr.active&&tr.total>0&&tr.total<480,std::string(label)+": manual glide has the shorter actual duration");
  check(tr.endFrame==tr.startFrame+tr.total,std::string(label)+": manual glide end equals start+actual");
  std::cout<<"manual toggle glide "<<block<<" "<<label<<" step="<<step<<" actual="<<tr.total<<" nominal="<<tr.nominalTotal<<"\n";
 };
 glideCase("disable during insertion",true);
 glideCase("disable during removal",false);
 // Rapid disable then re-enable inside the short bypass dezipper: the interrupted
 // out receipt keeps its actual end and the reverse in completes smoothly.
 {
  Probe f(block,presets[1].second,true);f.recordAndPlay();f.render(26000,false);
  const int outDir=f.toggle();f.render(120,false);
  std::vector<float> pre;f.renderCapture(240,pre);const float last=pre.back();
  const int inDir=f.toggle();
  std::vector<float> post;f.renderCapture(240,post);
  const double step=std::abs(double(post[0])-double(last));
  f.render(4096,false);std::vector<float> after;f.renderCapture(240,after);
  check(outDir==-1&&inDir==1,"rapid manual toggle directions");
  checkSmooth(step,rms(pre),rms(after),rms(post),"rapid manual re-enable");
  const auto prior=f.e->inspectAudioThread(0).track.compressorTransitions[1];
  check(prior.direction==-1&&prior.cancelled&&prior.endFrame<=f.e->inspectAudioThread(0).track.compressorTransitions[0].startFrame,"rapid re-enable keeps the interrupted out receipt end");
  checkReceipt(f,inDir,"rapid manual re-enable");
  std::cout<<"manual toggle rapid "<<block<<" step="<<step<<" outActual="<<prior.total<<" inActual="<<f.e->inspectAudioThread(0).track.compressorTransitions[0].total<<"\n";
 }
 std::cout<<"PASS manual compressor enable/disable dezipper "<<block<<": settled both presets/states, live insertion and removal, rapid reverse, exact own receipts, zero boundary jump\n";
}
int main(){
 using namespace aion;
 transitionSampleClock();
 primingDomain();
 primingPhaseMatrix();
 for(unsigned block:{64u,128u}){compressorOnset(block);liveEffectsBank(block);}
 for(unsigned block:{64u,128u})chainTransitionEnvelope(block);
 for(unsigned block:{64u,128u})chainRemovalTransition(block);
 for(unsigned block:{64u,128u})chainTransitionContent(block);
 for(unsigned block:{64u,128u})chainTransitionLifecycle(block);
 for(unsigned block:{64u,128u})manualCompressorToggle(block);
 chainTransitionStereo();
 for(unsigned block:{64u,128u})chainHistoryProvenance(block);
 for(unsigned block:{64u,128u})for(auto action:{LoopAction::overdub,LoopAction::substitute,LoopAction::multiply,LoopAction::stop})liveStateControls(block,action);
 for(unsigned block:{64u,128u}){for(unsigned p=0;p<7;++p)midiCompressorControls(block,p);persistentChain(block);}
 for(unsigned block:{64u,128u}){
  auto e=std::make_unique<Engine>();e->prepare(48000,65536);e->setMonitoring(false);
  std::array<float,128> l{},r{};float* audio[]{l.data(),r.data()};
  auto render=[&]{l.fill(0);r.fill(0);watch=true;e->process(audio,2,block,{},true);watch=false;};
  std::array<EqSettings,20> eq{};std::array<CompressorSettings,20> comp{};
  eq[19]={eqPresetValues(8),true,8};comp[19]={compressorPresetValues(8),true,8};
  unsigned accepted=0;while(e->enqueueLoop({LoopAction::volume,0,10,e->generation()}))++accepted;
  check(accepted==255&&!e->enqueueEffectsBank(eq,comp,100),"full queue rejects combined restore atomically");
  for(unsigned n=0;n<5;++n)render();
  check(e->inspectAudioThread(19).track.equalizer==EqSettings{}&&e->inspectAudioThread(19).track.compressor==CompressorSettings{},"rejected bank publishes neither EQ nor compressor prefix");
  check(e->enqueueEffectsBank(eq,comp,100),"combined restore accepted after drain");render();
  check(e->inspectAudioThread(19).track.equalizer==eq[19]&&e->inspectAudioThread(19).track.compressor==comp[19],"both restored on expanded track");
  LoopCommand c{LoopAction::compressor,19,200,e->generation()};c.compressor=comp[19];c.compressor.values[0]=-70;c.compressor.preset=0;c.compressorMask=0;
  check(e->enqueueLoop(c),"invalid mask enters bounded queue");render();check(e->inspectAudioThread(19).track.compressor==comp[19],"unmasked mutation rolls back entire settings");
  c.compressorMask=compressorAllParameters;c.compressorClearEpoch=1;check(e->enqueueLoop(c),"stale epoch enters queue");render();check(e->inspectAudioThread(19).track.compressor==comp[19],"stale ownership cannot change compressor");
  check(e->enqueueLoop({LoopAction::clear,19,201,e->generation()}),"DEL accepted");render();check(e->inspectAudioThread(19).track.compressor==CompressorSettings{},"DEL resets compressor settings and runtime");
  // Short arming cancellation retains selected effects; explicit deletion does not.
  auto bank=std::make_unique<LoopBank>();bank->prepare(262144,0,48000);SyncSettings sync;sync.mode=SyncMode::fixed;sync.bars=1;bank->configureSync(sync);
  for(unsigned i=0;i<64;++i)bank->tick({});
  check(bank->setCompressor(0,comp[19],compressorAllParameters,1,0),"configure before ARM");
  for(auto action:{LoopAction::finish,LoopAction::stop,LoopAction::stopAll}){
   watch=true;check(bank->apply(LoopAction::record,0),"arm with compressor");check(bank->trackView(0).state==LoopState::armed,"armed grid");check(bank->apply(action,0),"cancel ARM");bank->tick({});watch=false;
   check(bank->trackView(0).state==LoopState::empty&&bank->trackView(0).compressor==comp[19],"cancel preserves configured compressor");
  }
 }
 check(operations==0,"callback new/delete prohibited");
 std::cout<<"PASS connected compressor: live OD/SUB/MULT/STOP PCM, raw export, MIDI offsets/learn, combined restore atomicity, epoch/mask rollback and no callback new/delete\n";
}
