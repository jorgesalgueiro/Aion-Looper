#include "core/MeterFollower.h"
#include "core/LoopMeter.h"
#include "core/LoopBank.h"
#include "core/Engine.h"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <type_traits>
extern thread_local bool watch;
extern std::atomic<int> allocations;
namespace {void check(bool ok,const char* label){if(!ok){std::cerr<<label<<'\n';std::exit(1);}}}
void meterTests(){
    static_assert(std::is_trivially_destructible_v<aion::MeterFollower>);
    const int before=allocations.load();
    watch=true;
    {
        aion::MeterFollower meter;
        const float hot[]={1,-1,1,-1},silent[]={0,0,0,0};
        auto v=meter.update(hot,0,0,1,1,1,true);
        check(v.rms==1&&v.peak==1&&v.clipped,"Meter unity RMS/peak/clip");
        static constexpr std::array<float,aion::MeterFollower::maximumWindow+1> oversized{};
        const auto rejected=meter.update(oversized,999,999,99,99,99,false);
        check(rejected.rms==1&&rejected.peak==1&&rejected.clipped,"Oversized window rejection preserves complete meter ownership/state");
        v=meter.update(silent,0.8,0.8,1,1,1,true);
        check(v.peak==1&&v.clipped,"Meter 0.8-second hold boundary");
        v=meter.update(silent,1.2,1.2,1,1,1,true);
        check(std::abs(v.peak-std::pow(10.0,-0.4))<1e-12&&!v.clipped,"Meter clip ends at 1.2s and peak falls 20 dB/s");
        for(unsigned i=0;i<1024;++i){const double t=1.3+i/100.0;meter.update(silent,t,t,1,1,1,true);}
        v=meter.update(silent,20,20,1,1,1,true);
        check(v.rms==0&&v.peak==0&&v.peakDb==-60,"Meter silence floor after bounded-history wraps");
        const float invalid[]={std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),0.5f,-0.5f};
        v=meter.update(invalid,0,0,2,2,2,true);
        check(std::abs(v.rms-std::sqrt(0.125))<1e-12&&v.peak==0.5,"Meter sanitizes nonfinite samples and resets clock/source");
        v=meter.update(hot,1,1,2,2,2,false);check(v.rms==0&&v.peak==0&&!v.clipped,"Suspended context resets to silence");
        // Identical 256-frame analyser observations assembled from 64/128 blocks.
        aion::MeterFollower a,b;std::array<float,256> x{},y{};
        for(unsigned frame=0;frame<8192;frame+=256){
            for(unsigned block=0;block<256;block+=64)for(unsigned i=0;i<64;++i)x[block+i]=static_cast<float>(std::sin((frame+block+i)*0.07)*0.75);
            for(unsigned block=0;block<256;block+=128)for(unsigned i=0;i<128;++i)y[block+i]=static_cast<float>(std::sin((frame+block+i)*0.07)*0.75);
            const double t=static_cast<double>(frame)/48000;
            const auto av=a.update(x,t,t,1,1,1,true),bv=b.update(y,t,t,1,1,1,true);
            check(av.rms==bv.rms&&av.peak==bv.peak&&av.clipped==bv.clipped,"Meter supplied-window 64/128 partition invariance");
        }
    }
    watch=false;
    check(allocations.load()==before,"Meter construction/update/destruction must not allocate/free");
    std::cout<<"PASS: native meter RMS, peak/clip boundaries, invalid samples, ring wraps, source reset and supplied-window 64/128; zero tracked new/delete\n";
}
void loopStripMeterTests(){
    using namespace aion;
    static_assert(std::is_trivially_destructible_v<LoopMeter>);
    const int before=allocations.load();
    watch=true;
    {
        // Constant stereo signal: true RMS and held sample peak per channel.
        LoopMeter meter;meter.prepare(48000);
        for(unsigned i=0;i<LoopMeter::windowFrames;++i)meter.push(0.5f,0.25f);
        auto v=meter.value();
        check(std::abs(v.rmsLeft-0.5f)<1e-6f&&std::abs(v.rmsRight-0.25f)<1e-6f,"Strip meter true stereo RMS");
        check(std::abs(v.peakLeft-0.5f)<1e-6f&&std::abs(v.peakRight-0.25f)<1e-6f&&!v.clipped,"Strip meter true sample peaks");
        // 0.18s RMS release is applied per fixed audio-time window.
        LoopMeter release;release.prepare(48000);
        for(unsigned i=0;i<LoopMeter::windowFrames;++i)release.push(0.5f,0.25f);
        for(unsigned i=0;i<LoopMeter::windowFrames;++i)release.push(0.0f,0.0f);
        const double coefficient=std::exp(-(static_cast<double>(LoopMeter::windowFrames)/48000.0)/0.18);
        v=release.value();
        check(std::abs(v.rmsLeft-static_cast<float>(0.5*coefficient))<1e-6f
            &&std::abs(v.rmsRight-static_cast<float>(0.25*coefficient))<1e-6f,"Strip meter 0.18s RMS release, not block peak");
        // 0.8s hold is exactly 600 fixed 64-frame windows at 48 kHz.
        LoopMeter hold;hold.prepare(48000);
        for(unsigned i=0;i<LoopMeter::windowFrames;++i)hold.push(0.5f,0.25f);
        for(unsigned n=0;n<600;++n)for(unsigned i=0;i<LoopMeter::windowFrames;++i)hold.push(0.0f,0.0f);
        v=hold.value();
        check(v.peakLeft==0.5f&&v.peakRight==0.25f,"Strip meter peak hold includes the 0.8s boundary");
        for(unsigned i=0;i<LoopMeter::windowFrames;++i)hold.push(0.0f,0.0f);
        const double fall=std::pow(10.0,-(static_cast<double>(LoopMeter::windowFrames)/48000.0));
        v=hold.value();
        check(std::abs(v.peakLeft-static_cast<float>(0.5*fall))<1e-6f
            &&std::abs(v.peakRight-static_cast<float>(0.25*fall))<1e-6f,"Strip meter falls 20 dB/s only after the hold");
        // 1.2s clip timing is also counted in fixed audio-time windows.
        LoopMeter clip;clip.prepare(48000);
        for(unsigned i=0;i<LoopMeter::windowFrames;++i)clip.push(1.0f,-1.0f);
        check(clip.value().clipped,"Strip meter clip latches on an over-range sample");
        for(unsigned n=0;n<899;++n)for(unsigned i=0;i<LoopMeter::windowFrames;++i)clip.push(0.0f,0.0f);
        check(clip.value().clipped,"Strip meter clip retains the 1.2s boundary");
        for(unsigned i=0;i<LoopMeter::windowFrames;++i)clip.push(0.0f,0.0f);
        check(!clip.value().clipped,"Strip meter clip clears after 1.2s");
        // Invalid samples never leak NaN/Inf into the published reading.
        LoopMeter invalid;invalid.prepare(48000);
        for(unsigned i=0;i<16;++i){invalid.push(std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity());invalid.push(-std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN());invalid.push(0.5f,-0.5f);invalid.push(0.25f,0.25f);}
        v=invalid.value();
        check(std::isfinite(v.rmsLeft)&&std::isfinite(v.rmsRight)&&std::isfinite(v.peakLeft)&&std::isfinite(v.peakRight),"Strip meter sanitizes nonfinite samples");
        check(std::abs(v.rmsLeft-std::sqrt(5.0/64.0))<1e-6f&&std::abs(v.rmsRight-std::sqrt(5.0/64.0))<1e-6f&&v.peakLeft==0.5f,"Strip meter ignores nonfinite energy but keeps valid stereo RMS");
        invalid.reset();v=invalid.value();check(v.rmsLeft==0&&v.rmsRight==0&&v.peakLeft==0&&v.peakRight==0&&!v.clipped,"Strip meter reset clears every transient field");
        // The fixed windows make the published reading independent of how callers
        // partition the same samples into callbacks.
        LoopMeter one,chunked;one.prepare(44100);chunked.prepare(44100);
        for(unsigned i=0;i<4096;++i){const float l=static_cast<float>(std::sin(i*0.031)*0.7),r=static_cast<float>(std::cos(i*0.017)*0.4);one.push(l,r);}
        unsigned at=0;while(at<4096)for(const unsigned size:{1u,3u,7u,64u,127u,128u})for(unsigned n=0;n<size&&at<4096;++n,++at){const float l=static_cast<float>(std::sin(at*0.031)*0.7),r=static_cast<float>(std::cos(at*0.017)*0.4);chunked.push(l,r);}
        check(at==4096,"Strip meter partition fixture covers every sample");
        const auto a=one.value(),b=chunked.value();
        check(a.rmsLeft==b.rmsLeft&&a.rmsRight==b.rmsRight&&a.peakLeft==b.peakLeft&&a.peakRight==b.peakRight&&a.clipped==b.clipped,"Strip meter is independent of callback partition at 44.1kHz");
    }
    watch=false;
    // Actual LoopBank output: RMS/peak observe post gain/pan and clear/reset/reuse
    // lifecycle. Direct tick() exercises the production audio-owned path.
    for(unsigned block:{64u,128u}){
        auto bank=std::make_unique<LoopBank>();bank->prepare(81920,0,48000);
        check(bank->apply(LoopAction::record,0),"Strip meter fixture records");
        watch=true;for(unsigned i=0;i<4096;++i)bank->tick({0.5f*std::sin(i*0.031f),0.25f*std::cos(i*0.017f)});watch=false;
        bank->apply(LoopAction::pan,0,0); // Fresh meter/playback starts hard-left.
        check(bank->apply(LoopAction::finish,0),"Strip meter fixture finishes");bank->completeOfflineEdits();
        check(bank->trackView(0).state==LoopState::playing,"Strip meter fixture autoplays committed PCM");
        std::array<float,128> output{};
        LoopMeter expectedMeter;expectedMeter.prepare(48000);
        watch=true;
        for(unsigned offset=0;offset<block;offset+=64){for(unsigned i=0;i<64;++i){const auto out=bank->tick({});output[offset+i]=out.left;expectedMeter.push(out.left,out.right);}}
        watch=false;
        auto v=bank->trackView(0);
        const auto expected=expectedMeter.value();
        check(v.meterRmsLeft>0.01f&&v.meterRmsLeft==expected.rmsLeft&&v.meterRmsRight==expected.rmsRight
            &&v.meterPeakLeft==expected.peakLeft&&v.meterPeakRight==expected.peakRight
            &&v.meterClipped==expected.clipped,"Strip meter tracks actual post-gain/pan LoopBank PCM");
        check(v.meterRmsLeft>0.01f&&v.meterRmsRight<1e-5f&&v.meterPeakLeft>0.01f&&v.meterPeakRight<1e-5f,"Strip meter separates hard-left pan from silent right");
        bank->apply(LoopAction::volume,0,0);
        watch=true;for(unsigned i=0;i<static_cast<unsigned>(4.0*48000);++i)bank->tick({});watch=false;
        v=bank->trackView(0);
        check(v.meterRmsLeft==0&&v.meterPeakLeft==0&&v.meterRmsRight==0&&v.meterPeakRight==0,"Strip meter decays to silence after gain zero");
        bank->apply(LoopAction::clear,0);
        v=bank->trackView(0);
        check(v.meterRmsLeft==0&&v.meterPeakLeft==0&&v.meterRmsRight==0&&v.meterPeakRight==0&&!v.meterClipped,"Clear resets the strip meter immediately without a stale hold");
        // A cleared strip can be reused, and a sample-rate prepare must clear
        // the transient meter instead of retaining the previous take's hold.
        check(bank->apply(LoopAction::record,0),"Reused strip records");
        watch=true;for(unsigned i=0;i<4096;++i)bank->tick({0.1f*std::sin(i*0.05f),0.1f*std::cos(i*0.03f)});watch=false;
        check(bank->apply(LoopAction::finish,0),"Reused strip finishes");bank->completeOfflineEdits();
        LoopMeter reuseExpected;reuseExpected.prepare(48000);
        watch=true;
        for(unsigned offset=0;offset<block;offset+=64){for(unsigned i=0;i<64;++i){const auto out=bank->tick({});reuseExpected.push(out.left,out.right);}}
        watch=false;
        v=bank->trackView(0);const auto reused=reuseExpected.value();
        check(v.meterRmsLeft==reused.rmsLeft&&v.meterPeakLeft==reused.peakLeft&&v.meterRmsLeft<0.2f,"Reused strip starts a fresh native meter");
        bank->prepare(81920,0,44100);
        v=bank->trackView(0);
        check(v.meterRmsLeft==0&&v.meterPeakLeft==0&&v.meterRmsRight==0&&v.meterPeakRight==0&&!v.meterClipped,"Sample-rate prepare clears the strip meter");
    }
    // Actual Engine separation: the same loop output feeds the same strip meter
    // with different MASTER, input monitor and metronome settings.
    for(unsigned block:{64u,128u}){
        auto a=std::make_unique<Engine>(),b=std::make_unique<Engine>();
        for(auto* e:{a.get(),b.get()}){e->prepare(48000,81920);e->configureSync({SyncMode::off,120,1,4,4,false});
            check(e->enqueueLoop({LoopAction::record,0,1,e->generation(),0,0}),"Engine strip meter records");
            check(e->enqueueLoop({LoopAction::finish,0,2,e->generation(),4096,0}),"Engine strip meter schedules finish");}
        a->setMonitoring(false);a->setTarget(0);b->setMonitoring(true);b->setTarget(2);b->setMetronome(true,0.5f);
        std::array<float,128> al{},ar{},bl{},br{};
        EngineView av,bv;
        for(unsigned offset=0;offset<8192;offset+=block){
            for(unsigned i=0;i<block;++i){al[i]=bl[i]=0.4f*static_cast<float>(std::sin((offset+i)*0.031));ar[i]=br[i]=0.25f*static_cast<float>(std::cos((offset+i)*0.017));}
            float* ac[]={al.data(),ar.data()},*bc[]={bl.data(),br.data()};
            watch=true;a->process(ac,2,static_cast<int>(block),{},true);b->process(bc,2,static_cast<int>(block),{},true);watch=false;
            EngineView nextA,nextB;
            while(a->popView(nextA))av=nextA;while(b->popView(nextB))bv=nextB;
        }
        check(av.tracks[0].state==LoopState::playing&&av.tracks[0].length==4096,"Engine strip meter fixture commits the take");
        check(av.tracks[0].meterRmsLeft>0.01f&&av.tracks[0].meterPeakLeft>0.01f,"Engine strip meter observes real loop PCM");
        check(av.tracks[0].meterRmsLeft==bv.tracks[0].meterRmsLeft&&av.tracks[0].meterRmsRight==bv.tracks[0].meterRmsRight
            &&av.tracks[0].meterPeakLeft==bv.tracks[0].meterPeakLeft&&av.tracks[0].meterPeakRight==bv.tracks[0].meterPeakRight
            &&av.tracks[0].meterClipped==bv.tracks[0].meterClipped,"Strip meter excludes MASTER/input monitor/metronome");
    }
    watch=false;
    check(allocations.load()==before,"Strip meter callback/window work must not allocate/free");
    std::cout<<"PASS: native strip meter true stereo RMS/peak, 0.18s release, 0.8s hold, 20dB/s fall, 1.2s clip, invalid samples, callback partition, post-gain/pan routing, clear/reset/reuse lifecycle and MASTER/monitor/click separation at 64/128; zero tracked new/delete\n";
}
