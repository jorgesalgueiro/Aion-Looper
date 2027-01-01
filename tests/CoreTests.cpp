#include "core/SpectralDrone.h"
#include "core/Engine.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <initializer_list>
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
void queuedReplacementSpeedTests(bool overlapOnly=false);
void queuedOverlapCapacityTests();
void queuedChainCapacityTests();
void queuedTripleCapacityTests();
void queuedEarlySpeedTests();
void queuedEarlyControlTests();
void queuedCleanupSourceTests();
void queuedLateSourceTests();
void queuedScheduledSourceTests();
void meterQueuedStopCallbackClockTests();
void meterQueuedDueDeliveryTests();
void meterQueuedCallbackClockTests();
void meterQueuedGraphTransactionTests();
void meterQueuedWindowTransactionTests();
void meterQueuedWindowTests();
void meterQueuedLateStopTests();
void meterQueuedReceiptLifecycleTests();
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
#include "DroneSpectralFreezeTests.cpp"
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
static void spectralDroneTests() {
    using aion::SpectralDrone;
    constexpr double tau = 2.0 * std::numbers::pi;
    for (const int rate : {44100,48000,96000}) {
        std::vector<float> left(SpectralDrone::frames), right(left.size());
        SpectralDrone drone;
        check(!drone.prepare(left,{},rate),"Silence cannot seed a drone");
        for (std::size_t n=0;n<left.size();++n) {
            left[n]=static_cast<float>(0.35*std::sin(tau*217.3*n/rate));
            right[n]=-left[n];
        }
        check(drone.prepare(left,right,rate),"Opposite stereo phase must survive analysis");
        const auto initial=drone;
        std::vector<float> reference(rate);
        for (const int block : {64,128}) {
            drone=initial;
            int crossings=0;
            float prior=0,peak=0;
            const auto before=allocations.load();
            bool valid=true;
            watch=true;
            drone.gate(true);
            for (int base=0;base<rate;base+=block) {
                for (int n=base;n<std::min(rate,base+block);++n) {
                    const auto out=drone.next();
                    valid &= std::isfinite(out.left) && out.left==-out.right;
                    if (block==64) reference[n]=out.left;
                    else valid &= reference[n]==out.left;
                    if (out.left>0 && prior<=0) ++crossings;
                    prior=out.left;
                    peak=std::max(peak,std::abs(out.left));
                }
            }
            drone.gate(false);
            for (int n=0;n<=rate/100;++n) drone.next();
            const auto stopped=drone.next();
            watch=false;
            check(allocations==before,"Spectral playback and stop allocate nothing");
            check(valid && peak>0.25f && peak<0.4f && std::abs(crossings-217)<=2,
                  "Spectral stereo, pitch and block-size invariance");
            check(stopped.left==0 && stopped.right==0,"Spectral gate reaches silence");
        }
        for (std::size_t n=0;n<right.size();++n)
            right[n]=static_cast<float>(0.2*std::cos(tau*653.2*n/rate));
        check(drone.prepare(left,right,rate),"Distinct stereo partials");
        drone.gate(true);
        int lCount=0,rCount=0;
        SpectralDrone::Stereo previous{};
        for (int n=0;n<rate;++n) {
            const auto out=drone.next();
            if (out.left>0 && previous.left<=0) ++lCount;
            if (out.right>0 && previous.right<=0) ++rCount;
            previous=out;
        }
        check(std::abs(lCount-217)<=2 && std::abs(rCount-653)<=2,"Separate left and right pitch");
        check(drone.prepare(left,{},rate),"Mono analysis");
        drone.gate(true);
        for (int n=0;n<rate/10;++n) {
            const auto out=drone.next();
            check(out.left==out.right,"Mono capture stays centred");
        }
        for (std::size_t i=0;i<left.size();++i)
            left[i]=static_cast<float>(3.0*std::sin(tau*350*i/rate)+2.0*std::cos(tau*817*i/rate));
        check(drone.prepare(left,{},rate),"Hot multitone capture");
        drone.gate(true);
        float peak=0;
        for (int n=0;n<rate;++n) peak=std::max(peak,std::abs(drone.next().left));
        check(peak>0.5f && peak<=0.80001f,"Phase alignment stays inside headroom");
        left[0]=std::numeric_limits<float>::quiet_NaN();
        check(!drone.prepare(left,right,rate),"Reject nonfinite samples");
        drone.gate(true);
        check(drone.next().left==0 && !drone.prepare({},right,rate),"Failed analysis retains no old tone");
    }
    std::cout<<"PASS: spectral capture, pitch, stereo, headroom, gate and allocation at 64/128\n";
}
static double spectralCrossingHz(aion::SpectralDrone& drone, int rate, int samples) {
    int crossings=0; float prior=0;
    for(int n=0;n<samples;++n){const auto out=drone.next();if(out.left>0&&prior<=0)++crossings;prior=out.left;}
    return static_cast<double>(crossings)*rate/samples;
}
static void spectralPitchAndScaleTests() {
    using aion::SpectralDrone;
    using aion::SpectralPitchMap;
    constexpr double tau=2.0*std::numbers::pi;
    const int rate=48000;
    check(aion::droneScaleTableCount==38&&aion::droneScaleAt(21)->a4==528.0f
          &&aion::droneScaleAt(23)->rootHz==111.0f&&aion::droneScaleAt(36)->rootHz==121.0f,
          "Drone scale IDs and tuning references stay stable");
    std::vector<float> left(SpectralDrone::frames),right(left.size());
    for(std::size_t n=0;n<left.size();++n){
        left[n]=static_cast<float>(0.35*std::sin(tau*217.3*n/rate));
        right[n]=-left[n];
    }
    SpectralDrone original;
    check(original.prepare(left,right,rate),"Spectral original pitch prepare");
    const auto initial=original;
    check(std::abs(original.originalPitchHz()-217.3)<0.5&&std::abs(original.soundingPitchHz()-original.originalPitchHz())<1e-12,
          "Spectral original pitch retained without mapping");
    SpectralDrone samePitch;
    check(samePitch.prepare(left,right,rate,SpectralPitchMap{true,21,69.0}),
          "Spectral original mode accepts a valid tuning selection");
    original.gate(true);samePitch.gate(true);
    bool exactOriginal=true;
    for(int n=0;n<rate/2;++n){
        const auto a=original.next(),b=samePitch.next();
        exactOriginal=exactOriginal&&a.left==b.left&&a.right==b.right&&a.left==-a.right;
    }
    check(exactOriginal,"Spectral original pitch ignores tuning and preserves stereo phase");
    original=initial;original.gate(true);
    const double measuredOriginal=spectralCrossingHz(original,rate,rate*2);
    check(std::abs(measuredOriginal-217.3)<1.0,"Spectral original pitch sounds at captured frequency");
    // Stable scale IDs map the captured original pitch to each tuning reference.
    const struct { unsigned scale; double note; double target; } cases[]={
        {0,69.0,aion::droneFrequency(0,69.0)},
        {21,69.0,aion::droneFrequency(21,69.0)},
        {23,36.0,aion::droneFrequency(23,36.0)},
        {36,36.0,aion::droneFrequency(36,36.0)},
        {1,43.0,aion::droneFrequency(1,43.0)}};
    for(const auto& c:cases){
        SpectralDrone tuned;
        const SpectralPitchMap map{false,c.scale,c.note};
        check(tuned.prepare(left,right,rate,map),"Spectral tuned prepare");
        check(std::abs(tuned.originalPitchHz()-217.3)<0.5
              &&std::abs(tuned.soundingPitchHz()-c.target)<0.5,
              "Spectral pitch map records original and table target frequency");
        tuned.gate(true);
        const double hz=spectralCrossingHz(tuned,rate,rate*2);
        check(std::abs(hz-c.target)<1.0,"Spectral mapped pitch follows drone tuning/scale table");
        bool opposite=true,finite=true;
        for(int n=0;n<4096;++n){const auto out=tuned.next();opposite=opposite&&out.left==-out.right;finite=finite&&std::isfinite(out.left)&&std::isfinite(out.right);}
        check(opposite&&finite,"Spectral tuned stereo remains finite and phase coherent");
    }
    // Multi-partial spectral spacing is preserved when the original pitch moves.
    for(std::size_t n=0;n<right.size();++n)
        right[n]=static_cast<float>(0.28*std::cos(tau*653.2*n/rate));
    SpectralDrone spaced;
    check(spaced.prepare(left,right,rate,SpectralPitchMap{false,21,69.0}),"Spectral retuned stereo prepare");
    spaced.gate(true);
    int lCount=0,rCount=0;float priorL=0,priorR=0;
    const int span=rate*2;
    for(int n=0;n<span;++n){
        const auto out=spaced.next();
        if(out.left>0&&priorL<=0)++lCount;
        if(out.right>0&&priorR<=0)++rCount;
        priorL=out.left;priorR=out.right;
    }
    const double leftHz=static_cast<double>(lCount)*rate/span,rightHz=static_cast<double>(rCount)*rate/span;
    check(std::abs(leftHz-528.0)<1.0&&std::abs(rightHz-528.0*653.2/217.3)<1.5,
          "Spectral retune preserves inter-partial ratios across channels");
    // Bounded retuned headroom with hot partials.
    for(std::size_t i=0;i<left.size();++i){
        left[i]=static_cast<float>(3.0*std::sin(tau*350.0*i/rate)+2.0*std::cos(tau*817.0*i/rate));
        right[i]=static_cast<float>(2.5*std::sin(tau*350.0*i/rate+0.7));
    }
    SpectralDrone hot;
    check(hot.prepare(left,right,rate,SpectralPitchMap{false,0,69.0}),"Spectral hot retune prepare");
    hot.gate(true);
    float peak=0;bool finite=true;
    const int before=allocations.load();
    watch=true;
    for(int n=0;n<rate/2;++n){const auto out=hot.next();finite=finite&&std::isfinite(out.left)&&std::isfinite(out.right);peak=std::max({peak,std::abs(out.left),std::abs(out.right)});}
    watch=false;
    check(allocations==before,"Spectral retuned audio allocates nothing");
    check(finite&&peak>0.4f&&peak<=0.80001f,"Spectral retuned hot capture stays bounded");
    // Invalid mappings and out-of-band transpositions fail cleanly and clear old sound.
    SpectralDrone rejected;
    check(rejected.prepare(left,right,rate),"Spectral invalid-map reference prepare");
    rejected.gate(true);
    bool audible=false;
    for(int n=0;n<128;++n) audible=audible||rejected.next().left!=0.0f;
    check(audible,"Spectral invalid-map baseline sounds");
    check(!rejected.prepare(left,right,rate,SpectralPitchMap{false,aion::droneScaleTableCount,69.0}),
          "Spectral rejects unknown scale ID");
    check(!rejected.prepare(left,right,rate,SpectralPitchMap{false,0,std::numeric_limits<double>::quiet_NaN()}),
          "Spectral rejects NaN target note");
    check(!rejected.prepare(left,right,rate,SpectralPitchMap{false,0,-1.0})
          &&!rejected.prepare(left,right,rate,SpectralPitchMap{false,0,128.0}),
          "Spectral rejects out-of-range target note");
    rejected.gate(true);
    check(rejected.next().left==0.0f&&rejected.next().right==0.0f,"Spectral failed pitch map clears old tone");
    std::vector<float> low(SpectralDrone::frames);
    for(std::size_t n=0;n<low.size();++n) low[n]=static_cast<float>(0.3*std::sin(tau*217.3*n/8000.0));
    SpectralDrone band;
    check(band.prepare(low,{},8000.0),"Spectral band-limit reference prepare");
    band.gate(true);
    check(!band.prepare(low,{},8000.0,SpectralPitchMap{false,0,127.0}),
          "Spectral rejects retune entirely above Nyquist");
    check(!band.prepare(low,{},8000.0,SpectralPitchMap{false,0,0.0}),
          "Spectral rejects retune entirely below audio band");
    std::cout<<"PASS: spectral original pitch, drone scale/tuning accuracy, bounded retune and invalid map rejection\n";
}
static void percussionTests() {
    using aion::DroneBank;
    using aion::DroneRenderSettings;
    const auto makeSettings=[](int model){
        auto settings=std::make_unique<DroneBank::Settings>();
        auto& s=(*settings)[0];
        s.model=static_cast<std::uint8_t>(model);
        s.playing=true;s.volume=1.0f;s.pan=0.0f;variation:s.variation=0.0f;
        s.stepsCount=1;s.rate=0.25f;s.scale=0;s.steps[0]=0.5f;s.gates[0]=1.0f;s.vels[0]=1.0f;
        s.strike=0.65f;s.pitchAmount=18.0f;s.pitchDecay=0.035f;s.ampDecay=0.3f;
        s.tone=0.65f;s.brightness=0.7f;s.modal=0.55f;s.noiseMix=0.5f;s.drive=0.0f;
        return settings;
    };
    const auto renderModel=[&](int model,int rate,int block,bool variation= false,double velocity=1.0,
                               double pitchAmount=18.0,int steps=0,double ampDecay=0.3){
        auto bank=std::make_unique<DroneBank>();
        auto settings=makeSettings(model);
        auto& s=(*settings)[0];
        s.variation=variation?1.0f:0.0f;s.pitchAmount=static_cast<float>(pitchAmount);
        s.ampDecay=static_cast<float>(ampDecay);s.vels[0]=static_cast<float>(velocity);
        if(steps>0){s.stepsCount=static_cast<std::uint16_t>(steps);s.rate=1.0f;
            s.gates[1]=1.0f;s.vels[1]=static_cast<float>(velocity);s.steps[1]=s.steps[0];}
        bank->prepare(rate);
        if(steps>0)bank->setClock(480.0,0.0,false);
        bank->publish(*settings);
        const int frames=static_cast<int>(rate*0.8);
        std::vector<float> left(static_cast<std::size_t>(frames)),right(left.size());
        const int before=allocations.load();
        watch=true;
        for(int f=0;f<frames;++f){
            if(f%block==0)bank->beginBlock(static_cast<std::uint64_t>(f));
            const auto out=bank->render(static_cast<std::uint64_t>(f));
            left[static_cast<std::size_t>(f)]=out.left;right[static_cast<std::size_t>(f)]=out.right;
        }
        watch=false;
        check(allocations==before,"Percussion render allocates and frees nothing");
        return std::make_pair(std::move(left),std::move(right));
    };
    for(int model:{1,2,3,5}){
        for(int rate:{44100,48000,96000}){
            auto [l64,r64]=renderModel(model,rate,64);
            auto [l128,r128]=renderModel(model,rate,128);
            check(l64==l128&&r64==r128,"Percussion is sample-identical at 64/128 blocks");
            float peak=0;double early=0,late=0;bool finite=true,mono=true;
            for(std::size_t i=0;i<l64.size();++i){
                finite=finite&&std::isfinite(l64[i])&&std::isfinite(r64[i]);
                mono=mono&&l64[i]==r64[i];
                peak=std::max(peak,std::max(std::abs(l64[i]),std::abs(r64[i])));
                const double energy=double(l64[i])*l64[i];
                if(i<static_cast<std::size_t>(rate*0.03))early+=energy;
                if(i>=static_cast<std::size_t>(rate*0.45)&&i<static_cast<std::size_t>(rate*0.55))late+=energy;
            }
            check(finite&&peak>0.02f&&peak<1.2f,"Percussion stays finite and level-safe");
            check(mono,"Percussion at centre pan and zero variation is mono compatible");
            check(early>0&&late<early*0.05,"Percussion has clear attack and decay");
        }
        auto [again64,againR]=renderModel(model,48000,64);
        auto [repeat64,repeatR]=renderModel(model,48000,64);
        check(again64==repeat64&&againR==repeatR,"Percussion is deterministic for identical settings");
        // Velocity-aware brightness: hot hits contain more high-frequency energy.
        auto highFrequencyRatio=[](const std::vector<float>& samples,int rate){
            double total=0,diff=0;
            const int count=std::min<int>(static_cast<int>(samples.size()),rate/5);
            for(int i=1;i<count;++i){total+=double(samples[static_cast<std::size_t>(i)])*samples[static_cast<std::size_t>(i)];
                const double d=double(samples[static_cast<std::size_t>(i)])-samples[static_cast<std::size_t>(i-1)];
                diff+=d*d;}
            return total>0?diff/total:0.0;
        };
        auto [soft,softR]=renderModel(model,48000,64,false,0.2,0.0);
        auto [hot,hotR]=renderModel(model,48000,64,false,1.0,0.0);
        check(highFrequencyRatio(hot,48000)>highFrequencyRatio(soft,48000)*1.10,
              "Percussion velocity increases brightness");
        // Controlled variation: zero variation repeats identical hits; variation changes them statically bounded.
        auto [steadyA,steadyB]=renderModel(model,48000,64,false,1.0,0.0,1,0.08);
        auto [varyA,varyB]=renderModel(model,48000,64,true,1.0,0.0,1,0.08);
        const int hitFrames=4800,secondStart=24000;
        bool steadyRepeat=true;double varyDiff=0,steadyDiff=0;
        for(int i=0;i<hitFrames;++i){
            steadyDiff=std::max(steadyDiff,double(std::abs(steadyA[static_cast<std::size_t>(i)]
                -steadyA[static_cast<std::size_t>(secondStart+i)])));
            varyDiff=std::max(varyDiff,double(std::abs(varyA[static_cast<std::size_t>(i)]
                -varyA[static_cast<std::size_t>(secondStart+i)])));
            steadyRepeat=steadyRepeat&&std::isfinite(varyA[static_cast<std::size_t>(i)])
                &&std::isfinite(varyB[static_cast<std::size_t>(i)]);
        }
        check(steadyDiff<1e-7&&steadyRepeat,"Zero percussion variation reproduces the same hit");
        check(varyDiff>1e-5,"Controlled percussion variation changes repeated hits deterministically");
        // Tuned pitch: pitchAmount=0 keeps the resonant body at the shared drone frequency.
        const double target=aion::droneFrequency(0,36.0);
        for(int rate:{44100,48000,96000}){
            auto [pitched,ignoredRight]=renderModel(model,rate,64,false,1.0,0.0);
            auto toneMagnitude=[&](double frequency){
                const int start=rate/20,count=rate*3/10;
                double re=0,im=0;
                for(int i=0;i<count;++i){
                    const double w=0.5-0.5*std::cos(2.0*std::acos(-1.0)*i/(count-1));
                    const double phase=2.0*std::acos(-1.0)*frequency*i/rate;
                    const double value=pitched[static_cast<std::size_t>(start+i)]*w;
                    re+=value*std::cos(phase);im+=value*std::sin(phase);
                }
                return std::sqrt(re*re+im*im)/count;
            };
            const double atTarget=toneMagnitude(target);
            const double below=toneMagnitude(target*0.8);
            const double above=toneMagnitude(target*1.25);
            check(atTarget>below*1.5&&atTarget>above*1.5,
                  "Percussion tuned body follows the shared drone pitch table across rates");
        }
    }
    // Dry/wet and stem taps route the same percussion voice without a separate path.
    {
        auto bank=std::make_unique<DroneBank>();
        auto settings=makeSettings(1);
        bank->prepare(48000);
        bank->publish(*settings);
        double wetEnergy=0,dryEnergy=0,stemEnergy=0;
        for(std::uint64_t f=0;f<48000;++f){
            if(f%64==0)bank->beginBlock(f);
            DroneBank::Sample dry{};
            const auto out=bank->renderWithDry(f,0,dry);
            dryEnergy+=double(dry.left)*dry.left;wetEnergy+=double(out.left)*out.left;
        }
        bank=std::make_unique<DroneBank>();bank->prepare(48000);bank->publish(*settings);
        float dryLeft[20]{},dryRight[20]{},wetLeft[20]{},wetRight[20]{};
        for(std::uint64_t f=0;f<48000;++f){
            if(f%64==0)bank->beginBlock(f);
            const auto out=bank->renderWithStems(f,1u,dryLeft,dryRight,wetLeft,wetRight);
            check(out.left==wetLeft[0]&&out.right==wetRight[0]&&dryLeft[0]==dryRight[0],
                  "Percussion stem tap preserves the active bus and mono compatibility");
            stemEnergy+=double(dryLeft[0])*dryLeft[0];
        }
        check(wetEnergy>0&&dryEnergy==wetEnergy&&stemEnergy>0,
              "Percussion dry/wet and stem taps match the direct bus");
    }
    std::cout<<"PASS: percussion models, tuning, envelopes, velocity brightness, variation, mono, levels and taps\n";
}
static void textureTests() {
    using aion::DroneBank;
    const auto makeSettings=[]{
        auto settings=std::make_unique<DroneBank::Settings>();
        auto& s=(*settings)[0];
        s.model=static_cast<std::uint8_t>(aion::DroneSynthModel::texture);
        s.playing=true;s.volume=1.0f;s.pan=0.0f;s.variation=0.0f;
        s.textureMorph=0.35f;s.textureMotion=0.60f;s.textureGrain=0.45f;
        s.tone=0.65f;s.brightness=0.55f;s.drive=0.0f;
        s.attack=0.02f;s.decay=0.2f;s.sustain=0.8f;s.release=0.08f;
        s.stepsCount=1;s.rate=0.25f;s.scale=0;
        s.steps[0]=0.5f;s.gates[0]=1.0f;s.vels[0]=1.0f;
        return settings;
    };
    const auto renderTexture=[&](int rate,int block,float pan=0.0f,float motion=0.60f,
                                 float morph=0.35f,float grain=0.45f,int framesOverride=0){
        auto bank=std::make_unique<DroneBank>();
        auto settings=makeSettings();
        auto& s=(*settings)[0];
        s.pan=pan;s.textureMotion=motion;s.textureMorph=morph;s.textureGrain=grain;
        bank->prepare(rate);
        bank->publish(*settings);
        const int frames=framesOverride>0?framesOverride:static_cast<int>(rate*0.9);
        std::vector<float> left(static_cast<std::size_t>(frames)),right(left.size());
        const int before=allocations.load();
        watch=true;
        for(int f=0;f<frames;++f){
            if(f%block==0)bank->beginBlock(static_cast<std::uint64_t>(f));
            const auto out=bank->render(static_cast<std::uint64_t>(f));
            left[static_cast<std::size_t>(f)]=out.left;right[static_cast<std::size_t>(f)]=out.right;
        }
        watch=false;
        check(allocations==before,"Texture render allocates and frees nothing");
        return std::make_pair(std::move(left),std::move(right));
    };
    auto highFrequencyRatio=[](const std::vector<float>& samples,std::size_t begin,std::size_t end){
        double total=0,diff=0;
        for(std::size_t i=begin+1;i<end&&i<samples.size();++i){
            total+=double(samples[i])*samples[i];
            const double d=double(samples[i])-samples[i-1];
            diff+=d*d;
        }
        return total>0?diff/total:0.0;
    };
    for(int rate:{44100,48000,96000}){
        auto [l64,r64]=renderTexture(rate,64);
        auto [l128,r128]=renderTexture(rate,128);
        check(l64==l128&&r64==r128,"Texture is sample-identical at 64/128 blocks");
        float peak=0;bool finite=true,mono=true;
        for(std::size_t i=0;i<l64.size();++i){
            finite=finite&&std::isfinite(l64[i])&&std::isfinite(r64[i]);
            mono=mono&&l64[i]==r64[i];
            peak=std::max(peak,std::max(std::abs(l64[i]),std::abs(r64[i])));
        }
        check(finite&&peak>0.02f&&peak<1.2f,"Texture stays finite and level-safe");
        check(mono,"Texture at centre pan and zero variation is mono compatible");
        double minEnergy=1e99,maxEnergy=0;
        const std::size_t chunk=static_cast<std::size_t>(rate/10);
        for(std::size_t start=static_cast<std::size_t>(rate/5);
            start+chunk<l64.size();start+=chunk){
            double energy=0;
            for(std::size_t i=0;i<chunk;++i){
                const double v=l64[start+i];
                energy+=v*v;
            }
            minEnergy=std::min(minEnergy,energy);maxEnergy=std::max(maxEnergy,energy);
        }
        check(maxEnergy>0&&(maxEnergy-minEnergy)/maxEnergy>0.02,
              "Texture evolves over time instead of holding a static tone");
        const auto early=highFrequencyRatio(l64,static_cast<std::size_t>(rate/5),static_cast<std::size_t>(rate*3/10));
        const auto late=highFrequencyRatio(l64,static_cast<std::size_t>(rate*7/10),static_cast<std::size_t>(rate*8/10));
        check(std::abs(early-late)>1e-5,"Texture spectral brightness evolves over time");
    }
    auto [againA,againB]=renderTexture(48000,64);
    auto [repeatA,repeatB]=renderTexture(48000,64);
    check(againA==repeatA&&againB==repeatB,"Texture is deterministic for identical settings");
    auto [stillA,stillB]=renderTexture(48000,64,0.0f,0.0f);
    auto [movingA,movingB]=renderTexture(48000,64,0.0f,0.95f);
    check(stillA!=movingA,"Texture motion parameter changes the evolving output");
    // Pan routing and stereo/mono compatibility.
    auto [leftA,leftB]=renderTexture(48000,64,-1.0f);
    auto [rightA,rightB]=renderTexture(48000,64,1.0f);
    auto [wideA,wideB]=renderTexture(48000,64,0.5f);
    double leftEnergy=0,leftRight=0,rightLeft=0,rightEnergy=0,wideLeft=0,wideRight=0;
    for(std::size_t i=0;i<leftA.size();++i){
        leftEnergy+=double(leftA[i])*leftA[i];leftRight+=std::abs(leftB[i]);
        rightLeft+=std::abs(rightA[i]);rightEnergy+=double(rightB[i])*rightB[i];
        wideLeft+=std::abs(wideA[i]);wideRight+=std::abs(wideB[i]);
    }
    check(leftEnergy>0&&leftRight==0&&rightEnergy>0&&rightLeft==0,
          "Texture hard pan routes exclusively to the selected channel");
    check(wideLeft>0&&wideRight>0&&std::abs(wideLeft-wideRight)>0.01,
          "Texture partial pan produces an asymmetric stereo pair");
    // Tuning follows the shared drone scale table at all supported rates.
    const double target=aion::droneFrequency(0,36.0);
    for(int rate:{44100,48000,96000}){
        auto [pitched,ignoredRight]=renderTexture(rate,64,0.0f,0.20f,0.0f);
        auto toneMagnitude=[&](double frequency){
            const int start=rate/5,count=rate*3/10;
            double re=0,im=0;
            for(int i=0;i<count;++i){
                const double w=0.5-0.5*std::cos(2.0*std::acos(-1.0)*i/(count-1));
                const double phase=2.0*std::acos(-1.0)*frequency*i/rate;
                const double value=pitched[static_cast<std::size_t>(start+i)]*w;
                re+=value*std::cos(phase);im+=value*std::sin(phase);
            }
            return std::sqrt(re*re+im*im)/count;
        };
        const double atTarget=toneMagnitude(target);
        const double below=toneMagnitude(target*0.8);
        const double above=toneMagnitude(target*1.25);
        check(atTarget>below*1.5&&atTarget>above*1.5,
              "Texture tuned layer follows the shared drone pitch table across rates");
    }
    // Release/stop reaches exact silence with zero callback allocation.
    {
        auto bank=std::make_unique<DroneBank>();
        auto settings=makeSettings();
        bank->prepare(48000);
        bank->publish(*settings);
        double energy=0;
        bool finite=true;
        const int before=allocations.load();
        watch=true;
        for(int f=0;f<4800;++f){
            if(f%64==0)bank->beginBlock(static_cast<std::uint64_t>(f));
            const auto out=bank->render(static_cast<std::uint64_t>(f));
            energy+=std::abs(double(out.left));finite=finite&&std::isfinite(out.left);
        }
        check(bank->activeVoices(0)>0,"Texture sustains an active voice");
        (*settings)[0].playing=false;bank->publish(*settings);
        bool released=false;
        for(int f=4800;f<9600;++f){
            if(f%64==0)bank->beginBlock(static_cast<std::uint64_t>(f));
            bank->render(static_cast<std::uint64_t>(f));
            if(bank->activeVoices(0)==0){released=true;break;}
        }
        double tail=0;
        for(int f=9600;f<9664;++f){
            if(f%64==0)bank->beginBlock(static_cast<std::uint64_t>(f));
            const auto out=bank->render(static_cast<std::uint64_t>(f));
            tail+=std::abs(double(out.left))+std::abs(double(out.right));
        }
        watch=false;
        check(allocations==before,"Texture release/stop allocates and frees nothing");
        check(finite&&energy>0&&released&&tail==0.0,
              "Texture stop releases voice and reaches exact silence");
    }
    // Dry/wet and stem taps route the texture voice without a separate path.
    {
        auto bank=std::make_unique<DroneBank>();
        auto settings=makeSettings();
        bank->prepare(48000);
        bank->publish(*settings);
        double wetEnergy=0,dryEnergy=0,stemEnergy=0,stemDryEnergy=0;
        bool identity=true;
        for(std::uint64_t f=0;f<48000;++f){
            if(f%64==0)bank->beginBlock(f);
            DroneBank::Sample dry{};
            const auto out=bank->renderWithDry(f,0,dry);
            dryEnergy+=double(dry.left)*dry.left;
            wetEnergy+=double(out.left)*out.left;
        }
        bank=std::make_unique<DroneBank>();
        settings=makeSettings();
        bank->prepare(48000);
        bank->publish(*settings);
        float dryLeft[20]{},dryRight[20]{},wetLeft[20]{},wetRight[20]{};
        for(std::uint64_t f=0;f<48000;++f){
            if(f%64==0)bank->beginBlock(f);
            const auto out=bank->renderWithStems(f,1u,dryLeft,dryRight,wetLeft,wetRight);
            identity=identity&&out.left==wetLeft[0]&&out.right==wetRight[0]
                &&dryLeft[0]==dryRight[0]&&wetLeft[0]==wetRight[0];
            stemEnergy+=double(dryLeft[0])*dryLeft[0];
            stemDryEnergy+=double(wetLeft[0])*wetLeft[0];
        }
        check(wetEnergy>0&&std::abs(dryEnergy-wetEnergy)<1e-6*dryEnergy
              &&stemEnergy>0&&stemDryEnergy>0&&identity,
              "Texture dry/wet and stem taps match the direct bus");
    }
    std::cout<<"PASS: texture model evolution, motion, tuning, stereo/mono, levels, release/stop and taps\n";
}
static void naturalPercussionTests() {
    using aion::DroneBank;
    const auto makeSettings=[]{
        auto settings=std::make_unique<DroneBank::Settings>();
        auto& s=(*settings)[0];
        s.model=static_cast<std::uint8_t>(aion::DroneSynthModel::natural);
        s.playing=true;s.volume=1.0f;s.variation=0.0f;
        s.stepsCount=1;s.rate=0.25f;s.scale=0;
        s.steps[0]=0.5f;s.gates[0]=1.0f;s.vels[0]=1.0f;
        s.strike=0.65f;s.pitchAmount=18.0f;s.pitchDecay=0.035f;s.ampDecay=0.3f;
        s.tone=0.65f;s.brightness=0.7f;s.modal=0.55f;s.noiseMix=0.5f;s.drive=0.0f;
        return settings;
    };
    const auto render=[&](int rate,int block,const std::function<void(aion::DroneRenderSettings&)>& edit={}){
        auto bank=std::make_unique<DroneBank>();
        auto settings=makeSettings();
        if(edit)edit((*settings)[0]);
        bank->prepare(rate);
        bank->publish(*settings);
        const int frames=static_cast<int>(rate*0.8);
        std::vector<float> left(static_cast<std::size_t>(frames)),right(left.size());
        const int before=allocations.load();
        watch=true;
        for(int f=0;f<frames;++f){
            if(f%block==0)bank->beginBlock(static_cast<std::uint64_t>(f));
            const auto out=bank->render(static_cast<std::uint64_t>(f));
            left[static_cast<std::size_t>(f)]=out.left;right[static_cast<std::size_t>(f)]=out.right;
        }
        watch=false;
        check(allocations==before,"Natural render allocates and frees nothing");
        return std::make_pair(std::move(left),std::move(right));
    };
    auto highFrequencyRatio=[](const std::vector<float>& samples,std::size_t begin,std::size_t end){
        double total=0,diff=0;
        for(std::size_t i=begin+1;i<end&&i<samples.size();++i){
            total+=double(samples[i])*samples[i];
            const double d=double(samples[i])-samples[i-1];
            diff+=d*d;
        }
        return total>0?diff/total:0.0;
    };
    auto pcmDifference=[](const std::vector<float>& a,const std::vector<float>& b){
        if(a.size()!=b.size())return 1e9;
        double difference=0;
        for(std::size_t i=0;i<a.size();++i)
            difference=std::max(difference,std::abs(double(a[i])-double(b[i])));
        return difference;
    };
    for(int rate:{44100,48000,96000}){
        auto [l64,r64]=render(rate,64);
        auto [l128,r128]=render(rate,128);
        check(l64==l128&&r64==r128,"Natural percussion is sample-identical at 64/128 blocks");
        float peak=0;bool finite=true,mono=true;
        for(std::size_t i=0;i<l64.size();++i){
            finite=finite&&std::isfinite(l64[i])&&std::isfinite(r64[i]);
            mono=mono&&l64[i]==r64[i];
            peak=std::max(peak,std::max(std::abs(l64[i]),std::abs(r64[i])));
        }
        check(finite&&peak>0.02f&&peak<1.2f,"Natural percussion stays finite and level-safe");
        check(mono,"Natural percussion at centre pan/zero variation stays mono compatible");
    }
    auto [againL,againR]=render(48000,64);
    auto [repeatL,repeatR]=render(48000,64);
    check(againL==repeatL&&againR==repeatR,"Natural percussion is deterministic for identical settings");
    // Natural voice character must stay distinct from every older model.
    const auto modelPcm=[&](int model){
        return render(48000,64,[model](aion::DroneRenderSettings& s){
            s.model=static_cast<std::uint8_t>(model);
        });
    };
    auto [naturalL,naturalR]=modelPcm(static_cast<int>(aion::DroneSynthModel::natural));
    for(int model:{1,2,3,4}){
        auto [otherL,otherR]=modelPcm(model);
        check(pcmDifference(naturalL,otherL)>1e-4&&pcmDifference(naturalR,otherR)>1e-4,
              "Natural percussion output is distinct from kick/snare/metal/texture");
    }
    // Skin/wood body balance, tone filter and strike/noise excitation parameters
    // all produce measurable, deterministic spectral changes.
    const std::size_t earlyEnd=48000*3/10;
    auto [darkL,darkR]=render(48000,64,[](aion::DroneRenderSettings& s){s.tone=0.12f;s.modal=0.08f;});
    auto [brightL,brightR]=render(48000,64,[](aion::DroneRenderSettings& s){s.tone=0.92f;s.modal=0.92f;});
    const double darkHf=highFrequencyRatio(darkL,0,earlyEnd);
    const double brightHf=highFrequencyRatio(brightL,0,earlyEnd);
    check(brightHf>darkHf*1.2,"Natural tone/body controls brighten wood/skin modes");
    auto [modalLowL,modalLowR]=render(48000,64,[](aion::DroneRenderSettings& s){s.tone=0.65f;s.modal=0.05f;});
    auto [modalHighL,modalHighR]=render(48000,64,[](aion::DroneRenderSettings& s){s.tone=0.65f;s.modal=0.95f;});
    check(highFrequencyRatio(modalHighL,0,earlyEnd)>highFrequencyRatio(modalLowL,0,earlyEnd)*1.05
          &&pcmDifference(modalLowL,modalHighL)>1e-5,
          "Natural modal body spreads and lifts the wood-bar modes");
    auto [softStrikeL,softStrikeR]=render(48000,64,[](aion::DroneRenderSettings& s){s.strike=0.0f;});
    auto [hardStrikeL,hardStrikeR]=render(48000,64,[](aion::DroneRenderSettings& s){s.strike=0.95f;});
    check(pcmDifference(softStrikeL,hardStrikeL)>1e-4
          &&highFrequencyRatio(hardStrikeL,0,2400)>highFrequencyRatio(softStrikeL,0,2400)*1.05,
          "Natural strike excitation shapes the attack transient");
    auto [dryNoiseL,dryNoiseR]=render(48000,64,[](aion::DroneRenderSettings& s){s.noiseMix=0.0f;});
    auto [wetNoiseL,wetNoiseR]=render(48000,64,[](aion::DroneRenderSettings& s){s.noiseMix=0.95f;});
    check(pcmDifference(dryNoiseL,wetNoiseL)>1e-4,"Natural noise mix changes the skin/stick noise");
    auto [bendL,bendR]=render(48000,64,[](aion::DroneRenderSettings& s){s.pitchAmount=0.0f;});
    check(pcmDifference(bendL,naturalL)>1e-4,"Natural pitch envelope bends the tensioned skin body");
    // Stereo pan routing and mono compatibility remain shared.
    auto [leftL,leftR]=render(48000,64,[](aion::DroneRenderSettings& s){s.pan=-1.0f;});
    auto [rightL,rightR]=render(48000,64,[](aion::DroneRenderSettings& s){s.pan=1.0f;});
    auto [wideL,wideR]=render(48000,64,[](aion::DroneRenderSettings& s){s.pan=0.5f;});
    double leftEnergy=0,leftRight=0,rightLeft=0,rightEnergy=0,wideLeft=0,wideRight=0;
    for(std::size_t i=0;i<leftL.size();++i){
        leftEnergy+=std::abs(double(leftL[i]));leftRight+=std::abs(double(leftR[i]));
        rightLeft+=std::abs(double(rightL[i]));rightEnergy+=std::abs(double(rightR[i]));
        wideLeft+=std::abs(double(wideL[i]));wideRight+=std::abs(double(wideR[i]));
    }
    check(leftEnergy>0&&leftRight<1e-6&&rightEnergy>0&&rightLeft<1e-6,
          "Natural hard pan routes to one channel");
    check(wideLeft>0&&wideRight>0&&std::abs(wideLeft-wideRight)>0.01,
          "Natural partial pan produces an asymmetric stereo pair");
    // Dry/wet and stem taps route the natural voice without a separate path.
    {
        auto bank=std::make_unique<DroneBank>();
        auto settings=makeSettings();
        bank->prepare(48000);bank->publish(*settings);
        double wetEnergy=0,dryEnergy=0,stemEnergy=0,stemWetEnergy=0;
        bool identity=true;
        for(std::uint64_t f=0;f<48000;++f){
            if(f%64==0)bank->beginBlock(f);
            DroneBank::Sample dry{};
            const auto out=bank->renderWithDry(f,0,dry);
            dryEnergy+=double(dry.left)*dry.left;wetEnergy+=double(out.left)*out.left;
        }
        bank=std::make_unique<DroneBank>();bank->prepare(48000);bank->publish(*settings);
        float dryLeft[20]{},dryRight[20]{},wetLeft[20]{},wetRight[20]{};
        for(std::uint64_t f=0;f<48000;++f){
            if(f%64==0)bank->beginBlock(f);
            const auto out=bank->renderWithStems(f,1u,dryLeft,dryRight,wetLeft,wetRight);
            identity=identity&&out.left==wetLeft[0]&&out.right==wetRight[0]
                &&dryLeft[0]==dryRight[0]&&wetLeft[0]==wetRight[0];
            stemEnergy+=double(dryLeft[0])*dryLeft[0];
            stemWetEnergy+=double(wetLeft[0])*wetLeft[0];
        }
        check(wetEnergy>0&&dryEnergy==wetEnergy&&stemEnergy>0&&stemWetEnergy>0&&identity,
              "Natural dry/wet and stem taps match the direct bus");
    }
    std::cout<<"PASS: natural percussion skin/wood modes, spectra, tuning, velocity/variation, stereo, levels and taps\n";
}
// Native drone Arp chain stage: the shared ArpDelayGraph kernel is prepared
// off audio, runs through the ordinary per-drone FX chain and matches the
// standalone kernel sample-for-sample at both block sizes and sample rates.
// Disabling/clearing resets to exact dry passthrough and the active callback
// allocates nothing.
static void droneArpTests() {
    using namespace aion;
    for (const double rate : {8000.0, 48000.0}) {
        for (const int block : {64, 128}) {
            auto bank = std::make_unique<DroneBank>();
            auto settings = std::make_unique<DroneBank::Settings>();
            bank->prepare(rate);
            bank->setClock(120.0, 0.0, false);
            auto& drone = (*settings)[0];
            drone.playing = true; drone.volume = 1.0f;
            drone.stepsCount = 1; drone.rate = 32.0f;
            drone.attack = 0.001f; drone.decay = 0.05f; drone.sustain = 1.0f; drone.release = 0.02f;
            drone.cutoff = 6000.0f; drone.resonance = 4.0f;
            drone.osc1Type = 2; drone.osc2Type = 2; drone.subMix = 0.0f; drone.noiseMix = 0.0f;
            drone.pan = 0.15f;
            drone.steps[0] = 0.5f; drone.gates[0] = 1.0f; drone.vels[0] = 1.0f;
            drone.fx.chain = SignalChain{{'A'}, 1};
            drone.fx.arp.values = ArpControlValues{0.3, 4.0, 0.8, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 0.0};
            drone.fx.arp.enabled = true;
            drone.fx.arp.preset = 0;
            drone.fx.arp.voicing = ArpVoicing::original;
            drone.fx.revision = 1;
            ArpRenderSettings rendered;
            check(compileArpSettings(drone.fx.arp, 120.0, droneArpSeed, rendered),
                  "Drone Arp settings compile through shared ArpSettings");
            ArpDelayGraph reference;
            check(reference.prepare(rate, rendered.values, rendered.seed, 0, rendered.voicing),
                  "Reference ArpDelayGraph prepares for drone timing oracle");
            bank->publish(*settings);
            const int samples = rate < 16000.0 ? 8000 : 16000;
            double maxError = 0.0, dryEnergy = 0.0, wetEnergy = 0.0, difference = 0.0;
            bool finite = true;
            std::uint64_t frame = 0;
            for (int n = 0; n < samples; ++n, ++frame) {
                if (n % block == 0) bank->beginBlock(frame);
                DroneBank::Sample dry{};
                const auto wet = bank->renderWithDry(frame, 0, dry);
                float refLeft = 0.0f, refRight = 0.0f;
                check(reference.process(&dry.left, &dry.right, 2, &refLeft, &refRight, 1),
                      "Reference Arp graph processes one sample");
                maxError = std::max({maxError, std::abs(double(wet.left) - refLeft),
                                     std::abs(double(wet.right) - refRight)});
                dryEnergy += std::abs(double(dry.left)) + std::abs(double(dry.right));
                wetEnergy += std::abs(double(wet.left)) + std::abs(double(wet.right));
                difference += std::abs(double(wet.left) - dry.left)
                            + std::abs(double(wet.right) - dry.right);
                finite = finite && std::isfinite(wet.left) && std::isfinite(wet.right);
            }
            check(finite && maxError < 1e-6,
                  "Drone Arp matches the shared ArpDelayGraph sample timing at 64/128");
            check(dryEnergy > 1e-6 && wetEnergy > 1e-6 && difference > 1e-5,
                  "Drone Arp audibly processes its own bus");
            // Bypass by clearing the chain: the next callback applies the empty
            // chain and returns the exact untouched dry bus.
            drone.fx.chain = SignalChain{{}, 0};
            drone.fx.revision = 2;
            bank->publish(*settings);
            bank->beginBlock(frame);
            double bypassError = 0.0;
            for (int n = 0; n < 2 * block; ++n, ++frame) {
                DroneBank::Sample dry{};
                const auto wet = bank->renderWithDry(frame, 0, dry);
                bypassError = std::max({bypassError, std::abs(double(wet.left) - dry.left),
                                        std::abs(double(wet.right) - dry.right)});
            }
            check(bypassError == 0.0, "Cleared drone A chain returns exact dry passthrough");
            // Re-enable at a boundary and verify the callback stays allocation free.
            drone.fx.chain = SignalChain{{'A'}, 1};
            drone.fx.revision = 3;
            bank->publish(*settings);
            bank->beginBlock(frame);
            const int before = allocations.load();
            watch = true;
            for (int n = 0; n < 2 * block; ++n, ++frame) {
                DroneBank::Sample dry{};
                (void)bank->renderWithDry(frame, 0, dry);
            }
            watch = false;
            check(allocations.load() == before, "Active drone Arp callback allocates and frees nothing");
            check(bank->canRenderArp(0), "Prepared drone Arp storage is reported renderable");
            // Deterministic prepare failure: an enabled A with unavailable
            // prepared storage must fail closed instead of passing dry audio,
            // without callback allocation; a fresh prepare recovers storage.
            bank->injectNextArpPrepareFailureForTest(0);
            bank->prepare(rate);
            check(!bank->canRenderArp(0), "Injected Arp prepare failure leaves storage unavailable");
            bank->setClock(120.0, 0.0, false);
            bank->beginBlock(frame);
            const int failedBefore = allocations.load();
            double failedDry = 0.0, failedWet = 0.0, failedDifference = 0.0;
            bool failedFinite = true;
            watch = true;
            for (int n = 0; n < 2 * block; ++n, ++frame) {
                DroneBank::Sample dry{};
                const auto wet = bank->renderWithDry(frame, 0, dry);
                failedDry += std::abs(double(dry.left)) + std::abs(double(dry.right));
                failedWet += std::abs(double(wet.left)) + std::abs(double(wet.right));
                failedDifference += std::abs(double(wet.left) - dry.left)
                    + std::abs(double(wet.right) - dry.right);
                failedFinite = failedFinite && std::isfinite(wet.left) && std::isfinite(wet.right);
            }
            watch = false;
            check(allocations.load() == failedBefore,
                  "Unrenderable enabled drone Arp callback allocates and frees nothing");
            check(failedDry > 1e-6 && failedFinite && failedWet == 0.0 && failedDifference > 1e-6,
                  "Unrenderable enabled drone Arp fails closed instead of dry bypass");
            bank->prepare(rate);
            check(bank->canRenderArp(0), "Fresh prepare recovers drone Arp storage after failure");
            bank->setClock(120.0, 0.0, false);
            bank->beginBlock(frame);
            double recoveredWet = 0.0, recoveredDifference = 0.0;
            for (int n = 0; n < 4 * block; ++n, ++frame) {
                DroneBank::Sample dry{};
                const auto wet = bank->renderWithDry(frame, 0, dry);
                recoveredWet += std::abs(double(wet.left)) + std::abs(double(wet.right));
                recoveredDifference += std::abs(double(wet.left) - dry.left)
                    + std::abs(double(wet.right) - dry.right);
            }
            check(recoveredWet > 1e-6 && recoveredDifference > 1e-5,
                  "Recovered drone Arp audibly processes the bus again");
        }
    }
    std::cout<<"PASS: drone Arp timing, bypass, prepare-time storage and zero callback allocation at 64/128\n";
}
// Live tempo and voicing edits must audibly reach an active drone Arp without
// requiring a new prepare. Two identical banks run in lockstep so the only
// difference is the edited clock or original/loose voicing.
static void droneArpTempoVoicingTests() {
    using namespace aion;
    for (const int block : {64, 128}) {
        const double rate = 8000.0;
        auto make = [&](std::unique_ptr<DroneBank>& bank, std::unique_ptr<DroneBank::Settings>& settings) {
            bank = std::make_unique<DroneBank>();
            settings = std::make_unique<DroneBank::Settings>();
            bank->prepare(rate);
            bank->setClock(120.0, 0.0, false);
            auto& drone = (*settings)[0];
            drone.playing = true; drone.volume = 1.0f;
            drone.stepsCount = 1; drone.rate = 0.25f;
            drone.attack = 0.001f; drone.decay = 0.05f; drone.sustain = 1.0f; drone.release = 0.02f;
            drone.cutoff = 6000.0f; drone.resonance = 4.0f;
            drone.osc1Type = 2; drone.osc2Type = 2; drone.subMix = 0.0f; drone.noiseMix = 0.0f;
            drone.pan = 0.15f;
            drone.steps[0] = 0.5f; drone.gates[0] = 1.0f; drone.vels[0] = 1.0f;
            drone.fx.chain = SignalChain{{'A'}, 1};
            drone.fx.arp.values = ArpControlValues{0.166, 6.0, 0.5, 0.0, 1.0, 1.0, 1.0, 1.0, 0.35, 0.0, 0.8};
            drone.fx.arp.enabled = true;
            drone.fx.arp.preset = 0;
            drone.fx.arp.voicing = ArpVoicing::original;
            drone.fx.revision = 1;
            bank->publish(*settings);
        };
        auto renderLockstep = [&](DroneBank& a, DroneBank& b, std::uint64_t& frame, int frames,
                                  double& difference, double& energyA, double& energyB, bool& finite) {
            difference = energyA = energyB = 0.0; finite = true;
            for (int n = 0; n < frames; ++n, ++frame) {
                if (n % block == 0) { a.beginBlock(frame); b.beginBlock(frame); }
                const auto sa = a.render(frame);
                const auto sb = b.render(frame);
                difference += std::abs(double(sa.left) - sb.left) + std::abs(double(sa.right) - sb.right);
                energyA += std::abs(double(sa.left)) + std::abs(double(sa.right));
                energyB += std::abs(double(sb.left)) + std::abs(double(sb.right));
                finite = finite && std::isfinite(sa.left) && std::isfinite(sa.right)
                    && std::isfinite(sb.left) && std::isfinite(sb.right);
            }
        };
        {
            std::unique_ptr<DroneBank> a, b;
            std::unique_ptr<DroneBank::Settings> sa, sb;
            make(a, sa); make(b, sb);
            std::uint64_t frame = 0;
            double difference = 0.0, energyA = 0.0, energyB = 0.0; bool finite = true;
            renderLockstep(*a, *b, frame, 4 * block, difference, energyA, energyB, finite);
            check(energyA > 1e-6 && energyB > 1e-6 && difference == 0.0 && finite,
                  "Identical drone Arp banks start in audible lockstep");
            b->setClock(200.0, 0.0, false);
            renderLockstep(*a, *b, frame, 16 * block, difference, energyA, energyB, finite);
            check(energyA > 1e-6 && energyB > 1e-6 && difference > 1e-5 && finite,
                  "Live drone tempo change audibly updates active Arp");
        }
        {
            std::unique_ptr<DroneBank> a, b;
            std::unique_ptr<DroneBank::Settings> sa, sb;
            make(a, sa); make(b, sb);
            std::uint64_t frame = 0;
            double difference = 0.0, energyA = 0.0, energyB = 0.0; bool finite = true;
            renderLockstep(*a, *b, frame, 4 * block, difference, energyA, energyB, finite);
            check(energyA > 1e-6 && energyB > 1e-6 && difference == 0.0 && finite,
                  "Identical original-voicing drone Arp banks start in lockstep");
            (*sb)[0].fx.arp.voicing = ArpVoicing::loose;
            (*sb)[0].fx.revision = 2;
            b->publish(*sb);
            renderLockstep(*a, *b, frame, 24 * block, difference, energyA, energyB, finite);
            check(energyA > 1e-6 && energyB > 1e-6 && difference > 1e-5 && finite,
                  "Live original-to-loose drone voicing edit audibly changes Arp");
        }
    }
    std::cout<<"PASS: drone Arp live tempo and original/loose voicing edits are audible at 64/128\n";
}
static void droneTests() {
    spectralDroneTests();
    spectralPitchAndScaleTests();
    spectralFreezeTests();
    percussionTests();
    textureTests();
    naturalPercussionTests();
    droneArpTests();
    droneArpTempoVoicingTests();
    for (double rate : {44100.0, 48000.0, 96000.0}) {
        aion::DroneAdsr env;
        env.configure(0.1f, 0.02f, 1.0f, 0.5f, rate);
        env.noteOn();
        for (int i=0; i<rate*0.05; ++i) env.tick();
        const float initial=env.level;
        for (int i=0; i<rate*0.5; ++i) {
            env.noteOff();
            const auto prior=env.level;
            const auto level=env.tick();
            check(level<=prior && level>=0,"Release falls monotonically even with repeated gate-off");
            if (i==static_cast<int>(rate*0.25)) check(level>initial*0.1f,"Release retains its musical decay");
        }
        check(!env.active() && env.level==0,"Dry release reaches silence within the selected duration");
    }
    for (unsigned block : {64u,128u}) {
        for (bool withFx : {false, true}) {
            auto bank=std::make_unique<aion::DroneBank>();
            auto settings=std::make_unique<aion::DroneBank::Settings>();
            bank->prepare(48000);
            auto& pad=(*settings)[0];
            pad.playing=true;pad.volume=1;pad.stepsCount=1;pad.steps[0]=0.28f;
            pad.gates[0]=1;pad.vels[0]=1;pad.rate=32;pad.release=5;pad.attack=0.002f;
            pad.osc1Type=pad.osc2Type=pad.subType=0;
            pad.detune=pad.noiseMix=pad.unison=pad.subMix=0;pad.cutoff=4000;
            // A bypassed Q keeps the FX bus path active to exercise its steal fade,
            // dry tap and stem accounting without altering the voice output.
            if (withFx) pad.fx.chain=aion::SignalChain{{'Q'},1};
            bank->publish(*settings);
            aion::DroneBank::Sample prior{};
            float edge=0, ordinary=0;
            for (unsigned f=0; f<96000; ++f) {
                if (f%block==0) bank->beginBlock();
                aion::DroneBank::Sample dry{};
                const auto out=bank->renderWithDry(f,0,dry);
                check(out.left==dry.left && out.right==dry.right,"Steal fade follows the dry track");
                if (f>=24000) {
                    auto& peak=f%3000==0 ? edge : ordinary;
                    peak=std::max({peak,std::abs(out.left-prior.left),std::abs(out.right-prior.right)});
                }
                prior=out;
            }
            check(ordinary>0 && edge<=ordinary*2 && bank->activeVoices(0)==aion::droneVoicesPerTrack,
                  "Replacing a sustained voice does not create an isolated amplitude jump");
            pad.playing=false;++pad.stopEpoch;bank->publish(*settings);bank->beginBlock();
            for (unsigned f=96000; f<96720; ++f) bank->render(f);
            check(bank->activeVoices()==0,"Panic fades long and already-releasing voices within 15 ms");
        }
        // Preset/edit changes retire sounding pads within the selected release
        // instead of leaving an exponential tail; gated-off steps stay silent.
        auto bank=std::make_unique<aion::DroneBank>();
        auto settings=std::make_unique<aion::DroneBank::Settings>();
        bank->prepare(48000);
        auto& pad=(*settings)[0];
        pad.playing=true;pad.volume=1;pad.stepsCount=1;pad.steps[0]=0.5f;
        pad.gates[0]=1;pad.vels[0]=1;pad.rate=32;pad.release=0.25f;pad.attack=0.002f;
        pad.osc1Type=pad.osc2Type=pad.subType=0;
        pad.detune=pad.noiseMix=pad.unison=pad.subMix=0;pad.cutoff=4000;
        bank->publish(*settings);
        bank->beginBlock();
        for (unsigned f=0; f<block; ++f) bank->render(f);
        check(bank->activeVoices(0)==1,"Edit release fixture has one sounding voice");
        pad.gates[0]=0;++pad.editEpoch;
        bank->publish(*settings);
        std::uint64_t frame=block;
        while (frame<block+12800) {
            bank->beginBlock();
            for (unsigned i=0; i<block; ++i) bank->render(frame++);
        }
        check(bank->activeVoices(0)==0,"Preset or edit changes retire pads within the selected release");
    }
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
// Native exclusive drone solo and its documented drone/loop solo interaction.
// Direct DroneBank rendering is compared block-for-block against an isolated
// single-drone oracle; Engine coupling proves loop solo gates drones and a
// drone solo clears loop solo without changing either source's transport.
static void droneSoloTests() {
    using namespace aion;
    for(const int block:{64,128}){
        constexpr double rate=8000.0;
        auto makeSettings=[]{
            auto settings=std::make_unique<DroneBank::Settings>();
            for(unsigned id=0;id<2;++id){
                auto& d=(*settings)[id];
                d.playing=true;d.stepsCount=4;d.rate=8.0f;d.volume=0.4f;
                d.cutoff=id==0?1800.0f:3200.0f;d.resonance=4.0f;
                d.attack=0.001f;d.decay=0.05f;d.sustain=0.8f;d.release=0.02f;
                d.pan=id==0?-0.8f:0.8f;
                for(unsigned s=0;s<4;++s){d.gates[s]=1;d.vels[s]=1;d.steps[s]=id==0?0.5f:0.62f;}
            }
            return settings;
        };
        auto render=[&](const DroneBank::Settings& settings,unsigned blocks,bool loopSolo){
            auto bank=std::make_unique<DroneBank>();bank->prepare(rate);
            bank->setClock(120.0,0.0,false);
            bank->setLoopSolo(loopSolo);
            bank->publish(settings);
            std::vector<float> out;out.reserve(static_cast<std::size_t>(blocks)*block*2);
            std::uint64_t frame=0;
            for(unsigned n=0;n<blocks;++n){
                bank->beginBlock();
                for(int i=0;i<block;++i){const auto sample=bank->render(frame++);out.push_back(sample.left);out.push_back(sample.right);}
            }
            return out;
        };
        auto energy=[](const std::vector<float>& pcm){
            double value=0;for(const float sample:pcm)value+=std::abs(static_cast<double>(sample));return value;
        };
        auto maxDifference=[](const std::vector<float>& left,const std::vector<float>& right){
            if(left.size()!=right.size())return std::numeric_limits<double>::infinity();
            double difference=0;for(std::size_t i=0;i<left.size();++i)
                difference=std::max(difference,std::abs(static_cast<double>(left[i])-static_cast<double>(right[i])));
            return difference;
        };
        const auto two=makeSettings();
        auto only0=*two;only0[1].playing=false;
        auto only1=*two;only1[0].playing=false;
        auto solo0=*two;solo0.soloId=0;
        auto solo1=*two;solo1.soloId=1;
        auto solo0Ref=*two;solo0Ref[1].muted=true; // Same voice RNG order as solo0.
        auto solo1Ref=*two;solo1Ref[0].muted=true; // Same voice RNG order as solo1.
        const unsigned blocks=12; // Below one drone step at this fixture tempo.
        const auto bothPcm=render(*two,blocks,false);
        const auto only0Pcm=render(only0,blocks,false);
        const auto only1Pcm=render(only1,blocks,false);
        const auto solo0Pcm=render(solo0,blocks,false);
        const auto solo1Pcm=render(solo1,blocks,false);
        check(energy(bothPcm)>1e-6&&energy(only0Pcm)>1e-6&&energy(only1Pcm)>1e-6,
              "Solo fixture drones produce audible stereo PCM");
        check(maxDifference(only0Pcm,only1Pcm)>1e-4,"Distinct drones produce distinct PCM");
        check(maxDifference(solo0Pcm,render(solo0Ref,blocks,false))==0,
              "Soloed drone 0 matches the muted-other reference and silences drone 1 exactly");
        check(maxDifference(solo1Pcm,render(solo1Ref,blocks,false))==0,
              "Soloed drone 1 matches the muted-other reference and silences drone 0 exactly");
        auto mutedSolo=*two;mutedSolo.soloId=0;mutedSolo[0].muted=true;
        check(energy(render(mutedSolo,blocks,false))==0,"Mute takes precedence over an active drone solo");
        auto mutedOther=*two;mutedOther.soloId=0;mutedOther[1].muted=true;
        check(maxDifference(render(mutedOther,blocks,false),only0Pcm)==0,
              "A muted non-solo drone changes nothing while another drone is soloed");
        check(energy(render(*two,blocks,true))==0,"Loop solo silences every playing drone");
        check(energy(render(solo0,blocks,true))==0,"Loop solo takes precedence over an active drone solo");
        // Toggle off restores both sources without stopping/restarting them; the
        // callback path stays allocation/free-free.
        {
            auto bank=std::make_unique<DroneBank>();bank->prepare(rate);
            bank->setClock(120.0,0.0,false);
            auto settings=*two;
            settings[0].rate=settings[1].rate=0.25f;
            std::uint64_t frame=0;
            const auto run=[&](unsigned count){
                double value=0;
                for(unsigned n=0;n<count;++n){
                    bank->beginBlock();
                    for(int i=0;i<block;++i){const auto sample=bank->render(frame++);value+=std::abs(sample.left)+std::abs(sample.right);}
                }
                return value;
            };
            bank->publish(settings);
            check(run(8)>1e-6,"Two drones start audible before solo toggle");
            const int beforeOperations=allocations.load();
            watch=true;
            settings.soloId=0;bank->publish(settings);
            const auto soloEnergy=run(4);
            check(soloEnergy>0,"Solo keeps the selected drone sounding");
            const auto steps0=bank->activeStep(0),steps1=bank->activeStep(1);
            settings.soloId=-1;bank->publish(settings);
            const auto restoredEnergy=run(4);
            watch=false;
            check(allocations.load()==beforeOperations,"Drone solo render allocates nothing on the callback path");
            check(soloEnergy>0&&restoredEnergy>1e-6,"Repeating solo toggle off restores both drones");
            check(bank->activeStep(0)==steps0&&bank->activeStep(1)==steps1,
                  "Solo gain gating leaves both drone sequencers running");
            check(bank->activeVoices(0)>0&&bank->activeVoices(1)>0,"Solo release retains both sounding tracks");
        }
        // LoopBank follows a drone solo: its gain ramps to silence while the
        // committed source keeps playing and resumes when solo clears.
        {
            auto loopBank=std::make_unique<LoopBank>();
            loopBank->prepare(8192,240,rate);
            loopBank->setAutoPlay(false);
            loopBank->configureSync({SyncMode::off,120,1,4,4,false,false});
            check(loopBank->apply(LoopAction::record,0),"Drone solo loop fixture record");
            for(int i=0;i<512;++i)loopBank->tick({0.25f,0.25f});
            check(loopBank->apply(LoopAction::finish,0),"Drone solo loop fixture finish");
            for(int n=0;loopBank->finalizationPending()&&n<20000;++n){
                loopBank->beginBlock();loopBank->tick({});
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(!loopBank->finalizationPending()&&loopBank->view()[0].state==LoopState::stopped,
                  "Drone solo loop fixture finalizes stopped");
            check(loopBank->apply(LoopAction::play,0),"Drone solo loop fixture play");
            const auto tickEnergy=[&](unsigned count){
                double value=0;for(unsigned i=0;i<count;++i){const auto out=loopBank->tick({});value+=std::abs(out.left)+std::abs(out.right);}return value;
            };
            check(tickEnergy(1024)>1e-6,"Loop fixture is audible after play");
            const auto clipBefore=loopBank->view()[0];
            loopBank->setDroneSolo(true);
            (void)tickEnergy(2048);
            check(tickEnergy(512)==0,"Active drone solo silences loop output after the bounded fade");
            const auto duringSolo=loopBank->view()[0];
            check(duringSolo.state==LoopState::playing&&duringSolo.waveformId==clipBefore.waveformId
                  &&duringSolo.length==clipBefore.length,"Drone solo leaves loop playback source intact");
            loopBank->setDroneSolo(false);
            (void)tickEnergy(2048);
            check(tickEnergy(512)>1e-6,"Clearing drone solo restores loop playback");
        }
        // Engine coupling: active loop solo gates every drone, and a drone solo
        // clears loop solo at the audio boundary while preserving both sources.
        {
            auto engine=std::make_unique<Engine>();
            engine->prepare(rate,8192);
            check(engine->enqueue({0,1.0f}),"Drone solo Engine master gain");
            engine->configureSync({SyncMode::off,120,1,4,4,false,false});
            auto settings=makeSettings();
            engine->publishDroneSettings(*settings);
            std::array<float,128> left{},right{};
            const auto processEnergy=[&](unsigned count){
                double value=0;
                for(unsigned n=0;n<count;++n){
                    left.fill(0.0f);right.fill(0.0f);float* channels[]={left.data(),right.data()};
                    const int before=allocations.load();watch=true;engine->process(channels,2,block);watch=false;
                    check(allocations.load()==before,"Engine drone solo callback allocates nothing");
                    for(int i=0;i<block;++i)value+=std::abs(left[static_cast<std::size_t>(i)])+std::abs(right[static_cast<std::size_t>(i)]);
                }
                return value;
            };
            check(processEnergy(8)>1e-6,"Engine two-drone fixture is audible");
            check(engine->enqueueLoop({LoopAction::solo,1,1,engine->generation(),0,0}),"Engine loop solo admission");
            (void)processEnergy(1);
            check(engine->inspectAudioThread(1).track.solo,"Engine loop solo becomes active");
            check(processEnergy(2)==0,"Engine loop solo silences all drones");
            settings->soloId=0;
            engine->publishDroneSettings(*settings);
            (void)processEnergy(1);
            check(!engine->inspectAudioThread(1).track.solo,"Drone solo clears active loop solo at the audio boundary");
            check(processEnergy(4)>1e-6,"Drone solo becomes audible after stopping loop solo");
            settings->soloId=-1;
            engine->publishDroneSettings(*settings);
            (void)processEnergy(1);
            check(processEnergy(4)>1e-6,"Engine drones resume both sources after solo release");
        }
    }
    std::cout<<"PASS: native drone solo isolation, mute precedence, repeat recovery, loop-solo interaction and zero callback allocation at 64/128\n";
}
static void trackerEnginePcmTests() {
    using namespace aion;
    for (const int block : {64, 128}) {
        auto engineStorage = std::make_unique<Engine>();
        Engine& engine = *engineStorage;
        const double rate = 8000.0;
        engine.prepare(rate, 16384);
        engine.setMonitoring(false);
        engine.setAutoPlay(false);
        engine.configureSync({SyncMode::off, 999, 1, 1, 1, false, false});
        check(engine.enqueue({0, 1.0f}), "Tracker Engine fixture master gain");
        unsigned requestId = 0;
        const auto command = [&](LoopAction action, unsigned track, double value = 0.0) {
            check(engine.enqueueLoop({action, track, ++requestId, engine.generation(), 0, value}),
                  "Tracker Engine command admission");
        };
        EngineView latest{};
        const auto runBlock = [&](const float* inLeft, const float* inRight, int frames, bool nonRealtime,
                                  std::vector<Stereo>* sink, std::size_t base) {
            std::vector<float> left(static_cast<std::size_t>(frames)), right(static_cast<std::size_t>(frames));
            for (int i = 0; i < frames; ++i) {
                left[static_cast<std::size_t>(i)] = inLeft ? inLeft[i] : 0.0f;
                right[static_cast<std::size_t>(i)] = inRight ? inRight[i] : 0.0f;
            }
            float* channels[] = {left.data(), right.data()};
            const auto allocationsBefore = allocations.load();
            watch = true;
            engine.process(channels, 2, frames, {}, nonRealtime);
            watch = false;
            check(allocations.load() == allocationsBefore, "Tracker Engine callback performs zero new/delete");
            EngineView view{};
            while (engine.popView(view)) latest = view;
            if (sink) for (int i = 0; i < frames; ++i)
                (*sink)[base + static_cast<std::size_t>(i)] = {left[static_cast<std::size_t>(i)], right[static_cast<std::size_t>(i)]};
        };
        std::vector<Stereo> scratch(256);
        for (int offset = 0; offset < 256; offset += block) runBlock(nullptr, nullptr, block, false, &scratch, static_cast<std::size_t>(offset));
        // Deterministic stereo clip: distinct channels and non-zero first sample.
        std::vector<float> clipLeft(512), clipRight(512);
        for (int i = 0; i < 512; ++i) {
            clipLeft[static_cast<std::size_t>(i)] = 0.25f + 0.12f * std::sin(0.11f * i);
            clipRight[static_cast<std::size_t>(i)] = -0.2f + 0.08f * std::cos(0.07f * i);
        }
        unsigned loadRequestId = 0;
        check(engine.enqueueLoad(0, latest.tracks[0].clearEpoch, engine.generation(), rate, 2,
                                 std::vector<float>(clipLeft), std::vector<float>(clipRight), ++loadRequestId),
              "Tracker Engine stereo load admitted");
        LoopBank::LoadResult loadResult{};
        for (int n = 0; n < 2000 && latest.tracks[0].waveformId == 0; ++n) {
            runBlock(nullptr, nullptr, block, false, nullptr, 0);
            while (engine.popLoadResult(loadResult)) {}
            if (!latest.tracks[0].waveformId) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        while (engine.popLoadResult(loadResult)) {}
        check(loadResult.status == LoopBank::LoadStatus::accepted && latest.tracks[0].waveformId != 0
              && latest.tracks[0].length == 512 && latest.tracks[0].state == LoopState::stopped,
              "Tracker Engine fixture adopted a stored stereo clip");
        {
            LoopCommand route{LoopAction::zigZ, 0, ++requestId, engine.generation()};
            route.zigZ = ZigZSettings{};
            route.zigZ.values = {4.0, 0.0, 0.0};
            route.zigZ.enabled = true;
            route.zigZMask = 0xf;
            route.zigZClearEpoch = latest.tracks[0].clearEpoch;
            check(engine.enqueueLoop(route), "Tracker Engine fixture stereo route admitted");
            runBlock(nullptr, nullptr, block, false, nullptr, 0);
        }
        const auto waveformBefore = latest.tracks[0].waveformId;
        const auto lengthBefore = latest.tracks[0].length;
        const auto undoBefore = latest.tracks[0].undoCount;
        const auto redoBefore = latest.tracks[0].redoCount;
        // Unsynced row scheduling: 50 ms start delay, one row per 0.1 s floor.
        TrackerSong song;
        song.patterns.resize(1);
        song.patterns[0].resize(4);
        song.patterns[0].set(0, 0, TrackerCommand::on);
        song.patterns[0].set(1, 0, TrackerCommand::on);
        song.patterns[0].set(2, 0, TrackerCommand::off);
        song.playlist = {0};
        check(engine.publishTrackerSong(song, true, 0, 1), "Tracker Engine snapshot publishes");
        const std::uint64_t unsyncStart = engine.clock();
        check(engine.startTracker(true, 0), "Tracker Engine unsync start admitted");
        const std::size_t window = 4096;
        std::vector<Stereo> pcm(window);
        for (std::size_t offset = 0; offset < window; offset += static_cast<std::size_t>(block))
            runBlock(nullptr, nullptr, block, false, &pcm, offset);
        std::size_t firstAudible = window;
        for (std::size_t i = 0; i < window; ++i)
            if (pcm[i].left != 0.0f || pcm[i].right != 0.0f) { firstAudible = i; break; }
        check(unsyncStart == 0 || firstAudible == static_cast<std::size_t>(400),
              "Tracker Engine unsync ON starts at the exact 50 ms row sample");
        check(pcm[480].left > 0.1f && pcm[480].right < -0.05f && pcm[480].left != pcm[480].right,
              "Tracker Engine renders stereo stored PCM on ON");
        // Row one ON restarts the playing loop at its exact row sample.
        check(std::abs(pcm[1240].left - pcm[440].left) < 1e-4f
              && std::abs(pcm[1240].right - pcm[440].right) < 1e-4f,
              "Tracker Engine ON-on-playing restarts source phase at row one");
        check(pcm[1199].left != pcm[440].left || pcm[1199].right != pcm[440].right,
              "Tracker Engine restart is sample-accurate");
        // OFF row keeps the bounded output tail, then falls silent; history and
        // stored clip identity stay untouched.
        bool tailAudible = false;
        for (std::size_t i = 2000; i < 2040; ++i)
            if (pcm[i].left != 0.0f || pcm[i].right != 0.0f) tailAudible = true;
        check(tailAudible, "Tracker Engine OFF keeps the native output tail");
        check(pcm[2300].left == 0.0f && pcm[2300].right == 0.0f,
              "Tracker Engine OFF tail decays to silence");
        check(latest.tracks[0].waveformId == waveformBefore && latest.tracks[0].length == lengthBefore
              && latest.tracks[0].undoCount == undoBefore && latest.tracks[0].redoCount == redoBefore,
              "Tracker Engine ON/OFF/restart preserves stored clip and Undo/Redo history");
        engine.stopTracker();
        command(LoopAction::stopImmediate, 0);
        runBlock(nullptr, nullptr, block, false, nullptr, 0);
        runBlock(nullptr, nullptr, block, false, nullptr, 0);
        // Synchronized phase: ON starts on the quantized bar grid with the
        // reference 30 ms lead, and row timing stays on that native grid.
        engine.configureSync({SyncMode::fixed, 300, 1, 1, 1, false, false});
        runBlock(nullptr, nullptr, block, false, nullptr, 0);
        const auto syncBefore = latest.sync;
        const std::uint64_t syncRequestFrame = engine.clock();
        const double barSeconds = (60.0 / 300.0) * 1.0;
        const double originSeconds = syncBefore.origin / rate;
        const double nowSeconds = static_cast<double>(syncRequestFrame) / rate;
        const double steps = std::max(0.0, std::ceil((nowSeconds + 0.03 - originSeconds) / barSeconds));
        const double targetSeconds = originSeconds + steps * barSeconds;
        const std::uint64_t expectedSyncStart = SyncClock::deadline(std::max(nowSeconds, targetSeconds) * rate);
        check(engine.startTracker(true, 0), "Tracker Engine sync start admitted");
        std::vector<Stereo> syncPcm(window);
        for (std::size_t offset = 0; offset < window; offset += static_cast<std::size_t>(block))
            runBlock(nullptr, nullptr, block, false, &syncPcm, offset);
        std::size_t syncAudible = window;
        for (std::size_t i = 0; i < window; ++i)
            if (syncPcm[i].left != 0.0f || syncPcm[i].right != 0.0f) { syncAudible = i; break; }
        check(expectedSyncStart >= syncRequestFrame
              && syncAudible == static_cast<std::size_t>(expectedSyncStart - syncRequestFrame),
              "Tracker Engine sync ON starts at the quantized bar grid with 30 ms lead");
        const auto syncRow0 = static_cast<std::size_t>(expectedSyncStart - syncRequestFrame);
        check(syncRow0 + 1700 < window && std::abs(syncPcm[syncRow0 + 1680].left - syncPcm[syncRow0 + 80].left) < 1e-4f
              && std::abs(syncPcm[syncRow0 + 1680].right - syncPcm[syncRow0 + 80].right) < 1e-4f,
              "Tracker Engine sync ON-on-playing restarts on the bar grid");
        engine.stopTracker();
        runBlock(nullptr, nullptr, block, false, nullptr, 0);
        // Queued and stopping source interruption: tracker ON cuts both and
        // restarts immediately at the row sample instead of waiting or decaying.
        {
            auto queuedEngineStorage = std::make_unique<Engine>();
            Engine& queuedEngine = *queuedEngineStorage;
            queuedEngine.prepare(rate, 16384);
            queuedEngine.setMonitoring(false);
            queuedEngine.setAutoPlay(false);
            queuedEngine.configureSync({SyncMode::fixed, 300, 1, 1, 1, false, false});
            check(queuedEngine.enqueue({0, 1.0f}), "Tracker queued fixture gain");
            EngineView queuedLatest{};
            const auto queuedRun = [&](std::vector<Stereo>* sink, std::size_t base) {
                std::vector<float> left(static_cast<std::size_t>(block), 0.0f), right(static_cast<std::size_t>(block), 0.0f);
                float* channels[] = {left.data(), right.data()};
                watch = true;
                queuedEngine.process(channels, 2, block, {}, false);
                watch = false;
                EngineView view{};
                while (queuedEngine.popView(view)) queuedLatest = view;
                if (sink) for (int i = 0; i < block; ++i)
                    (*sink)[base + static_cast<std::size_t>(i)] = {left[static_cast<std::size_t>(i)], right[static_cast<std::size_t>(i)]};
            };
            for (int n = 0; n < 4; ++n) queuedRun(nullptr, 0);
            unsigned queuedRequest = 0;
            check(queuedEngine.enqueueLoad(0, queuedLatest.tracks[0].clearEpoch, queuedEngine.generation(), rate, 2,
                                           std::vector<float>(clipLeft), std::vector<float>(clipRight), ++queuedRequest),
                  "Tracker queued fixture load admitted");
            LoopBank::LoadResult queuedLoad{};
            for (int n = 0; n < 2000 && queuedLatest.tracks[0].waveformId == 0; ++n) {
                queuedRun(nullptr, 0);
                while (queuedEngine.popLoadResult(queuedLoad)) {}
                if (!queuedLatest.tracks[0].waveformId) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(queuedLoad.status == LoopBank::LoadStatus::accepted && queuedLatest.tracks[0].waveformId != 0,
                  "Tracker queued fixture clip installed");
            {
                LoopCommand route{LoopAction::zigZ, 0, ++queuedRequest, queuedEngine.generation()};
                route.zigZ = ZigZSettings{};
                route.zigZ.values = {4.0, 0.0, 0.0};
                route.zigZ.enabled = true;
                route.zigZMask = 0xf;
                route.zigZClearEpoch = queuedLatest.tracks[0].clearEpoch;
                check(queuedEngine.enqueueLoop(route), "Tracker queued fixture stereo route admitted");
                queuedRun(nullptr, 0);
            }
            TrackerSong queuedSong;
            queuedSong.patterns.resize(1);
            queuedSong.patterns[0].resize(2);
            queuedSong.patterns[0].set(0, 0, TrackerCommand::on);
            queuedSong.patterns[0].set(1, 0, TrackerCommand::on);
            queuedSong.playlist = {0};
            check(queuedEngine.publishTrackerSong(queuedSong, true, 0, 3), "Tracker queued fixture snapshot publishes");
            const std::uint64_t queuedFrame = queuedEngine.clock();
            const double queuedBar = (60.0 / 300.0) * 1.0;
            const double queuedOrigin = queuedLatest.sync.origin / rate;
            const double queuedNow = static_cast<double>(queuedFrame) / rate;
            double queuedSteps = std::max(0.0, std::ceil((queuedNow + 0.03 - queuedOrigin) / queuedBar));
            std::uint64_t grid1 = SyncClock::deadline(std::max(queuedNow, queuedOrigin + queuedSteps * queuedBar) * rate);
            while (grid1 <= queuedFrame + 300) {
                ++queuedSteps;
                grid1 = SyncClock::deadline((queuedOrigin + queuedSteps * queuedBar) * rate);
            }
            const std::uint64_t grid2 = grid1 + static_cast<std::uint64_t>(queuedBar * rate);
            LoopCommand playCommand{LoopAction::play, 0, ++queuedRequest, queuedEngine.generation()};
            playCommand.frame = grid1 - 100;
            check(queuedEngine.enqueueLoop(playCommand), "Tracker queued fixture PLAY command admitted");
            LoopCommand stopCommand{LoopAction::stop, 0, ++queuedRequest, queuedEngine.generation()};
            stopCommand.frame = grid1 + 100;
            check(queuedEngine.enqueueLoop(stopCommand), "Tracker stopping fixture STOP command admitted");
            check(queuedEngine.startTracker(true, 0), "Tracker queued fixture start admitted");
            const std::size_t queuedNeeded = static_cast<std::size_t>(grid2 + 400 - queuedFrame);
            const std::size_t queuedTotal = ((queuedNeeded + static_cast<std::size_t>(block) - 1) / static_cast<std::size_t>(block)) * static_cast<std::size_t>(block);
            std::vector<Stereo> queuedPcm(queuedTotal);
            for (std::size_t offset = 0; offset < queuedTotal; offset += static_cast<std::size_t>(block))
                queuedRun(&queuedPcm, offset);
            const std::size_t atGrid1 = static_cast<std::size_t>(grid1 - queuedFrame);
            const std::size_t atGrid2 = static_cast<std::size_t>(grid2 - queuedFrame);
            check((queuedPcm[atGrid1].left != 0.0f || queuedPcm[atGrid1].right != 0.0f)
                  && queuedPcm[atGrid1 - 1].left == 0.0f && queuedPcm[atGrid1 - 1].right == 0.0f,
                  "Tracker ON cuts a queued source and starts at its exact row sample");
            check((queuedPcm[atGrid2 + 80].left != 0.0f || queuedPcm[atGrid2 + 80].right != 0.0f)
                  && queuedLatest.tracks[0].state == LoopState::playing,
                  "Tracker ON cuts a stopping source and restarts beyond the stop tail");
        }
        // Actual Undo/Redo history remains usable after tracker playback.
        engine.stopTracker();
        command(LoopAction::stopImmediate, 0);
        runBlock(nullptr, nullptr, block, false, nullptr, 0);
        command(LoopAction::multiply, 0, 0.0);
        for (int n = 0; n < 2000 && (latest.tracks[0].undoCount != 1
                                      || latest.tracks[0].state != LoopState::stopped
                                      || latest.tracks[0].length != 1024); ++n) {
            runBlock(nullptr, nullptr, block, true, nullptr, 0);
            if (latest.tracks[0].undoCount != 1 || latest.tracks[0].state != LoopState::stopped
                || latest.tracks[0].length != 1024)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(latest.tracks[0].undoCount == 1 && latest.tracks[0].length == 1024
              && latest.tracks[0].state == LoopState::stopped,
              "Tracker Engine fixture created an Undo entry");
        command(LoopAction::undo, 0);
        runBlock(nullptr, nullptr, block, false, nullptr, 0);
        runBlock(nullptr, nullptr, block, false, nullptr, 0);
        check(latest.tracks[0].undoCount == 0 && latest.tracks[0].redoCount == 1
              && latest.tracks[0].length == 512 && latest.tracks[0].waveformId == waveformBefore,
              "Undo restores the pre-tracker stored clip after tracker playback");
        command(LoopAction::redo, 0);
        runBlock(nullptr, nullptr, block, false, nullptr, 0);
        runBlock(nullptr, nullptr, block, false, nullptr, 0);
        check(latest.tracks[0].undoCount == 1 && latest.tracks[0].redoCount == 0
              && latest.tracks[0].length == 1024,
              "Redo reapplies the stored edit after tracker playback");
    }
    std::cout << "PASS: actual Engine tracker stereo PCM ON/OFF/restart, unsync 50ms phase/tails/sync bar grid, queued/stopping source interruption, Undo/history preservation and zero callback allocations at 64/128\n";
}
static void trackerTests() {
    using namespace aion;
    // Bounded song model: defaults mirror TrackerManager.init().
    TrackerSong song;
    song.ensureDefaults();
    check(song.patterns.size() == 1 && song.patterns[0].rows == 16 && song.playlist.size() == 1,
          "Tracker defaults");
    song.playlist = {5, 0};
    song.ensureDefaults();
    check(song.playlist.size() == 1 && song.playlist[0] == 0, "Tracker playlist drops out-of-range entries");
    check(song.patterns[0].set(0, 0, TrackerCommand::mut), "Tracker cell in range");
    check(!song.patterns[0].set(0, trackerLoopColumns, TrackerCommand::mut), "Tracker rejects a column past the loop bank");
    check(!song.patterns[0].set(16, 0, TrackerCommand::mut), "Tracker rejects a row past the pattern");
    auto snapshot = std::make_unique<TrackerSnapshot>();
    check(compileTrackerSnapshot(song, true, 0, 7, 1, *snapshot), "Tracker compiles a bounded song");
    check(snapshot->at(0, 0, 0) == TrackerCommand::mut && snapshot->at(0, 0, 1) == TrackerCommand::none,
          "Tracker snapshot keeps row/column identity");
    {
        TrackerSong bad = song;
        bad.patterns[0].rows = 0; bad.patterns[0].cells.clear();
        check(!compileTrackerSnapshot(bad, true, 0, 7, 1, *snapshot), "Tracker rejects zero rows");
        bad.patterns[0].rows = 513; bad.patterns[0].cells.assign(513 * trackerLoopColumns, 0);
        check(!compileTrackerSnapshot(bad, true, 0, 7, 1, *snapshot), "Tracker rejects more than 512 rows");
        bad = song;
        bad.patterns.resize(trackerMaxPatterns + 1);
        check(!compileTrackerSnapshot(bad, true, 0, 7, 1, *snapshot), "Tracker rejects more than 64 patterns");
        bad = song;
        bad.playlist.assign(trackerMaxPlaylist + 1, 0);
        check(!compileTrackerSnapshot(bad, true, 0, 7, 1, *snapshot), "Tracker rejects an oversized playlist");
    }
    // One committed clip so ON/OFF have real playback states to observe.
    auto bankStorage = std::make_unique<LoopBank>();
    auto& bank = *bankStorage;
    bank.prepare(48000, 8192);
    bank.setAutoPlay(false);
    bank.configureSync({SyncMode::off, 999, 1, 1, 1, false, false});
    check(bank.apply(LoopAction::record, 0), "Tracker fixture record");
    for (int i = 0; i < 512; ++i) bank.tick({0.25f, 0.25f});
    check(bank.apply(LoopAction::finish, 0), "Tracker fixture finish");
    for (int n = 0; bank.finalizationPending() && n < 20000; ++n) {
        bank.beginBlock(); bank.tick({});
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(!bank.finalizationPending() && bank.view()[0].state == LoopState::stopped,
          "Tracker fixture clip settled stopped");
    TrackerSong pattern;
    pattern.patterns.resize(1);
    pattern.patterns[0].resize(4);
    pattern.patterns[0].set(0, 0, TrackerCommand::on);
    pattern.patterns[0].set(1, 0, TrackerCommand::off);
    pattern.patterns[0].set(2, 0, TrackerCommand::mut);
    pattern.patterns[0].set(3, 0, TrackerCommand::unm);
    pattern.playlist = {0};
    check(compileTrackerSnapshot(pattern, true, 0, 1, 1, *snapshot), "Tracker playback song compiles");
    TrackerPlayback playback;
    playback.prepare(48000, 1);
    playback.writeSnapshot() = *snapshot;
    playback.publishSnapshot();
    check(playback.requestStart(1, true, 0), "Tracker start request");
    playback.beginBlock(0, bank);
    const double rowSamples = std::max(0.1 * 48000.0, (60.0 / 999.0) * 1.0 * 48000.0);
    const auto due = [&](unsigned row) { return static_cast<int>(std::ceil(2400.0 + row * rowSamples - 1e-9)); };
    int playFrame = -1, stopFrame = -1, muteFrame = -1, unmuteFrame = -1;
    bool wasPlaying = false, wasMuted = false;
    for (std::uint64_t frame = 0; frame < 26000; ++frame) {
        playback.tick(frame, bank);
        const auto view = bank.view()[0];
        const bool playing = view.state == LoopState::playing;
        if (playing && !wasPlaying && playFrame < 0) playFrame = static_cast<int>(frame);
        if (!playing && wasPlaying && stopFrame < 0) stopFrame = static_cast<int>(frame);
        if (view.muted && !wasMuted) muteFrame = static_cast<int>(frame);
        if (!view.muted && wasMuted) unmuteFrame = static_cast<int>(frame);
        wasPlaying = playing; wasMuted = view.muted;
    }
    check(playFrame == due(0), "Tracker ON starts exactly at the native row sample");
    check(stopFrame == due(1), "Tracker OFF stops exactly at the native row sample");
    check(muteFrame == due(2), "Tracker MUT mutes exactly at the native row sample");
    check(unmuteFrame == due(3), "Tracker UNM unmutes exactly at the native row sample");
    check(playback.view().playing && playback.view().row == 0, "Tracker wraps at the end of the pattern");
    // Cancellation: a start admitted before STOP must never resurrect playback.
    playback.requestStop();
    playback.beginBlock(12000, bank);
    check(!playback.isPlaying(), "Tracker STOP cancels playback");
    check(playback.requestStart(1, true, 0), "Tracker stale start admitted");
    playback.requestStop();
    playback.beginBlock(12001, bank);
    check(!playback.isPlaying(), "Tracker start admitted before STOP is rejected");
    check(playback.requestStart(1, true, 0), "Tracker fresh start admitted");
    playback.beginBlock(12002, bank);
    check(playback.isPlaying(), "Tracker start admitted after STOP runs");
    playback.cancel();
    check(!playback.isPlaying(), "Tracker direct panic cancel");
    // LOP resets the row and, in song mode, the playlist: pattern 1 and row 2
    // must never run.
    TrackerSong looping;
    looping.patterns.resize(2);
    looping.patterns[0].resize(3);
    looping.patterns[0].set(0, 1, TrackerCommand::mut);
    looping.patterns[0].set(1, 0, TrackerCommand::lop);
    looping.patterns[0].set(2, 1, TrackerCommand::unm);
    looping.patterns[1].resize(1);
    looping.patterns[1].set(0, 1, TrackerCommand::unm);
    looping.playlist = {0, 1};
    check(compileTrackerSnapshot(looping, true, 0, 2, 1, *snapshot), "Tracker LOP song compiles");
    TrackerPlayback lopPlayback;
    lopPlayback.prepare(48000, 1);
    lopPlayback.writeSnapshot() = *snapshot;
    lopPlayback.publishSnapshot();
    check(lopPlayback.requestStart(1, true, 0), "Tracker LOP start");
    lopPlayback.beginBlock(0, bank);
    bank.view()[1].muted = false;
    for (std::uint64_t frame = 0; frame < 14500; ++frame) lopPlayback.tick(frame, bank);
    check(bank.view()[1].muted, "Tracker LOP prevents the following row from running");
    check(lopPlayback.view().playlistIndex == 0 && lopPlayback.view().row == 0,
          "Tracker LOP resets the playlist and row");
    lopPlayback.cancel();
    // Natural playlist advance and wrap: pattern 0 mutes, pattern 1 unmutes,
    // then pattern 0 mutes again only if the playlist wrapped at its end.
    TrackerSong sequence;
    sequence.patterns.resize(2);
    sequence.patterns[0].resize(1);
    sequence.patterns[0].set(0, 2, TrackerCommand::mut);
    sequence.patterns[1].resize(1);
    sequence.patterns[1].set(0, 2, TrackerCommand::unm);
    sequence.playlist = {0, 1};
    check(compileTrackerSnapshot(sequence, true, 0, 3, 1, *snapshot), "Tracker playlist song compiles");
    TrackerPlayback playlistPlayback;
    playlistPlayback.prepare(48000, 1);
    playlistPlayback.writeSnapshot() = *snapshot;
    playlistPlayback.publishSnapshot();
    check(playlistPlayback.requestStart(1, true, 0), "Tracker playlist start");
    playlistPlayback.beginBlock(0, bank);
    int secondRowMute = -1, secondRowUnmute = -1, wrappedMute = -1;
    bool lastMuted = false;
    for (std::uint64_t frame = 0; frame < 15000; ++frame) {
        playlistPlayback.tick(frame, bank);
        const bool muted = bank.view()[2].muted;
        if (!lastMuted && muted) { if (secondRowMute < 0) secondRowMute = static_cast<int>(frame); else if (wrappedMute < 0) wrappedMute = static_cast<int>(frame); }
        if (lastMuted && !muted && secondRowUnmute < 0) secondRowUnmute = static_cast<int>(frame);
        lastMuted = muted;
    }
    check(secondRowMute >= 0 && secondRowUnmute > secondRowMute && wrappedMute > secondRowUnmute,
          "Tracker playlist advances through entries and wraps to the first pattern");
    playlistPlayback.cancel();
    // Sync-enabled tracker rows are already on the native musical grid: ON and
    // OFF apply at their exact row sample, not one grid/bar later. The 30 ms
    // start lead skips an imminent bar, and ON-on-playing preserves startDelay.
    auto syncBankStorage = std::make_unique<LoopBank>();
    auto& syncBank = *syncBankStorage;
    syncBank.prepare(48000, 8192);
    syncBank.setAutoPlay(false);
    syncBank.configureSync({SyncMode::off, 300, 1, 1, 1, false, false});
    check(syncBank.apply(LoopAction::record, 0), "Tracker sync fixture record");
    for (int i = 0; i < 512; ++i) syncBank.tick({0.25f, 0.25f});
    check(syncBank.apply(LoopAction::finish, 0), "Tracker sync fixture finish");
    for (int n = 0; syncBank.finalizationPending() && n < 20000; ++n) {
        syncBank.beginBlock(); syncBank.tick({});
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(!syncBank.finalizationPending() && syncBank.view()[0].state == LoopState::stopped,
          "Tracker sync fixture clip settled stopped");
    syncBank.configureSync({SyncMode::fixed, 300, 1, 1, 1, false, false});
    check(syncBank.setStartDelay(0, 0.25), "Tracker sync fixture start delay");
    TrackerSong syncSong;
    syncSong.patterns.resize(1);
    syncSong.patterns[0].resize(3);
    syncSong.patterns[0].set(0, 0, TrackerCommand::on);
    syncSong.patterns[0].set(1, 0, TrackerCommand::on);
    syncSong.patterns[0].set(2, 0, TrackerCommand::off);
    syncSong.playlist = {0};
    check(compileTrackerSnapshot(syncSong, true, 0, 4, 1, *snapshot), "Tracker sync song compiles");
    TrackerPlayback syncPlayback;
    syncPlayback.prepare(48000, 1);
    syncPlayback.writeSnapshot() = *snapshot;
    syncPlayback.publishSnapshot();
    check(syncPlayback.requestStart(1, true, 0), "Tracker sync start request");
    syncPlayback.beginBlock(0, syncBank);
    int syncPlayFrame = -1, syncRestartFrame = -1, syncStopFrame = -1;
    bool wasSyncPlaying = false;
    for (std::uint64_t frame = 0; frame < 36000; ++frame) {
        syncPlayback.tick(frame, syncBank);
        const auto view = syncBank.view()[0];
        const bool playing = view.state == LoopState::playing;
        if (playing && !wasSyncPlaying && syncPlayFrame < 0) syncPlayFrame = static_cast<int>(frame);
        if (frame == 19200) {
            syncRestartFrame = static_cast<int>(frame);
            check(view.state == LoopState::playing, "Tracker sync ON-on-playing stays playing");
            check(std::abs(view.startDelay - 0.25) < 1e-9, "Tracker sync restart preserves startDelay");
        }
        if (!playing && wasSyncPlaying && syncStopFrame < 0) syncStopFrame = static_cast<int>(frame);
        wasSyncPlaying = playing;
    }
    check(syncPlayFrame == 9600, "Tracker sync ON starts at the quantized row sample");
    check(syncRestartFrame == 19200, "Tracker sync row two executes on the bar grid");
    check(syncStopFrame == 28800, "Tracker sync OFF stops at the row sample, not a later grid");
    check(syncPlayback.view().playing, "Tracker sync pattern continues after OFF row");
    // Start quantization keeps the original 30 ms lead: 9000 is only 12.5 ms
    // before the 9600 boundary, so the next allowed boundary is 19200.
    TrackerPlayback leadPlayback;
    leadPlayback.prepare(48000, 1);
    leadPlayback.writeSnapshot() = *snapshot;
    leadPlayback.publishSnapshot();
    check(leadPlayback.requestStart(1, true, 0), "Tracker lead start request");
    leadPlayback.beginBlock(9000, syncBank);
    int leadPlayFrame = -1;
    for (std::uint64_t frame = 9000; frame < 25000; ++frame) {
        const bool before = syncBank.view()[0].state == LoopState::playing;
        leadPlayback.tick(frame, syncBank);
        if (!before && syncBank.view()[0].state == LoopState::playing && leadPlayFrame < 0)
            leadPlayFrame = static_cast<int>(frame);
    }
    check(leadPlayFrame == 19200, "Tracker sync start skips an imminent grid boundary with 30 ms lead");
    leadPlayback.cancel();
    // Pause keeps the next row cursor; stop resets row and playlist position.
    syncBank.apply(LoopAction::stopImmediate, 0);
    syncPlayback.prepare(48000, 1);
    syncPlayback.writeSnapshot() = *snapshot;
    syncPlayback.publishSnapshot();
    check(syncPlayback.requestStart(1, true, 0), "Tracker pause fixture start");
    syncPlayback.beginBlock(0, syncBank);
    for (std::uint64_t frame = 0; frame < 10000; ++frame) syncPlayback.tick(frame, syncBank);
    check(syncPlayback.isPlaying() && syncPlayback.view().playing, "Tracker pause fixture playing row one");
    syncPlayback.requestPause();
    syncPlayback.beginBlock(10000, syncBank);
    check(!syncPlayback.isPlaying() && syncPlayback.view().row == 1 && syncPlayback.view().playlistIndex == 0,
          "Tracker pause stops scheduling and reports the next row cursor");
    syncPlayback.requestStop();
    syncPlayback.beginBlock(10001, syncBank);
    check(!syncPlayback.isPlaying() && syncPlayback.view().row == 0 && syncPlayback.view().playlistIndex == 0,
          "Tracker stop resets row and playlist position");
    // Stop/restore during an in-flight callback: a replacement snapshot
    // published after the stop must never execute a row in this callback.
    {
        auto fenceBankStorage = std::make_unique<LoopBank>();
        auto& fenceBank = *fenceBankStorage;
        fenceBank.prepare(48000, 8192);
        fenceBank.setAutoPlay(false);
        fenceBank.configureSync({SyncMode::off, 999, 1, 1, 1, false, false});
        check(fenceBank.apply(LoopAction::mute, 2, 1), "Tracker fence fixture mute");
        TrackerSong runningSong;
        runningSong.patterns.resize(1);
        runningSong.patterns[0].resize(2);
        runningSong.playlist = {0};
        TrackerSong restoredSong;
        restoredSong.patterns.resize(1);
        restoredSong.patterns[0].resize(2);
        restoredSong.patterns[0].set(0, 2, TrackerCommand::unm);
        restoredSong.playlist = {0};
        auto runningSnapshot = std::make_unique<TrackerSnapshot>();
        auto restoredSnapshot = std::make_unique<TrackerSnapshot>();
        check(compileTrackerSnapshot(runningSong, true, 0, 10, 1, *runningSnapshot), "Tracker fence running song compiles");
        check(compileTrackerSnapshot(restoredSong, true, 0, 11, 1, *restoredSnapshot), "Tracker fence restored song compiles");
        TrackerPlayback fencePlayback;
        fencePlayback.prepare(48000, 1);
        fencePlayback.writeSnapshot() = *runningSnapshot;
        fencePlayback.publishSnapshot();
        check(fencePlayback.requestStart(1, true, 0), "Tracker fence start admitted");
        fencePlayback.beginBlock(0, fenceBank);
        check(fencePlayback.isPlaying() && fenceBank.view()[2].muted, "Tracker fence callback started");
        // Stop/restore lands after beginBlock but before the row deadline.
        fencePlayback.requestStop();
        fencePlayback.writeSnapshot() = *restoredSnapshot;
        fencePlayback.publishSnapshot();
        for (std::uint64_t frame = 0; frame < 5000; ++frame) fencePlayback.tick(frame, fenceBank);
        check(fenceBank.view()[2].muted, "In-flight callback rejects a row from the restored replacement snapshot");
        check(!fencePlayback.isPlaying(), "Stop fence cancels in-flight playback");
        check(fencePlayback.requestStart(1, true, 0), "Fresh start after stop fence admitted");
        fencePlayback.beginBlock(6000, fenceBank);
        for (std::uint64_t frame = 6000; frame < 12000; ++frame) fencePlayback.tick(frame, fenceBank);
        check(!fenceBank.view()[2].muted, "Fresh start after stop fence runs the replacement row");
    }
    // Pause retains the next row and playlist cursors; a resume request without
    // explicit indices starts exactly at the retained position.
    {
        auto cursorBankStorage = std::make_unique<LoopBank>();
        auto& cursorBank = *cursorBankStorage;
        cursorBank.prepare(48000, 8192);
        cursorBank.setAutoPlay(false);
        cursorBank.configureSync({SyncMode::off, 999, 1, 1, 1, false, false});
        check(cursorBank.apply(LoopAction::mute, 2, 1), "Tracker cursor fixture mute");
        TrackerSong cursorSong;
        cursorSong.patterns.resize(2);
        cursorSong.patterns[0].resize(3);
        cursorSong.patterns[0].set(0, 2, TrackerCommand::mut);
        cursorSong.patterns[0].set(1, 2, TrackerCommand::unm);
        cursorSong.patterns[0].set(2, 2, TrackerCommand::mut);
        cursorSong.patterns[1].resize(1);
        cursorSong.patterns[1].set(0, 2, TrackerCommand::unm);
        cursorSong.playlist = {0, 1};
        auto cursorSnapshot = std::make_unique<TrackerSnapshot>();
        check(compileTrackerSnapshot(cursorSong, true, 0, 20, 1, *cursorSnapshot), "Tracker cursor song compiles");
        TrackerPlayback cursorPlayback;
        cursorPlayback.prepare(48000, 1);
        cursorPlayback.writeSnapshot() = *cursorSnapshot;
        cursorPlayback.publishSnapshot();
        check(cursorPlayback.requestStart(1, true, 0), "Tracker cursor start admitted");
        cursorPlayback.beginBlock(0, cursorBank);
        for (std::uint64_t frame = 0; frame < 3000; ++frame) cursorPlayback.tick(frame, cursorBank);
        check(cursorBank.view()[2].muted && cursorPlayback.view().row == 0, "Tracker cursor row zero executed");
        check(cursorPlayback.view().playlistIndex == 0, "Tracker cursor playlist starts at zero");
        cursorPlayback.requestPause();
        cursorPlayback.beginBlock(3000, cursorBank);
        check(!cursorPlayback.isPlaying() && cursorPlayback.view().row == 1, "Tracker pause retains next row cursor");
        check(cursorPlayback.requestStart(1, true, 0, 0, 0, true, true), "Tracker resume request admitted");
        cursorPlayback.beginBlock(4000, cursorBank);
        for (std::uint64_t frame = 4000; frame < 7000; ++frame) cursorPlayback.tick(frame, cursorBank);
        check(!cursorBank.view()[2].muted, "Tracker resume executes retained row one without replaying row zero");
        cursorPlayback.requestStop();
        cursorPlayback.beginBlock(5000, cursorBank);
        // Playlist pause retains the next playlist entry in SONG mode.
        TrackerSong playlistSong;
        playlistSong.patterns.resize(2);
        playlistSong.patterns[0].resize(1);
        playlistSong.patterns[0].set(0, 2, TrackerCommand::mut);
        playlistSong.patterns[1].resize(1);
        playlistSong.patterns[1].set(0, 2, TrackerCommand::unm);
        playlistSong.playlist = {0, 1};
        auto playlistSnapshot = std::make_unique<TrackerSnapshot>();
        check(compileTrackerSnapshot(playlistSong, true, 0, 21, 1, *playlistSnapshot), "Tracker playlist cursor song compiles");
        cursorPlayback.prepare(48000, 1);
        cursorPlayback.writeSnapshot() = *playlistSnapshot;
        cursorPlayback.publishSnapshot();
        check(cursorPlayback.requestStart(1, true, 0), "Tracker playlist cursor start admitted");
        cursorPlayback.beginBlock(6000, cursorBank);
        for (std::uint64_t frame = 6000; frame < 9000; ++frame) cursorPlayback.tick(frame, cursorBank);
        check(cursorPlayback.view().playlistIndex == 0, "Tracker playlist first entry running");
        cursorPlayback.requestPause();
        cursorPlayback.beginBlock(9000, cursorBank);
        check(!cursorPlayback.isPlaying() && cursorPlayback.view().playlistIndex == 1,
              "Tracker pause retains next playlist entry");
        check(cursorPlayback.requestStart(1, true, 0, 0, 0, true, true), "Tracker playlist resume admitted");
        cursorPlayback.beginBlock(10000, cursorBank);
        for (std::uint64_t frame = 10000; frame < 13000; ++frame) cursorPlayback.tick(frame, cursorBank);
        check(!cursorBank.view()[2].muted, "Tracker resume executes retained playlist entry immediately");
    }
    // Pause is row-atomic across a concurrent mid-row pause: already applied
    // columns are never replayed, the completed row advances its retained
    // row/playlist cursor, and resume timing uses the normal 50 ms lead. A
    // stop/restore during the row still aborts immediately and resets cursors.
    {
        auto pauseBankStorage = std::make_unique<LoopBank>();
        auto& pauseBank = *pauseBankStorage;
        pauseBank.prepare(48000, 8192);
        pauseBank.setAutoPlay(false);
        pauseBank.configureSync({SyncMode::off, 999, 1, 1, 1, false, false});
        struct RowCancellationLog {
            TrackerPlayback* playback = nullptr;
            bool pauseAfterFirst = false, stopAfterFirst = false;
            unsigned count = 0;
            unsigned track[8]{};
            LoopAction action[8]{};
            unsigned value[8]{};
        };
        auto rowCancellationApply = [](void* context, LoopAction action, unsigned track, double value) noexcept {
            auto& log = *static_cast<RowCancellationLog*>(context);
            if (log.count < 8) {
                log.track[log.count] = track;
                log.action[log.count] = action;
                log.value[log.count] = static_cast<unsigned>(value);
            }
            if (log.count == 0) {
                if (log.pauseAfterFirst) log.playback->requestPause();
                if (log.stopAfterFirst) log.playback->requestStop();
            }
            ++log.count;
            return true;
        };
        // Row cursor: row 0 has two MUT columns; pausing after column 0 must
        // finish column 1 once, stop at row 1, and resume row 1 exactly 50 ms
        // after the next callback admission without replaying row 0.
        TrackerSong rowSong;
        rowSong.patterns.resize(1);
        rowSong.patterns[0].resize(2);
        rowSong.patterns[0].set(0, 0, TrackerCommand::mut);
        rowSong.patterns[0].set(0, 1, TrackerCommand::mut);
        rowSong.patterns[0].set(1, 0, TrackerCommand::mut);
        rowSong.playlist = {0};
        auto rowPauseSnapshot = std::make_unique<TrackerSnapshot>();
        check(compileTrackerSnapshot(rowSong, true, 0, 40, 1, *rowPauseSnapshot),
              "Tracker mid-row pause song compiles");
        TrackerPlayback rowPausePlayback;
        rowPausePlayback.prepare(48000, 1);
        rowPausePlayback.writeSnapshot() = *rowPauseSnapshot;
        rowPausePlayback.publishSnapshot();
        check(rowPausePlayback.requestStart(1, true, 0), "Tracker mid-row pause start admitted");
        rowPausePlayback.beginBlock(0, pauseBank);
        RowCancellationLog rowLog;
        rowLog.playback = &rowPausePlayback;
        rowLog.pauseAfterFirst = true;
        for (std::uint64_t frame = 0; frame < 2400; ++frame)
            rowPausePlayback.tick(frame, pauseBank, &rowLog, rowCancellationApply);
        check(rowLog.count == 0 && rowPausePlayback.isPlaying() && rowPausePlayback.view().row == 0,
              "Tracker mid-row pause fixture waits for the row due sample");
        rowPausePlayback.tick(2400, pauseBank, &rowLog, rowCancellationApply);
        check(rowLog.count == 2 && rowLog.track[0] == 0 && rowLog.track[1] == 1
              && rowLog.action[0] == LoopAction::mute && rowLog.action[1] == LoopAction::mute
              && rowLog.value[0] == 1 && rowLog.value[1] == 1,
              "Tracker mid-row pause applies each column of the started row exactly once");
        check(!rowPausePlayback.isPlaying() && rowPausePlayback.view().row == 1
              && rowPausePlayback.view().playlistIndex == 0,
              "Tracker mid-row pause advances the retained row cursor and stops");
        check(rowPausePlayback.requestStart(1, true, 0, 0, 0, true, true),
              "Tracker row-atomic resume request admitted");
        rowPausePlayback.beginBlock(10000, pauseBank);
        for (std::uint64_t frame = 10000; frame < 12400; ++frame)
            rowPausePlayback.tick(frame, pauseBank, &rowLog, rowCancellationApply);
        check(rowLog.count == 2, "Tracker row-atomic resume never replays the completed row");
        rowPausePlayback.tick(12400, pauseBank, &rowLog, rowCancellationApply);
        check(rowLog.count == 3 && rowLog.track[2] == 0 && rowLog.action[2] == LoopAction::mute,
              "Tracker row-atomic resume runs the retained next row at its due sample");
        rowPausePlayback.cancelAll();
        // Playlist cursor: pausing after column 0 of a one-row pattern in SONG
        // mode finishes the row, advances to playlist entry 1 and resumes there.
        TrackerSong playlistPauseSong;
        playlistPauseSong.patterns.resize(2);
        playlistPauseSong.patterns[0].resize(1);
        playlistPauseSong.patterns[0].set(0, 0, TrackerCommand::mut);
        playlistPauseSong.patterns[0].set(0, 1, TrackerCommand::mut);
        playlistPauseSong.patterns[1].resize(1);
        playlistPauseSong.patterns[1].set(0, 2, TrackerCommand::mut);
        playlistPauseSong.playlist = {0, 1};
        auto playlistPauseSnapshot = std::make_unique<TrackerSnapshot>();
        check(compileTrackerSnapshot(playlistPauseSong, true, 0, 41, 1, *playlistPauseSnapshot),
              "Tracker mid-row playlist pause song compiles");
        TrackerPlayback playlistPausePlayback;
        playlistPausePlayback.prepare(48000, 1);
        playlistPausePlayback.writeSnapshot() = *playlistPauseSnapshot;
        playlistPausePlayback.publishSnapshot();
        check(playlistPausePlayback.requestStart(1, true, 0), "Tracker playlist mid-row pause start admitted");
        playlistPausePlayback.beginBlock(0, pauseBank);
        RowCancellationLog playlistLog;
        playlistLog.playback = &playlistPausePlayback;
        playlistLog.pauseAfterFirst = true;
        for (std::uint64_t frame = 0; frame < 2400; ++frame)
            playlistPausePlayback.tick(frame, pauseBank, &playlistLog, rowCancellationApply);
        playlistPausePlayback.tick(2400, pauseBank, &playlistLog, rowCancellationApply);
        check(playlistLog.count == 2 && playlistLog.track[0] == 0 && playlistLog.track[1] == 1,
              "Tracker playlist mid-row pause finishes both row columns once");
        check(!playlistPausePlayback.isPlaying() && playlistPausePlayback.view().playlistIndex == 1
              && playlistPausePlayback.view().row == 0,
              "Tracker playlist mid-row pause retains the advanced playlist entry");
        check(playlistPausePlayback.requestStart(1, true, 0, 0, 0, true, true),
              "Tracker playlist mid-row resume admitted");
        playlistPausePlayback.beginBlock(20000, pauseBank);
        for (std::uint64_t frame = 20000; frame < 22400; ++frame)
            playlistPausePlayback.tick(frame, pauseBank, &playlistLog, rowCancellationApply);
        check(playlistLog.count == 2, "Tracker playlist mid-row resume waits for its due sample without replay");
        playlistPausePlayback.tick(22400, pauseBank, &playlistLog, rowCancellationApply);
        check(playlistLog.count == 3 && playlistLog.track[2] == 2
              && playlistLog.action[2] == LoopAction::mute,
              "Tracker playlist mid-row resume runs the retained next playlist pattern");
        playlistPausePlayback.cancelAll();
        // Stop/restore mid-row remains an immediate reset abort: no later column
        // executes and row/playlist cursors reset rather than advancing.
        TrackerSong stopRowSong;
        stopRowSong.patterns.resize(2);
        stopRowSong.patterns[0].resize(1);
        stopRowSong.patterns[0].set(0, 0, TrackerCommand::mut);
        stopRowSong.patterns[0].set(0, 1, TrackerCommand::mut);
        stopRowSong.patterns[1].resize(1);
        stopRowSong.playlist = {0, 1};
        auto stopRowSnapshot = std::make_unique<TrackerSnapshot>();
        check(compileTrackerSnapshot(stopRowSong, true, 0, 42, 1, *stopRowSnapshot),
              "Tracker mid-row stop song compiles");
        TrackerPlayback stopRowPlayback;
        stopRowPlayback.prepare(48000, 1);
        stopRowPlayback.writeSnapshot() = *stopRowSnapshot;
        stopRowPlayback.publishSnapshot();
        check(stopRowPlayback.requestStart(1, true, 0), "Tracker mid-row stop start admitted");
        stopRowPlayback.beginBlock(0, pauseBank);
        RowCancellationLog stopLog;
        stopLog.playback = &stopRowPlayback;
        stopLog.stopAfterFirst = true;
        stopRowPlayback.tick(2400, pauseBank, &stopLog, rowCancellationApply);
        check(stopLog.count == 1 && !stopRowPlayback.isPlaying() && stopRowPlayback.view().row == 0
              && stopRowPlayback.view().playlistIndex == 0,
              "Tracker mid-row stop aborts remaining columns and resets the cursors");
    }
    trackerEnginePcmTests();
    std::cout << "PASS: native tracker bounded song/snapshot, sample-accurate ON/OFF/MUT/UNM, sync rows, row wrap, LOP reset, stop/pause cancellation, in-flight stop fence, retained row/playlist cursors, .trk load validation and Engine stereo PCM\n";
}
static void realtimeEngineTests() {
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
}
static void queuedReplacementSpeedDefaultTests(){queuedReplacementSpeedTests();}
static void queuedMultiplyInputDefaultTests(){queuedMultiplyInputTests();}
// The original no-argument invocation is the authoritative inventory and
// ordering. Named suites partition every entry exactly once; both the legacy
// invocation and every suite run through this single table. The former single
// meterQueuedTests() call is expanded at its original position into the exact
// contiguous sub-invocations that meterQueuedTests() itself still runs for the
// --meter-queued mode.
struct CoreInventoryStep { const char* id; void (*run)(); };
static const CoreInventoryStep coreInventory[] = {
    {"device-callback-scope", deviceCallbackScopeTests},
    {"host-transport", hostTransportTests},
    {"callback-audible-time", callbackAudibleTimeTests},
    {"realtime-engine", realtimeEngineTests},
    {"loop", loopTests},
    {"reverse", reverseTests},
    {"history", historyTests},
    {"multiply", multiplyTests},
    {"sync", syncTests},
    {"metronome", metronomeTests},
    {"meter", meterTests},
    {"meter-strip", loopStripMeterTests},
    {"meter-window", meterWindowTests},
    {"meter-transfer", meterTransferTests},
    {"meter-source", meterSourceTests},
    {"meter-graph", meterGraphTests},
    {"meter-buffer", meterBufferTests},
    {"meter-playback", meterPlaybackTests},
    {"meter-stop", meterStopTests},
    {"meter-panic", meterPanicTests},
    {"meter-queued-replacement-speed", queuedReplacementSpeedDefaultTests},
    {"meter-queued-overlap-capacity", queuedOverlapCapacityTests},
    {"meter-queued-chain-capacity", queuedChainCapacityTests},
    {"meter-queued-triple-capacity", queuedTripleCapacityTests},
    {"meter-queued-history", queuedHistoryTests},
    {"meter-queued-postbirth-history", postbirthHistoryTests},
    {"meter-queued-stopping-merge", stoppingMergeTests},
    {"meter-queued-merge-destination", queuedMergeDestinationTests},
    {"meter-queued-merge-source", queuedMergeSourceTests},
    {"meter-queued-postbirth-multiply", postbirthMultiplyTests},
    {"meter-queued-input-multiply", queuedMultiplyInputDefaultTests},
    {"meter-queued-prebirth-multiply", prebirthMultiplyTests},
    {"meter-queued-prebirth-norm", prebirthNormTests},
    {"meter-queued-norm", queuedNormTests},
    {"meter-queued-stale-norm", staleNormTests},
    {"meter-queued-stopping-norm", stoppingNormTests},
    {"meter-queued-stopping-history", stoppingHistoryTests},
    {"meter-queued-stopping-multiply", stoppingMultiplyTests},
    {"meter-queued-stop-multiply", queuedStopMultiplyTests},
    {"meter-queued-pending-retrigger", pendingRetriggerTests},
    {"meter-queued-stop-history", queuedStopHistoryTests},
    {"meter-queued-norm-pending", normPendingTests},
    {"meter-queued-early-speed", queuedEarlySpeedTests},
    {"meter-queued-early-restart", queuedEarlyRestartTests},
    {"meter-queued-early-control", queuedEarlyControlTests},
    {"meter-queued-cleanup-source", queuedCleanupSourceTests},
    {"meter-queued-late-source", queuedLateSourceTests},
    {"meter-queued-scheduled-source", queuedScheduledSourceTests},
    {"meter-queued-stop-callback-clock", meterQueuedStopCallbackClockTests},
    {"meter-queued-due-delivery", meterQueuedDueDeliveryTests},
    {"meter-queued-callback-clock", meterQueuedCallbackClockTests},
    {"meter-queued-graph-transaction", meterQueuedGraphTransactionTests},
    {"meter-queued-window-transaction", meterQueuedWindowTransactionTests},
    {"meter-queued-window", meterQueuedWindowTests},
    {"meter-queued-late-stop", meterQueuedLateStopTests},
    {"meter-queued-receipt-lifecycle", meterQueuedReceiptLifecycleTests},
    {"playback-clock", playbackClockTests},
    {"callback-clock", callbackClockTests},
    {"output-latency", outputLatencyTests},
    {"count-in", countInTests},
    {"start-phase", startPhaseTests},
    {"stutter", stutterTests},
    {"export", exportTests},
    {"wav-load", wavLoadTests},
    {"load-core", loadCoreTests},
    {"project-snapshot", projectSnapshotTests},
    {"project-open", projectOpenTests},
    {"merge", mergeTests},
    {"midi", midiTests},
    {"waveform", waveformTests},
    {"live-input", liveInputTests},
    {"drone", droneTests},
    {"drone-solo", droneSoloTests},
    {"sampler", samplerTests},
    {"tracker", trackerTests},
};
static constexpr std::size_t coreInventoryCount=sizeof(coreInventory)/sizeof(coreInventory[0]);
struct CoreSuiteDefinition { const char* name; std::initializer_list<const char*> steps; };
static const CoreSuiteDefinition coreSuites[] = {
    {"suite_01", {
        "metronome",
        "meter-source",
        "meter-queued-postbirth-multiply",
        "meter-queued-stale-norm",
        "merge",
        "live-input",
    }},
    {"suite_02", {
        "meter-graph",
        "meter-buffer",
        "meter-queued-replacement-speed",
        "meter-queued-triple-capacity",
        "meter-queued-cleanup-source",
        "meter-queued-scheduled-source",
        "callback-clock",
        "wav-load",
    }},
    {"suite_03", {
        "callback-audible-time",
        "realtime-engine",
        "loop",
        "history",
        "meter",
        "meter-queued-history",
        "meter-queued-stopping-history",
        "meter-queued-pending-retrigger",
        "meter-queued-window-transaction",
        "meter-queued-receipt-lifecycle",
        "playback-clock",
    }},
    {"suite_04", {
        "device-callback-scope",
        "meter-window",
        "meter-transfer",
        "meter-queued-postbirth-history",
        "meter-queued-merge-source",
        "meter-queued-prebirth-multiply",
        "meter-queued-early-control",
        "meter-queued-due-delivery",
        "start-phase",
        "project-open",
    }},
    {"suite_05", {
        "reverse",
        "multiply",
        "meter-stop",
        "meter-queued-input-multiply",
        "meter-queued-prebirth-norm",
        "meter-queued-norm",
        "meter-queued-early-speed",
        "meter-queued-callback-clock",
        "export",
        "project-snapshot",
    }},
    {"suite_06", {
        "sync",
        "meter-playback",
        "meter-panic",
        "meter-queued-overlap-capacity",
        "meter-queued-stopping-norm",
        "meter-queued-stopping-multiply",
        "meter-queued-stop-multiply",
        "meter-queued-norm-pending",
        "count-in",
        "stutter",
    }},
    {"suite_07", {
        "host-transport",
        "meter-strip",
        "meter-queued-chain-capacity",
        "meter-queued-stopping-merge",
        "meter-queued-merge-destination",
        "meter-queued-stop-history",
        "meter-queued-stop-callback-clock",
        "meter-queued-window",
        "load-core",
        "drone-solo",
    }},
    {"suite_08", {
        "meter-queued-early-restart",
        "meter-queued-late-source",
        "meter-queued-graph-transaction",
        "meter-queued-late-stop",
        "output-latency",
        "midi",
        "waveform",
        "drone",
        "sampler",
        "tracker",
    }},
};
static constexpr std::size_t coreSuiteCount=sizeof(coreSuites)/sizeof(coreSuites[0]);
static bool coreSuiteError(const char* message,std::string_view detail={}) {
    std::cerr<<"Core suite coverage error: "<<message;
    if(!detail.empty()) std::cerr<<" ("<<detail<<")";
    std::cerr<<'\n';
    return false;
}
static const CoreInventoryStep* findCoreStep(std::string_view id) {
    for(const auto& step:coreInventory) if(std::string_view(step.id)==id) return &step;
    return nullptr;
}
static const CoreSuiteDefinition* findCoreSuite(std::string_view name) {
    for(const auto& suite:coreSuites) if(std::string_view(suite.name)==name) return &suite;
    return nullptr;
}
static bool verifyCoreSuites() {
    if(coreInventoryCount==0) return coreSuiteError("original inventory is empty");
    std::size_t selected[coreInventoryCount]{};
    for(std::size_t i=0;i<coreInventoryCount;++i) {
        if(!coreInventory[i].id||!*coreInventory[i].id) return coreSuiteError("inventory step has an empty id");
        if(!coreInventory[i].run) return coreSuiteError("inventory step has no runner",coreInventory[i].id);
        for(std::size_t j=0;j<i;++j) if(std::string_view(coreInventory[i].id)==coreInventory[j].id)
            return coreSuiteError("duplicate inventory step id",coreInventory[i].id);
    }
    if(coreSuiteCount==0) return coreSuiteError("no named suites are defined");
    for(std::size_t s=0;s<coreSuiteCount;++s) {
        const auto& suite=coreSuites[s];
        if(!suite.name||!*suite.name) return coreSuiteError("suite has an empty name");
        for(std::size_t p=0;p<s;++p) if(std::string_view(coreSuites[p].name)==suite.name)
            return coreSuiteError("duplicate suite name",suite.name);
        if(suite.steps.size()==0) return coreSuiteError("suite is empty",suite.name);
        for(const char* id:suite.steps) {
            if(!id||!*id) return coreSuiteError("suite contains an empty step id",suite.name);
            bool found=false;
            for(std::size_t i=0;i<coreInventoryCount;++i) if(std::string_view(coreInventory[i].id)==id) {
                ++selected[i]; found=true; break;
            }
            if(!found) return coreSuiteError("unknown step in a named suite",id);
        }
    }
    for(std::size_t i=0;i<coreInventoryCount;++i) {
        if(selected[i]==0) return coreSuiteError("inventory step is missing from all suites",coreInventory[i].id);
        if(selected[i]!=1) return coreSuiteError("inventory step has wrong multiplicity across suites",coreInventory[i].id);
    }
    return true;
}
static bool verifyExpectedSuites(int argc,char** argv) {
    if(!verifyCoreSuites()) return false;
    if(argc==2) return true;
    const std::size_t expected=static_cast<std::size_t>(argc-2);
    if(expected!=coreSuiteCount) return coreSuiteError("registered suite count does not match the runner");
    bool seen[coreSuiteCount]{};
    for(int a=2;a<argc;++a) {
        const auto* suite=findCoreSuite(argv[a]);
        if(!suite) return coreSuiteError("unknown registered suite",argv[a]);
        const std::size_t index=static_cast<std::size_t>(suite-coreSuites);
        if(seen[index]) return coreSuiteError("duplicate registered suite",argv[a]);
        seen[index]=true;
    }
    for(std::size_t s=0;s<coreSuiteCount;++s) if(!seen[s])
        return coreSuiteError("suite is not registered",coreSuites[s].name);
    return true;
}
static void resetCoreStepState() {
    watch=false;
    failWorkerAllocation.store(false);
    holdWorkerAllocation.store(false);
    heldWorkerAllocations.store(0);
}
static void runCoreInventoryStep(const CoreInventoryStep& step) {
    resetCoreStepState();
    step.run();
    resetCoreStepState();
}
int main(int argc,char** argv) {
    if(argc==2&&std::string_view(argv[1])=="--midi"){midiTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--drone"){droneTests();droneSoloTests();return 0;}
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
    if(argc==2&&std::string_view(argv[1])=="--project-open"){projectOpenTests();droneTests();droneSoloTests();return 0;}
    if(argc==2&&std::string_view(argv[1])=="--tracker"){trackerTests();return 0;}
    if(argc>=2&&std::string_view(argv[1])=="--verify-suites") {
        return verifyExpectedSuites(argc,argv)?0:1;
    }
    if(argc>=2&&std::string_view(argv[1])=="--list-suites") {
        if(argc!=2) {std::cerr<<"Core suite error: --list-suites takes no arguments\n";return 2;}
        if(!verifyCoreSuites()) return 1;
        for(const auto& suite:coreSuites) std::cout<<suite.name<<'\n';
        return 0;
    }
    if(argc>=2&&std::string_view(argv[1])=="--suite") {
        if(argc!=3) {std::cerr<<"Core suite error: --suite requires exactly one suite name\n";return 2;}
        if(!verifyCoreSuites()) return 1;
        const auto* suite=findCoreSuite(argv[2]);
        if(!suite) {std::cerr<<"Core suite error: unknown suite selection ("<<argv[2]<<")\n";return 2;}
        for(const char* id:suite->steps) {
            const auto* step=findCoreStep(id);
            if(!step) return 2;
            runCoreInventoryStep(*step);
        }
        std::cout<<"PASS: core suite "<<suite->name<<" ("<<suite->steps.size()<<" steps)\n";
        return 0;
    }
    if(argc!=1) {std::cerr<<"Core suite error: unknown selection ("<<argv[1]<<")\n";return 2;}
    if(!verifyCoreSuites()) return 1;
    for(const auto& step:coreInventory) runCoreInventoryStep(step);
    std::cout<<"PASS: queue bounds/concurrency, sample timing, smoothing, 64/128 invariance, no callback new/delete, finite output\n";
}
