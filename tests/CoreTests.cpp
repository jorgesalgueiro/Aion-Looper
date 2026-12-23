#include "core/Engine.h"
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <string_view>
#include <thread>
#include <vector>
thread_local bool watch=false;
std::atomic<bool> failWorkerAllocation{false};
std::atomic<bool> holdWorkerAllocation{false};
std::atomic<unsigned> heldWorkerAllocations{0};
const auto testRunnerThread=std::this_thread::get_id();
std::atomic<int> allocations{0};
void* operator new(std::size_t n) {
 if(!watch&&holdWorkerAllocation.load()&&std::this_thread::get_id()!=testRunnerThread){
  heldWorkerAllocations.fetch_add(1);while(holdWorkerAllocation.load())std::this_thread::yield();
 }
 if(watch) ++allocations; if(!watch && failWorkerAllocation.exchange(false))throw std::bad_alloc(); if(auto* p=std::malloc(n == 0 ? 1 : n)) return p; throw std::bad_alloc(); }
void operator delete(void* p) noexcept { if(watch) ++allocations; std::free(p); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }
static void check(bool ok, const char* what) { if(!ok) { std::cerr<<what<<'\n'; std::exit(1); } }
void loopTests();
void reverseTests();
void historyTests();
void multiplyTests();
void syncTests();
void metronomeTests();
void meterTests();
void loopStripMeterTests();
void meterWindowTests();
void meterTransferTests();
void meterSourceTests();
void meterGraphTests();
void meterBufferTests();
void meterPlaybackTests();
void meterStopTests();
void meterPanicTests();
void meterQueuedTests();
void meterOverlapTests();
void normPendingTests();
void queuedNormTests();
void staleNormTests();
void lateHistoryTests();
void stoppingNormTests();
void stoppingHistoryTests();
void stoppingMultiplyTests();
void queuedStopMultiplyTests();
void queuedStopHistoryTests();
void pendingRetriggerTests();
void queuedEarlyRestartTests();
void prebirthNormTests();
void queuedHistoryTests();
void postbirthHistoryTests();
void prebirthMultiplyTests();
void postbirthMultiplyTests();
void queuedMultiplyInputTests(bool gatedOnly=false);
void playbackClockTests();
void callbackAudibleTimeTests();
void callbackClockTests();
void outputLatencyTests();
void deviceCallbackScopeTests();
void countInTests();
void startPhaseTests();
void stutterTests();
void exportTests();
void wavLoadTests();
void loadCoreTests();
void mergeTests();
void queuedMergeSourceTests();
void queuedMergeDestinationTests();
void stoppingMergeTests();
void midiTests();
void waveformTests();
void liveInputTests();
// The protected CMake test source list is frozen for this repair. Compile the
// focused WAV decoder/adoption units into the existing aggregate target without
// duplicating their bodies; each unit defines a local `check` helper.
#define check loadWavCheck
#define AION_CORE_TEST_ALLOCATION_HOOK
#include "WavLoadTests.cpp"
#undef AION_CORE_TEST_ALLOCATION_HOOK
#undef check
#define check loadCoreCheck
#include "LoadCoreTests.cpp"
#undef check
#include "ProjectSnapshotTests.cpp"
#include "ProjectOpenTests.cpp"
#include "SamplerTests.cpp"
static void hostTransportTests() {
    aion::Transport good;good.hostValid=true;good.playing=good.recording=good.looping=true;good.callbackFrame=64;
    good.hasBpm=good.hasPpq=good.hasSamples=good.hasSeconds=good.hasTimeSignature=good.hasBarStart=good.hasLoopPoints=true;
    good.bpm=137.3;good.ppq=-1.25;good.samplePosition=-12000;good.seconds=-0.25;good.numerator=7;good.denominator=8;good.barStartPpq=-3.5;good.loopStartPpq=-8;good.loopEndPpq=6;
    auto valid=aion::validatedTransport(good);check(valid.hasBpm&&valid.bpm==137.3&&valid.hasPpq&&valid.ppq==-1.25&&valid.hasSamples&&valid.samplePosition==-12000&&valid.hasTimeSignature&&valid.numerator==7&&valid.denominator==8&&valid.hasLoopPoints&&valid.loopStartPpq==-8,"Valid host fractional meter/tempo/negative preroll");
    for(double bad:{std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity(),-std::numeric_limits<double>::infinity()}){
        auto t=good;t.bpm=t.ppq=t.seconds=t.barStartPpq=t.loopStartPpq=bad;const auto clean=aion::validatedTransport(t);
        check(!clean.hasBpm&&!clean.hasPpq&&!clean.hasSeconds&&!clean.hasBarStart&&!clean.hasLoopPoints&&clean.bpm==120&&clean.ppq==0&&clean.seconds==0&&clean.barStartPpq==0&&clean.loopStartPpq==0&&clean.loopEndPpq==0,"Nonfinite host fields never escape validation");
    }
    for(double bad:{0.0,-1.0}){auto t=good;t.bpm=bad;check(!aion::validatedTransport(t).hasBpm,"Host tempo must be positive");}
    for(int bad:{0,-1}){auto t=good;t.denominator=bad;check(!aion::validatedTransport(t).hasTimeSignature,"Host denominator must be positive");t=good;t.numerator=bad;check(!aion::validatedTransport(t).hasTimeSignature,"Host numerator must be positive");}
    auto t=good;t.loopEndPpq=t.loopStartPpq;check(!aion::validatedTransport(t).hasLoopPoints,"Empty host cycle unavailable");t.loopEndPpq-=1;check(!aion::validatedTransport(t).hasLoopPoints,"Reversed host cycle unavailable");
    t=good;t.hostValid=false;valid=aion::validatedTransport(t);check(!valid.hostValid&&!valid.playing&&!valid.recording&&!valid.looping&&!valid.hasBpm&&!valid.hasPpq&&!valid.hasSamples&&!valid.hasSeconds&&!valid.hasTimeSignature&&!valid.hasBarStart&&!valid.hasLoopPoints&&valid.callbackFrame==64,"Host loss resets every stale flag, retaining callback stamp");
    for(int block:{64,128}){
        auto engine=std::make_unique<aion::Engine>();engine->prepare(48000,8192);std::array<float,128> left{},right{};float* channels[]={left.data(),right.data()};
        for(unsigned n=0;n<32;++n){t=good;t.callbackFrame=engine->clock();t.ppq=double(n);engine->transport=aion::validatedTransport(t);watch=true;engine->process(channels,2,block);watch=false;}
        aion::EngineView view;unsigned popped=0;
        while(engine->popView(view)){++popped;check(view.hostTransport.callbackFrame+block==view.frame&&view.hostTransport.ppq==double(view.hostTransport.callbackFrame/block),"Saturated snapshot queue never mixes host position and audio block");}
        check(popped==7,"Host telemetry retains bounded original snapshot capacity");
        engine->transport={};engine->transport.callbackFrame=engine->clock();watch=true;engine->process(channels,2,block);watch=false;
        check(engine->popView(view)&&!view.hostTransport.hostValid&&view.hostTransport.callbackFrame+block==view.frame,"Host loss publishes after slow-editor recovery");
        engine->transport=good;engine->prepare(48000,8192);check(!engine->transport.hostValid&&!engine->transport.hasBpm,"Prepare resets prior host observation");
    }
    check(allocations==0,"Host snapshot callback allocation/free");
    std::cout<<"PASS: optional host validation, preroll, meter/cycle, loss/reset and coherent bounded snapshots at 64/128\n";
}
static void droneTests() {
    // Tuning meanings: a4 retunes A4, rootHz pins C2, default stays 440.
    check(std::abs(aion::droneFrequency(21,69.0)-528.0)<1e-9,"A4 reference retunes A4");
    check(std::abs(aion::droneFrequency(23,36.0)-111.0)<1e-9,"rootHz pins C2");
    check(std::abs(aion::droneFrequency(0,69.0)-440.0)<1e-9,"default A4=440");
    check(std::abs(aion::droneFrequency(36,36.0)-121.0)<1e-9,"microtonal rootHz 121 pins C2");
    for(int block:{64,128}){
        auto engine=std::make_unique<aion::Engine>();engine->prepare(8000,8192);
        engine->enqueue({32,1.0f}); // Master gain starts at zero until commanded.
        auto settings=std::make_unique<aion::DroneBank::Settings>();
        auto& source=(*settings)[0];
        source.playing=true;source.volume=1.0f;source.cutoff=6000.0f;source.resonance=4.0f;
        source.attack=0.001f;source.decay=0.05f;source.sustain=0.8f;source.release=0.02f;
        source.stepsCount=4;source.rate=8.0f;source.scale=0;source.osc1Type=2;source.osc2Type=3;
        source.subMix=0.3f;source.noiseMix=0.0f;source.pan=0.6f;
        for(unsigned i=0;i<4;++i){source.gates[i]=1;source.vels[i]=1;source.steps[i]=i==1?0.7f:(i==2?0.3f:0.5f);}
        engine->publishDroneSettings(*settings);
        std::vector<float> left(static_cast<std::size_t>(block)),right(static_cast<std::size_t>(block));
        double energy=0,stereo=0;
        watch=true;
        for(unsigned n=0;n<32;++n){std::fill(left.begin(),left.end(),0.0f);std::fill(right.begin(),right.end(),0.0f);float* channels[]={left.data(),right.data()};engine->process(channels,2,block);
            for(int i=0;i<block;++i){energy+=double(left[static_cast<std::size_t>(i)])*left[static_cast<std::size_t>(i)]+double(right[static_cast<std::size_t>(i)])*right[static_cast<std::size_t>(i)];stereo+=std::abs(left[static_cast<std::size_t>(i)]-right[static_cast<std::size_t>(i)]);}}
        watch=false;
        check(allocations==0,"Drone callback allocation/free");
        check(energy>0,"Drone produces audible stereo output");
        check(stereo>0,"Drone pan reaches both channels independently");
        check(engine->droneBank().activeVoices(0)>0,"Drone 0 owns its voices");
        check(engine->droneBank().activeVoices(1)==0,"Idle Drone 1 owns no voices");
        // CLR mutes gates but retains pitches and velocities.
        auto& bank=engine->droneBank();
        auto& model0=(*settings)[0];
        const auto keptSteps=model0.steps,keptVels=model0.vels;
        aion::droneClear(model0,model0.editEpoch+1);engine->publishDroneSettings(*settings);
        for(unsigned n=0;n<16;++n){std::fill(left.begin(),left.end(),0.0f);std::fill(right.begin(),right.end(),0.0f);float* channels[]={left.data(),right.data()};engine->process(channels,2,block);}
        check(bank.activeVoices(0)==0,"Clear releases active drone voices");
        check(model0.steps==keptSteps&&model0.vels==keptVels,"Clear retains pitches and velocities");
        for(unsigned i=0;i<4;++i)check(model0.gates[i]==0,"Clear mutes gates");
        // Complete copy: render state is copied, destination transport kept, no aliasing.
        aion::droneGenerate(model0,aion::DroneRhythm::fill,5);
        auto& model1=(*settings)[1];
        const auto epoch=model0.editEpoch+1;
        aion::droneCopyRender(model1,model0,epoch);
        check(model1.scale==model0.scale&&model1.steps==model0.steps&&model1.vels==model0.vels,"Copy transfers notes and synth parameters");
        check(!model1.playing&&model1.editEpoch==epoch,"Copy keeps destination transport and installs a fresh epoch");
        model1.steps[0]=0.123f;
        check(std::abs(model0.steps[0]-0.123f)>1e-6f,"Copy does not alias source note storage");
        model1.playing=true;model0.playing=false;engine->publishDroneSettings(*settings);
        for(unsigned n=0;n<32;++n){std::fill(left.begin(),left.end(),0.0f);std::fill(right.begin(),right.end(),0.0f);float* channels[]={left.data(),right.data()};engine->process(channels,2,block);}
        check(bank.activeVoices(1)>0,"Copied Drone 1 plays independently");
        check(bank.activeVoices(0)==0,"Stopped Drone 0 is silent");
        model1.playing=false;engine->publishDroneSettings(*settings);
        for(unsigned n=0;n<16;++n){std::fill(left.begin(),left.end(),0.0f);std::fill(right.begin(),right.end(),0.0f);float* channels[]={left.data(),right.data()};engine->process(channels,2,block);}
        check(bank.activeVoices()==0,"Stop releases every drone voice");
    }
    // Sample-accurate transport stages mirror togglePlay/_startSynth/_stopSynth:
    // grid-armed start, armed cancellation, synchronized stop and hard stop.
    {
        constexpr double rate=8000.0;
        auto bankStorage=std::make_unique<aion::DroneBank>();
        auto& bank=*bankStorage;
        bank.prepare(rate);
        bank.setClock(120.0,0.0,true,16000.0); // 4/4 at 120 BPM = 2s loop
        auto settingsStorage=std::make_unique<aion::DroneBank::Settings>();
        auto& settings=*settingsStorage;
        auto& drone=settings[0];
        drone.playing=false;drone.stepsCount=4;drone.rate=8.0f;drone.volume=1.0f;
        bank.publish(settings);bank.beginBlock();
        for(std::uint64_t f=0;f<100;++f)bank.render(f);
        check(bank.stage(0)==0,"Idle drone stage is stopped");
        drone.playing=true;bank.publish(settings);bank.beginBlock();bank.render(100);
        check(bank.stage(0)==1,"Synced start arms to the next grid");
        check(!bank.trackRunning(0),"Armed drone has not started its sequencer");
        for(std::uint64_t f=101;f<16000;++f)bank.render(f);
        check(bank.stage(0)==1,"Armed drone waits for the grid boundary");
        bank.render(16000);
        check(bank.stage(0)==2,"Armed drone starts exactly on the grid");
        check(bank.trackRunning(0)&&bank.activeVoices(0)>0,"Grid start runs and sounds");
        drone.playing=false;bank.publish(settings);bank.beginBlock();bank.render(16001);
        check(bank.stage(0)==3,"Synced stop schedules at the grid");
        for(std::uint64_t f=16002;f<32000;++f)bank.render(f);
        check(bank.stage(0)==3,"Stopping drone holds until the grid boundary");
        bank.render(32000);
        check(bank.stage(0)==0&&!bank.trackRunning(0),"Synchronized stop finishes on the grid");
        drone.playing=true;bank.publish(settings);bank.beginBlock();bank.render(32001);
        check(bank.stage(0)==1,"Re-armed after a grid stop");
        drone.playing=false;bank.publish(settings);bank.beginBlock();bank.render(32100);
        check(bank.stage(0)==0,"Toggling off cancels an armed start immediately");
        drone.playing=true;bank.publish(settings);bank.beginBlock();bank.render(32101);
        check(bank.stage(0)==1,"Armed again for the hard stop");
        drone.playing=false;++drone.stopEpoch;bank.publish(settings);bank.beginBlock();bank.render(32102);
        check(bank.stage(0)==0,"STOP ALL generation bypasses the grid boundary");
        bank.setClock(120.0,0.0,false);
        drone.playing=true;bank.publish(settings);bank.beginBlock();bank.render(32103);
        check(bank.stage(0)==2,"Unsynced start is immediate");
    }
    // Re-arming during a synchronized stop keeps the retained stop release: the
    // pre-stop voices must end at the original boundary instead of bleeding into
    // the new armed start. A long step keeps the old voice alive without it.
    {
        constexpr double rate=8000.0;
        auto bankStorage=std::make_unique<aion::DroneBank>();
        auto& bank=*bankStorage;
        bank.prepare(rate);
        bank.setClock(120.0,0.0,true,16000.0); // 4/4 at 120 BPM = 2s loop
        auto settingsStorage=std::make_unique<aion::DroneBank::Settings>();
        auto& settings=*settingsStorage;
        auto& drone=settings[0];
        drone.playing=true;drone.stepsCount=4;drone.rate=0.25f;drone.volume=1.0f;
        drone.attack=0.001f;drone.decay=0.05f;drone.sustain=0.8f;drone.release=0.01f;
        bank.publish(settings);bank.beginBlock();
        for(std::uint64_t f=0;f<16000;++f)bank.render(f); // Arm, then wait for the grid
        bank.render(16000);                               // Start on the grid
        check(bank.stage(0)==2&&bank.trackRunning(0),"Long-step drone starts on the grid");
        for(std::uint64_t f=16001;f<16200;++f)bank.render(f);
        check(bank.activeVoices(0)>0,"Long-step drone sounds before the stop");
        drone.playing=false;bank.publish(settings);bank.beginBlock();bank.render(16200);
        check(bank.stage(0)==3,"Stop during playing schedules at the next grid");
        const unsigned heldStep=bank.activeStep(0);
        drone.playing=true;bank.publish(settings);bank.beginBlock();bank.render(31800);
        check(bank.stage(0)==1,"Re-arm before the stop boundary arms the next start");
        check(!bank.trackRunning(0),"Re-armed track runs no sequencer steps");
        for(std::uint64_t f=31801;f<31880;++f)bank.render(f);
        check(bank.activeStep(0)==heldStep,"No new step while the retained release waits");
        check(bank.activeVoices(0)>0,"Pre-stop voice is retained until the stop boundary");
        for(std::uint64_t f=31880;f<32200;++f)bank.render(f);
        check(bank.stage(0)==1,"Still armed after the retained stop boundary");
        check(bank.activeVoices(0)==0,"Pre-stop voice is released at the retained stop boundary");
        check(bank.activeStep(0)==heldStep,"Releasing the old voice runs no new step");
    }
    // Second stop -> re-arm cycle: the retained release owed by the first re-arm
    // must survive the second stop and re-arm, or the old sustained voice bleeds
    // into the next start.
    {
        constexpr double rate=8000.0;
        auto bank=std::make_unique<aion::DroneBank>();
        bank->prepare(rate);
        bank->setClock(120.0,0.0,true,16000.0); // 4/4 at 120 BPM = 2s loop
        auto settings=std::make_unique<aion::DroneBank::Settings>();
        auto& drone=(*settings)[0];
        drone.playing=true;drone.stepsCount=4;drone.rate=0.25f;drone.volume=1.0f;
        drone.attack=0.001f;drone.decay=0.05f;drone.sustain=0.8f;drone.release=0.01f;
        bank->publish(*settings);bank->beginBlock();
        for(std::uint64_t f=0;f<16000;++f)bank->render(f); // Arm, then wait for the grid
        bank->render(16000);                               // Start on the grid
        check(bank->stage(0)==2&&bank->trackRunning(0),"Double-toggle drone starts on the grid");
        for(std::uint64_t f=16001;f<16200;++f)bank->render(f);
        drone.playing=false;bank->publish(*settings);bank->beginBlock();bank->render(16200);
        const unsigned heldStep=bank->activeStep(0);
        drone.playing=true;bank->publish(*settings);bank->beginBlock();bank->render(31800);
        check(bank->stage(0)==1,"First re-arm before the stop boundary arms the next start");
        drone.playing=false;bank->publish(*settings);bank->beginBlock();bank->render(31810);
        check(bank->stage(0)==0,"Second stop cancels the armed start");
        drone.playing=true;bank->publish(*settings);bank->beginBlock();bank->render(31820);
        check(bank->stage(0)==1,"Second re-arm arms again");
        for(std::uint64_t f=31821;f<31880;++f)bank->render(f);
        check(bank->activeStep(0)==heldStep,"No new step while the retained release waits");
        check(bank->activeVoices(0)>0,"Pre-stop voice is retained until the stop boundary");
        for(std::uint64_t f=31880;f<32200;++f)bank->render(f);
        check(bank->stage(0)==1,"Still armed after the retained stop boundary");
        check(bank->activeVoices(0)==0,"Pre-stop voice is released at the retained boundary after a double toggle");
        check(bank->activeStep(0)==heldStep,"Releasing the old voice runs no new step");
    }
    // Grid change between a synchronized stop and the re-arm: the retained stop
    // release stays scoped to the voices it owed and must not cut a start made at
    // the new (shorter) loop boundary.
    {
        constexpr double rate=8000.0;
        auto bankStorage=std::make_unique<aion::DroneBank>();
        auto& bank=*bankStorage;
        bank.prepare(rate);
        bank.setClock(120.0,0.0,true,16000.0); // 4/4 at 120 BPM = 2s loop
        auto settingsStorage=std::make_unique<aion::DroneBank::Settings>();
        auto& settings=*settingsStorage;
        auto& drone=settings[0];
        drone.playing=true;drone.stepsCount=4;drone.rate=0.25f;drone.volume=1.0f;
        drone.attack=0.001f;drone.decay=0.05f;drone.sustain=0.8f;drone.release=0.01f;
        bank.publish(settings);bank.beginBlock();
        for(std::uint64_t f=0;f<16000;++f)bank.render(f);
        bank.render(16000); // Start on the grid
        check(bank.stage(0)==2&&bank.trackRunning(0),"Grid-change drone starts on the grid");
        for(std::uint64_t f=16001;f<16200;++f)bank.render(f);
        drone.playing=false;bank.publish(settings);bank.beginBlock();bank.render(16200);
        check(bank.stage(0)==3,"Grid-change stop schedules at the old grid");
        bank.setClock(120.0,0.0,true,6000.0); // Shorten the loop before the re-arm
        drone.playing=true;bank.publish(settings);bank.beginBlock();bank.render(29000);
        check(bank.stage(0)==1,"Re-arm after the grid change arms the new boundary");
        for(std::uint64_t f=29001;f<=30000;++f)bank.render(f);
        check(bank.stage(0)==2,"New grid boundary starts the re-armed drone");
        check(bank.activeVoices(0)>0,"Re-armed drone sounds after the new grid start");
        for(std::uint64_t f=30001;f<30500;++f)bank.render(f);
        // A second synchronized stop after the re-arm must own its own release:
        // the retained release owed by the first stop runs earlier and must not
        // mark this newer stop as already released.
        drone.playing=false;bank.publish(settings);bank.beginBlock();bank.render(30500);
        check(bank.stage(0)==3,"Second stop after the re-arm schedules at the new grid");
        for(std::uint64_t f=30501;f<=32200;++f)bank.render(f);
        check(bank.activeVoices(0)==1,"Retained release does not cut the post-re-arm start");
        // The second stop releases at 36000 - 15ms = 35880; the 0.01s amp
        // release at 8kHz needs ~316 frames to reach idle, so 36100 would still
        // count the tail. 36200 observes the released voice actually gone.
        for(std::uint64_t f=32201;f<=36200;++f)bank.render(f);
        check(bank.stage(0)==0,"Second synchronized stop finishes stopped");
        check(bank.activeVoices(0)==0,"Second stop releases the post-re-arm voice at its own boundary");
    }
    // Noise and LFO must be audible controls, not metadata: each setting changes
    // the rendered PCM, the three noise colours stay distinct and the LFO sweeps
    // the filter at the requested rate while zero depth stays exactly inactive.
    {
        constexpr double rate=48000.0;
        auto renderSettings=[&](const aion::DroneRenderSettings& source,int samples){
            auto bank=std::make_unique<aion::DroneBank>();
            bank->prepare(rate);
            bank->setClock(120.0,0.0,false);
            auto settings=std::make_unique<aion::DroneBank::Settings>();
            auto& drone=(*settings)[0];
            drone=source;
            drone.playing=true;drone.volume=1.0f;drone.stepsCount=1;drone.rate=0.25f;
            drone.attack=0.001f;drone.decay=0.05f;drone.sustain=1.0f;drone.release=1.0f;
            drone.gates[0]=1;drone.vels[0]=1;drone.steps[0]=0.5f;
            bank->publish(*settings);bank->beginBlock();
            std::vector<float> out(static_cast<std::size_t>(samples));
            for(int i=0;i<samples;++i)out[static_cast<std::size_t>(i)]=bank->render(static_cast<std::uint64_t>(i)).left;
            return out;
        };
        auto meanDifference=[](const std::vector<float>& a,const std::vector<float>& b){
            double d=0;for(std::size_t i=0;i<a.size()&&i<b.size();++i)d+=std::abs(double(a[i])-b[i]);return d/a.size();
        };
        auto zeroCrossingRate=[](const std::vector<float>& a){
            long z=0;for(std::size_t i=1;i<a.size();++i)if((a[i-1]<0)!=(a[i]<0))++z;return double(z)/a.size();
        };
        auto windowVariation=[](const std::vector<float>& a){
            constexpr int window=512;double sum=0,sumSq=0;unsigned count=0;
            for(std::size_t start=4000;start+window<=a.size();start+=window){
                double e=0;for(int i=0;i<window;++i)e+=double(a[start+i])*a[start+i];
                const double rms=std::sqrt(e/window);sum+=rms;sumSq+=rms*rms;++count;
            }
            const double mean=sum/count;return std::sqrt(std::max(0.0,sumSq/count-mean*mean));
        };
        aion::DroneRenderSettings base;
        base.osc1Type=0;base.osc2Type=0;base.subMix=0;base.unison=0;
        base.cutoff=6000;base.envMod=0;base.noiseMix=0;base.lfoDepth=0;
        constexpr int samples=12000;
        const auto dry=renderSettings(base,samples);
        auto noisy=base;noisy.noiseMix=1.0f;
        noisy.noiseType=0;const auto white=renderSettings(noisy,samples);
        noisy.noiseType=1;const auto pink=renderSettings(noisy,samples);
        noisy.noiseType=2;const auto brown=renderSettings(noisy,samples);
        check(meanDifference(dry,white)>1e-3,"Noise mix adds audible white noise");
        check(meanDifference(white,pink)>1e-3&&meanDifference(pink,brown)>1e-3&&meanDifference(white,brown)>1e-3,"White, pink and brown noise render distinctly");
        check(zeroCrossingRate(white)>zeroCrossingRate(pink)&&zeroCrossingRate(pink)>zeroCrossingRate(brown),"Noise colours keep their spectral ordering");
        auto lfoBase=base;lfoBase.cutoff=120;lfoBase.osc1Type=2;lfoBase.osc2Type=2;
        const auto lfoOff=renderSettings(lfoBase,samples);
        auto lfoSlow=lfoBase;lfoSlow.lfoDepth=100;lfoSlow.lfoRate=3;
        const auto lfoSlowRun=renderSettings(lfoSlow,samples);
        auto lfoFast=lfoSlow;lfoFast.lfoRate=9;
        const auto lfoFastRun=renderSettings(lfoFast,samples);
        check(windowVariation(lfoSlowRun)>windowVariation(lfoOff)*1.5,"LFO depth audibly sweeps the filter");
        check(meanDifference(lfoSlowRun,lfoFastRun)>1e-3,"LFO rate changes the modulation");
        check(meanDifference(lfoOff,renderSettings(lfoBase,samples))==0,"Zero LFO depth is exactly inactive");
        bool finite=true;for(float x:lfoSlowRun)finite=finite&&std::isfinite(x)&&std::abs(x)<8.0f;
        check(finite,"LFO output stays finite and bounded");
    }
    std::cout<<"PASS: drone tuning, audible stereo synthesis, noise/LFO controls, grid-armed transport, clear/copy isolation and callback allocation at 64/128\n";
}
int main(int argc,char** argv) {
    if(argc==2&&std::string_view(argv[1])=="--midi"){midiTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--drone"){droneTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--sampler"){samplerTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--meter-buffers"){meterBufferTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--meter-strip"){loopStripMeterTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--meter-playback"){meterPlaybackTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--meter-stops"){meterStopTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--meter-panic"){meterPanicTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--gated-input-multiply"){queuedMultiplyInputTests(true);return 0;}
    if(argc==2&&std::string_view(argv[1])=="--queued-input-multiply"){queuedMultiplyInputTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--postbirth-multiply"){postbirthMultiplyTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--prebirth-multiply"){prebirthMultiplyTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--postbirth-history"){postbirthHistoryTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--queued-history"){queuedHistoryTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--prebirth-norm"){prebirthNormTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--stopping-history"){stoppingHistoryTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--stopping-multiply"){stoppingMultiplyTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--queued-stop-multiply"){queuedStopMultiplyTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--queued-stop-history"){queuedStopHistoryTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--pending-retrigger"){pendingRetriggerTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--early-restart"){queuedEarlyRestartTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--stopping-norm"){stoppingNormTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--queued-norm"){queuedNormTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--norm-pending"){normPendingTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--stale-norm"){staleNormTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--late-history"){lateHistoryTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--start-phase"){startPhaseTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--stopping-merge"){stoppingMergeTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--queued-merge-destination"){queuedMergeDestinationTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--merge"){mergeTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--queued-merge-source"){queuedMergeSourceTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--loop-edits"){loopTests();reverseTests();historyTests();multiplyTests();startPhaseTests();mergeTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--meter-overlap"){meterOverlapTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--meter-queued"){meterQueuedTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--callback-clock"){callbackClockTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--export"){exportTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--load"){wavLoadTests();loadCoreTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--project-snapshot"){projectSnapshotTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--project-open"){projectOpenTests();droneTests();return 0;}
    deviceCallbackScopeTests();
    hostTransportTests();
    callbackAudibleTimeTests();
    aion::SpscQueue<unsigned, 8> q; unsigned value=0;
    for(unsigned i=0;i<7;++i) check(q.push(i),"queue capacity");
    check(!q.push(99),"overflow must reject");
    for(unsigned i=0;i<7;++i) {check(q.pop(value)&&value==i,"FIFO");} check(!q.pop(value),"underflow");
    aion::SpscQueue<unsigned,1024> threaded;
    std::thread producer([&]{for(unsigned i=0;i<100000;++i)while(!threaded.push(i))std::this_thread::yield();});
    for(unsigned i=0;i<100000;++i){while(!threaded.pop(value))std::this_thread::yield();check(value==i,"concurrent FIFO");} producer.join();
    // Large engine state (each ~190 KB) belongs on the heap: this frame runs
    // below the per-fixture views in the MIDI suite, and Windows' default
    // thread stack is 1 MB. This changes no assertion or audio behavior.
    auto a=std::make_unique<aion::Engine>(),b=std::make_unique<aion::Engine>();
    a->prepare(48000, 8192); b->prepare(48000, 8192);
    check(a->enqueue({32,1.0f})&&b->enqueue({32,1.0f}),"timestamped gain");
    check(!a->enqueue({0,std::numeric_limits<float>::quiet_NaN()}),"reject nonfinite control");
    std::vector<float> x(2048,0.5f), y=x;
    float* ax[]={x.data()}; float* by[]={y.data()};
    watch=true;
    for(int offset=0;offset<2048;offset+=64){float* block[]={ax[0]+offset};a->process(block,1,64);}
    for(int offset=0;offset<2048;offset+=128){float* block[]={by[0]+offset};b->process(block,1,128);}
    watch=false;
    check(allocations==0,"callback allocation/free"); check(x==y,"64/128 block invariance");
    check(x[31]==0.0f&&x[32]>0.0f,"sample accurate command boundary");
    check(std::abs(x.back()-0.5f)<1e-5f,"smoothing reaches target"); check(a->clock()==2048,"sample clock");
    x[0]=std::numeric_limits<float>::infinity(); a->process(ax,1,1);check(x[0]==0.0f,"nonfinite audio");
    loopTests();
    reverseTests();
    historyTests();
    multiplyTests();
    syncTests();
    metronomeTests();
    meterTests();
    loopStripMeterTests();
    meterWindowTests();
    meterTransferTests();
    meterSourceTests();
    meterGraphTests();
    meterBufferTests();
    meterPlaybackTests();
    meterStopTests();
    meterPanicTests();
    meterQueuedTests();
    playbackClockTests();
    callbackClockTests();
    outputLatencyTests();
    countInTests();
    startPhaseTests();
    stutterTests();
    exportTests();
    wavLoadTests();
    loadCoreTests();
    projectSnapshotTests();
    projectOpenTests();
    mergeTests();
    midiTests();
    waveformTests();
    liveInputTests();
    droneTests();
    samplerTests();
    std::cout<<"PASS: queue bounds/concurrency, sample timing, smoothing, 64/128 invariance, no callback new/delete, finite output\n";
}
