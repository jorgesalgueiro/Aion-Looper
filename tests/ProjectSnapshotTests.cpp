// SPDX-License-Identifier: AGPL-3.0-only
// D2b27 persistence S0: the core owns one coherent all-loop snapshot. A single
// audio boundary validates caller-pinned generation/rate/source/clear identity,
// pins every stored clip lease (or none), and the worker copies exact PCM and
// matching metadata into owned buffers. This file is compiled into the existing
// aggregate core target (CMake is owner-protected) and reuses its allocation
// hooks for determinism.
#include "core/Engine.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <thread>
#include <vector>
extern thread_local bool watch;
extern std::atomic<int> allocations;
extern std::atomic<bool> failWorkerAllocation;
extern std::atomic<bool> holdWorkerAllocation;
extern std::atomic<unsigned> heldWorkerAllocations;

namespace project_snapshot_tests {
using namespace aion;
void check(bool ok,const char* what){if(!ok){std::cerr<<"FAIL: "<<what<<'\n';std::exit(1);}}
using Pins=std::array<LoopBank::ProjectSnapshotPin,LoopBank::trackCount>;

struct Pump {
    Engine& engine;
    EngineView latest{};
    std::vector<float> left,right;
    std::uint32_t request=0;
    explicit Pump(Engine& value):engine(value){}
    void frames(unsigned count){
        left.assign(count,0.0f);right.assign(count,0.0f);
        float* channels[2]={left.data(),right.data()};
        watch=true;engine.process(channels,2,static_cast<int>(count));watch=false;
        EngineView view{};while(engine.popView(view))latest=view;
    }
    void zero(){
        watch=true;engine.process(nullptr,0,0);watch=false;
        EngineView view{};while(engine.popView(view))latest=view;
    }
    void command(LoopAction action,unsigned track,double value=0){
        check(engine.enqueueLoop({action,track,++request,engine.generation(),0,value}),"loop command admission");
        frames(64);
    }
    void load(unsigned track,unsigned channels,std::vector<float> leftPcm,std::vector<float> rightPcm,std::uint32_t requestId){
        const auto epoch=latest.tracks[track].clearEpoch;
        check(engine.enqueueLoad(track,epoch,engine.generation(),engine.sampleRate(),channels,
            std::move(leftPcm),std::move(rightPcm),requestId),"load admission");
        LoopBank::LoadResult result{};
        for(unsigned n=0;n<10000;++n){
            if(engine.popLoadResult(result)&&result.requestId==requestId)break;
            zero();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(result.requestId==requestId&&result.status==LoopBank::LoadStatus::accepted,"load accepted");
        frames(64);
    }
    Pins pins() const {
        Pins output{};
        for(unsigned id=0;id<LoopBank::trackCount;++id){
            output[id].clearEpoch=latest.tracks[id].clearEpoch;
            output[id].waveformId=latest.tracks[id].waveformId;
        }
        return output;
    }
    LoopBank::ProjectSnapshotResult take(std::uint32_t requestId){
        LoopBank::ProjectSnapshotResult result{};
        for(unsigned n=0;n<20000;++n){
            if(engine.popProjectSnapshot(result)){check(result.requestId==requestId,"snapshot request id");return result;}
            zero();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(false,"snapshot timeout");return result;
    }
};

bool sameBits(const std::vector<float>& actual,const std::vector<float>& expected){
    return actual.size()==expected.size()
        &&(actual.empty()||std::memcmp(actual.data(),expected.data(),actual.size()*sizeof(float))==0);
}
void waitHeld(){
    for(unsigned n=0;n<10000&&heldWorkerAllocations.load()==0;++n)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    check(heldWorkerAllocations.load()>0,"snapshot worker held outside audio");
}

void coherentSnapshot(unsigned block){
    Engine engine;engine.prepare(48000,16384);engine.setMonitoring(false);
    Pump pump(engine);pump.frames(block);
    const std::vector<float> stereoLeft{1.25f,-0.75f,0.0f,3.5f,-2.0f,std::numeric_limits<float>::denorm_min()};
    const std::vector<float> stereoRight{-1.5f,0.5f,0.25f,-0.125f,2.25f,-std::numeric_limits<float>::denorm_min()};
    const std::vector<float> monoPcm{0.75f,-1.0f,2.5f,0.0f};
    pump.load(0,2,stereoLeft,stereoRight,100);
    pump.load(1,1,monoPcm,{},101);
    pump.command(LoopAction::volume,0,1.5);
    pump.command(LoopAction::pan,0,2);
    pump.command(LoopAction::feedback,0,0.65);
    pump.command(LoopAction::speed,0,1.5);
    pump.command(LoopAction::startDelay,0,0.25);
    pump.command(LoopAction::reverse,0,1);
    pump.command(LoopAction::mute,0,1);
    pump.command(LoopAction::volume,1,0.5);
    pump.command(LoopAction::pan,1,9);
    pump.command(LoopAction::feedback,1,0.2);
    pump.command(LoopAction::speed,1,0.5);
    pump.command(LoopAction::startDelay,1,0.75);
    pump.command(LoopAction::play,0);
    const auto view=pump.latest;
    check(view.tracks[0].state==LoopState::playing&&view.tracks[1].state==LoopState::stopped,"distinct snapshot states");
    const auto pins=pump.pins();
    const auto before=engine.clock();
    check(engine.requestProjectSnapshot(200, pins),"snapshot admitted while playback continues");
    check(!engine.requestProjectSnapshot(201, pins),"one outstanding snapshot bound");
    pump.frames(block);
    auto result=pump.take(200);
    check(result.status==LoopBank::ProjectSnapshotStatus::accepted,"coherent snapshot accepted");
    check(result.generation==engine.generation()&&result.sampleRate==48000&&result.frame==before,"snapshot generation/rate/frame");
    check(result.tracks[0].present&&result.tracks[1].present&&!result.tracks[2].present,"present/absent track identity");
    check(result.tracks[0].id==0&&result.tracks[1].id==1&&result.tracks[2].id==2,"stable track ids");
    check(result.tracks[0].sourceChannels==2&&result.tracks[1].sourceChannels==1,"mono/stereo source identity");
    check(result.tracks[0].length==stereoLeft.size()&&result.tracks[1].length==monoPcm.size(),"exact lengths");
    check(result.tracks[0].waveformId==pins[0].waveformId&&result.tracks[0].clearEpoch==pins[0].clearEpoch,"stereo identities");
    check(result.tracks[1].waveformId==pins[1].waveformId&&result.tracks[1].clearEpoch==pins[1].clearEpoch,"mono identities");
    check(result.tracks[0].volume==1.5f&&result.tracks[0].pan==2.0f&&result.tracks[0].feedback==0.65f
        &&result.tracks[0].playbackRate==1.5f&&result.tracks[0].startDelay==0.25
        &&result.tracks[0].reverse&&result.tracks[0].muted,"stereo metadata");
    check(result.tracks[1].volume==0.5f&&result.tracks[1].pan==9.0f&&result.tracks[1].feedback==0.2f
        &&result.tracks[1].playbackRate==0.5f&&result.tracks[1].startDelay==0.75
        &&!result.tracks[1].reverse&&!result.tracks[1].muted,"mono metadata");
    check(sameBits(result.left[0],stereoLeft)&&sameBits(result.right[0],stereoRight),"stereo exact finite PCM/headroom");
    check(sameBits(result.left[1],monoPcm)&&sameBits(result.right[1],monoPcm),"mono dual-mono exact PCM");
    check(result.left[2].empty()&&result.right[2].empty(),"empty track owns no buffers");
    check(allocations.load()==0,"snapshot callback zero new/delete");
    pump.command(LoopAction::stopImmediate,0);
    check(engine.requestProjectSnapshot(202, pump.pins()),"fresh request after result pop admitted");
    pump.frames(block);
    auto second=pump.take(202);
    check(second.status==LoopBank::ProjectSnapshotStatus::accepted,"fresh snapshot after pop accepted");
    check(sameBits(second.left[0],stereoLeft),"fresh snapshot still exact");
}

void emptyAndFullPool(){
    Engine engine;engine.prepare(48000,LoopBank::blockFrames);engine.setMonitoring(false);
    Pump pump(engine);pump.frames(64);
    auto pins=pump.pins();
    const auto before=engine.clock();
    check(engine.requestProjectSnapshot(300, pins),"empty snapshot admitted");
    pump.frames(64);
    auto empty=pump.take(300);
    check(empty.status==LoopBank::ProjectSnapshotStatus::accepted&&empty.frame==before,"empty snapshot accepted");
    check(empty.sampleRate==48000,"empty snapshot rate");
    for(unsigned id=0;id<LoopBank::trackCount;++id)
        check(!empty.tracks[id].present&&empty.left[id].empty()&&empty.right[id].empty(),"empty snapshot has no fabricated audio");
    std::vector<float> left(LoopBank::blockFrames),right(LoopBank::blockFrames);
    for(unsigned i=0;i<LoopBank::blockFrames;++i){
        left[i]=std::sin(static_cast<float>(i)*0.017f)*1.75f;
        right[i]=std::cos(static_cast<float>(i)*0.013f)*-1.25f;
    }
    pump.load(3,2,left,right,301);
    check(pump.latest.tracks[3].length==LoopBank::blockFrames,"full pool clip length");
    auto fullPins=pump.pins();
    const auto fullBefore=engine.clock();
    check(engine.requestProjectSnapshot(302, fullPins),"full-pool snapshot admitted");
    pump.frames(64);
    auto full=pump.take(302);
    check(full.status==LoopBank::ProjectSnapshotStatus::accepted&&full.frame==fullBefore,"full-pool snapshot accepted");
    check(full.tracks[3].present&&full.tracks[3].length==LoopBank::blockFrames,"full-pool metadata");
    check(sameBits(full.left[3],left)&&sameBits(full.right[3],right),"full-pool exact PCM");
    check(allocations.load()==0,"empty/full-pool callback zero new/delete");
}

void staleBusyAndBounds(){
    {
        Engine engine;engine.prepare(48000,16384);engine.setMonitoring(false);
        Pump pump(engine);pump.frames(64);
        const std::vector<float> pcm{1.0f,-1.0f,0.5f};
        pump.load(0,1,pcm,{},400);
        const auto oldPins=pump.pins();
        pump.command(LoopAction::clear,0);
        check(engine.requestProjectSnapshot(401, oldPins),"stale snapshot request admitted");
        pump.frames(64);
        auto stale=pump.take(401);
        check(stale.status==LoopBank::ProjectSnapshotStatus::stale,"DEL before capture rejects stale snapshot");
        check(stale.left[0].empty()&&stale.right[0].empty()&&!stale.tracks[0].present,"stale result owns no audio");
        pump.load(1,1,pcm,{},402);
        const auto current=pump.pins();
        check(engine.requestProjectSnapshot(403, current),"current snapshot admitted");
        check(!engine.requestProjectSnapshot(404, current),"second request rejected while outstanding");
        pump.frames(64);
        auto accepted=pump.take(403);
        check(accepted.status==LoopBank::ProjectSnapshotStatus::accepted,"current snapshot accepted");
        check(sameBits(accepted.left[1],pcm),"current snapshot exact");
        check(allocations.load()==0,"stale/bound callback zero new/delete");
    }
    {
        Engine engine;engine.prepare(48000,16384);engine.setMonitoring(false);
        Pump pump(engine);pump.frames(64);
        pump.command(LoopAction::record,4);
        const auto recording=pump.pins();
        check(engine.requestProjectSnapshot(405, recording),"recording snapshot request admitted");
        pump.frames(64);
        auto busy=pump.take(405);
        check(busy.status==LoopBank::ProjectSnapshotStatus::busy,"recording snapshot rejected busy");
        check(busy.left[4].empty()&&busy.right[4].empty(),"busy result owns no audio");
        check(allocations.load()==0,"recording callback zero new/delete");
    }
    {
        Engine engine;engine.prepare(48000,16384);engine.setMonitoring(false);
        Pump pump(engine);pump.frames(64);
        const std::vector<float> pcm{1.0f,-1.0f,0.5f};
        pump.load(5,1,pcm,{},406);
        heldWorkerAllocations.store(0);holdWorkerAllocation.store(true);
        pump.command(LoopAction::normalize,5);
        const auto finalizing=pump.pins();
        check(engine.requestProjectSnapshot(407, finalizing),"finalizing snapshot request admitted");
        pump.frames(64);
        auto finalization=pump.take(407);
        check(finalization.status==LoopBank::ProjectSnapshotStatus::busy,"finalization snapshot rejected busy");
        holdWorkerAllocation.store(false);
        pump.frames(64);
        check(allocations.load()==0,"finalization callback zero new/delete");
    }
}

void editsAfterCaptureKeepPinnedSource(){
    Engine engine;engine.prepare(48000,16384);engine.setMonitoring(false);
    Pump pump(engine);pump.frames(64);
    const std::vector<float> originalLeft{2.0f,-0.5f,1.5f,-1.25f};
    const std::vector<float> originalRight{-2.0f,0.25f,-1.5f,1.25f};
    const std::vector<float> mono{0.5f,-0.75f,1.25f};
    pump.load(0,2,originalLeft,originalRight,500);
    pump.load(2,1,mono,{},501);
    auto pins=pump.pins();
    const auto before=engine.clock();
    heldWorkerAllocations.store(0);holdWorkerAllocation.store(true);
    check(engine.requestProjectSnapshot(502, pins),"held snapshot admitted");
    pump.frames(64);
    waitHeld();
    pump.command(LoopAction::clear,0);
    pump.command(LoopAction::normalize,2);
    pump.command(LoopAction::stopImmediate,0);
    holdWorkerAllocation.store(false);
    auto result=pump.take(502);
    check(result.status==LoopBank::ProjectSnapshotStatus::accepted&&result.frame==before,"delayed snapshot accepted");
    check(result.tracks[0].present&&result.tracks[2].present,"captured identities survive later edits");
    check(sameBits(result.left[0],originalLeft)&&sameBits(result.right[0],originalRight),"DEL cannot free leased stereo PCM");
    check(sameBits(result.left[2],mono)&&sameBits(result.right[2],mono),"NORM/history cannot mix later edit into snapshot");
    check(pump.latest.tracks[0].state==LoopState::empty,"DEL applied after capture");
    check(allocations.load()==0,"post-capture edit callbacks zero new/delete");
}

void cancellationAndRecovery(){
    Engine engine;engine.prepare(48000,16384);engine.setMonitoring(false);
    Pump pump(engine);pump.frames(64);
    const std::vector<float> pcm{1.5f,-1.5f,0.25f};
    pump.load(0,1,pcm,{},600);
    auto pins=pump.pins();
    heldWorkerAllocations.store(0);holdWorkerAllocation.store(true);
    check(engine.requestProjectSnapshot(601, pins),"cancel snapshot admitted");
    pump.frames(64);
    waitHeld();
    engine.cancelProjectSnapshot();
    holdWorkerAllocation.store(false);
    auto cancelled=pump.take(601);
    check(cancelled.status==LoopBank::ProjectSnapshotStatus::cancelled,"cancel terminal status");
    check(cancelled.left[0].empty()&&cancelled.right[0].empty(),"cancel releases owned buffers");
    check(pump.latest.tracks[0].waveformId==pins[0].waveformId&&pump.latest.tracks[0].volume==1.0f,
        "cancelled result leaves track controls untouched");
    auto freshPins=pump.pins();
    check(engine.requestProjectSnapshot(602, freshPins),"fresh request after cancellation admitted");
    pump.frames(64);
    auto fresh=pump.take(602);
    check(fresh.status==LoopBank::ProjectSnapshotStatus::accepted,"fresh snapshot after cancellation accepted");
    check(sameBits(fresh.left[0],pcm)&&sameBits(fresh.right[0],pcm),"fresh snapshot exact after cancellation");
}

void workerOomAndRecovery(){
    Engine engine;engine.prepare(48000,16384);engine.setMonitoring(false);
    Pump pump(engine);pump.frames(64);
    const std::vector<float> pcm{1.75f,-0.25f,0.5f};
    pump.load(0,1,pcm,{},700);
    auto pins=pump.pins();
    heldWorkerAllocations.store(0);holdWorkerAllocation.store(true);
    check(engine.requestProjectSnapshot(701, pins),"OOM snapshot admitted");
    pump.frames(64);
    waitHeld();
    failWorkerAllocation.store(true);
    holdWorkerAllocation.store(false);
    auto failed=pump.take(701);
    check(failed.status==LoopBank::ProjectSnapshotStatus::outOfMemory,"worker OOM terminal status");
    check(failed.left[0].empty()&&failed.right[0].empty(),"worker OOM releases partial buffers");
    check(!failWorkerAllocation.load(),"OOM injection consumed by worker");
    auto freshPins=pump.pins();
    check(engine.requestProjectSnapshot(702, freshPins),"fresh request after worker OOM admitted");
    pump.frames(64);
    auto fresh=pump.take(702);
    check(fresh.status==LoopBank::ProjectSnapshotStatus::accepted,"fresh snapshot after worker OOM accepted");
    check(sameBits(fresh.left[0],pcm)&&sameBits(fresh.right[0],pcm),"fresh snapshot exact after worker OOM");
}

void prepareAndDestructionDrain(){
    {
        auto engine=std::make_unique<Engine>();engine->prepare(48000,16384);engine->setMonitoring(false);
        Pump pump(*engine);pump.frames(64);
        const std::vector<float> pcm{0.75f,-0.5f,1.25f};
        pump.load(0,1,pcm,{},800);
        auto pins=pump.pins();
        check(engine->requestProjectSnapshot(801, pins),"prepare-cancel snapshot admitted");
        pump.frames(64);
        engine->prepare(96000,16384);
        LoopBank::ProjectSnapshotResult result{};
        check(!engine->popProjectSnapshot(result),"prepare cancels outstanding snapshot");
        pump.frames(64);
        check(engine->requestProjectSnapshot(802, pump.pins()),"post-prepare snapshot admitted");
        pump.frames(64);
        auto empty=pump.take(802);
        check(empty.status==LoopBank::ProjectSnapshotStatus::accepted&&empty.sampleRate==96000,"post-prepare rate identity");
        for(unsigned id=0;id<LoopBank::trackCount;++id)check(!empty.tracks[id].present,"rate re-prepare cleared session PCM");
    }
    {
        auto engine=std::make_unique<Engine>();engine->prepare(48000,16384);engine->setMonitoring(false);
        Pump pump(*engine);pump.frames(64);
        const std::vector<float> pcm{0.25f,0.5f};
        pump.load(0,1,pcm,{},803);
        check(engine->requestProjectSnapshot(804, pump.pins()),"destruction snapshot admitted");
        pump.frames(64);
        // Destroy without consuming the result: shutdown must join/cancel/release.
    }
}

void staleGenerationAtAudioBoundary(){
    // Direct core owner: a request pinned to a generation that the audio bank has
    // never adopted is rejected stale before any identity or lease work.
    LoopBank bank;bank.prepare(48000,16384,48000);
    std::array<LoopBank::ProjectSnapshotPin,LoopBank::trackCount> pins{};
    check(bank.requestProjectSnapshot(900,1,48000,pins),"direct snapshot request admitted");
    bank.beginBlock();
    LoopBank::ProjectSnapshotResult result{};
    check(bank.popProjectSnapshot(result),"direct rejection publishes a terminal result");
    check(result.status==LoopBank::ProjectSnapshotStatus::stale,"generation mismatch rejected at capture");
    check(result.left[0].empty()&&result.right[0].empty(),"generation rejection owns no audio");
}

void nonFiniteStoredPcmRejected(){
    Engine engine;engine.prepare(48000,16384);engine.setMonitoring(false);
    Pump pump(engine);pump.frames(64);
    const std::vector<float> bad{0.5f,std::numeric_limits<float>::infinity()};
    pump.load(0,1,bad,{},950);
    auto pins=pump.pins();
    check(engine.requestProjectSnapshot(951, pins),"nonfinite snapshot admitted");
    pump.frames(64);
    auto failed=pump.take(951);
    check(failed.status==LoopBank::ProjectSnapshotStatus::failed,"nonfinite stored PCM cannot escape as finite snapshot");
    check(failed.left[0].empty()&&failed.right[0].empty(),"failed snapshot owns no buffers");
    check(allocations.load()==0,"nonfinite snapshot callback zero new/delete");
}

void rejectedRequestsStayBoundedAndReclaimed(unsigned block){
    Engine engine;engine.prepare(48000,16384);engine.setMonitoring(false);
    Pump pump(engine);pump.frames(block);
    const std::vector<float> pcm{1.0f,-0.5f,0.25f,0.75f};
    pump.load(0,1,pcm,{},1000);
    const auto pins=pump.pins();
    auto stale=pins;
    ++stale[0].clearEpoch;
    const auto allocationBase=allocations.load();
    // Hold the worker inside an unrelated export allocation so terminal
    // rejections accumulate without any disposal draining. The export keeps
    // finalizationPending false, so stale/cancelled/busy outcomes stay distinct.
    heldWorkerAllocations.store(0);holdWorkerAllocation.store(true);
    check(engine.enqueueExport(ExportRequest{0,engine.generation(),pins[0].waveformId,false,WavEncoding::pcm16}),
        "held export admission");
    pump.frames(block);
    waitHeld();
    // Stale rejection.
    check(engine.requestProjectSnapshot(1100,stale),"stale rejection admitted");
    pump.frames(block);
    LoopBank::ProjectSnapshotResult result{};
    check(engine.popProjectSnapshot(result),"stale rejection published");
    check(result.requestId==1100&&result.status==LoopBank::ProjectSnapshotStatus::stale,"stale rejection identity");
    // Cancelled rejection with a terminal result published at the audio boundary.
    check(engine.requestProjectSnapshot(1101,stale),"cancelled rejection admitted");
    engine.cancelProjectSnapshot();
    pump.frames(block);
    check(engine.popProjectSnapshot(result),"cancelled rejection published");
    check(result.requestId==1101&&result.status==LoopBank::ProjectSnapshotStatus::cancelled,"cancelled rejection identity");
    // Busy rejection from an in-flight import whose worker is also held.
    check(engine.enqueueLoad(1,pump.latest.tracks[1].clearEpoch,engine.generation(),engine.sampleRate(),
        1,std::vector<float>{2.0f,-2.0f},{},1102),"held load admission");
    pump.frames(block);
    check(engine.requestProjectSnapshot(1103,stale),"busy rejection admitted");
    pump.frames(block);
    check(engine.popProjectSnapshot(result),"busy rejection published");
    check(result.requestId==1103&&result.status==LoopBank::ProjectSnapshotStatus::busy,"busy rejection identity");
    check(result.left[0].empty()&&result.right[0].empty(),"terminal rejections own no PCM");
    check(engine.projectSnapshotOutstandingForTest()==3,"three rejected allocations retained");
    check(!engine.requestProjectSnapshot(1104,stale),"saturated rejection admission refused");
    check(engine.projectSnapshotOutstandingForTest()==3,"refused admission allocates nothing");
    check(allocations.load()==allocationBase,"held rejection callbacks zero new/delete");
    // Resume the held worker: it must complete the unrelated export/import and
    // reclaim every rejection exactly once before a fresh snapshot is admitted.
    holdWorkerAllocation.store(false);
    WavExport heldExport{};
    bool exported=false;
    for(unsigned n=0;n<20000&&!exported;++n){
        if(engine.popExport(heldExport))exported=true;
        else {pump.zero();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    }
    check(exported&&heldExport.waveformId==pins[0].waveformId,"held export completed after worker resumed");
    LoopBank::LoadResult loadResult{};
    bool loaded=false;
    for(unsigned n=0;n<20000&&!loaded;++n){
        if(engine.popLoadResult(loadResult)&&loadResult.requestId==1102)loaded=true;
        else {pump.zero();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    }
    check(loaded&&loadResult.status==LoopBank::LoadStatus::accepted,"held import completed after worker resumed");
    pump.frames(block); // Refresh the view with the completed import identity.
    for(unsigned n=0;n<20000&&engine.projectSnapshotOutstandingForTest()!=0;++n){
        pump.zero();std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(engine.projectSnapshotOutstandingForTest()==0,"resumed worker reclaimed all rejected requests");
    check(allocations.load()==allocationBase,"reclamation callbacks zero new/delete");
    const auto freshPins=pump.pins();
    check(engine.requestProjectSnapshot(1105,freshPins),"fresh admission after reclamation");
    pump.frames(block);
    auto fresh=pump.take(1105);
    check(fresh.status==LoopBank::ProjectSnapshotStatus::accepted,"fresh snapshot accepted after reclamation");
    check(fresh.tracks[0].present&&fresh.tracks[0].length==pcm.size(),"fresh snapshot identity after reclamation");
    check(fresh.tracks[1].present&&fresh.tracks[1].length==2&&fresh.left[1]==std::vector<float>({2.0f,-2.0f}),
        "held import remains coherent in fresh snapshot");
    check(engine.projectSnapshotOutstandingForTest()==0,"accepted request reclaimed");
    check(allocations.load()==allocationBase,"fresh snapshot callback zero new/delete");
}

void readyResultCancelReadmit(unsigned block){
    Engine engine;engine.prepare(48000,16384);engine.setMonitoring(false);
    Pump pump(engine);pump.frames(block);
    const std::vector<float> pcm{0.75f,-1.25f,0.5f};
    pump.load(0,1,pcm,{},1200);
    auto stale=pump.pins();
    ++stale[0].clearEpoch;
    const auto pins=pump.pins();
    const auto allocationBase=allocations.load();
    for(unsigned round=0;round<2;++round){
        check(engine.requestProjectSnapshot(1210+round,stale),"ready rejection admitted");
        pump.frames(block);
        // The result is ready (state 3) but not consumed; cancel must discard it.
        engine.cancelProjectSnapshot();
        LoopBank::ProjectSnapshotResult discarded{};
        check(!engine.popProjectSnapshot(discarded),"ready-result cancel clears terminal state");
        check(engine.requestProjectSnapshot(1220+round,pins),"immediate readmit after ready-result cancel");
        pump.frames(block);
        auto accepted=pump.take(1220+round);
        check(accepted.status==LoopBank::ProjectSnapshotStatus::accepted,"readmitted snapshot accepted");
        check(sameBits(accepted.left[0],pcm)&&sameBits(accepted.right[0],pcm),"readmitted snapshot exact PCM");
        for(unsigned n=0;n<20000&&engine.projectSnapshotOutstandingForTest()!=0;++n){
            pump.zero();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(engine.projectSnapshotOutstandingForTest()==0,"cancel/readmit reclaimed both requests");
    }
    check(allocations.load()==allocationBase,"cancel/readmit callbacks zero new/delete");
}

void run(){
    for(unsigned block:{64u,128u})coherentSnapshot(block);
    emptyAndFullPool();
    staleBusyAndBounds();
    editsAfterCaptureKeepPinnedSource();
    cancellationAndRecovery();
    workerOomAndRecovery();
    prepareAndDestructionDrain();
    staleGenerationAtAudioBoundary();
    nonFiniteStoredPcmRejected();
    for(unsigned block:{64u,128u})rejectedRequestsStayBoundedAndReclaimed(block);
    for(unsigned block:{64u,128u})readyResultCancelReadmit(block);
    std::cout<<"PASS: coherent all-loop PCM/metadata snapshot, identity/busy/stale bounds, lease pinning, cancel/OOM/prepare drain, bounded rejection reclamation at 64/128\n";
}
}
void projectSnapshotTests(){project_snapshot_tests::run();}
