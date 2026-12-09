// SPDX-License-Identifier: AGPL-3.0-only
// D2b20 core adoption contract: message-prepared PCM crosses the bounded load
// command, audio installs only an empty/current target, and the worker assigns
// waveform identity before the clip becomes visible.
#include "core/Engine.h"
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <vector>
extern thread_local bool watch;
extern std::atomic<int> allocations;
namespace {
void check(bool ok,const char* why){if(!ok){std::cerr<<"FAIL: "<<why<<'\n';std::exit(1);}}
struct Pump {
    aion::Engine& engine;aion::EngineView latest{};
    void frames(unsigned count){
        std::vector<float> left(count),right(count);float* channels[2]={left.data(),right.data()};
        watch=true;engine.process(channels,2,static_cast<int>(count));watch=false;
        aion::EngineView view{};while(engine.popView(view))latest=view;
    }
    void zero(){watch=true;engine.process(nullptr,0,0);watch=false;
        aion::EngineView view{};while(engine.popView(view))latest=view;}
    aion::LoopBank::LoadResult load(std::uint32_t requestId){
        aion::LoopBank::LoadResult result{};
        for(unsigned n=0;n<10000;++n){
            if(engine.popLoadResult(result)&&result.requestId==requestId)return result;
            frames(1);std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(false,"load result timeout");return result;
    }
    aion::WavExport exportFloat(unsigned track,std::uint64_t waveformId){
        aion::WavExport output{};
        check(engine.enqueueExport({track,engine.generation(),waveformId,true}),"float export admission");
        for(unsigned n=0;n<10000;++n){
            zero();if(engine.popExport(output))return output;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(false,"load export timeout");return output;
    }
    void command(aion::LoopAction action,unsigned track,float value=0){
        check(engine.enqueueLoop({action,track,++request,engine.generation(),0,value}),"loop command admission");
        frames(64);
    }
    std::uint32_t request=0;
};
}
void loadCoreTests(){
    using namespace aion;
    {
        auto engine=std::make_unique<Engine>();engine->prepare(48000,16384);engine->setMonitoring(false);
        Pump pump{*engine};pump.frames(64);
        check(engine->generation()>0,"prepared generation");
        const auto epoch=pump.latest.tracks[2].clearEpoch;
        pump.command(LoopAction::volume,2,0.25f);
        pump.command(LoopAction::pan,2,7.0f);
        pump.command(LoopAction::feedback,2,0.4f);
        pump.command(LoopAction::mute,2,1.0f);
        const std::vector<float> left{-1.0f,-0.5f,0.0f,0.5f,1.0f};
        const std::vector<float> right{0.25f,0.5f,-0.25f,-0.75f,0.125f};
        check(engine->enqueueLoad(2,epoch,engine->generation(),48000,2,std::vector<float>(left),std::vector<float>(right),9),"stereo load admitted");
        auto result=pump.load(9);
        if(result.status!=LoopBank::LoadStatus::accepted)std::cerr<<"stereo load status="<<static_cast<int>(result.status)<<" length="<<result.length<<'\n';
        check(result.status==LoopBank::LoadStatus::accepted,"stereo load accepted");
        check(result.length==5&&result.sourceChannels==2&&result.waveformId>0,"stereo result identity");
        auto view=pump.latest;const auto& track=view.tracks[2];
        if(!(track.state==LoopState::stopped&&track.length==5&&track.position==0))
            std::cerr<<"install state="<<static_cast<int>(track.state)<<" length="<<track.length<<" position="<<track.position<<'\n';
        check(track.state==LoopState::stopped&&track.length==5&&track.position==0,"stopped start0 install");
        check(track.startDelay==0&&track.reverse==false&&track.sourceChannels==2,"load resets transport controls");
        check(track.volume==0.25f&&track.pan==7.0f&&track.muted&&track.feedback==0.4f,"mixer settings preserved");
        auto exported=pump.exportFloat(2,track.waveformId);
        check(exported.floatLeft.size()==5&&exported.floatRight.size()==5,"exact length/export");
        for(unsigned i=0;i<5;++i){
            check(exported.floatLeft[i]==left[i],"exact decoded left value");
            check(exported.floatRight[i]==right[i],"exact decoded right value");
        }
        WaveformEvent waveform{};bool gotWaveform=false;
        for(unsigned n=0;n<10000&&!gotWaveform;++n){pump.zero();while(engine->popWaveform(waveform))if(waveform.track==2){gotWaveform=true;break;}if(!gotWaveform)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        check(gotWaveform&&waveform.id==track.waveformId&&waveform.peaks[0]>=0.0f,"worker waveform identity published");
        const auto beforeWave=track.waveformId;const auto beforeLength=track.length;
        check(engine->enqueueLoad(2,epoch,engine->generation(),48000,1,std::vector<float>{0.5f},std::vector<float>{},10),"nonempty admission");
        result=pump.load(10);
        check(result.status==LoopBank::LoadStatus::nonempty,"nonempty target rejected");
        view=pump.latest;check(view.tracks[2].waveformId==beforeWave&&view.tracks[2].length==beforeLength,"nonempty keeps PCM");
        check(engine->enqueueLoad(3,epoch+100,engine->generation(),48000,1,std::vector<float>{0.5f},std::vector<float>{},11),"stale admission");
        result=pump.load(11);
        check(result.status==LoopBank::LoadStatus::stale,"stale clear epoch rejected");
        view=pump.latest;check(view.tracks[3].state==LoopState::empty&&!view.tracks[3].length,"stale leaves target empty");
        check(engine->enqueueLoad(4,view.tracks[4].clearEpoch,engine->generation(),48000,1,
            std::vector<float>{-0.5f,0.5f},std::vector<float>{},12),"mono load admitted");
        result=pump.load(12);
        check(result.status==LoopBank::LoadStatus::accepted&&result.sourceChannels==1&&result.length==2,"mono identity");
        view=pump.latest;
        auto mono=pump.exportFloat(4,view.tracks[4].waveformId);
        check(mono.floatLeft.size()==2&&mono.floatRight.size()==2,"mono playback stays stereo");
        check(mono.floatLeft[0]==-0.5f&&mono.floatLeft[1]==0.5f&&mono.floatRight==mono.floatLeft,"mono dual-mono exact");
        // Admitted authority is compared, never recaptured as current.
        check(!engine->enqueueLoad(5,view.tracks[5].clearEpoch,engine->generation()+1,48000,1,
            std::vector<float>{0.5f},std::vector<float>{},13),"stale-generation admission rejected");
        check(!engine->enqueueLoad(5,view.tracks[5].clearEpoch,engine->generation(),44100,1,
            std::vector<float>{0.5f},std::vector<float>{},14),"wrong-rate admission rejected");
        pump.frames(8);
        view=pump.latest;
        check(view.tracks[5].state==LoopState::empty&&!view.tracks[5].length,"mismatched admission never installs");
        check(allocations.load()==0,"load callback zero new/delete");
    }
    {
        // DEL advances the audio-owned clear epoch. The published current epoch
        // must admit a later load at both audio admission and final adoption,
        // while requests pinned to the old epoch can never install.
        auto engine=std::make_unique<Engine>();engine->prepare(48000,16384);engine->setMonitoring(false);
        Pump pump{*engine};pump.frames(64);
        const std::vector<float> first{0.125f,-0.25f,0.5f};
        const auto firstEpoch=pump.latest.tracks[0].clearEpoch;
        check(engine->enqueueLoad(0,firstEpoch,engine->generation(),48000,1,
            std::vector<float>(first),std::vector<float>{},50),"first source load admitted");
        auto result=pump.load(50);
        check(result.status==LoopBank::LoadStatus::accepted,"first source load accepted");
        const auto firstWave=pump.latest.tracks[0].waveformId;
        pump.command(LoopAction::clear,0);
        auto view=pump.latest;
        check(view.tracks[0].state==LoopState::empty&&!view.tracks[0].length
            &&view.tracks[0].clearEpoch>firstEpoch,"DEL publishes the next clear epoch");
        // The pre-DEL epoch is rejected at audio admission, before preparation.
        check(engine->enqueueLoad(0,firstEpoch,engine->generation(),48000,1,
            std::vector<float>{0.75f},std::vector<float>{},51),"old-epoch request queued");
        result=pump.load(51);
        check(result.status==LoopBank::LoadStatus::stale,"old-epoch request rejected at admission");
        view=pump.latest;
        check(view.tracks[0].state==LoopState::empty&&!view.tracks[0].length
            &&!view.tracks[0].waveformId,"old-epoch admission installs nothing");
        // The current published epoch admits a fresh source with exact PCM.
        const std::vector<float> second{0.75f,0.5f,-0.5f,0.25f};
        check(engine->enqueueLoad(0,view.tracks[0].clearEpoch,engine->generation(),48000,1,
            std::vector<float>(second),std::vector<float>{},52),"clear-then-load admitted");
        result=pump.load(52);
        check(result.status==LoopBank::LoadStatus::accepted,"clear-then-load accepted");
        view=pump.latest;
        check(view.tracks[0].state==LoopState::stopped&&view.tracks[0].position==0
            &&view.tracks[0].length==4,"clear-then-load stopped start0");
        check(view.tracks[0].waveformId&&view.tracks[0].waveformId!=firstWave
            &&view.tracks[0].waveformId==result.waveformId,"clear-then-load owns new waveform identity");
        auto exported=pump.exportFloat(0,view.tracks[0].waveformId);
        check(exported.floatLeft==second&&exported.floatRight==second,"clear-then-load exact stored samples");
        // A request accepted at admission but superseded by DEL before worker
        // publication must be rejected at final adoption.
        pump.command(LoopAction::clear,0);
        view=pump.latest;
        const auto staleEpoch=view.tracks[0].clearEpoch;
        check(engine->enqueueLoad(0,staleEpoch,engine->generation(),48000,1,
            std::vector<float>{-0.5f,-0.25f},std::vector<float>{},53),"prepared request queued");
        check(engine->enqueueLoop({LoopAction::clear,0,++pump.request,engine->generation(),0,0}),
            "DEL supersedes the prepared request");
        result=pump.load(53);
        if(result.status!=LoopBank::LoadStatus::stale&&result.status!=LoopBank::LoadStatus::cancelled)
            std::cerr<<"late load status="<<static_cast<int>(result.status)
                <<" pinned="<<staleEpoch<<" current="<<pump.latest.tracks[0].clearEpoch<<'\n';
        check(result.status==LoopBank::LoadStatus::stale||result.status==LoopBank::LoadStatus::cancelled,
            "late request rejected at final adoption");
        view=pump.latest;
        check(view.tracks[0].state==LoopState::empty&&!view.tracks[0].length
            &&!view.tracks[0].waveformId,"late request cannot install after DEL");
        // Repeated clear/reload and clearAll keep the same identity contract.
        check(engine->enqueueLoad(1,view.tracks[1].clearEpoch,engine->generation(),48000,2,
            std::vector<float>{0.5f,0.25f},std::vector<float>{-0.5f,-0.25f},54),"post-clear reload admitted");
        result=pump.load(54);
        check(result.status==LoopBank::LoadStatus::accepted&&result.length==2,"post-clear reload accepted");
        view=pump.latest;
        check(view.tracks[1].state==LoopState::stopped&&view.tracks[1].position==0
            &&view.tracks[1].length==2,"post-clear reload stopped start0");
        pump.command(LoopAction::clearAll,0);
        view=pump.latest;
        check(view.tracks[0].state==LoopState::empty&&view.tracks[1].state==LoopState::empty
            &&!view.tracks[1].length,"clearAll clears every committed target");
        const std::vector<float> third{-0.25f,0.0f,0.25f};
        check(engine->enqueueLoad(1,view.tracks[1].clearEpoch,engine->generation(),48000,1,
            std::vector<float>(third),std::vector<float>{},55),"reload after clearAll admitted");
        result=pump.load(55);
        check(result.status==LoopBank::LoadStatus::accepted,"reload after clearAll accepted");
        view=pump.latest;
        check(view.tracks[1].state==LoopState::stopped&&view.tracks[1].position==0
            &&view.tracks[1].length==3,"reload after clearAll stopped start0");
        exported=pump.exportFloat(1,view.tracks[1].waveformId);
        check(exported.floatLeft==third&&exported.floatRight==third,"reload after clearAll exact samples");
        check(allocations.load()==0,"clear/reload callback zero new/delete");
    }
    {
        // DEL/cancel must not resurrect a prepared lease.
        auto engine=std::make_unique<Engine>();engine->prepare(48000,16384);
        Pump pump{*engine};pump.frames(64);
        const auto epoch=pump.latest.tracks[0].clearEpoch;
        check(engine->enqueueLoad(0,epoch,engine->generation(),48000,1,std::vector<float>{1.0f},std::vector<float>{},20),"cancel load admitted");
        check(engine->enqueueLoop({LoopAction::clear,0,++pump.request,engine->generation(),0,0}),"clear admitted");
        auto result=pump.load(20);
        check(result.status==LoopBank::LoadStatus::cancelled||result.status==LoopBank::LoadStatus::stale,"cleared load is not accepted");
        check(pump.latest.tracks[0].state==LoopState::empty&&!pump.latest.tracks[0].length,"cleared target stays empty");
    }
    {
        // A same-rate prepare resets the timeline without replacing the worker;
        // global STOP ALL must cancel the prepared lease instead of letting it
        // install after the reset.
        auto engine=std::make_unique<Engine>();engine->prepare(48000,16384);
        Pump pump{*engine};pump.frames(64);
        const auto epoch=pump.latest.tracks[2].clearEpoch;
        check(engine->enqueueLoad(2,epoch,engine->generation(),48000,1,std::vector<float>{0.75f},std::vector<float>{},22),"reset load admitted");
        pump.frames(1);
        engine->prepare(48000,16384);
        for(unsigned n=0;n<200;++n){pump.frames(1);LoopBank::LoadResult late{};
            while(engine->popLoadResult(late))if(late.requestId==22)
                check(late.status==LoopBank::LoadStatus::cancelled||late.status==LoopBank::LoadStatus::stale,
                      "reset never publishes a late accepted load");}
        check(pump.latest.tracks[2].state==LoopState::empty&&!pump.latest.tracks[2].length,"reset leaves target empty");
    }
    {
        // Worker registration allocation failure must release the prepared clip
        // exactly once, publish a terminal failure and leave the slot reusable.
        auto engine=std::make_unique<Engine>();engine->prepare(48000,16384);
        Pump pump{*engine};pump.frames(64);
        const auto epoch=pump.latest.tracks[1].clearEpoch;
        engine->failNextLoadRegistrationForTest();
        check(engine->enqueueLoad(1,epoch,engine->generation(),48000,1,
            std::vector<float>{0.25f,0.5f},std::vector<float>{},30),"registration-failure load admitted");
        auto result=pump.load(30);
        check(result.status==LoopBank::LoadStatus::failed,"registration allocation failure is terminal");
        auto view=pump.latest;
        check(view.tracks[1].state==LoopState::empty&&!view.tracks[1].length,"failed registration leaves target empty");
        // Recovery: the bounded registration slot and worker remain usable.
        check(engine->enqueueLoad(1,view.tracks[1].clearEpoch,engine->generation(),48000,1,
            std::vector<float>{-0.25f,0.75f},std::vector<float>{},31),"post-failure load admitted");
        result=pump.load(31);
        check(result.status==LoopBank::LoadStatus::accepted&&result.length==2,"post-failure registration recovers");
        view=pump.latest;
        auto recovered=pump.exportFloat(1,view.tracks[1].waveformId);
        check(recovered.floatLeft.size()==2&&recovered.floatLeft[0]==-0.25f
            &&recovered.floatLeft[1]==0.75f,"post-failure PCM exact");
    }
    {
        // A STOP ALL barrier published before audio adoption rejects a request
        // admitted against the older revision. A request admitted after the
        // acknowledged barrier uses the new pin and installs normally.
        auto engine=std::make_unique<Engine>();engine->prepare(48000,16384);
        Pump pump{*engine};pump.frames(64);
        const auto epoch=pump.latest.tracks[6].clearEpoch;
        const auto staleRevision=engine->loadCancellation();
        pump.command(LoopAction::stopAll,0);
        check(engine->loadCancellation()>staleRevision,"STOP ALL publishes the load barrier");
        check(engine->enqueueLoad(6,epoch,engine->generation(),48000,1,
            std::vector<float>{0.5f},std::vector<float>{},40,staleRevision),"pre-barrier load admitted for adoption check");
        auto result=pump.load(40);
        if(result.status!=LoopBank::LoadStatus::cancelled)std::cerr<<"pre-barrier load status="<<static_cast<int>(result.status)<<'\n';
        check(result.status==LoopBank::LoadStatus::cancelled,"pre-barrier load rejected at audio adoption");
        check(pump.latest.tracks[6].state==LoopState::empty&&!pump.latest.tracks[6].length,"pre-barrier load installs nothing");
        check(engine->enqueueLoad(6,epoch,engine->generation(),48000,1,
            std::vector<float>{0.5f},std::vector<float>{},41,engine->loadCancellation()),"post-barrier load admitted");
        result=pump.load(41);
        check(result.status==LoopBank::LoadStatus::accepted&&result.length==1,"post-barrier load installs exact length");
        check(pump.latest.tracks[6].state==LoopState::stopped&&pump.latest.tracks[6].length==1,"post-barrier stopped start0");
    }
    {
        // Existing pool limits: a full bank rejects the outer load without
        // changing the resident recording.
        auto engine=std::make_unique<Engine>();engine->prepare(48000,8192);
        Pump pump{*engine};pump.frames(64);
        const auto generation=engine->generation();
        check(engine->enqueueLoop({LoopAction::record,0,++pump.request,generation,0,0}),"oom fixture record");
        for(unsigned n=0;n<8192;n+=64)pump.frames(64);
        check(engine->enqueueLoop({LoopAction::finish,0,++pump.request,generation,0,0}),"oom fixture finish");
        for(unsigned n=0;n<10000;++n){pump.frames(1);if(pump.latest.tracks[0].length)break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        auto view=pump.latest;
        if(view.tracks[0].length!=8192)std::cerr<<"oom length="<<view.tracks[0].length<<" state="<<static_cast<int>(view.tracks[0].state)<<" free="<<view.freeFrames<<" blocks="<<view.tracks[0].undoCount<<'\n';
        check(view.tracks[0].length==8192,"oom fixture commits full pool");
        check(!view.freeFrames,"oom fixture fills the pool");
        const auto resident=view.tracks[0].waveformId;
        check(engine->enqueueLoad(1,view.tracks[1].clearEpoch,engine->generation(),48000,1,
            std::vector<float>(5,0.1f),std::vector<float>{},21),"oom load admitted for audio check");
        const auto result=pump.load(21);
        check(result.status==LoopBank::LoadStatus::outOfMemory,"full pool rejects with OOM");
        view=pump.latest;
        check(view.tracks[0].waveformId==resident&&view.tracks[0].length==8192,"OOM keeps resident PCM");
        check(view.tracks[1].state==LoopState::empty&&!view.tracks[1].length,"OOM leaves target empty");
    }
    std::cout<<"PASS: exact mono/stereo adoption, stopped start0, waveform identity, preserved mixer settings, stale/nonempty/DEL/STOP-barrier/OOM safety and zero callback allocation\n";
}
