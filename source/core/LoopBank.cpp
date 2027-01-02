#include "core/LoopBank.h"
#include "core/ReferenceDsp.h"
#include <cmath>
#include <chrono>
#include <cstddef>
#include <limits>
#include <new>
namespace aion {
namespace {
float safe(float value) noexcept { return std::isfinite(value) ? std::clamp(value,-8.0f,8.0f) : 0.0f; }
void append(std::array<std::uint8_t,50>& order,std::uint32_t& size,std::uint32_t id) noexcept {
    if(size==order.size()){std::move(order.begin()+1,order.end(),order.begin());--size;}
    order[size++]=static_cast<std::uint8_t>(id);
}
bool remove(std::array<std::uint8_t,50>& order,std::uint32_t& size,std::uint32_t id,bool last) noexcept {
    int found=-1;
    for(std::uint32_t i=0;i<size;++i)if(order[i]==id){found=static_cast<int>(i);if(!last)break;}
    if(found<0)return false;
    std::move(order.begin()+found+1,order.begin()+size,order.begin()+found);--size;return true;
}
void forget(std::array<std::uint8_t,50>& order,std::uint32_t& size,std::uint32_t id) noexcept {
    std::uint32_t out=0;for(std::uint32_t i=0;i<size;++i)if(order[i]!=id)order[out++]=order[i];size=out;
}
bool capturing(LoopState state) noexcept {return state==LoopState::recording||state==LoopState::overdubbing||state==LoopState::substituting||state==LoopState::multiplying;}
// The project-open transaction installs PCM and the persisted loop controls.
// Per-loop FX configuration, its acknowledgement revisions/requests and the
// native DSP owners are not part of that transaction, so a reset here would
// desynchronise the view from DSP that keeps running. Preserve them instead.
void preservePerLoopFxMetadata(LoopView& target,const LoopView& previous) noexcept {
    target.equalizer=previous.equalizer;target.eqRequest=previous.eqRequest;
    target.compressor=previous.compressor;target.compressorRequest=previous.compressorRequest;
    target.drives=previous.drives;target.driveRequest=previous.driveRequest;
    target.signalChain=previous.signalChain;target.chainRequest=previous.chainRequest;
    target.arp=previous.arp;target.arpSettingsRevision=previous.arpSettingsRevision;target.arpRequest=previous.arpRequest;
    target.delay=previous.delay;target.delaySettingsRevision=previous.delaySettingsRevision;
    target.delayRequest=previous.delayRequest;target.delayTransitioning=previous.delayTransitioning;
    target.reverb=previous.reverb;target.reverbSettingsRevision=previous.reverbSettingsRevision;
    target.reverbRequest=previous.reverbRequest;target.reverbTransitioning=previous.reverbTransitioning;
    target.compressorTransitions=previous.compressorTransitions;
    target.dusk=previous.dusk;target.duskSettingsRevision=previous.duskSettingsRevision;target.duskRequest=previous.duskRequest;
    target.zigZ=previous.zigZ;target.zigZSettingsRevision=previous.zigZSettingsRevision;target.zigZRequest=previous.zigZRequest;
    target.griz=previous.griz;target.grizSettingsRevision=previous.grizSettingsRevision;target.grizRequest=previous.grizRequest;
    target.fxScalarSerial=previous.fxScalarSerial;
}
}
LoopBank::~LoopBank(){shutdown();}
void LoopBank::shutdown(){
    stopping.store(true,std::memory_order_release);
    if(worker.joinable())worker.join();
    arpStorage->releaseStopped();
    delayStorage->releaseStopped();pendingDelays={};pendingDelayBank->active=false;bankDelayResult={};
    reverbStorage->releaseStopped();pendingReverbs={};
    // The worker has joined. Retire only requests it did not own; an accepted
    // ready clip is registered in `owned` and cleared with the bank below.
    if(loadClaim){
        const auto state=loadState.load(std::memory_order_acquire);
        // State 2 means the worker either transferred ownership to `owned` or
        // already destroyed the rejected lease; only pre-terminal work still owns
        // a clip here.
        std::unique_ptr<Clip> orphan(state==2?nullptr:loadClaim->clip);
        loadClaim->clip=nullptr;
        delete loadClaim;
        loadClaim=nullptr;
    }
    LoadRequest* request=nullptr;
    while(loadDisposals.pop(request)){delete request->clip;delete request;}
    while(loadReturns.pop(request))delete request;
    LoadResult ignored{};
    while(loadResults.pop(ignored)){}
    loadState.store(0,std::memory_order_release);loadCancel.store(false,std::memory_order_release);
    loadWorkerStatus=LoadStatus::failed;
    // The worker has joined. No audio boundary can admit a snapshot now, so the
    // stopped prepare/destruction owner drains private requests and any pinned
    // capture. A ready result's buffers are released with the bank.
    ProjectSnapshotRequest* snapshot=nullptr;
    while(projectSnapshotRequests.pop(snapshot))delete snapshot;
    while(projectSnapshotDisposals.pop(snapshot))delete snapshot;
    if(projectSnapshotReclaim){delete projectSnapshotReclaim;projectSnapshotReclaim=nullptr;}
    projectSnapshotOutstanding.store(0,std::memory_order_release);
    delete projectSnapshotClaim;projectSnapshotClaim=nullptr;
    releaseProjectSnapshotCapture();
    if(projectSnapshotCapture)*projectSnapshotCapture={};
    if(projectSnapshotResult){
        for(auto& channel:projectSnapshotResult->left)channel.clear();
        for(auto& channel:projectSnapshotResult->right)channel.clear();
        projectSnapshotResult->tracks={};
    }
    projectSnapshotState.store(0,std::memory_order_release);
    projectSnapshotCancel.store(false,std::memory_order_release);
    if(freezeRegionClaim){
        releaseOnWorker(freezeRegionClaim);
        freezeRegionClaim=nullptr;
    }
    freezeRegionRequest={};
    freezeRegionResult={};
    freezeRegionState.store(0,std::memory_order_release);
    // The worker has joined. A queued/prepared/terminal project install is
    // private work; release any registered clips before the bank storage below.
    ProjectOpenRequest* open=nullptr;
    while(projectOpenRequests.pop(open))delete open;
    while(projectOpenDisposals.pop(open)){rollbackProjectOpenClips(open);delete open;}
    while(projectOpenReclaims.pop(open)){rollbackProjectOpenClips(open);delete open;}
    if(projectOpenClaim){rollbackProjectOpenClips(projectOpenClaim);delete projectOpenClaim;projectOpenClaim=nullptr;}
    projectOpenOutstanding.store(0,std::memory_order_release);
    *projectOpenResult={};
    projectOpenState.store(0,std::memory_order_release);
    projectOpenCancel.store(false,std::memory_order_release);
    projectOpenAllocationFailure.store(0,std::memory_order_release);
    projectOpenRegistrationFailure.store(0,std::memory_order_release);
    projectOpenRetirementFailure.store(false,std::memory_order_release);
    owned.clear();
    Clip* discarded=nullptr;while(retired.pop(discarded)){}
    result=nullptr;jobState.store(0,std::memory_order_relaxed);
}
void LoopBank::prepare(std::uint32_t frames,std::uint32_t fadeFrames,double sampleRate){
    shutdown();
    totalBlocks=std::clamp(frames/blockFrames,1u,maxBlocks);
    audio.assign(static_cast<std::size_t>(totalBlocks)*blockFrames*2,0.0f);
    retainedSources={};retainedCounts={};phaseEvents={};phaseRead=phaseWrite=0;
    for(auto& track:tracks)track=Track{};
    freeCount=totalBlocks;residentBlocks=0;undoSize=redoSize=0;
    for(std::uint32_t i=0;i<totalBlocks;++i)freeBlocks[i]=static_cast<std::uint16_t>(i);
    fadeLength=std::min(fadeFrames,1920u);poolFull=false;soloTrack=-1;droneSolo=false;
    rate=std::isfinite(sampleRate)&&sampleRate>0?sampleRate:48000;
    for(auto& track:tracks)track.meter.prepare(rate);
    prepareAfxKernels();
    (void)arpStorage->prepareStopped(rate);
    (void)delayStorage->prepareStopped(rate);
    (void)reverbStorage->prepareStopped(rate);
    if(Dusk::preparationBytes(rate,DuskSettings{})>128u*1024u*1024u/trackCount)throw std::bad_alloc();
    for(unsigned id=0;id<trackCount;++id)if(!(*dusks)[id].prepare(rate,DuskSettings{},0x9e3779b9u+id))throw std::bad_alloc();
    for(unsigned id=0;id<trackCount;++id)if(!(*zigzs)[id].prepare(rate,ZigZSettings{}))throw std::bad_alloc();
    for(unsigned id=0;id<trackCount;++id)if(!(*grizs)[id].prepare(rate,GrizSettings{}))throw std::bad_alloc();
    resetTimeline();previousInput=olderInput={};
    owned.reserve(128);stopping.store(false,std::memory_order_release);
    worker=std::thread([this]{workerLoop();});
}
float& LoopBank::sample(Track& track,std::uint32_t frame,std::uint32_t channel) noexcept {
    return audio[(static_cast<std::size_t>(track.blocks[frame/blockFrames])*blockFrames+frame%blockFrames)*2+channel];
}
void LoopBank::retire(Clip* clip) noexcept {
    if(clip)(void)retired.push(clip); // On overflow it stays worker-owned until stopped prepare; never delete on audio.
}
void LoopBank::releaseOnWorker(Clip* clip) noexcept {
    if(!clip||clip->leases.fetch_sub(1,std::memory_order_acq_rel)!=1)return;
    const auto found=std::find_if(owned.begin(),owned.end(),[clip](const auto& item){return item.get()==clip;});
    if(found!=owned.end())owned.erase(found);
}
void LoopBank::workerLoop() noexcept {
    // Drain a pinned export or captured snapshot even during prepare/shutdown
    // before destroying clips.
    while(!stopping.load(std::memory_order_acquire)||exportState.load(std::memory_order_acquire)==1
        ||projectSnapshotState.load(std::memory_order_acquire)==2
        ||freezeRegionState.load(std::memory_order_acquire)==2
        ||projectOpenState.load(std::memory_order_acquire)==2
        ||(stopping.load(std::memory_order_acquire)&&projectOpenState.load(std::memory_order_acquire)==3)){
        if(stopping.load(std::memory_order_acquire)&&projectOpenState.load(std::memory_order_acquire)==3){
            // Shutdown never publishes a prepared project into a torn-down bank.
            ProjectOpenRequest* prepared=projectOpenClaim;
            const bool ownedPrepared=prepared!=nullptr;
            rollbackProjectOpenClips(prepared);
            delete prepared;projectOpenClaim=nullptr;
            if(ownedPrepared)projectOpenOutstanding.fetch_sub(1,std::memory_order_acq_rel);
            projectOpenState.store(0,std::memory_order_release);
        }
        serviceLoadWorker();
        serviceProjectOpenWorker();
        serviceProjectSnapshotWorker();
        serviceFreezeRegionWorker();
        if(exportState.load(std::memory_order_acquire)==1){
            try {
                exported.sampleRate=exportRate;
                exported.waveformId=exportClip?exportClip->waveformId:0;
                if(exportClip&&exportFloat){
                    // Exact committed float reference for the connected PCM
                    // acceptance fixture. The worker already owns the pinned
                    // clip; no audio-thread allocation or access is involved.
                    exported.floatLeft=exportClip->channels[0];
                    exported.floatRight=exportClip->channels[1];
                } else if(exportClip)exported.bytes=encodeWav(exportClip->channels[0],exportClip->channels[1],exportRate,2,exportEncoding);
            }
            catch(...){exported.bytes.clear();exported.floatLeft.clear();exported.floatRight.clear();}
            releaseOnWorker(exportClip);exportClip=nullptr;
            exportState.store(2,std::memory_order_release);
        }
        unsigned expected=1;
        if(jobState.compare_exchange_strong(expected,2,std::memory_order_acquire)){
            result=nullptr;resultChanged=true;
            try {
                auto captured=[&](std::uint32_t index,unsigned channel)->float {
                    const auto raw=static_cast<std::uint64_t>(index)+job.captureLatency;
                    if(raw>=job.length)return 0.0f;
                    return audio[(static_cast<std::size_t>(job.blocks[raw/blockFrames])*blockFrames+raw%blockFrames)*2+channel];
                };
                auto output=std::make_unique<Clip>();
                output->length=job.multiply?job.base->length+(job.doubling?job.base->length:job.length):(job.edit?job.base->length:job.outputFrames);
                if(job.merge){
                    output->channels=job.edit?job.base->channels:job.mergeSource->channels;
                    if(job.edit)for(unsigned c=0;c<2;++c)
                        (void)reference::mixCircular(output->channels[c],job.mergeSource->channels[c],rate,0,1);
                } else if(job.multiply){
                    for(unsigned c=0;c<2;++c){
                        auto& data=output->channels[c];data=job.base->channels[c];
                        if(job.doubling)data.insert(data.end(),job.base->channels[c].begin(),job.base->channels[c].end());
                        else {
                            std::vector<float> take(job.length);
                            for(std::uint32_t i=0;i<job.length;++i)take[i]=captured(i,c);
                            reference::removeDc(take);(void)reference::crossfade(take,rate,0.008);
                            data.insert(data.end(),take.begin(),take.end());
                        }
                    }
                } else if(job.normalize){
                    output->channels=job.base->channels;
                    resultChanged=reference::normalize(output->channels[0],output->channels[1]);
                } else for(unsigned c=0;c<2;++c){
                    std::vector<float> take(job.length);
                    for(std::uint32_t i=0;i<job.length;++i)take[i]=captured(i,c);
                    if(job.edit){
                        reference::removeDc(take);
                        (void)reference::crossfade(take,rate,0.008);
                        output->channels[c]=job.base->channels[c];
                        (void)reference::mixCircular(output->channels[c],take,rate,static_cast<double>(job.offset)/rate,job.feedback);
                    } else {
                        if(job.recordMode==SyncMode::fixed){
                            std::vector<float> extracted(job.outputFrames,0);
                            const auto count=std::min(job.outputFrames,job.length);
                            std::copy_n(take.begin(),count,extracted.begin());
                            const auto tail=std::min(static_cast<std::uint32_t>(rate*0.02),job.length-count);
                            if(tail&&count==job.outputFrames){
                                for(std::uint32_t i=0;i<tail;++i)extracted[i]=static_cast<float>(std::clamp(static_cast<double>(extracted[i])+take[count+i]*(1-static_cast<double>(i)/tail),-1.0,1.0));
                            }else{
                                const auto fade=std::min(256u,count);
                                for(std::uint32_t i=0;i<fade;++i)extracted[count-1-i]=static_cast<float>(extracted[count-1-i]*std::sin(static_cast<double>(i)/fade*1.5707963267948966));
                                (void)reference::crossfade(extracted,rate,0.010);
                            }
                            take=std::move(extracted);
                        }else{
                            take.resize(job.outputFrames);
                            (void)reference::crossfade(take,rate,0.015);
                        }
                        reference::removeDc(take);
                        output->channels[c]=std::move(take);
                    }
                }
                const auto step=(output->length+waveformWidth-1)/waveformWidth;
                for(unsigned i=0;i<waveformWidth;++i)
                    for(unsigned j=0;j<step&&i*step+j<output->length;++j)
                        for(unsigned c=0;c<2;++c)output->peaks[i]=std::max(output->peaks[i],std::abs(output->channels[c][i*step+j]));
                output->waveformId=nextWaveformId++;
                result=output.get();owned.push_back(std::move(output));
            }catch(...){result=nullptr;}
            if(job.edit)releaseOnWorker(job.base);
            if(job.merge)releaseOnWorker(job.mergeSource);
            jobState.store(3,std::memory_order_release);
        }
        Clip* garbage=nullptr;
        while(retired.pop(garbage)){
            releaseOnWorker(garbage);
        }
        LoadRequest* request=nullptr;
        while(loadDisposals.pop(request)){delete request->clip;delete request;}
        while(loadReturns.pop(request))delete request;
        reclaimProjectSnapshotDisposals();
        reclaimProjectOpenDisposals();
        arpStorage->serviceWorker();
        delayStorage->serviceWorker();
        reverbStorage->serviceWorker();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
bool LoopBank::requestExport(std::uint32_t id,std::uint64_t waveformId,bool floatPcm,WavEncoding encoding) noexcept {
    if(exportState.load(std::memory_order_acquire)!=0)return false;
    exportClip=id<trackCount?tracks[id].clip:nullptr;
    if(exportClip&&(!waveformId||exportClip->waveformId!=waveformId))exportClip=nullptr;
    if(exportClip)exportClip->leases.fetch_add(1,std::memory_order_relaxed);
    exportFloat=floatPcm;exportEncoding=encoding;
    exportRate=rate;exportState.store(1,std::memory_order_release);return true;
}
bool LoopBank::popExport(WavExport& output) noexcept {
    if(exportState.load(std::memory_order_acquire)!=2)return false;
    output.bytes.swap(exported.bytes);exported.bytes.clear();
    output.floatLeft=std::move(exported.floatLeft);output.floatRight=std::move(exported.floatRight);
    output.sampleRate=exported.sampleRate;output.waveformId=exported.waveformId;
    exported.floatLeft.clear();exported.floatRight.clear();
    exportState.store(0,std::memory_order_release);return true;
}
bool LoopBank::requestFreezeRegion(std::uint32_t requestId,std::uint32_t generation,
                                   std::uint32_t track,std::uint64_t waveformId,
                                   std::uint64_t clearEpoch,std::uint64_t regionStart,
                                   std::uint32_t frames) noexcept {
    if(!requestId||!generation||track>=trackCount||!waveformId||!frames||frames>8192u)return false;
    if(regionStart>static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())-frames)return false;
    try {
        unsigned expected=0;
        if(!freezeRegionState.compare_exchange_strong(expected,4,std::memory_order_acq_rel,
            std::memory_order_acquire))return false;
        freezeRegionRequest={requestId,generation,track,frames,waveformId,clearEpoch,regionStart};
        freezeRegionResult=FreezeRegionResult{};
        freezeRegionClaim=nullptr;
        freezeRegionState.store(1,std::memory_order_release);
        return true;
    }catch(...){freezeRegionState.store(0,std::memory_order_release);return false;}
}
bool LoopBank::popFreezeRegion(FreezeRegionResult& output) noexcept {
    if(freezeRegionState.load(std::memory_order_acquire)!=3)return false;
    auto& source=freezeRegionResult;
    output=FreezeRegionResult{};
    output.requestId=source.requestId;output.generation=source.generation;output.track=source.track;
    output.frames=source.frames;output.waveformId=source.waveformId;output.clearEpoch=source.clearEpoch;
    output.regionStart=source.regionStart;output.sourceChannels=source.sourceChannels;output.status=source.status;
    output.left=std::move(source.left);output.right=std::move(source.right);
    source=FreezeRegionResult{};
    freezeRegionState.store(0,std::memory_order_release);
    return true;
}
void LoopBank::serviceFreezeRegionRequest() noexcept {
    if(freezeRegionState.load(std::memory_order_acquire)!=1)return;
    const auto request=freezeRegionRequest;
    auto& out=freezeRegionResult;
    out.requestId=request.requestId;out.generation=request.generation;out.track=request.track;
    out.frames=request.frames;out.waveformId=request.waveformId;out.clearEpoch=request.clearEpoch;
    out.regionStart=request.regionStart;out.sourceChannels=2;
    auto status=FreezeRegionStatus::accepted;
    Clip* clip=nullptr;
    if(request.generation!=audioGeneration.load(std::memory_order_acquire))status=FreezeRegionStatus::stale;
    else if(request.track>=trackCount||request.regionStart+request.frames<request.regionStart)
        status=FreezeRegionStatus::invalid;
    else {
        const auto& track=tracks[request.track];
        const auto state=track.info.state;
        if(!track.clip)status=FreezeRegionStatus::empty;
        else if(track.clearEpoch!=request.clearEpoch
            ||track.clip->waveformId!=request.waveformId)status=FreezeRegionStatus::stale;
        else if(state==LoopState::recording||state==LoopState::overdubbing
            ||state==LoopState::substituting||state==LoopState::multiplying
            ||state==LoopState::finalizing||state==LoopState::armed
            ||state==LoopState::queued||track.queuedSourcePending||track.queuedStoredEdit
            ||track.multiplyQueued||track.multiplySource||track.blockCount||track.captureLength)
            status=FreezeRegionStatus::busy;
        else if(track.clip->length<request.regionStart+request.frames
            ||track.clip->channels[0].size()!=track.clip->length
            ||track.clip->channels[1].size()!=track.clip->length)status=FreezeRegionStatus::invalid;
        else {
            clip=track.clip;out.sourceChannels=track.clip->sourceChannels;
        }
    }
    out.status=status;
    if(status==FreezeRegionStatus::accepted&&clip){
        clip->leases.fetch_add(1,std::memory_order_relaxed);
        freezeRegionClaim=clip;
        freezeRegionState.store(2,std::memory_order_release);
    }else freezeRegionState.store(3,std::memory_order_release);
}
void LoopBank::serviceFreezeRegionWorker() noexcept {
    if(freezeRegionState.load(std::memory_order_acquire)!=2)return;
    const auto request=freezeRegionRequest;
    Clip* clip=freezeRegionClaim;
    freezeRegionClaim=nullptr;
    auto& out=freezeRegionResult;
    auto status=FreezeRegionStatus::accepted;
    try {
        if(!clip||stopping.load(std::memory_order_acquire))status=FreezeRegionStatus::cancelled;
        else {
            const auto start=static_cast<std::size_t>(request.regionStart);
            const auto count=static_cast<std::size_t>(request.frames);
            if(start+count>clip->channels[0].size()||start+count>clip->channels[1].size())
                status=FreezeRegionStatus::invalid;
            else {
                out.left.assign(clip->channels[0].begin()+static_cast<std::ptrdiff_t>(start),
                    clip->channels[0].begin()+static_cast<std::ptrdiff_t>(start+count));
                out.right.assign(clip->channels[1].begin()+static_cast<std::ptrdiff_t>(start),
                    clip->channels[1].begin()+static_cast<std::ptrdiff_t>(start+count));
                out.sourceChannels=clip->sourceChannels;
            }
        }
    }catch(...){out.left.clear();out.right.clear();status=FreezeRegionStatus::outOfMemory;}
    if(clip)releaseOnWorker(clip);
    out.status=status;
    freezeRegionState.store(3,std::memory_order_release);
}
bool LoopBank::popLoadResult(LoadResult& output) noexcept {
    return loadResults.pop(output);
}
void LoopBank::rejectLoad(LoadRequest* request,LoadStatus status) noexcept {
    if(!request)return;
    LoadResult result{request->requestId,request->generation,request->track,0,
        request->clearEpoch,0,2,status};
    (void)loadResults.push(result);
    // The audio callback must never delete or free; the worker owns disposal.
    (void)loadDisposals.push(request);
}
void LoopBank::finishLoad(LoadRequest* request,LoadStatus status) noexcept {
    if(!request)return;
    LoadResult result{request->requestId,request->generation,request->track,0,
        request->clearEpoch,0,2,status};
    if(request->clip){
        result.length=request->clip->length;
        result.sourceChannels=request->clip->sourceChannels;
        if(status==LoadStatus::accepted){
            result.waveformId=request->clip->waveformId;
            request->clip=nullptr;
        } else {
            retire(request->clip);request->clip=nullptr;
        }
    }
    (void)loadResults.push(result);
    (void)loadReturns.push(request);
}
void LoopBank::beginLoad(LoadRequest* request) noexcept {
    if(!request)return;
    if(!request->clip||!request->clip->length||request->track>=trackCount
        ||request->clip->channels[0].size()!=request->clip->length
        ||request->clip->channels[1].size()!=request->clip->length
        ||request->clip->sourceChannels<1||request->clip->sourceChannels>2){
        rejectLoad(request,LoadStatus::invalid);return;
    }
    if(loadState.load(std::memory_order_acquire)!=0){rejectLoad(request,LoadStatus::busy);return;}
    if(!std::isfinite(request->sampleRate)||request->sampleRate!=rate){rejectLoad(request,LoadStatus::stale);return;}
    // Reject at audio adoption if a STOP ALL barrier was published after the
    // message owner pinned this request. The pin is never recaptured here.
    if(request->cancellation!=loadCancellationValue()){rejectLoad(request,LoadStatus::cancelled);return;}
    auto& track=tracks[request->track];
    auto status=LoadStatus::accepted;
    // Ordinary clears advance Track::clearEpoch, the audio-owned identity that
    // trackView() publishes; Track::info's own clearEpoch is never maintained.
    if(track.clearEpoch!=request->clearEpoch)status=LoadStatus::stale;
    else if(track.clip||track.info.state!=LoopState::empty||track.queuedSourcePending
        ||track.blockCount||track.captureLength||hasPreparedQueuedSource(track))status=LoadStatus::nonempty;
    else if(finalizationPending()&&job.track==request->track)status=LoadStatus::busy;
    else if(pendingArpBank.active&&includesLoopTrack(pendingArpBank.trackMask,request->track))status=LoadStatus::busy;
    const auto blocks=(request->clip->length+blockFrames-1)/blockFrames;
    if(status==LoadStatus::accepted&&blocks>freeCount)status=LoadStatus::outOfMemory;
    if(status!=LoadStatus::accepted){rejectLoad(request,status);return;}
    loadClaim=request;loadWorkerStatus=LoadStatus::failed;
    loadCancel.store(false,std::memory_order_release);
    loadState.store(1,std::memory_order_release);
}
void LoopBank::serviceLoadWorker() noexcept {
    if(loadState.load(std::memory_order_acquire)!=1)return;
    auto* request=loadClaim;
    if(!request){loadState.store(0,std::memory_order_release);return;}
    // One RAII owner crosses the registration boundary. On cancellation or a
    // vector-growth bad_alloc the local owner deletes exactly once; after a
    // successful transfer `owned` is the sole destructive owner and the request
    // keeps only the non-owning adoption alias used by the audio thread.
    std::unique_ptr<Clip> clip(request->clip);
    request->clip=nullptr;
    if(loadCancel.exchange(false,std::memory_order_acq_rel)
        ||request->cancellation!=loadCancellationValue()||!clip){
        loadWorkerStatus=LoadStatus::cancelled;
        loadState.store(2,std::memory_order_release);return;
    }
    try {
        const auto step=(clip->length+waveformWidth-1)/waveformWidth;
        for(unsigned i=0;i<waveformWidth;++i)
            for(unsigned j=0;j<step&&i*step+j<clip->length;++j)
                for(unsigned c=0;c<2;++c)clip->peaks[i]=std::max(clip->peaks[i],std::abs(clip->channels[c][i*step+j]));
        clip->waveformId=nextWaveformId++;
        if(loadRegistrationFailure.exchange(false,std::memory_order_acq_rel))throw std::bad_alloc();
        Clip* registered=clip.get();
        owned.push_back(std::move(clip));
        request->clip=registered;
        loadWorkerStatus=LoadStatus::accepted;
    } catch(...) {
        // If push_back failed, `clip` still owns the lease and is destroyed when
        // this scope exits. The request alias remains null; never delete twice.
        loadWorkerStatus=LoadStatus::failed;
    }
    loadState.store(2,std::memory_order_release);
}
void LoopBank::serviceLoad() noexcept {
    if(loadState.load(std::memory_order_acquire)!=2)return;
    auto* request=loadClaim;
    if(!request){loadState.store(0,std::memory_order_release);return;}
    auto status=loadWorkerStatus;
    // A panic/clear that raced the worker's publication still owns cancellation
    // even though the target's clear epoch may not have changed yet. The pinned
    // revision closes the same window for a STOP ALL barrier.
    if(loadCancel.exchange(false,std::memory_order_acq_rel)
        ||request->cancellation!=loadCancellationValue())status=LoadStatus::cancelled;
    if(status==LoadStatus::accepted&&!request->clip)status=LoadStatus::failed;
    if(status==LoadStatus::accepted&&request->clip){
        auto& track=tracks[request->track];
        const auto blocks=(request->clip->length+blockFrames-1)/blockFrames;
        // Final adoption compares the same authoritative clear identity pinned
        // at admission, so a DEL during worker preparation cannot install.
        if(track.clearEpoch!=request->clearEpoch)status=LoadStatus::stale;
        else if(track.clip||track.info.state!=LoopState::empty||track.queuedSourcePending
            ||track.blockCount||track.captureLength||hasPreparedQueuedSource(track))status=LoadStatus::nonempty;
        else if(blocks>freeCount)status=LoadStatus::outOfMemory;
        if(status==LoadStatus::accepted){
            auto* clip=request->clip;
            const auto id=request->track;
            track.clip=clip;request->clip=nullptr;
            residentBlocks+=blocks;
            ++track.storageVersion;++track.revision;++track.sourceRevision;++track.afxEpoch;++track.phaseEpoch;
            track.info.state=LoopState::stopped;
            track.info.length=clip->length;track.info.position=0;
            track.info.sourceChannels=clip->sourceChannels;
            track.info.startDelay=0;track.info.reverse=false;
            track.info.captureStartFrame=0;track.info.dynamicRecorded=false;
            track.info.originalBpm=sync.settings.bpm;
            track.info.mergeSerial=0;track.info.mergeSource=20;
            track.info.mergeSourceWaveform=track.info.mergeSourceClearEpoch=0;
            track.info.finalizationFailed=false;track.info.stopPending=false;
            track.info.queuedSourceReady=false;track.info.phaseApplyFrame=0;
            track.info.clockProgress=0;track.info.stuttering=track.info.stutterClock=false;
            track.info.stopTailLeft=track.info.stopTailRight=0;track.info.stopTailRemaining=0;
            track.info.peak=0;track.info.undoCount=track.info.redoCount=0;
            track.info.playbackRate=1;
            track.queuedSourcePending=false;track.queuedSourceTicket=0;track.queuedGainAt=0;
            track.startAt=track.endAt=0;track.plannedFrames=0;track.activeReverse=false;
            track.historyClock=false;track.multiplyQueued=track.multiplySource=track.multiplyCaptureSource=false;
            track.queuedStoredEdit=false;track.playWhileFinalizing=track.finalPlay=false;
            track.blendRemaining=track.tailRemaining=0;track.last=track.tail=track.blendFrom={};
            track.stoppedOutputRemaining=track.stoppedOutputLength=0;track.stoppedOutputFrom={};
            track.presetFadeRemaining=track.presetFadeLength=0;track.presetFadeFrom={};
            track.handoffDriveMask=0;track.handoffDriveOrderCount=0;track.handoffDriveRemaining=0;
            track.phase=0;track.phaseRate=effectiveRateFor(track,clip->length);
            track.rate=track.targetRate=static_cast<float>(track.phaseRate);
            track.rateRemaining=0;track.rateIncrement=0;track.panRemaining=0;
            track.undo.fill(nullptr);track.redo.fill(nullptr);
            resetMeter(track);
            publishMeterBuffer(static_cast<unsigned>(id));
            if(freeCount)poolFull=false;
        }
    }
    loadClaim=nullptr;loadState.store(0,std::memory_order_release);
    if(status==LoadStatus::accepted&&request->clip==nullptr){
        LoadResult result{request->requestId,request->generation,request->track,0,
            request->clearEpoch,0,2,status};
        if(request->requestId){
            const auto& installed=tracks[request->track];
            if(installed.clip){result.length=installed.clip->length;result.sourceChannels=installed.clip->sourceChannels;result.waveformId=installed.clip->waveformId;}
        }
        (void)loadResults.push(result);
        (void)loadReturns.push(request);
    } else finishLoad(request,status);
}
bool LoopBank::requestProjectSnapshot(std::uint32_t requestId,std::uint32_t generation,double sampleRate,
                                      const std::array<ProjectSnapshotPin,trackCount>& pins) noexcept {
    if(!requestId||!generation||!std::isfinite(sampleRate)||sampleRate<=0)return false;
    unsigned expected=0;
    if(!projectSnapshotState.compare_exchange_strong(expected,1,std::memory_order_acq_rel))return false;
    // Bound every allocation, including terminal rejections that the worker has
    // not reclaimed yet, so a disposal handoff always has a free slot.
    if(projectSnapshotOutstanding.load(std::memory_order_acquire)>=projectSnapshotRequestLimit){
        projectSnapshotState.store(0,std::memory_order_release);return false;
    }
    projectSnapshotCancel.store(false,std::memory_order_release);
    try {
        auto request=std::make_unique<ProjectSnapshotRequest>();
        request->requestId=requestId;request->generation=generation;
        request->sampleRate=sampleRate;request->pins=pins;
        projectSnapshotOutstanding.fetch_add(1,std::memory_order_acq_rel);
        if(!projectSnapshotRequests.push(request.get())){
            projectSnapshotOutstanding.fetch_sub(1,std::memory_order_acq_rel);
            projectSnapshotState.store(0,std::memory_order_release);return false;
        }
        (void)request.release();return true;
    } catch(...) {
        projectSnapshotState.store(0,std::memory_order_release);return false;
    }
}
void LoopBank::releaseProjectSnapshotCapture() noexcept {
    if(!projectSnapshotCapture)return;
    for(auto*& clip:projectSnapshotCapture->clips)if(clip){releaseOnWorker(clip);clip=nullptr;}
}
void LoopBank::publishProjectSnapshotRejection(ProjectSnapshotRequest* request,ProjectSnapshotStatus status) noexcept {
    auto& output=*projectSnapshotResult;
    // Fixed POD only: the audio callback never touches a result vector.
    output.requestId=request?request->requestId:0;
    output.generation=request?request->generation:audioGeneration.load(std::memory_order_acquire);
    output.status=status;output.frame=frame;output.sampleRate=rate;
    output.tracks={};
    // Reclaim before publishing: the worker may drain the normal queue as soon
    // as it is visible, and the fallback is then owned by the result consumer.
    if(request&&!projectSnapshotDisposals.push(request))projectSnapshotReclaim=request;
    projectSnapshotState.store(3,std::memory_order_release);
}
void LoopBank::reclaimProjectSnapshotDisposals() noexcept {
    ProjectSnapshotRequest* request=nullptr;
    while(projectSnapshotDisposals.pop(request)){
        delete request;
        projectSnapshotOutstanding.fetch_sub(1,std::memory_order_acq_rel);
    }
}
LoopBank::ProjectSnapshotStatus LoopBank::captureProjectSnapshot(ProjectSnapshotRequest* request) noexcept {
    if(!request)return ProjectSnapshotStatus::failed;
    // Finalization/edits, capture states, pending source ownership, and an
    // in-flight import are all unsafe for a single-instant view. Playback
    // (playing/stopping) is allowed.
    if(hasCapture()||loadState.load(std::memory_order_acquire)!=0)return ProjectSnapshotStatus::busy;
    for(std::uint32_t id=0;id<trackCount;++id){
        const auto& track=tracks[id];
        const auto& pin=request->pins[id];
        if(track.clearEpoch!=pin.clearEpoch)return ProjectSnapshotStatus::stale;
        const auto waveformId=track.clip?track.clip->waveformId:0;
        if(waveformId!=pin.waveformId)return ProjectSnapshotStatus::stale;
        const auto state=track.info.state;
        if(state==LoopState::recording||state==LoopState::overdubbing||state==LoopState::substituting
            ||state==LoopState::multiplying||state==LoopState::finalizing||state==LoopState::armed
            ||state==LoopState::queued)return ProjectSnapshotStatus::busy;
        if(track.queuedSourcePending||track.queuedStoredEdit||track.multiplyQueued||track.multiplySource
            ||track.multiplyCaptureSource||track.blockCount||track.captureLength)return ProjectSnapshotStatus::busy;
        if(track.clip){
            if(state!=LoopState::stopped&&state!=LoopState::playing&&state!=LoopState::stopping)
                return ProjectSnapshotStatus::busy;
            if(!track.clip->length||track.clip->length>capacity()
                ||track.clip->channels[0].size()!=track.clip->length
                ||track.clip->channels[1].size()!=track.clip->length)
                return ProjectSnapshotStatus::failed;
        } else if(state!=LoopState::empty) {
            return ProjectSnapshotStatus::busy;
        }
    }
    auto& capture=*projectSnapshotCapture;
    capture.requestId=request->requestId;capture.generation=request->generation;
    capture.frame=frame;capture.sampleRate=rate;
    for(std::uint32_t id=0;id<trackCount;++id){
        const auto& track=tracks[id];
        capture.clips[id]=track.clip;
        auto& meta=capture.tracks[id];
        meta.id=id;meta.present=track.clip!=nullptr;meta.state=track.info.state;
        meta.length=track.clip?track.clip->length:0;
        meta.sourceChannels=track.clip?track.clip->sourceChannels:2;
        meta.clearEpoch=track.clearEpoch;
        meta.waveformId=track.clip?track.clip->waveformId:0;
        meta.sourceRevision=track.sourceRevision;meta.afxEpoch=track.afxEpoch;
        meta.fxSerial=fxSerials[id];
        meta.arpRevision=track.info.arpSettingsRevision;meta.delayRevision=track.info.delaySettingsRevision;
        meta.reverbRevision=track.info.reverbSettingsRevision;meta.duskRevision=track.info.duskSettingsRevision;
        meta.zigZRevision=track.info.zigZSettingsRevision;meta.grizRevision=track.info.grizSettingsRevision;
        meta.eqRequest=track.info.eqRequest;meta.compressorRequest=track.info.compressorRequest;
        meta.driveRequest=track.info.driveRequest;meta.chainRequest=track.info.chainRequest;
        meta.arpRequest=track.info.arpRequest;meta.delayRequest=track.info.delayRequest;
        meta.reverbRequest=track.info.reverbRequest;meta.duskRequest=track.info.duskRequest;
        meta.zigZRequest=track.info.zigZRequest;meta.grizRequest=track.info.grizRequest;
        meta.volume=track.info.volume;meta.feedback=track.info.feedback;meta.pan=track.info.pan;
        meta.playbackRate=track.info.playbackRate;meta.startDelay=track.info.startDelay;
        meta.originalBpm=track.info.originalBpm;meta.muted=track.info.muted;
        meta.reverse=track.info.reverse;meta.dynamicRecorded=track.info.dynamicRecorded;
    }
    // All identities validated: pin every lease or none.
    for(auto* clip:capture.clips)if(clip)clip->leases.fetch_add(1,std::memory_order_relaxed);
    projectSnapshotClaim=request;
    projectSnapshotState.store(2,std::memory_order_release);
    return ProjectSnapshotStatus::accepted;
}
void LoopBank::serviceProjectSnapshot() noexcept {
    if(projectSnapshotState.load(std::memory_order_acquire)!=1)return;
    ProjectSnapshotRequest* request=nullptr;
    if(!projectSnapshotRequests.pop(request))return;
    if(!request){projectSnapshotState.store(0,std::memory_order_release);return;}
    auto status=ProjectSnapshotStatus::accepted;
    if(projectSnapshotCancel.load(std::memory_order_acquire))status=ProjectSnapshotStatus::cancelled;
    else if(request->generation!=audioGeneration.load(std::memory_order_acquire)
        ||!std::isfinite(request->sampleRate)||request->sampleRate!=rate)status=ProjectSnapshotStatus::stale;
    else status=captureProjectSnapshot(request);
    if(status!=ProjectSnapshotStatus::accepted)publishProjectSnapshotRejection(request,status);
}
void LoopBank::serviceProjectSnapshotWorker() noexcept {
    if(projectSnapshotState.load(std::memory_order_acquire)!=2)return;
    auto* request=projectSnapshotClaim;
    auto& capture=*projectSnapshotCapture;
    auto& output=*projectSnapshotResult;
    output.requestId=capture.requestId;output.generation=capture.generation;
    output.frame=capture.frame;output.sampleRate=capture.sampleRate;
    for(std::uint32_t id=0;id<trackCount;++id)output.tracks[id]=capture.tracks[id];
    auto status=ProjectSnapshotStatus::accepted;
    if(projectSnapshotCancel.load(std::memory_order_acquire)||stopping.load(std::memory_order_acquire))
        status=ProjectSnapshotStatus::cancelled;
    else {
        try {
            for(std::uint32_t id=0;id<trackCount&&status==ProjectSnapshotStatus::accepted;++id){
                const auto* clip=capture.clips[id];
                if(!clip)continue;
                output.left[id]=clip->channels[0];
                output.right[id]=clip->channels[1];
                for(const auto sample:output.left[id])if(!std::isfinite(sample)){status=ProjectSnapshotStatus::failed;break;}
                if(status==ProjectSnapshotStatus::accepted)
                    for(const auto sample:output.right[id])if(!std::isfinite(sample)){status=ProjectSnapshotStatus::failed;break;}
            }
            // Cancellation can arrive while a copy is in progress (including a
            // worker allocation hold). Recheck before publishing.
            if(status==ProjectSnapshotStatus::accepted
                &&(projectSnapshotCancel.load(std::memory_order_acquire)||stopping.load(std::memory_order_acquire)))
                status=ProjectSnapshotStatus::cancelled;
        } catch(...) {status=ProjectSnapshotStatus::outOfMemory;}
    }
    if(status!=ProjectSnapshotStatus::accepted){
        for(auto& channel:output.left)channel.clear();
        for(auto& channel:output.right)channel.clear();
    }
    releaseProjectSnapshotCapture();
    delete request;projectSnapshotClaim=nullptr;
    projectSnapshotOutstanding.fetch_sub(1,std::memory_order_acq_rel);
    *projectSnapshotCapture={};
    output.status=status;
    projectSnapshotState.store(3,std::memory_order_release);
}
bool LoopBank::popProjectSnapshot(ProjectSnapshotResult& output) noexcept {
    if(projectSnapshotState.load(std::memory_order_acquire)!=3)return false;
    auto& source=*projectSnapshotResult;
    output.requestId=source.requestId;output.generation=source.generation;
    output.status=source.status;output.frame=source.frame;output.sampleRate=source.sampleRate;
    output.tracks=source.tracks;
    for(std::uint32_t id=0;id<trackCount;++id){
        output.left[id]=std::move(source.left[id]);source.left[id].clear();
        output.right[id]=std::move(source.right[id]);source.right[id].clear();
    }
    if(projectSnapshotReclaim){
        delete projectSnapshotReclaim;projectSnapshotReclaim=nullptr;
        projectSnapshotOutstanding.fetch_sub(1,std::memory_order_acq_rel);
    }
    projectSnapshotState.store(0,std::memory_order_release);return true;
}
void LoopBank::cancelProjectSnapshot() noexcept {
    requestProjectSnapshotCancellation();
    // A ready result is already outside the worker's lease lifetime; consuming
    // the explicit cancellation simply discards it. In-flight copies observe the
    // flag and publish a cancelled result.
    unsigned expected=3;
    if(projectSnapshotState.compare_exchange_strong(expected,0,std::memory_order_acq_rel)){
        for(auto& channel:projectSnapshotResult->left)channel.clear();
        for(auto& channel:projectSnapshotResult->right)channel.clear();
        projectSnapshotResult->tracks={};
        if(projectSnapshotReclaim){
            delete projectSnapshotReclaim;projectSnapshotReclaim=nullptr;
            projectSnapshotOutstanding.fetch_sub(1,std::memory_order_acq_rel);
        }
    }
}
bool LoopBank::requestProjectOpen(std::uint32_t requestId,std::uint32_t generation,double sampleRate,
                                  std::uint64_t cancellation,
                                  const std::array<ProjectOpenPin,trackCount>& pins,
                                  std::array<ProjectOpenTrack,trackCount>&& projectTracks,
                                  const ProjectOpenEffects* effects,
                                  ProjectOpenPolicy policy,std::uint64_t editRevision,
                                  bool editFence) noexcept {
    if(!requestId||!generation||!std::isfinite(sampleRate)||sampleRate<=0)return false;
    unsigned expected=0;
    if(!projectOpenState.compare_exchange_strong(expected,1,std::memory_order_acq_rel))return false;
    // A consumed rejection still owns its request allocation until the worker
    // deletes it. Count that reservation here as well, so a storm of terminal
    // results cannot grow allocations or fill both disposal paths.
    if(projectOpenOutstanding.load(std::memory_order_acquire)>=projectOpenRequestLimit){
        projectOpenState.store(0,std::memory_order_release);return false;
    }
    projectOpenCancel.store(false,std::memory_order_release);
    try {
        auto request=std::make_unique<ProjectOpenRequest>();
        request->requestId=requestId;request->generation=generation;
        request->sampleRate=sampleRate;request->cancellation=cancellation;
        request->editRevision=editRevision;request->editFence=editFence;
        request->pins=pins;request->tracks=std::move(projectTracks);
        request->replace=policy==ProjectOpenPolicy::replaceStopped;
        if(effects){request->effects=*effects;request->hasEffects=effects->bankRequest!=0||effects->commitAfx||effects->commitMidi||effects->commitMixer;}
        projectOpenOutstanding.fetch_add(1,std::memory_order_acq_rel);
        if(!projectOpenRequests.push(request.get())){
            projectOpenOutstanding.fetch_sub(1,std::memory_order_acq_rel);
            projectOpenState.store(0,std::memory_order_release);
            return false;
        }
        (void)request.release();
        return true;
    } catch(...) {
        projectOpenState.store(0,std::memory_order_release);
        return false;
    }
}
LoopBank::ProjectOpenStatus LoopBank::projectOpenTargetState(bool replace) const noexcept {
    if(hasCapture()||finalizationPending())return ProjectOpenStatus::busy;
    if(loadState.load(std::memory_order_acquire)!=0
        ||projectSnapshotState.load(std::memory_order_acquire)!=0)return ProjectOpenStatus::busy;
    // A replacement retires the admitted PCM, so an in-flight export lease or a
    // not-yet-consumed WAV result is ownership we do not silently invalidate.
    if(replace&&exportState.load(std::memory_order_acquire)!=0)return ProjectOpenStatus::busy;
    if((pendingArpBank.active&&!pendingArpBank.deferCommit)||pendingDelayBank->active||pendingReverbBank->active)return ProjectOpenStatus::busy;
    for(std::uint32_t id=0;id<trackCount;++id)
        if(pendingDelays[id].active||pendingReverbs[id].active||pendingArpSettings[id].active)return ProjectOpenStatus::busy;
    if(phaseRead!=phaseWrite)return ProjectOpenStatus::busy;
    unsigned replacementResident=0;
    for(std::uint32_t id=0;id<trackCount;++id){
        const auto& track=tracks[id];
        if(!replace){
            if(track.clip)return ProjectOpenStatus::nonempty;
            if(track.info.state!=LoopState::empty)return ProjectOpenStatus::busy;
            if(track.undo[0]||track.redo[0]||track.reverseHold||track.forwardHold)return ProjectOpenStatus::busy;
        }else{
            // Replacement admits only genuinely idle stored takes. Empty IDs are
            // valid replacement targets and clear any old content at commit.
            if(track.info.state!=LoopState::empty&&track.info.state!=LoopState::stopped)return ProjectOpenStatus::busy;
            if((track.info.state==LoopState::empty)!=!track.clip)return ProjectOpenStatus::busy;
            if(track.startAt||track.endAt)return ProjectOpenStatus::busy;
            // The admitted history stacks are LIFO and exactly counted. A stale
            // slot outside the count would be a lease this transaction cannot pin
            // or retire, so refuse rather than leak it.
            const auto undoDecoded=std::min<std::uint32_t>(track.info.undoCount,
                static_cast<std::uint32_t>(track.undo.size()));
            const auto redoDecoded=std::min<std::uint32_t>(track.info.redoCount,
                static_cast<std::uint32_t>(track.redo.size()));
            for(std::uint32_t i=0;i<track.undo.size();++i)
                if((i<undoDecoded)!=(track.undo[i]!=nullptr))return ProjectOpenStatus::busy;
            for(std::uint32_t i=0;i<track.redo.size();++i)
                if((i<redoDecoded)!=(track.redo[i]!=nullptr))return ProjectOpenStatus::busy;
            if(track.clip)replacementResident+=(track.clip->length+blockFrames-1)/blockFrames;
        }
        if(track.blockCount||track.captureLength||track.queuedSourcePending||track.queuedStoredEdit
            ||track.multiplyQueued||track.multiplySource||track.multiplyCaptureSource)return ProjectOpenStatus::busy;
        if(track.tailRemaining||track.stoppedOutputRemaining||track.presetFadeRemaining)return ProjectOpenStatus::busy;
        // A stored edit can leave a dormant boundary-blend ramp on a stopped
        // track (the ramp only advances while audible). A replacement clears it
        // together with the retired PCM instead of refusing an otherwise idle
        // stopped session forever.
        if(track.blendRemaining&&(!replace||track.info.state!=LoopState::stopped))return ProjectOpenStatus::busy;
        if(track.info.stuttering||track.info.stopPending||retainedCounts[id])return ProjectOpenStatus::busy;
    }
    if(replace){
        // The block pool belongs to live capture scratch; stored PCM only affects
        // residentBlocks. An inconsistent identity means someone else is mid-edit.
        if(freeCount!=totalBlocks||replacementResident!=residentBlocks)return ProjectOpenStatus::busy;
        return ProjectOpenStatus::accepted;
    }
    if(residentBlocks!=0||freeCount!=totalBlocks)return ProjectOpenStatus::nonempty;
    return ProjectOpenStatus::accepted;
}
bool LoopBank::projectOpenPinsCurrent(const ProjectOpenRequest& request) const noexcept {
    for(std::uint32_t id=0;id<trackCount;++id){
        const auto& pin=request.pins[id];
        const auto waveformId=tracks[id].clip?tracks[id].clip->waveformId:0;
        if(tracks[id].clearEpoch!=pin.clearEpoch)return false;
        if(waveformId!=pin.waveformId)return false;
        if(!request.replace){
            if(pin.waveformId!=0)return false;
            continue;
        }
        if(tracks[id].info.undoCount!=pin.undoCount
            ||tracks[id].info.redoCount!=pin.redoCount)return false;
    }
    return true;
}
unsigned LoopBank::projectOpenRetirementLeases(const Track& track) noexcept {
    unsigned count=track.clip?1u:0u;
    count+=track.reverseHold?1u:0u;
    count+=track.forwardHold?1u:0u;
    const auto undo=std::min<std::uint32_t>(track.info.undoCount,static_cast<std::uint32_t>(track.undo.size()));
    const auto redo=std::min<std::uint32_t>(track.info.redoCount,static_cast<std::uint32_t>(track.redo.size()));
    for(std::uint32_t i=0;i<undo;++i)count+=track.undo[i]?1u:0u;
    for(std::uint32_t i=0;i<redo;++i)count+=track.redo[i]?1u:0u;
    return count;
}
LoopBank::ProjectOpenStatus LoopBank::prepareProjectOpen(ProjectOpenRequest* request) noexcept {
    if(!request)return ProjectOpenStatus::failed;
    if(projectOpenCancel.load(std::memory_order_acquire)||stopping.load(std::memory_order_acquire))
        return ProjectOpenStatus::cancelled;
    std::array<std::unique_ptr<Clip>,trackCount> built{};
    std::uint32_t total=0;
    try {
        for(std::uint32_t id=0;id<trackCount;++id){
            auto& input=request->tracks[id];
            if(!std::isfinite(input.volume)||input.volume<0||input.volume>2
                ||!std::isfinite(input.pan)||input.pan<0||input.pan>10
                ||!std::isfinite(input.feedback)||input.feedback<0||input.feedback>1
                ||!std::isfinite(input.playbackRate)||input.playbackRate<0.25f||input.playbackRate>2
                ||!std::isfinite(input.startDelay)||input.startDelay<0||input.startDelay>1
                ||!std::isfinite(input.originalBpm)||(input.originalBpm!=0&&(input.originalBpm<0||input.originalBpm>999)))
                return ProjectOpenStatus::invalid;
            if(!input.present){
                if(input.length||!input.left.empty()||!input.right.empty())return ProjectOpenStatus::invalid;
                continue;
            }
            if(!input.length||input.length>capacity()||input.sourceChannels<1||input.sourceChannels>2)
                return ProjectOpenStatus::invalid;
            if(input.left.size()!=input.length)return ProjectOpenStatus::invalid;
            if(input.sourceChannels==2){if(input.right.size()!=input.length)return ProjectOpenStatus::invalid;}
            else if(!input.right.empty())return ProjectOpenStatus::invalid;
            const auto blocks=(input.length+blockFrames-1)/blockFrames;
            if(total>=totalBlocks||blocks>totalBlocks-total)return ProjectOpenStatus::outOfMemory;
            for(const auto value:input.left)if(!std::isfinite(value))return ProjectOpenStatus::invalid;
            if(input.sourceChannels==2)
                for(const auto value:input.right)if(!std::isfinite(value))return ProjectOpenStatus::invalid;
            if(projectOpenAllocationFailure.load(std::memory_order_acquire)==id+1){
                projectOpenAllocationFailure.store(0,std::memory_order_release);
                throw std::bad_alloc();
            }
            auto clip=std::make_unique<Clip>();
            clip->length=input.length;clip->sourceChannels=input.sourceChannels;
            clip->channels[0]=std::move(input.left);
            if(input.sourceChannels==2)clip->channels[1]=std::move(input.right);
            else clip->channels[1]=clip->channels[0];
            const auto step=(clip->length+waveformWidth-1)/waveformWidth;
            for(unsigned i=0;i<waveformWidth;++i)
                for(unsigned j=0;j<step&&i*step+j<clip->length;++j)
                    for(unsigned c=0;c<2;++c)
                        clip->peaks[i]=std::max(clip->peaks[i],std::abs(clip->channels[c][i*step+j]));
            clip->waveformId=nextWaveformId++;
            total+=blocks;
            built[id]=std::move(clip);
        }
        if(projectOpenCancel.load(std::memory_order_acquire)||stopping.load(std::memory_order_acquire))
            return ProjectOpenStatus::cancelled;
        for(std::uint32_t id=0;id<trackCount;++id){
            if(!built[id])continue;
            if(projectOpenRegistrationFailure.load(std::memory_order_acquire)==id+1){
                projectOpenRegistrationFailure.store(0,std::memory_order_release);
                throw std::bad_alloc();
            }
            owned.push_back(std::move(built[id]));
            request->clips[id]=owned.back().get();
        }
        if(projectOpenCancel.load(std::memory_order_acquire)||stopping.load(std::memory_order_acquire)){
            rollbackProjectOpenClips(request);
            return ProjectOpenStatus::cancelled;
        }
        request->totalBlocks=total;
        return ProjectOpenStatus::accepted;
    } catch(std::bad_alloc&) {
        rollbackProjectOpenClips(request);
        return ProjectOpenStatus::outOfMemory;
    } catch(...) {
        rollbackProjectOpenClips(request);
        return ProjectOpenStatus::failed;
    }
}
void LoopBank::rollbackProjectOpenClips(ProjectOpenRequest* request) noexcept {
    if(!request)return;
    for(auto*& clip:request->clips){
        if(!clip)continue;
        const auto found=std::find_if(owned.begin(),owned.end(),[clip](const auto& item){return item.get()==clip;});
        if(found!=owned.end())owned.erase(found);
        clip=nullptr;
    }
}
bool LoopBank::installProjectOpen(ProjectOpenRequest& request) noexcept {
    if(request.replace){
        // Bound and reserve the retirement handoff before any live owner changes.
        // This read is conservative: only the worker consumes `retired`, so room
        // cannot shrink between this check and the pushes below.
        if(projectOpenRetirementFailure.exchange(false,std::memory_order_acq_rel))return false;
        unsigned required=0;
        for(const auto& track:tracks)required+=projectOpenRetirementLeases(track);
        constexpr unsigned retirementCapacity=511; // SpscQueue<Clip*,512> keeps one slot free.
        if(required>projectOpenRetirementBound||required>retirementCapacity
            ||retired.size()>retirementCapacity-required)return false;
    }
    if(request.hasEffects){
        if(request.effects.commitAfx&&!afx::validSnapshot(request.effects.afx))return false;
        // Prepare all staged graphs first. This mutates no audible owner; a
        // failure cancels only the staged bank.
        if(request.effects.bankRequest
            &&!prepareDeferredProjectBank(request.effects.bankRequest))return false;
        // The registry is installed before the chains that name its letters, but
        // only after the prepared graphs are ready and the snapshot validated.
        if(request.effects.commitAfx&&!setAfxRegistry(request.effects.afx)){
            if(request.effects.bankRequest)cancelDeferredProjectBank();
            return false;
        }
        if(request.effects.bankRequest
            &&!commitDeferredProjectBank(request.effects.bankRequest))return false;
    }
    undoSize=redoSize=0;
    if(request.replace){soloTrack=-1;residentBlocks=0;}
    for(std::uint32_t id=0;id<trackCount;++id){
        auto& track=tracks[id];
        const auto& input=request.tracks[id];
        auto* clip=request.clips[id];
        const auto removedBuffer=request.replace&&track.clip?track.clip->waveformId:0;
        if(request.replace){
            // Retire every admitted old lease at this boundary. A stopped track
            // cannot be using these sources; empty incoming IDs therefore clear
            // the old content exactly like a nonempty incoming ID replaces it.
            retire(track.clip);
            const auto undo=std::min<std::uint32_t>(track.info.undoCount,static_cast<std::uint32_t>(track.undo.size()));
            const auto redo=std::min<std::uint32_t>(track.info.redoCount,static_cast<std::uint32_t>(track.redo.size()));
            for(std::uint32_t i=0;i<undo;++i)retire(track.undo[i]);
            for(std::uint32_t i=0;i<redo;++i)retire(track.redo[i]);
            retire(track.reverseHold);retire(track.forwardHold);
            track.clip=nullptr;track.undo.fill(nullptr);track.redo.fill(nullptr);
            track.reverseHold=nullptr;track.forwardHold=nullptr;
            track.activeReverse=false;track.historyClock=false;
            track.queuedSourcePending=false;track.queuedSourceTicket=0;
            track.queuedSourcePhase=track.queuedStartFraction=0;track.queuedSourceReverse=false;
            track.queuedStoredEdit=track.multiplyQueued=track.multiplySource=track.multiplyCaptureSource=false;
            track.finalPlay=track.playWhileFinalizing=false;
            track.tailRemaining=track.blendRemaining=track.stoppedOutputRemaining=0;
            track.presetFadeRemaining=track.presetFadeLength=0;
            track.stoppedOutputLength=0;track.handoffDriveMask=0;track.handoffDriveOrderCount=0;
            track.handoffDriveRemaining=0;
            track.captureLength=track.captureOffset=track.blockCount=0;
            track.captureLatencyOffset=0;track.captureLatencyInitialized=false;
            track.startAt=track.endAt=0;track.plannedFrames=track.recordPrefix=0;
            track.recordMode=SyncMode::off;track.recordBarFrames=track.recordOrigin=track.recordStartSeconds=0;
            track.queuedGainAt=0;track.sourceStartFrame=track.sourceOffset=0;
            track.last=track.tail=track.blendFrom=track.stoppedOutputFrom=track.presetFadeFrom={};
        }
        // Advance every identity for every stable ID: an old pin, queued FX edit
        // or source replacement cannot target the newly opened project.
        ++track.storageVersion;++track.revision;++track.sourceRevision;++track.afxEpoch;++track.phaseEpoch;++track.clearEpoch;
        if(request.replace){
            // Retire the old analyser/window ownership before publishing any
            // replacement buffer. Incoming empty tracks need this receipt too.
            (*meterWindows)[id].reset();
            meterGraphTickets[id]=meterImmediateTickets[id]=0;meterGraphFrames[id]=0;
            meterPanicKnown[id]=false;meterQueuedIds[id]=meterQueuedBufferIds[id]=0;
            meterGraphEvents->publish(MeterGraphEventKind::cleared,id,0,frame,track.clearEpoch,removedBuffer);
        }
        const auto previousInfo=track.info;
        track.info=LoopView{};
        preservePerLoopFxMetadata(track.info,previousInfo);
        track.info.volume=input.volume;track.info.feedback=input.feedback;track.info.pan=input.pan;
        track.info.playbackRate=input.playbackRate;track.info.startDelay=input.startDelay;
        track.info.originalBpm=input.originalBpm;track.info.dynamicRecorded=input.dynamicRecorded;
        track.info.muted=input.muted;track.info.reverse=input.reverse;
        track.info.position=0;
        track.phase=0;track.phaseRate=1;track.rate=track.targetRate=1;
        track.rateRemaining=0;track.rateIncrement=0;track.panRemaining=0;
        if(request.replace){track.zigZRoute=0;track.gain=input.muted?0.0f:input.volume;}
        const float angle=input.pan*0.15707963267948966f;
        track.panTarget={input.pan==10?0.0f:std::cos(angle),input.pan==0?0.0f:std::sin(angle)};
        track.panGain=track.panTarget;
        if(clip){
            const auto blocks=(clip->length+blockFrames-1)/blockFrames;
            track.clip=clip;residentBlocks+=blocks;
            track.info.state=LoopState::stopped;
            track.info.length=clip->length;
            track.info.sourceChannels=clip->sourceChannels;
            track.phaseRate=effectiveRateFor(track,clip->length);
            track.rate=track.targetRate=static_cast<float>(track.phaseRate);
            resetMeter(track);
            publishMeterBuffer(id);
        } else {
            track.info.state=LoopState::empty;
            track.info.length=0;track.info.sourceChannels=2;
            resetMeter(track);
        }
    }
    if(freeCount)poolFull=false;
    // The validated MIDI intent joins this exact commit and cancels stale held/
    // learn work while the audio boundary still owns the new session. The hook
    // is non-failing; every fallible preparation already happened off audio.
    if(request.hasEffects&&request.effects.commitMidi)
        request.effects.commitMidi(request.effects.midiContext,
            request.effects.midiRevision,request.effects.midiLearnToken);
    if(request.hasEffects&&request.effects.commitMixer)
        request.effects.commitMixer(request.effects.mixerContext);
    // Publish the install boundary after every clip/control write. Ordinary
    // commands admitted earlier carry the previous value and are refused at
    // dispatch; commands admitted from now on target the installed project.
    projectOpenEpoch.fetch_add(1,std::memory_order_release);
    return true;
}
void LoopBank::publishProjectOpenResult(ProjectOpenStatus status) noexcept {
    auto* request=projectOpenClaim;
    auto& output=*projectOpenResult;
    output.requestId=request?request->requestId:0;
    output.generation=request?request->generation:audioGeneration.load(std::memory_order_acquire);
    output.status=status;output.frame=frame;output.sampleRate=rate;
    output.clearEpochs.fill(0);output.waveformIds.fill(0);
    output.arpRevisions.fill(0);output.delayRevisions.fill(0);output.reverbRevisions.fill(0);
    output.duskRevisions.fill(0);output.zigZRevisions.fill(0);output.grizRevisions.fill(0);
    output.fxSerials.fill(0);output.effectsRequest=0;
    output.effectsCommitted=false;output.afxCommitted=false;output.afxRevision=0;output.afxLetterMask=0;
    output.midiRevision=0;output.midiLearnToken=0;
    if(status==ProjectOpenStatus::accepted){
        for(std::uint32_t id=0;id<trackCount;++id){
            output.clearEpochs[id]=tracks[id].clearEpoch;
            output.waveformIds[id]=tracks[id].clip?tracks[id].clip->waveformId:0;
            output.arpRevisions[id]=tracks[id].info.arpSettingsRevision;
            output.delayRevisions[id]=tracks[id].info.delaySettingsRevision;
            output.reverbRevisions[id]=tracks[id].info.reverbSettingsRevision;
            output.duskRevisions[id]=tracks[id].info.duskSettingsRevision;
            output.zigZRevisions[id]=tracks[id].info.zigZSettingsRevision;
            output.grizRevisions[id]=tracks[id].info.grizSettingsRevision;
            output.fxSerials[id]=fxSerials[id];
        }
        if(request&&request->hasEffects){
            output.effectsRequest=request->effects.bankRequest;
            output.effectsCommitted=request->effects.bankRequest!=0;
            output.afxCommitted=request->effects.commitAfx;
            output.afxRevision=afxRevision;
            output.afxLetterMask=afxLetterMaskValue();
            output.midiRevision=request->effects.midiRevision;
            output.midiLearnToken=request->effects.midiLearnToken;
        }
    }
}
void LoopBank::reclaimProjectOpenDisposals() noexcept {
    ProjectOpenRequest* request=nullptr;
    while(projectOpenDisposals.pop(request)){
        rollbackProjectOpenClips(request);
        delete request;
        projectOpenOutstanding.fetch_sub(1,std::memory_order_acq_rel);
    }
    // Bounded fallback ownership never overwrites a previous request. Its
    // capacity is sufficient by construction: every request stays counted in
    // projectOpenOutstanding, so a full primary queue leaves this queue empty.
    while(projectOpenReclaims.pop(request)){
        rollbackProjectOpenClips(request);
        delete request;
        projectOpenOutstanding.fetch_sub(1,std::memory_order_acq_rel);
    }
}
void LoopBank::handOffProjectOpenDisposal(ProjectOpenRequest* request) noexcept {
    if(!request)return;
    if(projectOpenDisposals.push(request))return;
    if(projectOpenReclaims.push(request))return;
    // Unreachable while the admission bound holds: with four live allocations
    // at most, three may occupy the primary queue and one the fallback, so a
    // full primary always leaves fallback room. Retain ownership for the joined
    // prepare/destruction drain instead of deleting on the audio thread.
    projectOpenClaim=request;
}
void LoopBank::serviceProjectOpenWorker() noexcept {
    if(projectOpenState.load(std::memory_order_acquire)!=2)return;
    auto* request=projectOpenClaim;
    auto status=prepareProjectOpen(request);
    if(status==ProjectOpenStatus::accepted
        &&!stopping.load(std::memory_order_acquire)
        &&!projectOpenCancel.load(std::memory_order_acquire)){
        projectOpenState.store(3,std::memory_order_release);
        return;
    }
    if(status==ProjectOpenStatus::accepted){
        rollbackProjectOpenClips(request);
        status=ProjectOpenStatus::cancelled;
    }
    const bool ownedRequest=request!=nullptr;
    if(stopping.load(std::memory_order_acquire)){
        delete request;projectOpenClaim=nullptr;
        if(ownedRequest)projectOpenOutstanding.fetch_sub(1,std::memory_order_acq_rel);
        projectOpenState.store(0,std::memory_order_release);
        return;
    }
    publishProjectOpenResult(status);
    delete request;projectOpenClaim=nullptr;
    if(ownedRequest)projectOpenOutstanding.fetch_sub(1,std::memory_order_acq_rel);
    projectOpenState.store(4,std::memory_order_release);
}
void LoopBank::serviceProjectOpen() noexcept {
    const auto state=projectOpenState.load(std::memory_order_acquire);
    if(state==1){
        ProjectOpenRequest* request=nullptr;
        if(!projectOpenRequests.pop(request))return;
        if(!request){projectOpenState.store(0,std::memory_order_release);return;}
        auto status=ProjectOpenStatus::accepted;
        if(projectOpenCancel.load(std::memory_order_acquire))status=ProjectOpenStatus::cancelled;
        else if(request->generation!=audioGeneration.load(std::memory_order_acquire)
            ||!std::isfinite(request->sampleRate)||request->sampleRate!=rate)
            status=ProjectOpenStatus::stale;
        else if(request->cancellation!=loadCancellationValue())status=ProjectOpenStatus::cancelled;
        else if(request->editFence
            &&request->editRevision!=projectOpenEditRevision.load(std::memory_order_acquire))
            status=ProjectOpenStatus::stale;
        else if(request->hasEffects
            &&((request->effects.bankRequest
                    &&(!pendingArpBank.active||!pendingArpBank.deferCommit
                        ||pendingArpBank.request!=request->effects.bankRequest))
                ||(request->effects.commitAfx&&!afx::validSnapshot(request->effects.afx))))
            status=ProjectOpenStatus::stale;
        else {
            const auto target=projectOpenTargetState(request->replace);
            if(target==ProjectOpenStatus::nonempty)status=ProjectOpenStatus::nonempty;
            else if(!projectOpenPinsCurrent(*request))status=ProjectOpenStatus::stale;
            else status=target;
        }
        if(status==ProjectOpenStatus::accepted){
            projectOpenClaim=request;
            projectOpenState.store(2,std::memory_order_release);
            return;
        }
        projectOpenClaim=request;
        publishProjectOpenResult(status);
        projectOpenClaim=nullptr;
        handOffProjectOpenDisposal(request);
        projectOpenState.store(4,std::memory_order_release);
        return;
    }
    if(state!=3)return;
    auto* request=projectOpenClaim;
    auto status=ProjectOpenStatus::accepted;
    if(!request)status=ProjectOpenStatus::failed;
    else if(projectOpenCancel.load(std::memory_order_acquire))status=ProjectOpenStatus::cancelled;
    else if(request->generation!=audioGeneration.load(std::memory_order_acquire)
        ||!std::isfinite(request->sampleRate)||request->sampleRate!=rate)
        status=ProjectOpenStatus::stale;
    else if(request->cancellation!=loadCancellationValue())status=ProjectOpenStatus::cancelled;
    else if(request->editFence
        &&request->editRevision!=projectOpenEditRevision.load(std::memory_order_acquire))
        status=ProjectOpenStatus::stale;
    else if(request->hasEffects
        &&request->effects.bankRequest
        &&(!pendingArpBank.active||!pendingArpBank.deferCommit
            ||pendingArpBank.request!=request->effects.bankRequest))
        status=ProjectOpenStatus::stale;
    else if(request->hasEffects
        &&request->effects.bankRequest
        &&!projectBankReady(request->effects.bankRequest))
        return; // Storage worker still preparing; keep the claim, retry next block.
    else {
        const auto target=projectOpenTargetState(request->replace);
        if(target==ProjectOpenStatus::nonempty)status=ProjectOpenStatus::nonempty;
        else if(!projectOpenPinsCurrent(*request))status=ProjectOpenStatus::stale;
        else status=target;
        if(status==ProjectOpenStatus::accepted){
            // Empty-session installs draw from the whole pool. A replacement
            // retires the admitted stored take at the same boundary, so only the
            // incoming bound must fit; the old blocks are not double-counted.
            const auto used=request->replace?0u:residentBlocks;
            if(used>=totalBlocks||request->totalBlocks>totalBlocks-used)status=ProjectOpenStatus::outOfMemory;
        }
        if(status==ProjectOpenStatus::accepted)
            for(std::uint32_t id=0;id<trackCount;++id){
                const auto* clip=request->clips[id];
                if(request->tracks[id].present){
                    if(!clip||clip->length!=request->tracks[id].length
                        ||clip->sourceChannels!=request->tracks[id].sourceChannels)status=ProjectOpenStatus::failed;
                } else if(clip) status=ProjectOpenStatus::failed;
            }
        if(status==ProjectOpenStatus::accepted&&!installProjectOpen(*request))status=ProjectOpenStatus::failed;
    }
    if(status==ProjectOpenStatus::accepted&&request)
        for(auto*& clip:request->clips)clip=nullptr;
    publishProjectOpenResult(status);
    projectOpenClaim=nullptr;
    if(request)handOffProjectOpenDisposal(request);
    else projectOpenOutstanding.store(0,std::memory_order_release);
    projectOpenState.store(4,std::memory_order_release);
}
bool LoopBank::popProjectOpen(ProjectOpenResult& output) noexcept {
    if(projectOpenState.load(std::memory_order_acquire)!=4)return false;
    // Publish the complete accepted receipt, including the audio-owned effect
    // revisions and the MIDI transaction identity. The message owner adopts
    // exactly these values instead of re-deriving or resubmitting them.
    output=*projectOpenResult;
    projectOpenState.store(0,std::memory_order_release);
    return true;
}
void LoopBank::cancelProjectOpen() noexcept {
    requestProjectOpenCancellation();
}
void LoopBank::submitQueuedMeterGraph(std::uint32_t id,std::uint32_t ticket,std::uint64_t queueId,std::uint64_t bufferId,std::uint32_t generation) noexcept {
    if(!meterGraphEvents->current(generation))return;
    if(deferredMultiplyGraph.ticket==ticket&&ticket&&deferredMultiplyGraph.track==id
        &&deferredMultiplyGraph.queueId==queueId&&deferredMultiplyGraph.bufferId==bufferId)return; // Idempotent pending receipt.
    if(id<trackCount&&ticket&&queueId&&bufferId&&tracks[id].multiplyQueued&&waitingQueuedSource(tracks[id])
        &&tracks[id].queuedSourcePending&&job.track==id&&finalizationPending()
        &&ticket>meterGraphHighWater[id]&&queueId==meterQueuedIds[id]&&queueId!=meterQueuedWindowIds[id]
        &&meterQueuedBufferIds[id]==bufferId&&!deferredMultiplyGraph.ticket){
        deferredMultiplyGraph={id,ticket,generation,queueId,bufferId};return;
    }
    reportQueuedMeterGraph(startQueuedMeterGraph(id,ticket,queueId,bufferId),id,ticket,queueId,bufferId);
}
void LoopBank::acceptResult() noexcept {
    if(jobState.load(std::memory_order_acquire)!=3)return;
    auto& track=tracks[job.track];
    for(std::uint32_t i=0;i<job.blockCount;++i)freeBlocks[freeCount++]=job.blocks[i];
    const bool current=track.revision==job.revision&&track.info.state==LoopState::finalizing;
    // A stored-result edit worker holds an immutable copy of the take it started
    // from. An accepted history/replacement can install a newer stored generation
    // while it runs; that late result must never overwrite the newer PCM, receipt
    // or restored Redo entry. NORM edits the base in place, so its storage
    // generation also has to match; MERGE/MULT replace the base itself.
    const bool staleEdit=current&&job.edit&&(track.clip!=job.base||(job.normalize&&track.storageVersion!=job.baseVersion));
    if(current&&!staleEdit){
        const bool sourceMultiply=track.multiplySource&&track.finalPlay;
        const bool storedMultiply=job.multiply&&track.queuedStoredEdit;
        if(result&&sourceMultiply){
            const bool master=sync.settings.mode!=SyncMode::off&&(soloTrack<0||soloTrack==static_cast<int>(job.track));
            // Reserve the replacement and every overlap lease before installing PCM/history.
            if(track.storageVersion==std::numeric_limits<std::uint64_t>::max()
                ||!schedulePhase(track,job.track,static_cast<double>(frame)/rate+.005,master,true,result,&job.multiplyMetadata)){
                retire(result);result=nullptr;
            }else {freezeHistorySources(track,job.track);++track.storageVersion;}
        }
        if(result){
            // Like stopping Undo/Redo, original multiplyInstant replaces storage
            // without restarting the graph that still owns the STOP deadline.
            if(storedMultiply){
                const bool retainedSource=track.playWhileFinalizing||hasPreparedQueuedSource(track,true);
                if(retainedSource)freezeHistorySources(track,job.track);
                ++track.storageVersion;
                track.historyClock=retainedSource;
            }
            if(track.clip)residentBlocks-=(track.clip->length+blockFrames-1)/blockFrames;
            if(job.normalize||(job.merge&&job.edit))for(auto& voice:retainedSources){
                if(!voice.used||voice.reverse||voice.track!=job.track||voice.clip!=track.clip||voice.bufferVersion!=track.storageVersion)continue;
                result->leases.fetch_add(1,std::memory_order_relaxed);retire(voice.clip);voice.clip=result;
            }
            if(job.normalize||(job.merge&&job.edit)){
                const auto redirect=[&](Clip*& source,std::uint64_t version) noexcept {
                    if(source&&source==track.clip&&version==track.storageVersion){result->leases.fetch_add(1,std::memory_order_relaxed);retire(source);source=result;}
                };
                redirect(track.forwardHold,track.forwardVersion);
                for(unsigned at=phaseRead;at!=phaseWrite;at=(at+1)%phaseCapacity){auto& event=phaseEvents[at];
                    if(event.track==job.track&&event.epoch==track.phaseEpoch)redirect(event.forwardClip,event.bufferVersion);
                }
            }
            // Web Audio reverses into an independent source buffer. NORM edits
            // the stored buffer, leaving that playing reversed copy untouched.
            if(job.merge&&job.edit&&track.activeReverse&&!track.reverseHold){
                track.reverseHold=track.clip;track.reverseHold->leases.fetch_add(1,std::memory_order_relaxed);
            }
            if(job.edit&&!job.normalize)saveUndo(track,job.track,!job.multiply);
            else if((job.normalize||job.merge)&&resultChanged&&track.activeReverse&&!track.reverseHold)
                track.reverseHold=track.clip; // Transfer the old audio lease.
            else retire(track.clip);
            track.clip=result;
            resetMeter(track); // New/replaced take (record, merge, NORM/MULT) starts a fresh strip meter.
            // A recorded/replaced take is a new PCM identity: control edits
            // queued against the previous take must not land on this one. NORM
            // edits the same take and deliberately keeps the epoch.
            if(!job.normalize)++track.afxEpoch;
            residentBlocks+=(result->length+blockFrames-1)/blockFrames;
            track.info.length=result->length;
            if(job.merge){
                if(job.mergeNotify){
                    track.info.mergeSerial=nextMergeSerial++;
                    track.info.mergeSource=job.sourceTrack;
                    track.info.mergeSourceWaveform=job.sourceWaveform;
                    track.info.mergeSourceClearEpoch=job.sourceClearEpoch;
                }
                if(!job.edit){track.info.originalBpm=job.sourceBpm;track.info.dynamicRecorded=job.sourceDynamic;}
            }else track.info.mergeSerial=0;
            track.info.finalizationFailed=false;
        }else track.info.finalizationFailed=true;
        const bool queued=waitingQueuedSource(track);
        const bool play=track.finalPlay&&(job.edit||autoPlay);
        track.info.state=track.clip?(queued?LoopState::queued:play?(track.queuedStoredEdit&&track.endAt?LoopState::stopping:LoopState::playing):LoopState::stopped):LoopState::empty;
        const bool multipliedQueue=track.multiplyQueued;track.queuedStoredEdit=track.multiplyQueued=track.multiplySource=false;
        if(!track.clip)track.info.length=0;
        if(result){if(resultChanged){track.presetFadeRemaining=0;track.presetFadeLength=0;track.presetFadeFrom={};}if(sourceMultiply||(storedMultiply&&play))track.phaseRate=effectiveRateFor(track,result->length);else updateRate(track);if(!job.normalize&&!job.merge&&!multipliedQueue&&!sourceMultiply&&!storedMultiply){track.phase=0;track.info.position=0;restartSource(track);}
            if(resultChanged&&!sourceMultiply&&!storedMultiply&&!((job.normalize||job.merge)&&track.activeReverse))blend(track);}
        else if(sourceMultiply)updateRate(track,true); // A failed replacement leaves the surviving source in charge of accepted tempo controls.
        if(result)publishMeterBuffer(job.track,job.normalize||job.merge||multipliedQueue||storedMultiply); // Keep the immutable pending PLAY receipt.
    }else {
        if(staleEdit){
            // The newer take and its queued receipt win. Leave the finite
            // worker/queue flags coherent instead of a stuck finalizing state.
            const bool queued=waitingQueuedSource(track);
            track.queuedStoredEdit=track.multiplyQueued=track.multiplySource=false;
            track.info.state=track.clip?(queued?LoopState::queued
                :(track.finalPlay?(track.endAt?LoopState::stopping:LoopState::playing):LoopState::stopped)):LoopState::empty;
            track.finalPlay=track.playWhileFinalizing=false;
        }
        retire(result);
    }
    result=nullptr;jobState.store(0,std::memory_order_release);
    const auto deferred=deferredMultiplyGraph;deferredMultiplyGraph={};
    if(deferred.ticket)submitQueuedMeterGraph(deferred.track,deferred.ticket,deferred.queueId,deferred.bufferId,deferred.generation);
}
bool LoopBank::finish(Track& track) noexcept {
    if(track.info.state==LoopState::armed){cancelArmed(track);return true;}
    if(!capturing(track.info.state))return false;
    track.endAt=0;track.info.stopPending=false;
    if(!track.captureLength||(track.info.state==LoopState::multiplying&&track.captureLength<128)){
        for(std::uint32_t i=0;i<track.blockCount;++i)freeBlocks[freeCount++]=track.blocks[i];
        track.blockCount=track.captureLength=0;
        if(track.info.state==LoopState::recording)clear(track);
        else {track.info.state=track.multiplyCaptureSource&&track.startAt?LoopState::queued:LoopState::playing;track.multiplyCaptureSource=false;}
        return true;
    }
    if(finalizationPending())return false;
    job.blocks=track.blocks;job.blockCount=track.blockCount;job.length=track.captureLength;
    job.captureLatency=track.captureLatencyInitialized?track.captureLatencyOffset:0;
    job.track=static_cast<std::uint32_t>(&track-tracks.data());job.revision=track.revision;
    job.normalize=false;job.multiply=track.info.state==LoopState::multiplying;job.doubling=false;
    job.merge=false;
    const bool queuedCapture=track.multiplyCaptureSource;
    const bool waitingCapture=queuedCapture&&track.startAt;
    if(queuedCapture){track.multiplySource=true;
        job.multiplyMetadata={track.info.startDelay,track.info.reverse,effectiveRateFor(track,track.clip->length+job.length),sync.origin,
            sync.settings.mode!=SyncMode::off&&(soloTrack<0||soloTrack==static_cast<int>(job.track))};}
    track.multiplyCaptureSource=false;
    job.edit=track.info.state!=LoopState::recording;job.base=track.clip;job.baseLength=track.info.length;
    job.recordMode=track.recordMode;job.outputFrames=job.length;
    if(!job.edit){
        if(job.recordMode==SyncMode::fixed)job.outputFrames=track.plannedFrames;
        else if(job.recordMode==SyncMode::dynamic){
            const double bars=std::max(1.0,std::floor(job.length/track.recordBarFrames+0.5));
            job.outputFrames=static_cast<std::uint32_t>(std::min(static_cast<double>(job.length),std::floor(bars*track.recordBarFrames+0.5)));
        }
    }
    if(job.edit)job.base->leases.fetch_add(1,std::memory_order_relaxed);
    job.feedback=track.info.state==LoopState::substituting?0.0:track.info.feedback;job.offset=track.captureOffset;
    track.blockCount=0;track.captureLength=0;track.captureLatencyOffset=0;track.captureLatencyInitialized=false;
    track.finalPlay=true;track.playWhileFinalizing=job.edit&&!waitingCapture;
    track.info.state=LoopState::finalizing;
    jobState.store(1,std::memory_order_release);return true;
}
void LoopBank::blend(Track& track) noexcept {track.blendFrom=track.last;track.blendRemaining=fadeLength;}
bool LoopBank::setStartDelay(std::uint32_t id,double value) noexcept {
    if(id>=trackCount||!std::isfinite(value)||value<0||value>1)return false;
    tracks[id].info.startDelay=value;return true;
}
bool LoopBank::clearMergedSource(std::uint32_t id,double serial) noexcept {
    if(id>=trackCount||!std::isfinite(serial)||serial<1||serial!=std::floor(serial)||serial>9007199254740991.0)return false;
    const auto& merged=tracks[id].info;
    if(merged.mergeSerial!=static_cast<std::uint64_t>(serial)||merged.mergeSource>=trackCount)return false;
    auto& source=tracks[merged.mergeSource];
    if(!source.clip||source.clip->waveformId!=merged.mergeSourceWaveform||source.clearEpoch!=merged.mergeSourceClearEpoch||
       (source.info.state!=LoopState::playing&&source.info.state!=LoopState::stopped&&source.info.state!=LoopState::queued&&source.info.state!=LoopState::stopping))return false;
    ++source.clearEpoch;clear(source);return true;
}
void LoopBank::restartSource(Track& track,bool preparedQueue) noexcept {
    track.stoppedOutputRemaining=0;
    // Source restarts keep intentional persistent DSP and any live transition
    // state; only the priming ring is invalid.
    resetCompressorPriming(static_cast<unsigned>(&track-tracks.data()));
    if(hasPlaybackSource(track))++track.sourceRevision;
    // Activating an already constructed source at its grid must not cancel a
    // Start replacement scheduled while that source was still inaudible.
    if(!preparedQueue)invalidatePhase(track);
    track.info.stuttering=track.info.stutterClock=false;track.historyClock=preparedQueue&&track.historyClock;
    // An early graph already constructed its reversed AudioBuffer. NORM must
    // not replace that snapshot when the inaudible source reaches its grid.
    if(!preparedQueue){retire(track.reverseHold);track.reverseHold=nullptr;retire(track.forwardHold);track.forwardHold=nullptr;}
    // A queued source can reach its start grid with a later STOP already armed.
    // It still needs the same initial phase and reverse buffer as a playing source.
    const bool starting=track.info.state==LoopState::playing||track.info.state==LoopState::stopping
        ||(track.info.state==LoopState::multiplying&&track.multiplyCaptureSource)
        ||(track.info.state==LoopState::finalizing&&(track.queuedStoredEdit||track.multiplySource)&&track.playWhileFinalizing);
    track.activeReverse=starting&&(preparedQueue?track.queuedSourceReverse:track.info.reverse);
    if(track.clip&&starting){
        if(!preparedQueue){track.rate=track.targetRate=static_cast<float>(track.phaseRate);track.rateRemaining=0;track.rateIncrement=0;}
        const double length=playbackClip(track)->length,shift=track.info.startDelay*length;
        const double offset=sync.settings.mode!=SyncMode::off?(static_cast<double>(frame)-sync.origin)*track.phaseRate-shift:shift;
        track.phase=preparedQueue?track.queuedSourcePhase:std::fmod(offset,length);if(track.phase<0)track.phase+=length;
        track.info.position=static_cast<std::uint32_t>(track.phase);
        track.sourceStartFrame=static_cast<double>(frame);track.sourceOffset=track.phase;
    }
}
void LoopBank::admitQueuedSource(Track& track) noexcept {
    if(!track.queuedSourcePending)return;
    track.queuedSourcePending=false;
    // A fresh source takes the current AudioParam value, not an old source ramp.
    track.rate=track.targetRate;track.rateRemaining=0;track.rateIncrement=0;
    if(waitingQueuedSource(track)&&track.startAt&&frame>=track.startAt){
        if(track.info.state==LoopState::finalizing)track.playWhileFinalizing=true;
        else track.info.state=LoopState::playing;
        track.startAt=0;
        track.presetFadeRemaining=0;track.presetFadeLength=0;track.presetFadeFrom={};
        track.tailRemaining=0;restartSource(track);blend(track);
    }else if(waitingQueuedSource(track)&&track.startAt&&track.clip){
        // WebAudio constructs the future source now. Metadata-only Start and
        // Reverse edits cannot rewrite that source when its grid arrives.
        const double length=track.clip->length,shift=track.info.startDelay*length;
        const double offset=sync.settings.mode!=SyncMode::off?(static_cast<double>(track.startAt)-sync.origin)*track.phaseRate-shift:shift;
        track.queuedSourcePhase=std::fmod(offset,length);if(track.queuedSourcePhase<0)track.queuedSourcePhase+=length;
        track.queuedSourceReverse=track.info.reverse;
        if(track.queuedSourceReverse){
            retire(track.reverseHold);track.reverseHold=track.clip;
            track.reverseHold->leases.fetch_add(1,std::memory_order_relaxed);
        }
    }
}
void LoopBank::saveUndo(Track& track,std::uint32_t id,bool global) noexcept {
    if(track.info.undoCount==track.undo.size()){
        retire(track.undo[0]);std::move(track.undo.begin()+1,track.undo.end(),track.undo.begin());
        --track.info.undoCount;(void)remove(undoOrder,undoSize,id,false);
    }
    track.undo[track.info.undoCount++]=track.clip; // Transfer current audio lease into history.
    for(std::uint32_t i=0;i<track.info.redoCount;++i)retire(track.redo[i]);
    track.redo.fill(nullptr);track.info.redoCount=0;
    if(global){append(undoOrder,undoSize,id);redoSize=0;}
}
void LoopBank::freezeHistorySources(Track& track,std::uint32_t id) noexcept {
    // Construction captures an AudioBuffer identity, independently of storage.
    const bool reverse=hasPreparedQueuedSource(track,true)?track.queuedSourceReverse:track.activeReverse;
    auto*& held=reverse?track.reverseHold:track.forwardHold;
    if(!held){held=track.clip;held->leases.fetch_add(1,std::memory_order_relaxed);if(!reverse)track.forwardVersion=track.storageVersion;}
    for(unsigned at=phaseRead;at!=phaseWrite;at=(at+1)%phaseCapacity){auto& event=phaseEvents[at];
        if(event.track==id&&event.epoch==track.phaseEpoch&&!event.reverse&&!event.forwardClip){
            event.forwardClip=track.clip;event.forwardClip->leases.fetch_add(1,std::memory_order_relaxed);
        }
    }
}
bool LoopBank::restore(Track& track,std::uint32_t id,bool redo) noexcept {
    auto& from=redo?track.redo:track.undo;auto& to=redo?track.undo:track.redo;
    auto& fromCount=redo?track.info.redoCount:track.info.undoCount;
    auto& toCount=redo?track.info.undoCount:track.info.redoCount;
    const bool prebirth=track.info.state==LoopState::queued&&track.queuedSourcePending&&!track.queuedSourceTicket;
    const bool stopping=track.info.state==LoopState::stopping
        ||(track.info.state==LoopState::queued&&track.info.stopPending&&hasPreparedQueuedSource(track,true));
    const bool running=track.info.state==LoopState::playing||hasPreparedQueuedSource(track);
    // A stored-result edit worker (NORM, MERGE or MULT) holds an immutable copy
    // of this take and the queued PLAY receipt that names it. Replacing the
    // stored PCM under it would invalidate both, so history waits for the
    // bounded edit instead.
    if(finalizationPending()&&job.edit&&job.track==id)return false;
    if(!track.clip||!fromCount||toCount>=to.size()||track.storageVersion==std::numeric_limits<std::uint64_t>::max()||(!running&&track.info.state!=LoopState::stopped&&!prebirth&&!stopping))return false;
    const auto restored=from[fromCount-1];
    if(restored->length>track.clip->length&&restored->length-track.clip->length>growthRoom(track))return false;
    if(running){
        const bool master=sync.settings.mode!=SyncMode::off&&(soloTrack<0||soloTrack==static_cast<int>(id));
        // Reserve every event/overlap lease before mutating storage or history.
        if(!schedulePhase(track,id,static_cast<double>(frame)/rate+.005,master,true,restored))return false;
    }
    // Original history does not restart a stopping graph. Keep its immutable
    // source independently of the restored stored buffer, including forward PCM.
    if(running||stopping)freezeHistorySources(track,id);
    residentBlocks-=(track.clip->length+blockFrames-1)/blockFrames;
    ++track.storageVersion; // JS history restores a distinct buffer object, even when native immutable PCM is shared.
    to[toCount++]=track.clip;track.clip=from[--fromCount];from[fromCount]=nullptr;
    track.info.mergeSerial=0;
    residentBlocks+=(track.clip->length+blockFrames-1)/blockFrames;
    track.info.length=track.clip->length;track.info.finalizationFailed=false;
    if(stopping)track.historyClock=true; // Visual clock uses the restored duration, not the retained audio cursor.
    if(running||stopping)track.phaseRate=effectiveRateFor(track,track.clip->length);else updateRate(track);
    if(redo){if(remove(redoOrder,redoSize,id,true))append(undoOrder,undoSize,id);}
    else if(remove(undoOrder,undoSize,id,true))append(redoOrder,redoSize,id);
    resetMeter(track); // Undo/Redo replaces the audible PCM source.
    publishMeterBuffer(id,prebirth);
    return true;
}
void LoopBank::startStoppedOutputTail(Track& track) noexcept {
    const auto& comp=(*compressors)[static_cast<unsigned>(&track-tracks.data())];
    if(!comp.filter.transitioning()&&!comp.removal&&!track.presetFadeRemaining)return;
    track.stoppedOutputFrom=track.lastOutput;
    track.stoppedOutputLength=track.stoppedOutputRemaining=fadeLength;
}
void LoopBank::stop(Track& track) noexcept {
    // STOP/STOP ALL owns the end of the live bank bridge. The 20 ms bridge is
    // longer than the established 5 ms stop tail, so a stale held output must be
    // retired here instead of being applied after STOP's own fade.
    // Pin the actual audible bridge output before retiring the bridge. The
    // raw source tail may have a different phase, gain or effect history.
    startStoppedOutputTail(track);
    track.presetFadeRemaining=0;track.presetFadeLength=0;track.presetFadeFrom={};
    track.handoffDriveMask=0;track.handoffDriveOrderCount=0;track.handoffDriveRemaining=0;
    clearRetained(track);
    // STOP keeps its intentional output tail, but a later live enable must not
    // prime from obsolete pre-stop input, and any live transition is cancelled.
    resetCompressorState(static_cast<unsigned>(&track-tracks.data()));
    if(hasPlaybackSource(track))++track.sourceRevision;
    track.info.mergeSerial=0;
    if(track.info.state==LoopState::finalizing&&job.merge&&job.track==static_cast<std::uint32_t>(&track-tracks.data()))job.mergeNotify=false;
    track.info.stuttering=track.info.stutterClock=false;track.historyClock=false;
    if(track.info.state==LoopState::armed){cancelArmed(track);return;}
    track.queuedSourceTicket=0;
    track.rate=track.targetRate=static_cast<float>(track.phaseRate);track.rateRemaining=0;track.rateIncrement=0;
    track.queuedGainAt=0;
    track.queuedSourcePending=false;track.startAt=track.endAt=0;invalidatePhase(track);track.info.stopPending=false;
    if(capturing(track.info.state))(void)finish(track);
    if(track.info.state==LoopState::finalizing){track.finalPlay=false;track.playWhileFinalizing=false;}
    else if(track.info.state!=LoopState::empty)track.info.state=LoopState::stopped;
    retire(track.reverseHold);track.reverseHold=nullptr;retire(track.forwardHold);track.forwardHold=nullptr;track.activeReverse=false;
    track.tail=track.last;track.tailRemaining=fadeLength;track.phase=0;track.info.position=0;
}
void LoopBank::cutQueuedSource(Track& track) noexcept {
    stop(track);
    // AudioGraph.cleanup disconnects its nodes immediately, without STOP's tail.
    track.last=track.tail=track.blendFrom={};track.tailRemaining=track.blendRemaining=0;
    track.stoppedOutputRemaining=track.stoppedOutputLength=0;track.stoppedOutputFrom={};
}
void LoopBank::cancelArmed(Track& track) noexcept {
    // Original stopRecording cancels the take, not its configured effects.
    // Main CANCEL uses finish; CLI/MIDI/panic may use stop. DEL still calls
    // clear() directly. Reconstruct runtime filters on their next tick.
    const auto settings=track.info.equalizer;const auto request=track.info.eqRequest;
    const auto compressor=track.info.compressor;const auto compressorRequest=track.info.compressorRequest;
    const auto drive=track.info.drives;const auto driveRequest=track.info.driveRequest;
    const auto chain=track.info.signalChain;const auto chainRequest=track.info.chainRequest;
    const auto arp=track.info.arp;const auto arpRevision=track.info.arpSettingsRevision;const auto arpRequest=track.info.arpRequest;
    const auto delay=track.info.delay;const auto delayRevision=track.info.delaySettingsRevision;const auto delayRequest=track.info.delayRequest;
    const auto reverb=track.info.reverb;const auto reverbRevision=track.info.reverbSettingsRevision;const auto reverbRequest=track.info.reverbRequest;
    const auto dusk=track.info.dusk;const auto duskRevision=track.info.duskSettingsRevision;const auto duskRequest=track.info.duskRequest;
    clear(track,true);track.info.signalChain=chain;track.info.chainRequest=chainRequest;track.info.equalizer=settings;track.info.eqRequest=request;
    track.info.compressor=compressor;track.info.compressorRequest=compressorRequest;
    track.info.drives=drive;track.info.driveRequest=driveRequest;
    track.info.arp=arp;track.info.arpSettingsRevision=arpRevision;track.info.arpRequest=arpRequest;
    track.info.delay=delay;track.info.delaySettingsRevision=delayRevision;track.info.delayRequest=delayRequest;
    track.info.reverb=reverb;track.info.reverbSettingsRevision=reverbRevision;track.info.reverbRequest=reverbRequest;
    track.info.dusk=dusk;track.info.duskSettingsRevision=duskRevision;track.info.duskRequest=duskRequest;
}
void LoopBank::clear(Track& track,bool preserveArp) noexcept {
    const auto pendingLoadTrack=loadClaim?loadClaim->track:trackCount;
    if(loadState.load(std::memory_order_acquire)!=0&&pendingLoadTrack==static_cast<std::uint32_t>(&track-tracks.data()))
        loadCancel.store(true,std::memory_order_release);
    startStoppedOutputTail(track);
    track.presetFadeRemaining=0;track.presetFadeLength=0;track.presetFadeFrom={};
    track.handoffDriveMask=0;track.handoffDriveOrderCount=0;track.handoffDriveRemaining=0;
    cancelArpBank(static_cast<unsigned>(&track-tracks.data()));
    // DEL/clear invalidates every control edit queued against the old take.
    ++track.afxEpoch;
    (*equalizers)[static_cast<unsigned>(&track-tracks.data())]={};
    (*compressors)[static_cast<unsigned>(&track-tracks.data())]={};
    (*drives)[static_cast<unsigned>(&track-tracks.data())]={};
    track.historyClock=false;
    clearRetained(track);
    const auto removedBuffer=track.clip?track.clip->waveformId:0;
    ++track.sourceRevision;
    track.queuedSourcePending=false;
    track.queuedSourceTicket=0;
    track.queuedGainAt=0;
    invalidatePhase(track);++track.revision;track.startAt=track.endAt=0;track.plannedFrames=0;
    for(std::uint32_t i=0;i<track.info.undoCount;++i)retire(track.undo[i]);
    for(std::uint32_t i=0;i<track.info.redoCount;++i)retire(track.redo[i]);
    track.undo.fill(nullptr);track.redo.fill(nullptr);
    const auto historyId=static_cast<std::uint32_t>(&track-tracks.data());
    forget(undoOrder,undoSize,historyId);forget(redoOrder,redoSize,historyId);
    retire(track.reverseHold);track.reverseHold=nullptr;retire(track.forwardHold);track.forwardHold=nullptr;track.activeReverse=false;
    track.tail=track.last;track.tailRemaining=fadeLength;
    for(std::uint32_t i=0;i<track.blockCount;++i)freeBlocks[freeCount++]=track.blocks[i];
    track.blockCount=track.captureLength=0;track.captureLatencyOffset=0;track.captureLatencyInitialized=false;
    if(track.clip){residentBlocks-=(track.clip->length+blockFrames-1)/blockFrames;retire(track.clip);track.clip=nullptr;}
    const auto id=static_cast<std::uint32_t>(&track-tracks.data());
    if(preserveArp)cancelArpStorage(id);
    else {arpStorage->clear(id);pendingArpSettings[id]={};}
    if(preserveArp)resetDelay(id);
    else {cancelDelay(id);delayStorage->clear(id);}
    if(preserveArp)resetReverb(id);
    else {cancelReverb(id);reverbStorage->clear(id);}
    if(!preserveArp)(void)(*dusks)[id].set(DuskSettings{});
    (*dusks)[id].reset();
    (*zigzs)[id].reset();
    (*grizs)[id].reset();
    for(auto& kernel:(*afxKernels)[id])kernel.reset();
    track.zigZRoute=0;
    (*meterWindows)[id].reset();meterGraphTickets[id]=meterImmediateTickets[id]=0;meterGraphFrames[id]=0;
    meterPanicKnown[id]=false;
    meterQueuedIds[id]=meterQueuedBufferIds[id]=0;
    meterGraphEvents->publish(MeterGraphEventKind::cleared,id,0,frame,track.clearEpoch,removedBuffer);
    if(soloTrack==static_cast<int>(id))soloTrack=-1;
    (void)apply(LoopAction::pan,id,5);
    const bool muted=track.info.muted;track.info=LoopView{};track.info.muted=muted;
    resetMeter(track); // A cleared/reused strip must never retain a stale loud hold.
    track.phase=0;track.phaseRate=1;track.rate=track.targetRate=1;track.rateRemaining=0;track.playWhileFinalizing=track.queuedStoredEdit=track.multiplyQueued=track.multiplySource=track.multiplyCaptureSource=false;
    if(freeCount)poolFull=false;
}
bool LoopBank::apply(LoopAction action,std::uint32_t id,float value) noexcept {
    if(action==LoopAction::stopAll){
        // Publish the load barrier before touching the in-flight adoption. A
        // preparation admitted before this sample must never install later.
        cancelLoads();
        if(loadState.load(std::memory_order_acquire)!=0)loadCancel.store(true,std::memory_order_release);
        cancelArpBank();for(unsigned next=0;next<trackCount;++next){
        // Pending message intent survives the audible grid. That transition is
        // not proof that the independent queued graph callback was delivered.
        if(meterQueuedIds[next])publishMeterQueueEnd(next,MeterGraphEventKind::queuedCancel);
        else publishMeterPanic(next);
        stop(tracks[next]);
        auto& eq=(*equalizers)[next];eq={};(void)eq.filter.prepare(rate,tracks[next].info.equalizer.values,frame);eq.prepared=true;
        auto& comp=(*compressors)[next];comp={};(void)comp.filter.prepare(rate,tracks[next].info.compressor.values,frame);comp.prepared=true;
        resetDrives(next);
        resetDelay(next);
        resetReverb(next);
        resetDusk(next);
        resetZigZ(next);
        resetGriz(next);
        for(auto& kernel:(*afxKernels)[next])kernel.reset();
        if(tracks[next].info.arp.enabled){cancelArpStorage(next);if(auto* graph=arpStorage->graph(next))(void)graph->reset(tracks[next].info.arp.seed,frame);}
        }return true;}
    if(action==LoopAction::clearAll){undoSize=redoSize=0;for(auto& track:tracks){++track.clearEpoch;clear(track);}return true;}
    if(action==LoopAction::undoGlobal){const int next=nextUndo();return next>=0&&restore(tracks[next],static_cast<std::uint32_t>(next),false);}
    if(action==LoopAction::redoGlobal){const int next=nextRedo();return next>=0&&restore(tracks[next],static_cast<std::uint32_t>(next),true);}
    if(id>=trackCount)return false;
    auto& t=tracks[id];auto& s=t.info.state;
    switch(action){
        case LoopAction::clearMergedSource:return clearMergedSource(id,value);
        case LoopAction::merge: {
            if(!std::isfinite(value)||value<0||value>=trackCount||value!=std::floor(value))return false;
            const auto sourceId=static_cast<std::uint32_t>(value);
            if(sourceId==id||hasCapture()||(s!=LoopState::empty&&s!=LoopState::playing&&s!=LoopState::stopped&&s!=LoopState::queued&&s!=LoopState::stopping))return false;
            const auto& source=tracks[sourceId];
            // Stored source PCM is independent of its pending PLAY/graph. Pin
            // only the clip; do not reset the source receipt, phase or grid.
            if(!source.clip||(source.info.state!=LoopState::playing&&source.info.state!=LoopState::stopped&&source.info.state!=LoopState::queued&&source.info.state!=LoopState::stopping))return false;
            if(!t.clip&&source.clip->length>available())return false;
            job.blockCount=0;job.length=0;job.offset=0;job.captureLatency=0;job.track=id;job.revision=t.revision;
            job.base=t.clip;job.baseLength=t.info.length;job.edit=t.clip!=nullptr;
            job.normalize=job.multiply=job.doubling=false;job.merge=job.mergeNotify=true;
            job.outputFrames=source.clip->length;job.mergeSource=source.clip;
            job.sourceTrack=sourceId;job.sourceClearEpoch=source.clearEpoch;
            job.sourceWaveform=source.clip->waveformId;
            job.sourceBpm=source.info.originalBpm;job.sourceDynamic=source.info.dynamicRecorded;
            if(job.base)job.base->leases.fetch_add(1,std::memory_order_relaxed);
            job.mergeSource->leases.fetch_add(1,std::memory_order_relaxed);
            // The in-place worker also retains an already audible STOP deadline.
            t.queuedStoredEdit=s==LoopState::queued||s==LoopState::stopping;
            t.finalPlay=s==LoopState::playing||t.queuedStoredEdit;t.playWhileFinalizing=s==LoopState::playing||s==LoopState::stopping;t.info.finalizationFailed=false;
            s=LoopState::finalizing;jobState.store(1,std::memory_order_release);return true;
        }
        case LoopAction::multiply: {
            if(value!=0&&value!=1)return false;
            if(s==LoopState::multiplying)return finish(t);
            const bool prebirth=s==LoopState::queued&&t.queuedSourcePending&&!t.queuedSourceTicket&&!t.info.stopPending;
            const bool queuedCapture=value==1&&(hasPreparedQueuedSource(t)||(s==LoopState::playing&&t.queuedGainAt>frame));
            const bool sourceDouble=value==0&&(hasPreparedQueuedSource(t)||s==LoopState::playing);
            const bool stopping=s==LoopState::stopping||(s==LoopState::queued&&t.info.stopPending&&hasPreparedQueuedSource(t,true));
            if(!t.clip||(s!=LoopState::playing&&s!=LoopState::stopped&&!stopping&&!prebirth&&!sourceDouble&&!queuedCapture)||hasCapture())return false;
            if(stopping&&t.storageVersion==std::numeric_limits<std::uint64_t>::max())return false;
            if((s==LoopState::playing||sourceDouble||queuedCapture)&&(std::abs(t.info.playbackRate-1)>0.01f||(!sourceDouble&&t.rateRemaining)))return false;
            if((s==LoopState::playing||queuedCapture)&&value==1){
                if(!freeCount||growthRoom(t)<128)return false;
                if(!queuedCapture)invalidatePhase(t);
                t.multiplyCaptureSource=queuedCapture;
                t.captureLength=t.captureOffset=0;t.captureLatencyOffset=0;t.captureLatencyInitialized=false;
                t.info.finalizationFailed=false;s=LoopState::multiplying;poolFull=false;return true;
            }
            if(t.clip->length>growthRoom(t))return false;
            job.blockCount=0;job.length=0;job.offset=0;job.captureLatency=0;job.track=id;job.revision=t.revision;
            job.base=t.clip;job.baseLength=t.info.length;job.edit=true;job.normalize=false;job.multiply=job.doubling=true;
            job.merge=false;job.multiplyMetadata={t.info.startDelay,t.info.reverse,
                effectiveRateFor(t,t.clip->length*2),sync.origin,
                sync.settings.mode!=SyncMode::off&&(soloTrack<0||soloTrack==static_cast<int>(id))};
            job.base->leases.fetch_add(1,std::memory_order_relaxed);
            if(!sourceDouble&&!stopping)invalidatePhase(t);
            t.queuedStoredEdit=stopping;
            t.multiplyQueued=prebirth;t.multiplySource=sourceDouble;
            t.finalPlay=s==LoopState::playing||prebirth||sourceDouble||stopping;t.playWhileFinalizing=s==LoopState::playing||s==LoopState::stopping;t.info.finalizationFailed=false;
            s=LoopState::finalizing;jobState.store(1,std::memory_order_release);return true;
        }
        case LoopAction::undo:return restore(t,id,false);
        case LoopAction::redo:return restore(t,id,true);
        case LoopAction::record: {
            if(s!=LoopState::empty||!available()||hasCapture())return false;
            t.recordMode=sync.settings.mode;t.recordBarFrames=sync.barFrames();t.recordOrigin=sync.origin;t.plannedFrames=t.recordPrefix=0;
            if(t.recordMode==SyncMode::fixed){
                const double length=std::floor(sync.loopFrames()+0.5);
                if(length>available()||length<1)return false;
                t.plannedFrames=static_cast<std::uint32_t>(length);
            }
            t.phaseRate=1;t.info.playbackRate=t.rate=t.targetRate=1;t.rateRemaining=0;t.captureLength=t.captureOffset=0;
            t.captureLatencyOffset=0;t.captureLatencyInitialized=false;
            t.info.length=t.info.position=0;t.phase=0;t.info.finalizationFailed=false;
            t.info.captureStartFrame=frame;
            t.info.originalBpm=sync.settings.bpm;t.info.dynamicRecorded=t.recordMode==SyncMode::dynamic;
            s=LoopState::recording;poolFull=false;
            if(t.recordMode==SyncMode::fixed){
                double start=sync.nextGridSeconds(frame);
                if((sync.settings.countIn||sync.settings.countInAudio)&&start-static_cast<double>(frame)/rate<sync.barFrames()/rate*0.75)start+=sync.barFrames()/rate;
                t.recordStartSeconds=start;t.startAt=SyncClock::deadline(start*rate);
                // The unchanged extractor floors (targetTime - firstWorkletTime)*rate.
                // Preserve the preceding sample(s) when that falls before the
                // first deadline sample, including floating-point integer edges.
                const double first=static_cast<double>(frame)+std::floor((start-static_cast<double>(frame)/rate)*rate);
                t.recordPrefix=static_cast<std::uint32_t>(std::clamp(static_cast<double>(t.startAt)-first,0.0,2.0));
                t.endAt=t.startAt+t.plannedFrames+static_cast<std::uint64_t>(std::floor(rate*0.02));s=LoopState::armed;
            }
            return true;
        }
        case LoopAction::finish:
            if(s==LoopState::recording&&t.recordMode==SyncMode::dynamic&&!t.info.stopPending){
                const double end=t.recordOrigin+(std::floor((static_cast<double>(frame)-t.recordOrigin)/t.recordBarFrames)+1)*t.recordBarFrames;
                if(end-frame>rate*0.05){t.endAt=SyncClock::deadline(end);t.info.stopPending=true;return true;}
            }
            return finish(t);
        case LoopAction::stopImmediate:
            // The audible grid does not deliver the independent message callback.
            if(meterQueuedIds[id])publishMeterQueueEnd(id,MeterGraphEventKind::queuedStop);else publishImmediateMeterStop(id);
            stop(t);return true;
        case LoopAction::dusk:
            return false; // Dusk uses the validated setDusk path, not scalar apply.
        case LoopAction::zigZ:
            return false; // Z uses the validated setZigZ path, not scalar apply.
        case LoopAction::griz:
            return false; // G uses the validated setGriz path, not scalar apply.
        case LoopAction::stop:
            if((s==LoopState::playing||(s==LoopState::queued&&!t.info.stopPending&&!meterQueuedIds[id]&&meterImmediateTickets[id]
                &&meterImmediateTickets[id]==meterGraphTickets[id]))&&sync.settings.mode!=SyncMode::off){
                const double target=sync.nextGridSeconds(frame);
                // A replacement already scheduled by the healthy graph still
                // starts before its STOP deadline. stop() retires later events.
                // A graph can exist before its future source starts. Keep the
                // queued audio gate until startAt; stopping would render early.
                if(s==LoopState::queued)t.info.stopPending=true;else s=LoopState::stopping;
                t.endAt=SyncClock::deadline(target*rate);
                publishMeterStop(id,MeterGraphEventKind::scheduledStop,target-static_cast<double>(frame)/rate);return true;
            }
            // Sync may be disabled after the audio grid but before message birth.
            if(meterQueuedIds[id])publishMeterQueueEnd(id,MeterGraphEventKind::queuedStop);else publishImmediateMeterStop(id);
            stop(t);return true;
        case LoopAction::clear:++t.clearEpoch;clear(t);return true;
        case LoopAction::play:
            if(s!=LoopState::stopped||!t.clip)return false;
            if(sync.settings.mode!=SyncMode::off){
                const double grid=sync.nextGridSeconds(frame);
                meterPanicKnown[id]=false;t.queuedSourcePending=queuedStartMode==QueuedStartMode::messageCallback;
                s=LoopState::queued;t.startAt=SyncClock::deadline(grid*rate);t.queuedStartFraction=static_cast<double>(t.startAt)-grid*rate;
                publishMeterQueue(id,std::max(0.0,grid-static_cast<double>(frame)/rate-.1));return true;
            }
            s=LoopState::playing;t.phase=0;t.info.position=0;t.tailRemaining=0;restartSource(t);blend(t);publishImmediateMeterPlay(id);return true;
        case LoopAction::trackerPlay: {
            if(!t.clip||s==LoopState::playing)return false;
            // Capturing/armed/finalizing states belong to the existing
            // owners; a tracker edge must not tear them down.
            if(s==LoopState::recording||s==LoopState::armed||s==LoopState::overdubbing
                ||s==LoopState::substituting||s==LoopState::multiplying||s==LoopState::finalizing)return false;
            if(s==LoopState::queued||s==LoopState::stopping)cutQueuedSource(t);
            else if(s!=LoopState::stopped)return false;
            // A tracker row deadline is already on the native musical grid.
            // Start at this exact sample with the reference start-phase policy
            // instead of waiting for a second grid lead.
            t.queuedSourcePending=false;t.queuedGainAt=0;t.info.stopPending=false;
            s=LoopState::playing;t.phase=0;t.info.position=0;t.tailRemaining=0;
            restartSource(t);blend(t);publishImmediateMeterPlay(id);return true;
        }
        case LoopAction::trackerRestart: {
            if(!t.clip||s!=LoopState::playing)return false;
            // Reference tracker ON calls Loop.restart(rowTime): preserve
            // startDelay and replace the source at the exact row sample.
            const bool master=sync.settings.mode!=SyncMode::off&&(soloTrack<0||soloTrack==static_cast<int>(id));
            return schedulePhase(t,id,static_cast<double>(frame)/rate,master,true);
        }
        case LoopAction::overdub:
        case LoopAction::substitute:
            if(s!=LoopState::playing||!t.clip||hasCapture()||t.info.playbackRate!=1||t.rateRemaining)return false;
            invalidatePhase(t);t.captureLength=0;t.captureOffset=t.info.position;
            t.captureLatencyOffset=0;t.captureLatencyInitialized=false;t.info.finalizationFailed=false;
            s=action==LoopAction::overdub?LoopState::overdubbing:LoopState::substituting;return true;
        case LoopAction::volume:
            if(!std::isfinite(value)||value<0||value>2)return false;
            t.info.volume=value;return true;
        case LoopAction::feedback:
            if(!std::isfinite(value)||value<0||value>1)return false;
            t.info.feedback=value;return true;
        case LoopAction::mute:
            if(value!=0&&value!=1)return false;
            t.info.muted=value!=0;return true;
        case LoopAction::reverse:
            if(value!=0&&value!=1)return false;
            t.info.reverse=value!=0;return true; // Apply on the next play/retrigger.
        case LoopAction::solo:soloTrack=soloTrack==static_cast<int>(id)?-1:static_cast<int>(id);return true;
        case LoopAction::normalize:
            if(!t.clip||(s!=LoopState::playing&&s!=LoopState::stopped&&s!=LoopState::queued&&s!=LoopState::stopping)||hasCapture())return false;
            job.blockCount=0;job.length=t.clip->length;job.offset=0;job.captureLatency=0;job.track=id;job.revision=t.revision;
            job.base=t.clip;job.baseVersion=t.storageVersion;job.baseLength=t.info.length;job.edit=true;job.normalize=true;job.multiply=job.doubling=false;
            job.merge=false;
            job.base->leases.fetch_add(1,std::memory_order_relaxed);
            t.queuedStoredEdit=s==LoopState::queued||s==LoopState::stopping;
            t.finalPlay=s==LoopState::playing||t.queuedStoredEdit;t.playWhileFinalizing=s==LoopState::playing||s==LoopState::stopping;t.info.finalizationFailed=false;
            s=LoopState::finalizing;jobState.store(1,std::memory_order_release);return true;
        case LoopAction::retrigger: {
            const bool prepared=hasPreparedQueuedSource(t);
            if(!t.clip||(s!=LoopState::playing&&s!=LoopState::stopped&&s!=LoopState::queued&&s!=LoopState::stopping))return false;
            const double previous=t.info.startDelay;
            t.info.startDelay=0;
            if(sync.settings.mode!=SyncMode::off){
                const double duration=t.info.length/rate;
                double phase=std::fmod((static_cast<double>(frame)/rate-sync.origin/rate)*t.phaseRate,duration)/duration;
                if(phase<0)phase+=1;
                const auto round=[](double x) noexcept {const double base=std::floor(x);return base+(x-base>=0.5?1.0:0.0);};
                const double divisions=round(duration/(60.0/sync.settings.bpm/4.0));
                if(divisions>0)phase=round(phase*divisions)/divisions;
                t.info.startDelay=std::clamp(phase,0.0,1.0);
            }
            if(s==LoopState::playing||prepared){
                // Original Loop.retrigger -> healthy AudioGraph.retrigger starts
                // its replacement source 5ms later; metadata changes at the tap.
                const bool master=sync.settings.mode!=SyncMode::off&&(soloTrack<0||soloTrack==static_cast<int>(id));
                if(schedulePhase(t,id,static_cast<double>(frame)/rate+0.005,master,true))return true;
                t.info.startDelay=previous;return false;
            }
            // Original Loop.play(now) tears down a stopping graph immediately;
            // an unborn queue also starts now and its later callback is a no-op.
            // Retire every old source/deadline before publishing the fresh birth.
            if(s==LoopState::queued||s==LoopState::stopping)cutQueuedSource(t);
            s=LoopState::playing;t.tailRemaining=0;restartSource(t);blend(t);publishImmediateMeterPlay(id);return true;
        }
        case LoopAction::stutterStop:t.info.stuttering=false;return true;
        case LoopAction::stutterStart: {
            if(s!=LoopState::playing||!t.clip||t.info.stuttering)return true;
            const double duration=t.info.length/rate;
            const double position=t.sourceOffset/rate+(static_cast<double>(frame)/rate-t.sourceStartFrame/rate)*t.phaseRate;
            const double phase=std::fmod(std::fmod(position,duration)+duration,duration);
            const double fragment=std::max(0.01,std::min(60.0/sync.settings.bpm*0.25,duration*0.5));
            double end=std::min(phase+fragment,duration);
            if(end<=phase)end=std::min(phase+0.01,duration);
            t.info.stutterStart=phase*rate;t.info.stutterEnd=end*rate;t.info.stuttering=t.info.stutterEnd>t.info.stutterStart;t.info.stutterClock=true;return true;
        }
        case LoopAction::meterGraphStart:
        case LoopAction::meterQueuedWindowStart:
        case LoopAction::meterQueuedWindowRequest:
        case LoopAction::meterQueuedGraphRequest:return false; // Dedicated integer-identity entry points only.
        case LoopAction::sourceRestart:
            if(!t.clip||capturing(s)||s==LoopState::finalizing||s==LoopState::armed||s==LoopState::queued||s==LoopState::stopping)return false;
            s=LoopState::playing;t.phase=0;t.info.position=0;t.tailRemaining=0;restartSource(t);blend(t);return true;
        case LoopAction::pan: {
            if (!std::isfinite(value) || value < 0 || value > 10) return false;
            value = std::trunc(value); // UIManager.setLoopPan uses parseInt.
            if (value == t.info.pan) return true;
            t.info.pan = value;
            // Reference GainNodes feed mono ChannelMerger inputs, at angle pan*pi/20.
            const float angle = value * 0.15707963267948966f;
            t.panTarget = {value == 10 ? 0.0f : std::cos(angle), value == 0 ? 0.0f : std::sin(angle)};
            t.panRemaining = fadeLength * 4;
            if (t.panRemaining) t.panIncrement = {(t.panTarget.left-t.panGain.left)/t.panRemaining,(t.panTarget.right-t.panGain.right)/t.panRemaining};
            else t.panGain = t.panTarget;
            return true;
        }
        case LoopAction::startDelay:return setStartDelay(id,value);
        case LoopAction::nudgeStart: {
            if(value!=-1&&value!=1)return false;
            if(!t.clip||!t.info.length)return true;
            const double previous=t.info.startDelay;
            double phase=previous+value*((60.0/sync.settings.bpm/16.0)/(t.info.length/rate));
            // Preserve the reference's single-wrap arithmetic and endpoints.
            if(phase<0)phase+=1;
            if(phase>1)phase-=1;
            // A nudge can span many cycles on a tiny clip. Keep it playable.
            if(phase<0||phase>1){phase=std::fmod(phase,1.0);if(phase<0)phase+=1;}
            t.info.startDelay=phase;
            if(apply(LoopAction::applyStart,id))return true;
            t.info.startDelay=previous;return false;
        }
        case LoopAction::quantizeStart: {
            if(!t.clip||!t.info.length)return true;
            // Original Q uses recorded duration, not varispeed-adjusted duration.
            // floor(x+0.5) rounds the representable value just below a half
            // upward on some inputs; JS Math.round must leave it below.
            const auto round=[](double x) noexcept {const double base=std::floor(x);return base+(x-base>=0.5?1.0:0.0);};
            const double divisions=round((t.info.length/rate)/(60.0/sync.settings.bpm/4.0));
            if(divisions<=0)return true;
            const double previous=t.info.startDelay;
            t.info.startDelay=std::clamp(round(previous*divisions)/divisions,0.0,1.0);
            if(apply(LoopAction::applyStart,id))return true;
            t.info.startDelay=previous;return false; // FIFO rejection preserves accepted state.
        }
        case LoopAction::applyStart: {
            if(s==LoopState::finalizing)return false; // Never acknowledge an unapplied release as success.
            if((s!=LoopState::playing&&!hasPreparedQueuedSource(t))||!t.clip)return true;
            const bool master=sync.settings.mode!=SyncMode::off&&(soloTrack<0||soloTrack==static_cast<int>(id));
            return schedulePhase(t,id,static_cast<double>(frame)/rate+0.05,master);
        }
        case LoopAction::speed: {
            if (!std::isfinite(value) || value < 0.25f || value > 2 || s == LoopState::recording
                || s == LoopState::overdubbing || s == LoopState::substituting || s == LoopState::multiplying || s == LoopState::finalizing) return false;
            const auto previous=t.targetRate;
            t.info.playbackRate = value;updateRate(t,true);
            if(hasPreparedQueuedSource(t,true)&&t.targetRate!=previous){
                // Direct speed edits update the existing unstarted AudioParam.
                // Keep its captured offset, correcting only the sub-sample
                // advance to the first native deadline sample. No inaudible
                // smoothing ramp should be carried into source playback.
                t.queuedSourcePhase=std::fmod(t.queuedSourcePhase+t.queuedStartFraction*(t.targetRate-previous),static_cast<double>(t.clip->length));
                if(t.queuedSourcePhase<0)t.queuedSourcePhase+=t.clip->length;
                t.rate=t.targetRate;t.rateRemaining=0;t.rateIncrement=0;
            }
            return true;
        }
        case LoopAction::undoGlobal:
        case LoopAction::redoGlobal:
        case LoopAction::clearAll:
        case LoopAction::equalizer: // Dedicated validated settings command, never float payload.
        case LoopAction::compressor:
        case LoopAction::drive:
        case LoopAction::delay:
        case LoopAction::delayBank:
        case LoopAction::reverb:
        case LoopAction::reverbBank:
        case LoopAction::signalChain:
        case LoopAction::arpDelay:
        case LoopAction::stopAll:break;
    }
    return false;
}
std::uint32_t LoopBank::available() const noexcept {
    auto used=residentBlocks;
    for(const auto& track:tracks){
        if(track.info.state==LoopState::armed||(track.info.state==LoopState::recording&&track.recordMode==SyncMode::fixed))used+=(track.plannedFrames+blockFrames-1)/blockFrames;
        else if(track.info.state==LoopState::recording)used+=track.blockCount;
        if(track.info.state==LoopState::multiplying)
            used+=(track.info.length+track.captureLength+blockFrames-1)/blockFrames-(track.info.length+blockFrames-1)/blockFrames;
    }
    if(finalizationPending()){
        if(!job.edit)used+=(job.outputFrames+blockFrames-1)/blockFrames;
        else if(job.multiply)used+=(job.baseLength+(job.doubling?job.baseLength:job.length)+blockFrames-1)/blockFrames-(job.baseLength+blockFrames-1)/blockFrames;
    }
    return std::min(freeCount,totalBlocks-std::min(used,totalBlocks))*blockFrames;
}
std::uint32_t LoopBank::growthRoom(const Track& track) const noexcept {
    auto used=residentBlocks;
    for(const auto& t:tracks){
        if(t.info.state==LoopState::armed||(t.info.state==LoopState::recording&&t.recordMode==SyncMode::fixed))used+=(t.plannedFrames+blockFrames-1)/blockFrames;
        else if(t.info.state==LoopState::recording)used+=t.blockCount;
        if(t.info.state==LoopState::multiplying&& &t!=&track)
            used+=(t.info.length+t.captureLength+blockFrames-1)/blockFrames-(t.info.length+blockFrames-1)/blockFrames;
    }
    if(finalizationPending()){
        if(!job.edit)used+=(job.outputFrames+blockFrames-1)/blockFrames;
        else if(job.multiply&& &tracks[job.track]!=&track){
            const auto length=job.baseLength;
            used+=(length+(job.doubling?length:job.length)+blockFrames-1)/blockFrames-(length+blockFrames-1)/blockFrames;
        }
    }
    return (totalBlocks-std::min(used,totalBlocks)+(track.info.length+blockFrames-1)/blockFrames)*blockFrames-track.info.length;
}
bool LoopBank::hasCapture() const noexcept {
    if(finalizationPending())return true;
    for(const auto& track:tracks)if(capturing(track.info.state)||track.info.state==LoopState::armed)return true;
    return false;
}
void LoopBank::completeOfflineEdits() noexcept {
    // Only a host-declared offline render may wait. The worker still owns all
    // clip allocation, full-buffer DSP and destruction; audio time stands still.
    auto state=jobState.load(std::memory_order_acquire);
    while(state==1||state==2){
        std::this_thread::sleep_for(std::chrono::microseconds(100));
        state=jobState.load(std::memory_order_acquire);
    }
    acceptResult();
}
void LoopBank::beginBlock() noexcept {pollArps();pollDelays();pollReverbs();acceptResult();serviceLoad();serviceProjectOpen();serviceProjectSnapshot();serviceFreezeRegionRequest();for(auto& track:tracks)track.info.peak=0;}
bool LoopBank::schedulePhase(Track& track,std::uint32_t id,double target,bool master,bool replacePending,Clip* sourceBuffer,const SourceMetadata* metadata) noexcept {
    const auto deadline=SyncClock::deadline(target*rate);
    auto* source=sourceBuffer?sourceBuffer:track.clip;
    const double sourceRate=metadata?metadata->rate:sourceBuffer?effectiveRateFor(track,source->length):track.phaseRate;
    // Source construction belongs to the accepted MULT command. A later
    // metadata edit during its worker copy must not rewrite that source.
    const auto reverse=metadata?metadata->reverse:track.info.reverse;
    const double length=source->length,shift=(metadata?metadata->startDelay:track.info.startDelay)*length;
    const bool followMaster=metadata?metadata->master:master;
    const double sourceOrigin=metadata?metadata->origin:sync.origin;
    const double offset=followMaster?(target-sourceOrigin/rate)*sourceRate*rate-shift:shift;
    double residual=static_cast<double>(deadline)-target*rate;
    // deadline() already removes representational noise at integral samples.
    // Keep its source phase integral too: a tiny negative residual otherwise
    // wraps zero to length-epsilon and starts a spurious loop-boundary fade.
    if(std::abs(residual)<=4*std::numeric_limits<double>::epsilon()*std::max(1.0,std::abs(target*rate)))residual=0;
    double phase=std::fmod(offset+residual*sourceRate,length);
    if(phase<0)phase+=length;
    while(phaseRead!=phaseWrite&&phaseEvents[phaseRead].epoch!=tracks[phaseEvents[phaseRead].track].phaseEpoch){
        retire(phaseEvents[phaseRead].reverseClip);retire(phaseEvents[phaseRead].forwardClip);phaseRead=(phaseRead+1)%phaseCapacity;
    }
    if((phaseWrite+1)%phaseCapacity==phaseRead)return false;
    unsigned retainedSlot=phaseCapacity;
    if(replacePending){
        // Only the latest future Apply is stopped before birth. Its predecessors
        // retain their own start and following-Apply stop, independently of RTRG.
        std::array<unsigned,phaseCapacity> future{},slots{};
        unsigned futureCount=0,needed=0;
        for(unsigned at=phaseRead;at!=phaseWrite;at=(at+1)%phaseCapacity){const auto& e=phaseEvents[at];
            if(e.track==id&&e.epoch==track.phaseEpoch&&!e.retrigger&&e.frame>deadline)future[futureCount++]=at;
        }
        if(futureCount){
            needed=1; // Current source (possibly an earlier Apply) at RTRG birth.
            for(unsigned n=1;n<futureCount;++n)if(phaseEvents[future[n]].frame>phaseEvents[future[n-1]].frame)++needed;
            unsigned found=0;
            for(unsigned at=0;at<phaseCapacity&&found<needed;++at)if(!retainedSources[at].used)slots[found++]=at;
            if(found<needed)return false; // No lease/event mutation before all reservations fit.
            retainedSlot=slots[0];auto& old=retainedSources[retainedSlot];old={};old.used=true;old.track=id;old.epoch=track.phaseEpoch;
            old.stopAt=phaseEvents[future[0]].frame;++retainedCounts[id];
            unsigned slot=1;
            for(unsigned n=1;n<futureCount;++n){const auto& e=phaseEvents[future[n-1]];const auto stop=phaseEvents[future[n]].frame;
                if(stop<=e.frame)continue; // No representable sample between same-frame births.
                auto& voice=retainedSources[slots[slot++]];voice={};voice.used=true;voice.track=id;voice.epoch=track.phaseEpoch;
                voice.clip=e.reverse?e.reverseClip:e.forwardClip?e.forwardClip:track.clip;voice.clip->leases.fetch_add(1,std::memory_order_relaxed);
                voice.startAt=e.frame;voice.stopAt=stop;voice.phase=e.phase;voice.reverse=e.reverse;
                voice.rate=voice.targetRate=e.rate;voice.bufferVersion=e.bufferVersion;++retainedCounts[id];
            }
        }
        unsigned write=phaseRead;track.info.phaseApplyFrame=0;
        for(unsigned read=phaseRead;read!=phaseWrite;read=(read+1)%phaseCapacity){
            const auto event=phaseEvents[read];
            if(event.track==id&&!event.retrigger&&event.frame>deadline){retire(event.reverseClip);retire(event.forwardClip);continue;}
            phaseEvents[write]=event;write=(write+1)%phaseCapacity;
            if(event.track==id&&event.epoch==track.phaseEpoch)track.info.phaseApplyFrame=std::max(track.info.phaseApplyFrame,event.frame);
        }
        phaseWrite=write;
    }
    const unsigned next=(phaseWrite+1)%phaseCapacity;
    // RTRG's 5ms and Start's 50ms deadlines may interleave across tracks.
    // Bounded insertion keeps every accepted source in chronological order.
    unsigned at=phaseWrite;
    while(at!=phaseRead){const unsigned before=(at+phaseCapacity-1)%phaseCapacity;
        if(phaseEvents[before].frame<=deadline)break;
        phaseEvents[at]=phaseEvents[before];at=before;
    }
    double sourceOffset=std::fmod(offset,length);if(sourceOffset<0)sourceOffset+=length;
    auto* reverseClip=reverse?source:nullptr;
    auto* forwardClip=!reverse?sourceBuffer:nullptr;
    if(forwardClip)forwardClip->leases.fetch_add(1,std::memory_order_relaxed);
    if(reverseClip)reverseClip->leases.fetch_add(1,std::memory_order_relaxed);
    phaseEvents[at]={deadline,track.phaseEpoch,phase,id,reverse,replacePending,target,sourceOffset,static_cast<float>(sourceRate),retainedSlot,reverseClip,forwardClip,sourceBuffer?track.storageVersion+1:track.storageVersion};phaseWrite=next;
    track.info.phaseApplyFrame=std::max(track.info.phaseApplyFrame,deadline);return true;
}
void LoopBank::invalidatePhase(Track& track) noexcept {
    const auto id=static_cast<unsigned>(&track-tracks.data());
    ++track.phaseEpoch;track.info.phaseApplyFrame=0;
    for(unsigned at=phaseRead;at!=phaseWrite;at=(at+1)%phaseCapacity){auto& event=phaseEvents[at];
        if(event.track==id){retire(event.reverseClip);event.reverseClip=nullptr;retire(event.forwardClip);event.forwardClip=nullptr;}
    }
}
void LoopBank::applyPhaseEvents() noexcept {
    for(unsigned n=0;phaseRead!=phaseWrite&&n<phaseCapacity;++n){
        const auto event=phaseEvents[phaseRead];auto& track=tracks[event.track];
        const bool valid=event.epoch==track.phaseEpoch;
        if(valid&&event.frame>frame)break;
        phaseRead=(phaseRead+1)%phaseCapacity;
        const bool normalizing=track.info.state==LoopState::finalizing&&track.playWhileFinalizing&&(job.normalize||job.merge||track.multiplySource||track.queuedStoredEdit)&&job.track==event.track;
        if(!valid||!track.clip||(track.info.state!=LoopState::playing&&track.info.state!=LoopState::stopping&&!hasPreparedQueuedSource(track,true)&&!(track.info.state==LoopState::multiplying&&track.multiplyCaptureSource)&&!normalizing)){
            retire(event.reverseClip);retire(event.forwardClip);
            if(event.retainedSlot<phaseCapacity){const auto& voice=retainedSources[event.retainedSlot];
                if(voice.used&&voice.track==event.track&&voice.epoch==event.epoch)releaseRetained(event.retainedSlot);}
            continue;
        }
        if(event.retainedSlot<phaseCapacity){auto& voice=retainedSources[event.retainedSlot];
            if(voice.used&&voice.track==event.track&&voice.epoch==event.epoch){
                voice.clip=playbackClip(track);voice.clip->leases.fetch_add(1,std::memory_order_relaxed);
                voice.bufferVersion=track.forwardHold?track.forwardVersion:track.storageVersion;
                const bool queued=waitingQueuedSource(track);
                voice.startAt=queued?track.startAt:frame;voice.phase=queued?track.queuedSourcePhase:track.phase;
                voice.reverse=queued?track.queuedSourceReverse:track.activeReverse;
                voice.stuttering=track.info.stuttering;voice.stutterStart=track.info.stutterStart;voice.stutterEnd=track.info.stutterEnd;
                voice.rate=track.rate;voice.targetRate=track.targetRate;voice.rateIncrement=track.rateIncrement;voice.rateRemaining=track.rateRemaining;
                voice.last=track.last;voice.blendFrom=track.blendFrom;voice.blendRemaining=track.blendRemaining;
            }
        }
        if(waitingQueuedSource(track)){
            // The replacement can start before the original grid. Retire that
            // old activation deadline so it cannot restart this source again.
            track.queuedGainAt=track.startAt;
            if(track.info.state==LoopState::finalizing)track.playWhileFinalizing=true;
            else if(track.info.state!=LoopState::multiplying)track.info.state=track.info.stopPending?LoopState::stopping:LoopState::playing;
            track.startAt=0;track.tailRemaining=0;
        }
        ++track.sourceRevision;
        retire(track.reverseHold);track.reverseHold=event.reverseClip; // Transfer constructed source leases.
        retire(track.forwardHold);track.forwardHold=event.forwardClip;track.forwardVersion=event.forwardClip?event.bufferVersion:0;
        track.rate=track.targetRate=event.rate;track.rateRemaining=0;track.rateIncrement=0;
        track.phase=event.phase;track.activeReverse=event.reverse;track.info.stuttering=track.info.stutterClock=false;
        track.historyClock=track.historyClock&&event.bufferVersion!=track.storageVersion;
        track.sourceStartFrame=event.sourceStartSeconds*rate;track.sourceOffset=event.sourceOffset;
        track.info.position=static_cast<std::uint32_t>(track.phase);
        if(track.info.phaseApplyFrame==event.frame)track.info.phaseApplyFrame=0;
        blend(track);
    }
}
void LoopBank::releaseRetained(unsigned slot) noexcept {
    auto& voice=retainedSources[slot];if(voice.used)--retainedCounts[voice.track];retire(voice.clip);voice={};
}
void LoopBank::clearRetained(const Track& track) noexcept {
    const auto id=static_cast<unsigned>(&track-tracks.data());
    for(unsigned at=0;at<phaseCapacity;++at)if(retainedSources[at].used&&retainedSources[at].track==id)releaseRetained(at);
}
void LoopBank::resetMeter(Track& track) noexcept {
    track.meter.reset();
    track.info.meterRmsLeft=track.info.meterRmsRight=0;
    track.info.meterPeakLeft=track.info.meterPeakRight=0;
    track.info.meterClipped=false;
}
void LoopBank::publishMeter(Track& track) noexcept {
    const auto& reading=track.meter.value();
    track.info.meterRmsLeft=reading.rmsLeft;track.info.meterRmsRight=reading.rmsRight;
    track.info.meterPeakLeft=reading.peakLeft;track.info.meterPeakRight=reading.peakRight;
    track.info.meterClipped=reading.clipped;
}
Stereo LoopBank::tickRetained(const Track& track) noexcept {
    Stereo mix{};const auto id=static_cast<unsigned>(&track-tracks.data());
    if(!retainedCounts[id])return mix;
    for(unsigned at=0;at<phaseCapacity;++at){auto& voice=retainedSources[at];
        if(!voice.used||voice.track!=id)continue;
        if(voice.epoch!=track.phaseEpoch||frame>=voice.stopAt){releaseRetained(at);continue;}
        if(!voice.clip||frame<voice.startAt)continue;
        if(voice.rateRemaining){voice.rate+=voice.rateIncrement;if(--voice.rateRemaining==0)voice.rate=voice.targetRate;}
        const auto length=voice.clip->length;
        const auto index=static_cast<std::uint32_t>(voice.phase);auto next=index+1==length?0:index+1;
        if(voice.stuttering&&index<voice.stutterEnd&&index+1>=voice.stutterEnd){
            const double span=voice.stutterEnd-voice.stutterStart;
            const double neighbor=span>=1?voice.phase+1-span:voice.stutterStart+std::fmod(voice.phase+1-voice.stutterStart,span);
            next=static_cast<std::uint32_t>(std::clamp(neighbor,0.0,static_cast<double>(length-1)));
        }
        const auto i=voice.reverse?length-1-index:index,j=voice.reverse?length-1-next:next;
        const auto f=static_cast<float>(voice.phase-index);
        const auto& left=voice.clip->channels[0];const auto& right=voice.clip->channels[1];
        Stereo out{left[i]+(left[j]-left[i])*f,right[i]+(right[j]-right[i])*f};
        if(voice.stuttering&&next==index&&index>0){const auto previous=voice.reverse?length-index:index-1;
            out={left[i]+(left[i]-left[previous])*f,right[i]+(right[i]-right[previous])*f};}
        if(voice.blendRemaining){const float progress=1-static_cast<float>(--voice.blendRemaining)/fadeLength;
            out={voice.blendFrom.left+(out.left-voice.blendFrom.left)*progress,voice.blendFrom.right+(out.right-voice.blendFrom.right)*progress};}
        voice.last=out;voice.phase+=voice.rate;
        if(voice.stuttering&&voice.phase>=voice.stutterEnd)voice.phase=voice.stutterStart+std::fmod(voice.phase-voice.stutterStart,voice.stutterEnd-voice.stutterStart);
        else if(voice.phase>=length){voice.phase=std::fmod(voice.phase,static_cast<double>(length));voice.blendFrom=voice.last;voice.blendRemaining=fadeLength;}
        mix.left+=out.left;mix.right+=out.right;
    }
    return mix;
}
void LoopBank::resetEqualizers() noexcept {
    for(auto& track:tracks)track.stoppedOutputRemaining=0;
    for(unsigned i=0;i<trackCount;++i)resetDrives(i);
    for(unsigned i=0;i<trackCount;++i){auto& eq=(*equalizers)[i];eq={};(void)eq.filter.prepare(rate,tracks[i].info.equalizer.values,0);eq.prepared=true;}
    for(unsigned i=0;i<trackCount;++i){auto& comp=(*compressors)[i];comp={};(void)comp.filter.prepare(rate,tracks[i].info.compressor.values,0);comp.prepared=true;}
    resetAfxKernels();
}
int LoopBank::afxSlot(char code) const noexcept {
    for(unsigned i=0;i<afxCount;++i)if(afxEffects[i].letter==code)return static_cast<int>(i);
    return -1;
}
void LoopBank::prepareAfxKernels() noexcept {
    for(unsigned track=0;track<trackCount;++track)for(unsigned slot=0;slot<afx::effectCapacity;++slot){
        auto& kernel=(*afxKernels)[track][slot];kernel.prepare(rate);
        if(slot<afxCount){const auto& effect=afxEffects[slot];
            kernel.install(afx::kernelKind(effect.backend),
                effect.minimum[0],effect.maximum[0],effect.minimum[1],effect.maximum[1],
                effect.values[track][0],effect.values[track][1]);}
        else kernel.reset();
    }
}
void LoopBank::resetAfxKernels() noexcept {
    for(auto& row:*afxKernels)for(auto& kernel:row)kernel.reset();
}
Stereo LoopBank::tickAfx(unsigned track,unsigned slot,Stereo input,bool sourceActive) noexcept {
    const auto& effect=afxEffects[slot];
    // Disabled is an exact, stateless bypass: the kernel is not advanced, so a
    // later enable starts from the value last rendered, never a silent ramp.
    if(!effect.enabled[track])return input;
    (*afxKernels)[track][slot].process(afx::kernelKind(effect.backend),input.left,input.right);
    // STOP's existing source tail bounds audible output; never let a file-defined
    // effect revive PCM for a track that no longer owns a source.
    if(!sourceActive)input={};
    return input;
}
bool LoopBank::setAfxRegistry(const afx::RegistrySnapshot& snapshot) noexcept {    // Whole-snapshot validation first: a malformed/capacity/letter conflict leaves
    // routing, values and rendered PCM exactly as they were.
    if(!afx::validSnapshot(snapshot))return false;
    const auto previous=afxEffects;
    const auto previousCount=afxCount;
    for(unsigned track=0;track<trackCount;++track){
        // Copy the row before rewriting it: a reordered registry must still find
        // the kernel that belonged to each letter, not one written this pass.
        const std::array<afx::AfxKernel,afx::effectCapacity> before=(*afxKernels)[track];
        for(unsigned slot=0;slot<afx::effectCapacity;++slot){
            auto& kernel=(*afxKernels)[track][slot];
            if(slot>=snapshot.count){kernel=afx::AfxKernel{};kernel.prepare(rate);kernel.reset();continue;}
            const auto& next=snapshot.effects[slot];
            const auto kind=afx::kernelKind(next.backend);
            int source=-1;
            for(unsigned old=0;old<previousCount;++old)
                if(previous[old].letter==next.letter){source=static_cast<int>(old);break;}
            const bool sameSource=source>=0
                &&previous[static_cast<unsigned>(source)].instance==next.instance
                &&previous[static_cast<unsigned>(source)].backend==next.backend
                &&previous[static_cast<unsigned>(source)].parameterCount==next.parameterCount
                &&previous[static_cast<unsigned>(source)].minimum==next.minimum
                &&previous[static_cast<unsigned>(source)].maximum==next.maximum;
            if(sameSource){
                // Value edit: retarget and keep the ramp continuous. The values
                // are this track's own state, not another loop's.
                kernel=before[static_cast<unsigned>(source)];
                kernel.configure(kind,next.minimum[0],next.maximum[0],next.minimum[1],next.maximum[1]);
                kernel.setTargets(kind,next.values[track][0],next.values[track][1]);
            }else{
                // New or replaced instance: prepared coefficients, no inherited
                // ramp or history from the effect that used to own this letter.
                kernel=afx::AfxKernel{};kernel.prepare(rate);
                kernel.install(kind,next.minimum[0],next.maximum[0],next.minimum[1],next.maximum[1],
                               next.values[track][0],next.values[track][1]);
            }
        }
    }
    afxEffects=snapshot.effects;
    afxCount=snapshot.count;
    afxLetterMask.store(snapshot.letterMask,std::memory_order_release);
    ++afxRevision;
    return true;
}
afx::ValueApply LoopBank::setAfxDspValues(unsigned track,char letter,std::uint32_t instance,
                                           const std::array<float,afx::parameterCapacity>& values,
                                           bool enabled) noexcept {
    if(track!=afx::allTracks&&track>=trackCount)return afx::ValueApply::staleIdentity;
    const int slot=afxSlot(letter);
    if(slot<0)return afx::ValueApply::staleIdentity;
    auto& effect=afxEffects[static_cast<unsigned>(slot)];
    // Identity check first: an edit prepared for a previous instance must never
    // retarget the replacement that now owns this letter.
    if(effect.instance!=instance)return afx::ValueApply::staleIdentity;
    for(unsigned p=0;p<effect.parameterCount;++p){
        const float value=values[p];
        if(!std::isfinite(value)||value<effect.minimum[p]||value>effect.maximum[p])
            return afx::ValueApply::invalidValue;
    }
    // Per-track kernels keep their own ramp; the target changes on this sample,
    // and the next processed sample advances the first ramp step. The legacy
    // unscoped edit writes every track's own state, never a shared scalar.
    if(track==afx::allTracks){
        for(unsigned t=0;t<trackCount;++t){
            (*afxKernels)[t][static_cast<unsigned>(slot)].setTargets(afx::kernelKind(effect.backend),values[0],values[1]);
            effect.values[t]=values;
            effect.enabled[t]=enabled;
        }
    }else{
        (*afxKernels)[track][static_cast<unsigned>(slot)].setTargets(afx::kernelKind(effect.backend),values[0],values[1]);
        effect.values[track]=values;
        effect.enabled[track]=enabled;
    }
    ++afxValueRevision;
    return afx::ValueApply::ready;
}
bool LoopBank::setSignalChain(std::uint32_t id,const SignalChain& settings,std::uint32_t request,std::uint64_t epoch,bool checkEpoch) noexcept {
    if(id>=trackCount||!validSignalChain(settings,afxLetterMaskValue())||(checkEpoch&&epoch!=tracks[id].clearEpoch))return false;
    cancelEffectsRestore(id);
    auto& t=tracks[id];const auto previous=t.info.signalChain;
    const auto previousText=previous.text(),nextText=settings.text();
    const auto previousCompressor=previousText.find('C'),nextCompressor=nextText.find('C');
    std::uint8_t reinsertedDriveMask=0; // Reused in-flight filters must not be re-prepared below.
    if(previousCompressor!=std::string_view::npos&&nextCompressor!=std::string_view::npos){
        auto& driveBank=(*drives)[id];
        for(unsigned k=0;k<3;++k){
            const char code=driveCodes[k];
            const auto oldPosition=previousText.find(code);
            const auto bit=static_cast<std::uint8_t>(1u<<k);
            if(previous.contains(code)&&!settings.contains(code)&&oldPosition!=std::string_view::npos
               &&oldPosition<previousCompressor&&driveBank.prepared){
                // Keep this pre-compressor drive in the runtime path while its own
                // bypass ramp reaches dry; see Track::handoffDriveMask.
                t.handoffDriveMask|=bit;
                t.handoffDriveRemaining=std::max(t.handoffDriveRemaining,fadeLength*24);
                auto bypass=t.info.drives[k];bypass.enabled=false;(void)driveBank.filters[k].set(bypass);
            }else if(settings.contains(code)){
                // A drive re-added while its bounded handoff is still running must
                // reverse the same prepared filter from its current ramp position,
                // not prepare a fresh instance (which would step to full wet).
                const bool wasHandoff=(t.handoffDriveMask&bit)!=0;
                t.handoffDriveMask&=static_cast<std::uint8_t>(~bit);
                if(wasHandoff){reinsertedDriveMask|=bit;if(driveBank.prepared)(void)driveBank.filters[k].set(t.info.drives[k]);}
            }
        }
        // Rebuild the bounded handoff order from the ORIGINAL pre-C prefix so a
        // multi-drive removal keeps its T/O/F-vs-anything original ordering. Masked
        // drives no longer present in that prefix (from an earlier in-flight edit)
        // keep their prior relative order after it.
        std::array<std::uint8_t,3> order{};std::uint8_t orderCount=0;
        const auto append=[&](unsigned k){
            if(!(t.handoffDriveMask&(1u<<k)))return;
            for(unsigned i=0;i<orderCount;++i)if(order[i]==k)return;
            if(orderCount<order.size())order[orderCount++]=static_cast<std::uint8_t>(k);
        };
        for(const char code:previousText.substr(0,previousCompressor)){
            for(unsigned k=0;k<driveCodes.size();++k)if(code==driveCodes[k])append(k);
        }
        for(unsigned i=0;i<t.handoffDriveOrderCount;++i)append(t.handoffDriveOrder[i]);
        t.handoffDriveOrder=order;t.handoffDriveOrderCount=orderCount;
    }else{
        t.handoffDriveMask=0;t.handoffDriveOrderCount=0;t.handoffDriveRemaining=0;
    }
    const bool hadCompressor=previous.contains('C'),hasCompressor=settings.contains('C');
    // A removed compressor has no current pre-stage signal any more. Its captured
    // history belongs to a graph that no longer exists; a later reinsertion must
    // not publish that stale audio as the new stage's lookahead.
    if(hadCompressor&&!hasCompressor){
        (*compressors)[id].recentWrite=(*compressors)[id].recentCount=0;
        beginCompressorRemoval(id,request);
    }
    // Reorder retains included filters. Reinserting an omitted effect starts a
    // new instance with current controls, like the original rebuilt graph.
    if(settings.contains('Q')&&!previous.contains('Q')&&t.info.equalizer.enabled){auto& eq=(*equalizers)[id];(void)eq.filter.prepare(rate,t.info.equalizer.values,frame);eq.prepared=true;}
    if(hasCompressor&&!hadCompressor){
        auto& comp=(*compressors)[id];
        if(t.info.compressor.enabled){
            const bool active=hasPlaybackSource(t)||hasPreparedQueuedSource(t,true)||t.tailRemaining||retainedCounts[id];
            if(comp.removal){
                // Rapid reinsert while the removal glide is still running: reverse the
                // same wet path from its current delay/gain instead of resetting it, so
                // the output stays continuous across the edit. The interrupted removal
                // moves to the previous receipt with its actual end frame.
                comp.removal=false;
                if(active){comp.filter.beginTransitionIn();stampCompressorTransition(id,request,1);}
            }else{
                (void)comp.filter.prepare(rate,t.info.compressor.values,frame);comp.prepared=true;
                // Stopped installs keep their exact instantiation; an audible stage
                // glides its latency in rather than mixing two different delays.
                if(active)beginCompressorLive(id,request);
                else{comp.filter.cancelTransition();finishCompressorTransition(id,false,true);}
            }
        }else if(comp.removal){
            // C is back in the chain while the compressor is still disabled. The dry
            // stage ticks again, so hand a running manual disable tail back to
            // tickCompressor instead of servicing the same stage twice; with no
            // owned tail there is nothing to keep alive.
            comp.removal=false;
            if(!(comp.manualOut&&comp.filter.transitioning())){
                finishCompressorTransition(id,false,true);
                comp.manualOut=false;
                comp.filter.cancelTransition();
            }
        }
    }
    if(settings.contains('A')&&!previous.contains('A')&&t.info.arp.enabled){if(auto* graph=arpStorage->graph(id))(void)graph->reset(t.info.arp.seed,frame);}
    if(settings.contains('D')&&!previous.contains('D'))resetDelay(id,true);
    if(settings.contains('B')&&!previous.contains('B'))resetReverb(id);
    if(settings.contains('K')&&!previous.contains('K'))resetDusk(id);
    for(unsigned k=0;k<3;++k)if(settings.contains(driveCodes[k])&&!previous.contains(driveCodes[k])
       &&!(reinsertedDriveMask&(1u<<k))){
        auto& bank=(*drives)[id];(void)bank.filters[k].prepare(rate,static_cast<DriveKind>(k),t.info.drives[k]);
    }
    // A change to any stage before C changes the compressor's input while its
    // 288-sample (6 ms at 48 kHz) lookahead still holds the old signal. Start the
    // compressor's own structural latency glide so the new input is used now and
    // the old delayed input cannot appear as a step at the lookahead boundary.
    const bool compressorActive=hasPlaybackSource(t)||hasPreparedQueuedSource(t,true)||t.tailRemaining||retainedCounts[id];
    if(compressorHandoffForTest&&t.info.compressor.enabled&&previousCompressor!=std::string_view::npos&&nextCompressor!=std::string_view::npos&&compressorActive
       &&previousText.substr(0,previousCompressor)!=nextText.substr(0,nextCompressor)){
        auto& comp=(*compressors)[id];
        if(comp.filter.isPrepared()){comp.filter.beginPreStageHandoff();stampCompressorTransition(id,request,1);}
    }
    t.info.signalChain=settings;t.info.chainRequest=request;++fxSerials[id];return true;
}
bool LoopBank::setCompressor(std::uint32_t id,const CompressorSettings& settings,std::uint32_t mask,std::uint32_t request,std::uint64_t epoch,bool checkEpoch,bool smooth) noexcept {
    if(id>=trackCount||!validCompressorSettings(settings)||(mask&~compressorAllParameters)||(checkEpoch&&epoch!=tracks[id].clearEpoch))return false;
    auto& t=tracks[id];auto& comp=(*compressors)[id];
    for(unsigned p=0;p<7;++p)if(!(mask&(1u<<p))&&settings.values[p]!=t.info.compressor.values[p])return false;
    cancelEffectsRestore(id);
    const bool active=hasPlaybackSource(t)||hasPreparedQueuedSource(t,true)||t.tailRemaining||retainedCounts[id];
    const bool enabling=!t.info.compressor.enabled&&settings.enabled;
    if(!comp.prepared||enabling){
        if(comp.removal){
            // A chain removal tail is already returning to dry; keep its
            // persistent state and only retarget. Resetting here would
            // reintroduce a latency jump.
            if(settings.enabled)for(unsigned p=0;p<7;++p)if(mask&(1u<<p))(void)comp.filter.setTarget(p,settings.values[p]);
        }else if(smooth&&comp.manualOut&&comp.filter.transitioning()&&settings.enabled){
            // Rapid manual re-enable during the short bypass dezipper: reverse
            // from the current wet position instead of resetting the stage.
            comp.manualOut=false;
            for(unsigned p=0;p<7;++p)if(mask&(1u<<p))(void)comp.filter.setTarget(p,settings.values[p]);
            comp.filter.retargetTransition(1,comp.filter.manualTransitionFrames());
            stampCompressorTransition(id,request,1);
        }else{
            (void)comp.filter.prepare(rate,settings.values,frame);comp.prepared=true;
            // A complete current lookahead keeps the accepted exact priming for
            // the effects-bank path; a manual toggle uses the short dezipper.
            if(active&&settings.enabled){
                if(smooth&&t.info.signalChain.contains('C')){comp.filter.beginTransitionIn(comp.filter.manualTransitionFrames());stampCompressorTransition(id,request,1);}
                else if(smooth)comp.filter.cancelTransition(); // enabled while C absent: the later C insertion starts its own glide
                else beginCompressorLive(id,request);
            }else{comp.filter.cancelTransition();finishCompressorTransition(id,false,true);}
        }
    }else if(settings.enabled){
        for(unsigned p=0;p<7;++p)if(mask&(1u<<p))(void)comp.filter.setTarget(p,settings.values[p]);
    }else if(smooth&&active&&comp.prepared){
        // Manual bypass/engage dezipper, but only for a stage that actually owns
        // wet output. A repeated disable or parameter edit while the effect is
        // already off updates stored intent and must not invent or resurrect wet
        // audio, and a repeated disable during a live out tail keeps that tail's
        // original length and owner receipt instead of restarting or extending it.
        const bool activeManualTail=comp.manualOut&&comp.filter.transitionOut()&&comp.filter.transitioning();
        const bool wetOwner=compressorWetOwner(id);
        comp.manualOut=wetOwner;
        if(!wetOwner){
            if(comp.removal||comp.filter.transitioning())finishCompressorTransition(id,false,true);
            comp.removal=false;
            comp.filter.cancelTransition();
        }else if(!activeManualTail){
            comp.filter.retargetTransition(-1,comp.filter.manualTransitionFrames());
            if(comp.filter.transitioning())stampCompressorTransition(id,request,-1);
            else{comp.manualOut=false;finishCompressorTransition(id,false,true);comp.removal=false;comp.filter.cancelTransition();}
        }
    }else{
        // Bank/stopped installs and inactive toggles keep the immediate path.
        if(comp.removal||comp.filter.transitioning())finishCompressorTransition(id,false,true);
        comp.removal=false;comp.manualOut=false;
        comp.filter.cancelTransition();
    }
    t.info.compressor=settings;t.info.compressorRequest=request;++fxSerials[id];return true;
}
void LoopBank::resetCompressorPriming(unsigned id) noexcept {
    auto& comp=(*compressors)[id];
    comp.recentWrite=comp.recentCount=0;
}
void LoopBank::resetCompressorState(unsigned id) noexcept {
    auto& comp=(*compressors)[id];
    if(comp.removal||comp.filter.transitioning())finishCompressorTransition(id,false,true);
    comp.recentWrite=comp.recentCount=0;
    comp.removal=false;
    comp.manualOut=false;
    comp.filter.cancelTransition();
}
void LoopBank::stampCompressorTransition(unsigned id,std::uint32_t request,int direction) noexcept {
    auto& comp=(*compressors)[id];
    CompressorTransition next{};
    next.request=request;next.direction=direction;next.startFrame=frame;
    next.nominalTotal=comp.filter.transitionTotalFrames();
    next.total=comp.filter.transitionRemainingFrames();
    next.remaining=next.total;
    next.endFrame=frame+next.total;
    next.active=next.total>0;
    next.removal=direction<0;
    auto& current=comp.transition;
    if(current.direction){
        // Retain the immediately preceding receipt even when it completed normally.
        // Only a live predecessor needs its accepted interval closed here.
        if(!current.completed&&!current.cancelled){
            current.endFrame=frame;current.remaining=0;current.active=false;current.cancelled=true;
        }
        comp.previousTransition=current;
    }
    comp.transition=next;
}
void LoopBank::finishCompressorTransition(unsigned id,bool completed,bool cancelled) noexcept {
    auto& current=(*compressors)[id].transition;
    if(!current.direction||current.completed||current.cancelled)return;
    current.endFrame=completed?frame+1:frame;
    current.remaining=0;current.active=false;
    current.completed=completed;current.cancelled=cancelled;
}
void LoopBank::beginCompressorLive(unsigned id,std::uint32_t request) noexcept {
    auto& comp=(*compressors)[id];
    if(!comp.prepared)return;
    const unsigned latency=comp.filter.latencyFrames();
    if(latency&&comp.recentCount>=latency){
        // A complete current lookahead exists: preserve the accepted exact priming.
        // This is an instantaneous steady enable, not a latency glide.
        if(comp.transition.direction){
            if(!comp.transition.completed&&!comp.transition.cancelled){
                comp.transition.endFrame=frame;comp.transition.remaining=0;comp.transition.active=false;comp.transition.cancelled=true;
            }
            comp.previousTransition=comp.transition;
        }
        comp.filter.primeDelay(comp.recent[0].data(),comp.recent[1].data(),comp.recentWrite,comp.recentCount);
        CompressorTransition prime{};
        prime.request=request;prime.startFrame=frame;prime.endFrame=frame;prime.direction=1;prime.completed=true;
        comp.transition=prime;
        return;
    }
    // No valid pre-stage history (new insertion, or fewer samples than one
    // lookahead since it became available). Glide the wet latency in from zero;
    // the wet coefficient starts at the dry-equivalent unity gain, so there is no
    // silent fill, stale input or dry/wet cancellation.
    comp.filter.beginTransitionIn();
    stampCompressorTransition(id,request,1);
}
bool LoopBank::compressorWetOwner(unsigned id) const noexcept {
    const auto& t=tracks[id];const auto& comp=(*compressors)[id];
    // A removal tail is serviced by tickCompressorRemoval at its old position.
    if(comp.removal)return true;
    // A bounded manual disable tail is serviced by tickCompressor while disabled.
    if(comp.manualOut&&comp.filter.transitioning())return true;
    // A disabled or omitted stage that is neither tail owns no wet processing.
    return comp.prepared&&t.info.compressor.enabled&&t.info.signalChain.contains('C');
}
void LoopBank::beginCompressorRemoval(unsigned id,std::uint32_t request) noexcept {
    auto& t=tracks[id];auto& comp=(*compressors)[id];
    const auto& previous=t.info.signalChain;
    const bool active=hasPlaybackSource(t)||hasPreparedQueuedSource(t,true)||t.tailRemaining||retainedCounts[id];
    // Only a stage that currently ticks may start a removal glide. An enabled
    // stage already at the dry endpoint (an insertion that has not processed a
    // sample) needs none; a disabled stage owns the tail only while a manual
    // out-ramp is actually running.
    const bool ownedStage=t.info.compressor.enabled?(comp.prepared&&comp.filter.transitionPositionValue()>0.0)
                                                   :(comp.manualOut&&comp.filter.transitioning());
    if(!previous.contains('C')||!ownedStage||!active){
        if(comp.removal||comp.filter.transitioning())finishCompressorTransition(id,false,true);
        comp.removal=false;
        comp.manualOut=false;
        comp.filter.cancelTransition();
        return;
    }
    const unsigned index=static_cast<unsigned>(previous.text().find('C'));
    comp.removal=true;comp.removalIndex=index;comp.removalPrefixLength=index;
    for(unsigned i=0;i<index&&i<comp.removalPrefix.size();++i)comp.removalPrefix[i]=previous.codes[i];
    // The chain text is removed now, but the wet stage keeps running at its old
    // position for one bounded out-ramp; its delay glides from 6 ms to zero.
    // beginTransitionOut reverses an in-flight insertion from its actual position
    // and is a no-op on an out-ramp that is already running. A disabled stage
    // keeps its existing short manual tail at its own remaining length.
    if(t.info.compressor.enabled)comp.filter.beginTransitionOut();
    stampCompressorTransition(id,request,-1);
}
Stereo LoopBank::tickCompressor(unsigned id,Stereo input,bool sourceActive) noexcept {
    auto& comp=(*compressors)[id];const auto& settings=tracks[id].info.compressor;
    // Capture the pre-compressor signal even while disabled, so a live enable can
    // prime its fixed lookahead from the actual recent chain input.
    comp.recent[0][comp.recentWrite]=input.left;comp.recent[1][comp.recentWrite]=input.right;
    comp.recentWrite=(comp.recentWrite+1)&1023u;if(comp.recentCount<1024u)++comp.recentCount;
    if(settings.enabled){
        if(!comp.prepared){(void)comp.filter.prepare(rate,settings.values,frame);comp.prepared=true;comp.filter.beginTransitionIn();stampCompressorTransition(id,0,1);}
        comp.filter.process(&input.left,&input.right,2,&input.left,&input.right,1);
        if(comp.transition.active&&!comp.filter.transitioning())finishCompressorTransition(id,true,false);
        if(!sourceActive)input={}; // Preserve the existing STOP/output ownership gate.
    }else{
        // A manual bypass dezipper keeps the wet path for its bounded short tail;
        // after it the disabled stage owns no wet processing.
        if(comp.manualOut&&comp.filter.transitioning()){
            comp.filter.process(&input.left,&input.right,2,&input.left,&input.right,1);
            if(!sourceActive)input={};
            if(!comp.filter.transitioning()){
                comp.manualOut=false;
                finishCompressorTransition(id,true,false);
                comp.filter.cancelTransition();
            }
        }else{
            if(comp.removal||comp.filter.transitioning())finishCompressorTransition(id,false,true);
            comp.manualOut=false;
            comp.removal=false;
            comp.filter.cancelTransition();
        }
    }
    return input;
}
Stereo LoopBank::tickCompressorRemoval(unsigned id,Stereo input,bool sourceActive) noexcept {
    auto& comp=(*compressors)[id];
    if(!comp.removal){return input;}
    if(!tracks[id].info.compressor.enabled&&!comp.manualOut){
        // A state restore during the removal tail must cancel the retained wet
        // processing, not keep a disabled removed effect running.
        finishCompressorTransition(id,false,true);
        comp.removal=false;
        comp.manualOut=false;
        comp.filter.cancelTransition();
        return input;
    }
    if(!comp.filter.transitioning()){comp.removal=false;comp.manualOut=false;finishCompressorTransition(id,true,false);return input;}
    comp.filter.process(&input.left,&input.right,2,&input.left,&input.right,1);
    if(!sourceActive)input={};
    if(!comp.filter.transitioning()){comp.removal=false;comp.manualOut=false;finishCompressorTransition(id,true,false);}
    return input;
}
bool LoopBank::setEqualizer(std::uint32_t id,const EqSettings& settings,std::uint32_t mask,std::uint32_t request,std::uint64_t epoch,bool checkEpoch) noexcept {
    if(id>=trackCount||!validEqSettings(settings)||(mask&~eqAllParameters)||(checkEpoch&&epoch!=tracks[id].clearEpoch))return false;
    auto& t=tracks[id];auto& eq=(*equalizers)[id];
    const bool toggle=t.info.equalizer.enabled!=settings.enabled;
    for(unsigned i=0;i<24;++i)if(!(mask&(1u<<i))&&settings.values[i]!=t.info.equalizer.values[i])return false;
    cancelEffectsRestore(id);
    const bool active=hasPlaybackSource(t)||hasPreparedQueuedSource(t,true)||t.tailRemaining||retainedCounts[id];
    if(!eq.prepared){(void)eq.filter.prepare(rate,settings.values,frame);eq.prepared=true;}
    if(toggle){
        // Original rebuild inserts/removes EQ immediately. Its second
        // scheduledFade cancels the first ramp's endpoint: actual browser gain
        // is flat at settled levels. Do not invent an additional EQ duck.
        if(settings.enabled)(void)eq.filter.prepare(rate,settings.values,frame);
    }else if(settings.enabled){
        if(!active)(void)eq.filter.prepare(rate,settings.values,frame);
        else for(unsigned i=0;i<24;++i)if(mask&(1u<<i))(void)eq.filter.setTarget(i,settings.values[i]);
    }
    t.info.equalizer=settings;t.info.eqRequest=request;++fxSerials[id];return true;
}
Stereo LoopBank::tickEqualizer(unsigned id,Stereo input,bool sourceActive) noexcept {
    auto& eq=(*equalizers)[id];const auto& settings=tracks[id].info.equalizer;
    if(settings.enabled){
        if(!eq.prepared){(void)eq.filter.prepare(rate,settings.values,frame);eq.prepared=true;}
        eq.filter.process(&input.left,&input.right,&input.left,&input.right,1);
        // STOP's existing source tail bounds audible output. Preserve filter
        // continuity for source edits, but never let a stopped filter revive PCM.
        if(!sourceActive)input={};
    }
    return input;
}
Stereo LoopBank::tick(Stereo input, bool nonRealtime,
                      float* stemDryLeft, float* stemDryRight,
                      float* stemWetLeft, float* stemWetRight,
                      LoopTrackMask stemMask, std::uint32_t captureLatencyFrames) noexcept {
    applyPhaseEvents();
    input={safe(input.left),safe(input.right)};Stereo mix{};
    for(auto& t:tracks){
        const auto id=static_cast<unsigned>(&t-tracks.data());
        const bool captureStem=stemMask&&includesLoopTrack(stemMask,id);
        auto& v=t.info;schedules(t);
        if(capturing(v.state)&&!t.captureLatencyInitialized){
            t.captureLatencyOffset=captureLatencyFrames;t.captureLatencyInitialized=true;
        }
        if(capturing(v.state)){
            if(v.state==LoopState::multiplying&&t.captureLength>=growthRoom(t)){poolFull=true;(void)finish(t);}
            if(capturing(v.state)&&t.captureLength%blockFrames==0){
                const bool room=v.state!=LoopState::recording||t.recordMode==SyncMode::fixed||residentBlocks+t.blockCount<totalBlocks;
                if(freeCount&&room)t.blocks[t.blockCount++]=freeBlocks[--freeCount];
                else {poolFull=true;(void)finish(t);}
            }
            if(capturing(v.state)){
                sample(t,t.captureLength,0)=input.left;sample(t,t.captureLength,1)=input.right;++t.captureLength;
                if(v.state==LoopState::recording)v.length=t.captureLength;
            }
        }
        // Scheduled/space-limited capture can finish inside this sample.
        if(nonRealtime)completeOfflineEdits();
        const bool audible=t.clip&&!t.queuedSourcePending&&!(t.multiplyCaptureSource&&t.startAt)&&(v.state==LoopState::playing||v.state==LoopState::stopping||v.state==LoopState::overdubbing||v.state==LoopState::substituting||v.state==LoopState::multiplying||(v.state==LoopState::finalizing&&t.playWhileFinalizing));
        if(t.rateRemaining){t.rate+=t.rateIncrement;if(--t.rateRemaining==0)t.rate=t.targetRate;}
        if(t.panRemaining){t.panGain.left+=t.panIncrement.left;t.panGain.right+=t.panIncrement.right;if(--t.panRemaining==0)t.panGain=t.panTarget;}
        const bool eqSource=audible||t.tailRemaining||retainedCounts[static_cast<unsigned>(&t-tracks.data())];
        Stereo out{};
        if(audible){
            const auto* source=playbackClip(t);const auto sourceLength=source->length;
            if(v.stuttering&&t.phase>=v.stutterEnd)t.phase=v.stutterStart+std::fmod(t.phase-v.stutterStart,v.stutterEnd-v.stutterStart);
            else if(t.phase>=sourceLength){t.phase=std::fmod(t.phase,static_cast<double>(sourceLength));blend(t);}
            v.position=static_cast<std::uint32_t>(t.phase);
            auto next=v.position+1==sourceLength?0:v.position+1;
            if(v.stuttering&&v.position<v.stutterEnd&&v.position+1>=v.stutterEnd){
                const double span=v.stutterEnd-v.stutterStart;
                const double neighbor=span>=1?t.phase+1-span:v.stutterStart+std::fmod(t.phase+1-v.stutterStart,span);
                next=static_cast<std::uint32_t>(std::clamp(neighbor,0.0,static_cast<double>(sourceLength-1)));
            }
            const float fraction=static_cast<float>(t.phase-v.position);
            const auto index=t.activeReverse?source->length-1-v.position:v.position;
            const auto nextIndex=t.activeReverse?source->length-1-next:next;
            const auto& left=source->channels[0];const auto& right=source->channels[1];
            if(v.stuttering&&next==v.position&&v.position>0){
                const auto previous=t.activeReverse?source->length-v.position:v.position-1;
                out={left[index]+(left[index]-left[previous])*fraction,right[index]+(right[index]-right[previous])*fraction};
            }else out={left[index]+(left[nextIndex]-left[index])*fraction,right[index]+(right[nextIndex]-right[index])*fraction};
            if(t.blendRemaining){const float progress=1-static_cast<float>(--t.blendRemaining)/fadeLength;out={t.blendFrom.left+(out.left-t.blendFrom.left)*progress,t.blendFrom.right+(out.right-t.blendFrom.right)*progress};}
            t.last=out;t.phase+=t.rate;
            if(v.stuttering&&t.phase>=v.stutterEnd)t.phase=v.stutterStart+std::fmod(t.phase-v.stutterStart,v.stutterEnd-v.stutterStart);
            else if(t.phase>=sourceLength){t.phase=std::fmod(t.phase,static_cast<double>(sourceLength));blend(t);}
            v.position=static_cast<std::uint32_t>(t.phase>=sourceLength?std::fmod(t.phase,static_cast<double>(sourceLength)):t.phase);
        }else if(t.tailRemaining){const float progress=static_cast<float>(--t.tailRemaining)/fadeLength;out={t.tail.left*progress,t.tail.right*progress};t.last=out;}
        else t.last={};
        const auto retainedOut=tickRetained(t);out.left+=retainedOut.left;out.right+=retainedOut.right;t.last=out;
        // A source can advance behind the queued volume gate. Process its chosen
        // effect chain before gating audible output and STOP's raw
        // source tail. Never feed already-filtered PCM back through this chain.
        auto equalized=out;
        if(captureStem&&stemDryLeft&&stemDryRight){
            stemDryLeft[id]=out.left;stemDryRight[id]=out.right;
        }
        if(t.handoffDriveMask){
            // A removed pre-compressor drive stays audible only while its own
            // bypass ramp reaches dry. Once dry it is identity, so dropping it is
            // seamless and the compressor lookahead has seen the ramp, not a step.
            // Tick in the original pre-C order; the fallback only covers defensive
            // state (a mask without an order never occurs after setSignalChain).
            if(t.handoffDriveOrderCount){
                for(unsigned i=0;i<t.handoffDriveOrderCount;++i){
                    const auto k=t.handoffDriveOrder[i];
                    if(t.handoffDriveMask&(1u<<k))equalized=tickDrive(id,k,equalized,eqSource);
                }
            }else for(unsigned k=0;k<3;++k)if(t.handoffDriveMask&(1u<<k))equalized=tickDrive(id,k,equalized,eqSource);
            if(!t.handoffDriveRemaining||!--t.handoffDriveRemaining)t.handoffDriveMask=0,t.handoffDriveOrderCount=0;
        }
        const auto& driveBank=(*drives)[id];
        // A removed C keeps its wet stage processing at the old chain position for
        // one bounded out-ramp. Validate the retained prefix first: a simultaneous
        // reorder that changes the signal at that point falls back to a dry edit.
        auto& compressorState=(*compressors)[id];
        bool compressorTail=compressorState.removal;
        if(compressorTail){
            bool valid=compressorState.removalPrefixLength<=v.signalChain.size;
            for(unsigned i=0;i<compressorState.removalPrefixLength&&valid;++i)
                if(v.signalChain.codes[i]!=compressorState.removalPrefix[i])valid=false;
            if(!valid){compressorTail=false;compressorState.removal=false;finishCompressorTransition(id,false,true);compressorState.filter.cancelTransition();}
        }
        unsigned chainProcessed=0;
        auto serviceCompressorRemoval=[&](){
            if(!compressorTail)return;
            equalized=tickCompressorRemoval(id,equalized,eqSource);
            if(!compressorState.removal)compressorTail=false;
        };
        if(compressorTail&&compressorState.removalIndex==0)serviceCompressorRemoval();
        for(const auto code:v.signalChain.text()){
            if(code=='Q')equalized=tickEqualizer(id,equalized,eqSource);
            else if(code=='C')equalized=tickCompressor(id,equalized,eqSource);
            else if(code=='A')equalized=tickArp(id,equalized,eqSource);
            else if(code=='D'){if(delayStorage->hasOwner(id))equalized=tickDelay(id,equalized,eqSource);}
            else if(code=='B'){if(reverbStorage->hasOwner(id))equalized=tickReverb(id,equalized,eqSource);}
            else if(code=='K'){equalized=tickDusk(id,equalized);if(!eqSource)equalized={};}
            else if(code=='Z'){equalized=tickZigZ(id,equalized);if(!eqSource)equalized={};}
            else if(code=='G'){equalized=tickGriz(id,equalized);if(!eqSource)equalized={};}
            // Keep the first preparation after clear/cancel. Only skip a
            // prepared processor whose own tick is an exact, stateless bypass.
            else if(code=='T'){if(!driveBank.prepared||!driveBank.filters[0].isBypassed())equalized=tickDrive(id,0,equalized,eqSource);}
            else if(code=='O'){if(!driveBank.prepared||!driveBank.filters[1].isBypassed())equalized=tickDrive(id,1,equalized,eqSource);}
            else if(code=='F'){if(!driveBank.prepared||!driveBank.filters[2].isBypassed())equalized=tickDrive(id,2,equalized,eqSource);}
            // Unported original codes retain their position as metadata.
            else {const int slot=afxSlot(code);if(slot>=0)equalized=tickAfx(id,static_cast<unsigned>(slot),equalized,eqSource);}
            ++chainProcessed;
            if(compressorTail&&chainProcessed==compressorState.removalIndex)serviceCompressorRemoval();
        }
        if(compressorTail&&chainProcessed<compressorState.removalIndex)serviceCompressorRemoval();
        // A temporarily removed D must not strand a replacement's old owner.
        // Advance only its bounded transition with silence, then freeze it.
        if(!v.signalChain.contains('D')&&delayStorage->view(id).transitioning)(void)tickDelay(id,{},false);
        if(!v.signalChain.contains('B')&&reverbStorage->view(id).transitioning)(void)tickReverb(id,{},false);
        if(captureStem&&stemWetLeft&&stemWetRight){
            stemWetLeft[id]=equalized.left;stemWetRight[id]=equalized.right;
        }
        if(t.queuedGainAt){
            if(frame<t.queuedGainAt){out={};equalized={};}
            else if(fadeLength&&frame-t.queuedGainAt<fadeLength){
                const auto gain=static_cast<float>(frame-t.queuedGainAt+1)/fadeLength;
                out={out.left*gain,out.right*gain};
                equalized={equalized.left*gain,equalized.right*gain};
            }else t.queuedGainAt=0;
            // STOP/clear tails and replacements must use the audible value,
            // never leak a source that was advancing behind a closed graph gate.
            t.last=out;
        }
        out=equalized;
        const bool excluded=soloTrack>=0&&soloTrack!=static_cast<int>(&t-tracks.data());
        const bool silenced=v.muted||excluded||droneSolo;
        const float desired=silenced?0:v.volume;
        const float step=fadeLength?1.0f/static_cast<float>(fadeLength*4):2;
        t.gain+=std::clamp(desired-t.gain,-step,step);
        const float routeTarget=t.info.zigZ.enabled?1.f:0.f;const float routeStep=1.f/float(std::max(1u,fadeLength));
        t.zigZRoute=std::clamp(t.zigZRoute+std::clamp(routeTarget-t.zigZRoute,-routeStep,routeStep),0.f,1.f);
        const float mono=(out.left+out.right)*0.5f;
        const Stereo manual{mono*t.panGain.left*t.gain,mono*t.panGain.right*t.gain};
        const Stereo stereo{out.left*t.gain,out.right*t.gain};
        out={manual.left+(stereo.left-manual.left)*t.zigZRoute,manual.right+(stereo.right-manual.right)*t.zigZRoute};
        if(t.presetFadeRemaining){
            const float progress=1.f-static_cast<float>(--t.presetFadeRemaining)/static_cast<float>(std::max(1u,t.presetFadeLength));
            out.left=t.presetFadeFrom.left+(out.left-t.presetFadeFrom.left)*progress;
            out.right=t.presetFadeFrom.right+(out.right-t.presetFadeFrom.right)*progress;
        }
        if(t.stoppedOutputRemaining){
            // Cancelled glide output is already at the correct delay, gain, pan
            // and bank-bridge position. Fade that actual last output, not a
            // pre-effect sample routed through the newly cancelled fixed tap.
            const float gain=float(--t.stoppedOutputRemaining)/float(std::max(1u,t.stoppedOutputLength));
            out={t.stoppedOutputFrom.left*gain,t.stoppedOutputFrom.right*gain};
        }
        t.lastOutput=out;
        // Observe each loop after gain/pan, before MASTER/monitor/click mixing.
        (*meterWindows)[static_cast<unsigned>(&t-tracks.data())].pushStereo(out.left,out.right);
        if(t.meter.push(out.left,out.right))publishMeter(t);
        v.peak=std::max(v.peak,std::max(std::abs(out.left),std::abs(out.right)));mix.left+=out.left;mix.right+=out.right;
    }
    olderInput=previousInput;previousInput=input;++frame;return mix;
}
void LoopBank::configureSync(SyncSettings settings) noexcept {
    const auto previousBpm=sync.settings.bpm;
    sync.configure(settings,frame);for(auto& track:tracks)updateRate(track);
    if(previousBpm!=sync.settings.bpm)for(unsigned id=0;id<trackCount;++id)(void)delayStorage->setTempo(id,sync.settings.bpm);
    for(unsigned id=0;id<trackCount;++id)(*zigzs)[id].setBpm(sync.settings.bpm);
}
double LoopBank::effectiveRateFor(const Track& track,std::uint32_t length) const noexcept {
    double target=track.info.playbackRate;
    if(sync.settings.mode!=SyncMode::off&&!track.info.dynamicRecorded&&track.info.originalBpm>0&&length){
        const double duration=static_cast<double>(length)/rate;
        const double expected=duration/(sync.settings.bpm/track.info.originalBpm);
        const double ratio=expected/(sync.loopFrames()/rate);
        const double natural=ratio>=1?std::floor(ratio+0.5):1/std::max(1.0,std::floor(1/ratio+0.5));
        target=duration/(sync.loopFrames()/rate*natural)*track.info.playbackRate;
    }
    return std::max(.001,target);
}
void LoopBank::updateRate(Track& track,bool directSpeedEdit) noexcept {
    if(!track.clip)return;
    const auto previousControl=static_cast<float>(track.phaseRate);
    const auto target=effectiveRateFor(track,track.info.length);
    track.phaseRate=std::max(0.001,target); // JS source offset uses Number before AudioParam float conversion.
    const auto next=static_cast<float>(track.phaseRate);
    // The newest source is owned by the in-flight MULT snapshot. A tempo
    // target before its future initial-rate event cannot rewrite that source
    // or affect the older source that is waiting to stop at its replacement.
    if(track.info.state==LoopState::finalizing&&track.multiplySource)return;
    // Metadata and the current source AudioParam can differ: a future source
    // retains its initial-rate event at its start time. Unchanged clock polls
    // must not replay an older user control into that source after it starts.
    if(next==previousControl&&!directSpeedEdit)return;
    if(track.info.phaseApplyFrame>frame)return;
    if(directSpeedEdit&&track.info.phaseApplyFrame==frame){
        // A later AudioParam write at the same start timestamp wins.
        for(unsigned at=phaseRead;at!=phaseWrite;at=(at+1)%phaseCapacity){auto& e=phaseEvents[at];
            if(e.track!=static_cast<std::uint32_t>(&track-tracks.data())||e.epoch!=track.phaseEpoch||e.frame!=frame)continue;
            // A sub-sample future event can round to this native frame while
            // still following the user's write on the AudioParam timeline.
            if(e.sourceStartSeconds>static_cast<double>(frame)/rate)return;
            e.rate=next;
        }
    }
    if(next==track.targetRate)return;
    track.targetRate=next;track.rateRemaining=fadeLength*4;
    if(track.rateRemaining)track.rateIncrement=(next-track.rate)/track.rateRemaining;else track.rate=next;
}
void LoopBank::schedules(Track& track) noexcept {
    auto& state=track.info.state;
    if(track.startAt&&frame>=track.startAt){
        // A grid deadline is not source creation. A delayed/cancelled message
        // callback must not leak samples or move the user-visible queued state.
        if(waitingQueuedSource(track)&&track.queuedSourcePending)return;
        const bool queued=waitingQueuedSource(track);
        track.startAt=0;
        if(state==LoopState::armed){
            state=LoopState::recording;
            if(track.recordPrefix&&freeCount){
                track.blocks[track.blockCount++]=freeBlocks[--freeCount];
                for(std::uint32_t i=0;i<track.recordPrefix;++i){
                    const auto value=track.recordPrefix==2&&i==0?olderInput:previousInput;
                    sample(track,track.captureLength,0)=value.left;sample(track,track.captureLength,1)=value.right;++track.captureLength;
                }
            }
            track.recordPrefix=0;
        }
        else if(queued){
            if(state==LoopState::finalizing)track.playWhileFinalizing=true;
            else if(state!=LoopState::multiplying)state=track.info.stopPending?LoopState::stopping:LoopState::playing;
            track.presetFadeRemaining=0;track.presetFadeLength=0;track.presetFadeFrom={};
            track.tailRemaining=0;restartSource(track,queuedStartMode==QueuedStartMode::messageCallback&&track.queuedSourceTicket);blend(track);
        }
    }
    if(track.endAt&&frame>=track.endAt){
        track.endAt=0;
        if(state==LoopState::stopping||(state==LoopState::finalizing&&track.queuedStoredEdit))stop(track);
        else if(state==LoopState::recording)(void)finish(track);
    }
}
bool LoopBank::copyWaveform(std::uint32_t id,std::uint64_t expected,std::array<float,waveformWidth>& peaks) const noexcept {
    if(id>=trackCount||!tracks[id].clip||tracks[id].clip->waveformId!=expected)return false;
    peaks=tracks[id].clip->peaks;return true;
}
std::array<LoopView,LoopBank::trackCount> LoopBank::view() const noexcept {
    std::array<LoopView,trackCount> views{};
    for(std::uint32_t i=0;i<trackCount;++i){views[i]=tracks[i].info;views[i].waveformId=tracks[i].clip?tracks[i].clip->waveformId:0;views[i].sourceChannels=tracks[i].clip?tracks[i].clip->sourceChannels:2;views[i].solo=soloTrack==static_cast<int>(i);views[i].effectiveRate=static_cast<float>(tracks[i].phaseRate);
        views[i].clearEpoch=tracks[i].clearEpoch;views[i].sourceRevision=tracks[i].sourceRevision;views[i].afxEpoch=tracks[i].afxEpoch;views[i].fxScalarSerial=fxSerials[i];views[i].scheduledFrame=tracks[i].startAt?tracks[i].startAt:tracks[i].endAt;
        views[i].stopTailLeft=tracks[i].stoppedOutputFrom.left;views[i].stopTailRight=tracks[i].stoppedOutputFrom.right;views[i].stopTailRemaining=tracks[i].stoppedOutputRemaining;
        const auto& t=tracks[i];auto& v=views[i];v.queuedSourceReady=hasPreparedQueuedSource(t);
        v.delayTransitioning=delayStorage->view(i).transitioning;
        v.reverbTransitioning=reverbStorage->view(i).transitioning;
        const auto& compressor=(*compressors)[i];
        v.compressorTransitions[0]=compressor.transition;
        v.compressorTransitions[1]=compressor.previousTransition;
        auto& current=v.compressorTransitions[0];
        current.active=compressor.filter.transitioning()||compressor.removal;
        current.removal=current.removal||compressor.removal||compressor.filter.transitionOut();
        if(current.active){
            current.remaining=compressor.filter.transitioning()?compressor.filter.transitionRemainingFrames():(compressor.removal?1u:0u);
            current.endFrame=frame+current.remaining;
        }
        v.stutterClock=(v.stutterClock||t.historyClock)&&t.clip&&(v.state==LoopState::playing||v.state==LoopState::stopping);
        if(v.stutterClock){
            const double duration=v.length/rate,now=static_cast<double>(frame)/rate;
            const double visualRate=t.historyClock?effectiveRateFor(t,v.length):t.phaseRate;
            const double position=sync.settings.mode!=SyncMode::off?(now-sync.origin/rate)*visualRate-v.startDelay*duration:(now-t.sourceStartFrame/rate)*visualRate+t.sourceOffset/rate;
            double progress=std::fmod(position,duration);if(progress<0)progress+=duration;v.clockProgress=progress/duration;
        }
    }
    return views;
}
}
