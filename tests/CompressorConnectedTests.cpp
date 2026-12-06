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
static void check(bool b,const char* m){if(!b){std::cerr<<m<<'\n';std::exit(1);}}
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
    LoopCommand eq{LoopAction::compressor,0,5,wet->generation()};eq.compressor=settings;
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
 CompressorSettings settings{compressorPresetValues(3),true,3};LoopCommand c{LoopAction::compressor,0,4,wet->generation()};c.compressor=settings;check(wet->enqueueLoop(c),"connect after EQ");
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
 // Accepted path: C is present but disabled, so one full lookahead of current
 // pre-stage input exists and must keep priming exactly (no new transition).
 {
  f.reset("QC",1);f.moveTo(1500);f.capture=true;
  check(f.setCompressor(unity,true,10),"present-disabled live enable");const auto w=[&]{f.render(2048,false);f.capture=false;return f.analyze();}();
  check(w.finite&&w.quiet<=8&&w.peak>.02,"present-disabled live enable keeps accepted priming");
  check(w.first375>.05,"present-disabled live enable is primed from its real 375 Hz history");
  f.ownership("present-disabled enable leaves source ownership unchanged");
 }
 // Removed while playing, wait beyond the lookahead, reinsert enabled: the new
 // stage has no valid history. It must pass dry for one lookahead (no gap) and
 // settle at the current program, never pre-removal content.
 auto removedThenInserted=[&](Fixture& f,bool insertEnabled,bool delayedEnable,bool bank){
  f.reset("QC",1);f.moveTo(1200);
  check(f.setCompressor(unity,true,10),"warm compressor before removal");f.render(2048,false);
  f.moveTo(3800);check(f.setChain("Q",11),"remove compressor while playing");f.render(1024,false);
  f.moveTo(5200);f.capture=true;
  if(bank){
   std::array<EqSettings,LoopBank::trackCount> eq{};std::array<CompressorSettings,LoopBank::trackCount> comp{};std::array<SignalChain,LoopBank::trackCount> chains{};
   for(unsigned i=0;i<LoopBank::trackCount;++i)chains[i]=normalizedSignalChain("Q");
   chains[0]=normalizedSignalChain("QC");comp[0]={unity,insertEnabled,0};
   check(f.e->enqueueEffectsBank(eq,comp,chains,100),"effects bank inserts compressor while playing");
  }else{
   check(f.setChain("QC",12),"reinsert compressor while playing");
   if(!insertEnabled)check(f.setCompressor(unity,false,13),"reinserted compressor disabled");
  }
  if(!bank&&!insertEnabled){if(delayedEnable)f.render(block,false);check(f.setCompressor(unity,true,14),"enable after reinsertion");}
  const auto pos=f.position();check(pos>=5200&&pos<boundary+clipFrames/2,"reinsertion happens in the 750 Hz program");
  f.render(2048,false);f.capture=false;const auto w=f.analyze();
  f.ownership("compressor reinsertion leaves source ownership unchanged");
  return w;
 };
 {
  const auto w=removedThenInserted(f,true,false,false);
  check(w.finite&&w.quiet<=8,"reinsert-enabled leaves no lookahead silence gap");
  check(w.first750>=.9*reference.first750&&w.first375<=1.25*reference.first375,"reinsert-enabled publishes current 750 Hz program, never stale 375 Hz history");
  check(w.rmsTail>=.9*reference.rmsTail&&w.rmsTail<=1.1*reference.rmsTail,"reinsert-enabled settles at the dry/steady program level");
  check(w.step<=reference.step*1.5+1e-6,"reinsert-enabled adds no discontinuity beyond the source's own step");
 }
 {
  const auto w=removedThenInserted(f,false,false,false);
  check(w.finite&&w.quiet<=8,"reinsert-disabled immediate enable leaves no gap");
  check(w.first750>=.9*reference.first750&&w.first375<=1.25*reference.first375,"immediate enable cannot prime from pre-removal history");
  check(w.step<=reference.step*1.5+1e-6,"immediate enable transition step stays bounded");
 }
 {
  const auto w=removedThenInserted(f,false,true,false);
  check(w.finite&&w.quiet<=8,"short-delayed enable leaves no gap");
  check(w.first750>=.9*reference.first750&&w.first375<=1.25*reference.first375,"short-delayed enable cannot mix stale history");
 }
 {
  const auto w=removedThenInserted(f,true,false,true);
  check(w.finite&&w.quiet<=8,"effects-bank insertion leaves no lookahead gap");
  check(w.first750>=.9*reference.first750&&w.first375<=1.25*reference.first375,"effects-bank insertion publishes current program, never stale history");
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
  check(w.first750>=.9*reference.first750&&w.first375<=1.25*reference.first375,"first insertion uses the current program only");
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
int main(){
 using namespace aion;

 primingDomain();
 primingPhaseMatrix();
 for(unsigned block:{64u,128u}){compressorOnset(block);liveEffectsBank(block);}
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
