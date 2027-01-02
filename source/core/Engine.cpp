#include "core/Engine.h"
#include "core/HostedLatency.h"
#include "core/Wav.h"
#include <algorithm>
#include <cmath>
namespace aion {
struct Engine::LatencyDelayBank {
    StereoDelayRing dry;
    StereoDelayRing loopSum,droneSum,samplerSum,click;
    std::array<StereoDelayRing,LoopBank::trackCount> loopDry,loopWet;
    std::array<StereoDelayRing,droneCapacity> droneDry,droneWet;
    std::array<StereoDelayRing,samplerCapacity> samplerDry,samplerWet;
    void prepare(int maximumDelayFrames) {
        dry.prepare(maximumDelayFrames);
        loopSum.prepare(maximumDelayFrames);droneSum.prepare(maximumDelayFrames);
        samplerSum.prepare(maximumDelayFrames);click.prepare(maximumDelayFrames);
        for(auto& ring:loopDry)ring.prepare(maximumDelayFrames);
        for(auto& ring:loopWet)ring.prepare(maximumDelayFrames);
        for(auto& ring:droneDry)ring.prepare(maximumDelayFrames);
        for(auto& ring:droneWet)ring.prepare(maximumDelayFrames);
        for(auto& ring:samplerDry)ring.prepare(maximumDelayFrames);
        for(auto& ring:samplerWet)ring.prepare(maximumDelayFrames);
    }
    void resetNativeHistory() noexcept {
        loopSum.resetHistory();droneSum.resetHistory();
        samplerSum.resetHistory();click.resetHistory();
        for(auto& ring:loopDry)ring.resetHistory();
        for(auto& ring:loopWet)ring.resetHistory();
        for(auto& ring:droneDry)ring.resetHistory();
        for(auto& ring:droneWet)ring.resetHistory();
        for(auto& ring:samplerDry)ring.resetHistory();
        for(auto& ring:samplerWet)ring.resetHistory();
    }
};
float Engine::softLimit(float value) noexcept {
    if(!std::isfinite(value))return 0.0f;
    constexpr float knee=0.95f;
    constexpr float ceiling=0.98f;
    constexpr float width=ceiling-knee;
    const float magnitude=std::abs(value);
    if(magnitude<=knee)return value;
    // C1 output knee: the old exponential knee kept the value continuous but its
    // right derivative at |x|=knee was width/0.30 = 0.1, a 90% slope step that
    // produces a hard corner. The rational approach below is exactly 1 at the
    // join (d/dx [width*e/(e+width)] = 1 at e=0), decays smoothly and only
    // approaches the ceiling algebraically, so unlike a matched-slope
    // exponential it does not collapse onto one float value for hot material.
    const float excess=magnitude-knee;
    const float limited=knee+width*excess/(excess+width);
    return std::copysign(limited,value);
}
Engine::Engine(MeterEventScope scope,QueuedStartMode queuedStart) :loops(scope,queuedStart) {}
std::uint64_t Engine::masterRecordMaxFramesForRate(double sampleRate) noexcept {
    if(!std::isfinite(sampleRate)||sampleRate<=0)return 0;
    const auto rateFrames=static_cast<std::uint64_t>(sampleRate*1800.0);
    return std::min(rateFrames,wavFloat32MaxFrames);
}
Engine::~Engine() {clearPendingLoads();}
void Engine::clearPendingLoads() noexcept {
    LoopBank::LoadRequest* request=nullptr;
    while(loadRequests.pop(request)){delete request->clip;delete request;}
}
void Engine::prepare(double sampleRate, std::uint32_t poolFrames,DeviceOutputLatency reportedOutputLatency) {
    // Requests not yet visible to audio are message-side allocations; the
    // stopped prepare owner can retire them before the generation changes.
    clearPendingLoads();
    // A configuration change retires every preparation admitted before it,
    // including one that has not reached this audio owner yet.
    loops.cancelLoads();
    enableDuskMidi(false);
    cancelAllArpPreparations();
    cancelAllDelayEdits();
    cancelAllReverbEdits();
    loopFxReadyMask.store(allLoopTracks,std::memory_order_release);
    auto midiContext=midiDispatch();midi->prepare(midiContext);
    double rate = sampleRate;
    if (!std::isfinite(rate) || rate < 8000.0 || rate > 384000.0) rate = 48000.0;
    epoch.fetch_add(1, std::memory_order_acq_rel);
    loops.cancelProjectSnapshot();
    loops.cancelProjectOpen();
    projectOpenMidiPending=false;
    projectOpenMixerPending=false;
    loops.setAudioGeneration(generation());
    for(auto& fence:reverbPresetFences)fence.store(0,std::memory_order_release);
    audioReset = preparedRate != 0 && preparedRate != rate;
    if (preparedRate != rate || loops.capacity() != std::clamp(poolFrames / LoopBank::blockFrames, 1u, LoopBank::maxBlocks) * LoopBank::blockFrames)
        loops.prepare(poolFrames, static_cast<std::uint32_t>(rate * 0.005), rate);
    else (void) loops.apply(LoopAction::stopAll, 0);
    loops.resetTimeline();loops.resetMeterGraphEvents(generation());liveInput->cancel();meterTransfer->reset();meterGraphStarts->clear();sentWaveforms.fill(0);waveformCursor=0;metronome.prepare(rate);trackerPlayback->prepare(rate,generation());countIn.prepare(rate);inputMixer.prepare(rate);drones->prepare(rate);samplers->prepare(rate);
    if(!latencyDelay)latencyDelay=std::make_unique<LatencyDelayBank>();
    latencyDelay->prepare(hostedInputMaxLatencySamples);
    latencyDelaysActive=false;appliedEffectLatencySamples=0;appliedTotalLatencySamples=0;
    lastInstrumentLatencySamples=0;haveInstrumentLatencySnapshot=false;latencyQuarantined=false;
    monitorLoopGate=1.0f;monitorLoopGateInitialized=false;preparedRate = rate;
    // Prepared bounded recorder storage: several seconds of unread performed mix
    // plus a hard per-take limit. Allocated only here, never in the callback.
    {
        const auto ringSeconds=6.0;
        const auto ring=static_cast<std::uint32_t>(std::clamp(rate*ringSeconds,4096.0,1048576.0));
        const auto maxFrames=masterRecordMaxFramesForRate(rate);
        masterRecorder.prepare(rate,ring,maxFrames);
    }
    LoopCommand oldCommand{}; while (loopCommands->pop(oldCommand)) {};
    // Retire unprocessed requests, but retain an already completed receipt.
    // Its registry survives prepare, so the message owner must still reconcile
    // that audible fact, including a cancellation after this reconfigure.
    {AfxInstallRequest discard{}; while(afxRequests->pop(discard)){}}
    // Scheduled control edits of the retired generation are unprocessed work: the
    // queue is emptied and never republished. Completed receipts stay queued so
    // the message owner can reconcile values that are already installed (the
    // registry and its values survive prepare).
    {AfxValueEdit discard{}; while(afxValueEdits->pop(discard)){--afxValueOutstanding;}}
    if(hasPendingAfxValue)--afxValueOutstanding;
    hasPendingAfxValue=false;
    lastAfxValueFrame=0;
    {AfxInstallResult completed{};
     if(afxResults->pop(completed)&&completed.requestId==afxOutstandingRequest)
         (void)afxResults->push(completed);
     else afxOutstandingRequest=0;}
    admittedAfxLetterMask.store(loops.afxLetterMaskValue(),std::memory_order_release);
    for(unsigned track=0;track<LoopBank::trackCount;++track)
        afxTrackEpochs[track].store(loops.afxEpochValue(track),std::memory_order_release);
    hasPendingLoop = false; lastRequestId = 0; rejected = false;
    seenPanicCount=panicCount.load(std::memory_order_acquire);panicMuteRemaining=0;
    clearRequestReceipts.fill(0);
    transport={};
    callbackClock={};
    trackerPlayback->cancel();
    outputLatency=validatedOutputLatency(reportedOutputLatency,rate);
    frame = 0; gain = target = increment = renderedMasterPeak = 0.0f; remaining = 0;
    afxScheduleFrame.store(0,std::memory_order_release);
    rampLength = static_cast<std::uint32_t>(std::clamp(rate * 0.02, 1.0, 38400.0));
    GainCommand discard{}; while (commands.pop(discard)) {};
    hasPending = false;
}
void Engine::setTarget(float value) noexcept {
    value = std::isfinite(value) ? std::clamp(value, 0.0f, 2.0f) : 0.0f;
    if (value == target) return;
    target = value; remaining = rampLength; increment = (target - gain) / static_cast<float>(remaining);
}
bool Engine::enqueue(GainCommand command) noexcept {
    return std::isfinite(command.gain) && command.gain >= 0.0f && command.gain <= 2.0f && commands.push(command);
}
bool Engine::enqueueLoop(LoopCommand command) noexcept {
    if(command.arpTransaction||command.delayTransaction||command.reverbTransaction
        ||command.action==LoopAction::delay||command.action==LoopAction::delayBank
        ||command.action==LoopAction::reverb||command.action==LoopAction::reverbBank)return false; // Tracked edits use their dedicated admission.
    if (command.generation == 0 || command.generation != generation() || command.track >= LoopBank::trackCount
        || !std::isfinite(command.value)) return false;
    if(command.action==LoopAction::equalizer&&(!validEqSettings(command.equalizer)||(command.eqMask&~eqAllParameters)))return false;
    if(command.action==LoopAction::compressor&&(!validCompressorSettings(command.compressor)||(command.compressorMask&~compressorAllParameters)))return false;
    if(command.action==LoopAction::signalChain&&!validSignalChain(command.signalChain,admittedAfxLetterMask.load(std::memory_order_acquire)))return false;
    if(command.action==LoopAction::drive&&(!validDriveBank(command.drives)||(command.driveMask&~allDriveFields)))return false;
    if(command.action==LoopAction::arpDelay&&(!validArpRenderSettings(command.arp)||(command.arpMask&~arpAllParameters)||(command.arpPreset&&command.arpMask!=arpAllParameters)))return false;
    if(command.action==LoopAction::dusk&&(!validDuskSettings(command.dusk)||!command.duskMask||(command.duskMask&~0x1ff)))return false;
    if(command.action==LoopAction::zigZ&&(!validZigZSettings(command.zigZ)||!command.zigZMask||(command.zigZMask&~0xfu)))return false;
    if(command.action==LoopAction::griz&&(!validGrizSettings(command.griz)||!command.grizMask||(command.grizMask&~0x3ffu)))return false;
    if(isMeterCommand(command.action)&&!command.meterGraphTicket)return false;
    if((command.action==LoopAction::meterQueuedWindowStart||command.action==LoopAction::meterQueuedWindowRequest||command.action==LoopAction::meterQueuedGraphRequest)
        &&(command.frame||!command.meterQueueId||!command.meterBufferId))return false;
    if(command.action==LoopAction::stutterStart)command.stutterRevision=stutterRevisions[command.track].load(std::memory_order_acquire);
    command.installEpoch=loops.projectOpenEpochValue();
    return loopCommands->push(command);
}
bool Engine::enqueueEqBank(const std::array<EqSettings,LoopBank::trackCount>& settings,std::uint32_t firstRequest) noexcept {
    if(!firstRequest||firstRequest>UINT32_MAX-LoopBank::trackCount||!generation())return false;
    std::array<LoopCommand,LoopBank::trackCount> batch{};
    const auto installEpoch=loops.projectOpenEpochValue();
    for(unsigned i=0;i<settings.size();++i){
        if(!validEqSettings(settings[i]))return false;
        auto& c=batch[i];c.action=LoopAction::equalizer;c.track=i;c.requestId=firstRequest+i;
        c.generation=generation();c.equalizer=settings[i];c.eqCheckEpoch=false;c.installEpoch=installEpoch;
    }
    return loopCommands->pushBatch(batch);
}
bool Engine::enqueueEffectsBank(const std::array<EqSettings,LoopBank::trackCount>& eq,
                               const std::array<CompressorSettings,LoopBank::trackCount>& comp,std::uint32_t firstRequest) noexcept {
    constexpr unsigned count=LoopBank::trackCount;
    if(!firstRequest||firstRequest>UINT32_MAX-count*2||!generation())return false;
    std::array<LoopCommand,count*2> batch{};
    const auto current=generation();
    const auto installEpoch=loops.projectOpenEpochValue();
    for(unsigned i=0;i<count;++i){
        if(!validEqSettings(eq[i])||!validCompressorSettings(comp[i]))return false;
        auto& q=batch[i];q.action=LoopAction::equalizer;q.track=i;q.requestId=firstRequest+i;q.generation=current;q.equalizer=eq[i];q.eqCheckEpoch=false;q.installEpoch=installEpoch;
        auto& c=batch[i+count];c.action=LoopAction::compressor;c.track=i;c.requestId=firstRequest+count+i;c.generation=current;c.compressor=comp[i];c.compressorCheckEpoch=false;c.installEpoch=installEpoch;
    }
    return loopCommands->pushBatch(batch);
}
bool Engine::enqueueEffectsBank(const std::array<EqSettings,LoopBank::trackCount>& eq,
                               const std::array<CompressorSettings,LoopBank::trackCount>& comp,
                               const std::array<SignalChain,LoopBank::trackCount>& chain,std::uint32_t firstRequest) noexcept {
    constexpr unsigned count=LoopBank::trackCount;
    if(!firstRequest||firstRequest>UINT32_MAX-count*3||!generation())return false;
    std::array<LoopCommand,count*3> batch{};
    const auto current=generation();
    const auto installEpoch=loops.projectOpenEpochValue();
    const auto letters=admittedAfxLetterMask.load(std::memory_order_acquire);
    for(unsigned i=0;i<count;++i){
        if(!validEqSettings(eq[i])||!validCompressorSettings(comp[i])||!validSignalChain(chain[i],letters))return false;
        auto& q=batch[i];q.action=LoopAction::equalizer;q.track=i;q.requestId=firstRequest+i;q.generation=current;q.equalizer=eq[i];q.eqCheckEpoch=false;q.installEpoch=installEpoch;
        auto& c=batch[i+count];c.action=LoopAction::compressor;c.track=i;c.requestId=firstRequest+count+i;c.generation=current;c.compressor=comp[i];c.compressorCheckEpoch=false;c.installEpoch=installEpoch;
        auto& r=batch[i+count*2];r.action=LoopAction::signalChain;r.track=i;r.requestId=firstRequest+count*2+i;r.generation=current;r.signalChain=chain[i];r.chainCheckEpoch=false;r.installEpoch=installEpoch;
    }
    return loopCommands->pushBatch(batch);
}
void Engine::discardPendingLoopWork(std::uint32_t boundaryRequestId) noexcept {
    const auto discardedUiCommand=[&](const LoopCommand& command) noexcept {
        if(!isMeterCommand(command.action)&&command.action!=LoopAction::delay&&command.action!=LoopAction::delayBank
            &&command.action!=LoopAction::reverb&&command.action!=LoopAction::reverbBank){
            lastRequestId=std::max(lastRequestId,command.requestId);rejected=true;
        }
    };
    const auto stale=[&](const LoopCommand& command) noexcept {
        return command.requestId<=boundaryRequestId;
    };
    if(hasPendingLoop&&stale(pendingLoop)){discardedUiCommand(pendingLoop);hasPendingLoop=false;}
    LoopCommand next{};
    // Admission order is monotonic in requestId for product commands, so stale
    // entries form a prefix. Stop at the first newer recovery command instead
    // of dropping work admitted after the panic boundary.
    for(unsigned n=0;n<256&&!hasPendingLoop&&loopCommands->pop(next);++n){
        if(stale(next)){discardedUiCommand(next);continue;}
        pendingLoop=next;hasPendingLoop=true;
    }
}
bool Engine::consumePriorityPanic() noexcept {
    const auto requested=panicCount.load(std::memory_order_acquire);
    if(requested==seenPanicCount)return false;
    seenPanicCount=requested;
    const auto boundary=panicBoundary.load(std::memory_order_relaxed);
    discardPendingLoopWork(boundary);
    const bool stopped=applyLoop(LoopAction::stopAll,0,0,false);
    samplers->applyPriorityPanic();
    if(hostedInstrumentSource)hostedInstrumentSource->panic();
    if(hostedEffectSource)hostedEffectSource->panic();
    inputMixer.panic();
    if(preparedRate>0)
        panicMuteRemaining=std::max(panicMuteRemaining,
            static_cast<std::uint64_t>(std::llround(preparedRate*0.1)));
    lastAppliedAction=static_cast<std::uint8_t>(LoopAction::stopAll);
    lastAppliedTrack=0;lastAppliedFrame=frame;
    return stopped;
}
bool Engine::applyMidi(LoopAction action,std::uint32_t track,double value) noexcept {
    if(action==LoopAction::record&&!midiInputAvailable)return false;
    if(action==LoopAction::stopAll)discardPendingLoopWork(~std::uint32_t{0});
    return applyLoop(action,track,value);
}
bool Engine::applyLoop(LoopAction action,std::uint32_t track,double value,bool preserveTracker) noexcept {
    const bool ok=action==LoopAction::startDelay?loops.setStartDelay(track,value):action==LoopAction::clearMergedSource?loops.clearMergedSource(track,value):loops.apply(action,track,static_cast<float>(value));
    if(!ok)return false;
    if((action==LoopAction::stopAll||action==LoopAction::clearAll)&&!preserveTracker)trackerPlayback->cancelAll();
    if(action==LoopAction::stopAll||action==LoopAction::clearAll){cancelArpPreparation();cancelStaleArpPreparations();}
    else if(action==LoopAction::clear){cancelArpPreparation(track);cancelStaleArpPreparations();}
    else if(action==LoopAction::clearMergedSource)cancelStaleArpPreparations();
    if(action==LoopAction::stopAll||action==LoopAction::clearAll){cancelDelayEdit();cancelStaleDelayEdits();}
    else if(action==LoopAction::clear){cancelDelayEdit(track);cancelStaleDelayEdits();}
    else if(action==LoopAction::clearMergedSource)cancelStaleDelayEdits();
    if(action==LoopAction::stopAll||action==LoopAction::clearAll){cancelReverbEdit();cancelStaleReverbEdits();}
    else if(action==LoopAction::clear){cancelReverbEdit(track);cancelStaleReverbEdits();}
    else if(action==LoopAction::clearMergedSource)cancelStaleReverbEdits();
    if(action==LoopAction::stopAll||action==LoopAction::clearAll)meterGraphStarts->clear();
    else if(action==LoopAction::clear||action==LoopAction::clearMergedSource)
        meterGraphStarts->discardIf([&](const MeterGraphStart& start) noexcept {return start.clearEpoch!=loops.trackView(start.track).clearEpoch;});
    auto context=midiDispatch();
    if(action==LoopAction::stopAll||action==LoopAction::clearAll)midi->cancel(context);
    else if(action==LoopAction::clear)midi->cancel(context,static_cast<int>(track));
    if(action==LoopAction::record){
        const auto view=loops.trackView(track);
        if(view.state==LoopState::recording&&view.dynamicRecorded)liveInput->start(track,generation(),view.captureStartFrame);
        const double start=loops.armedStartSeconds(track);
        if(start>=0){const auto settings=loops.syncView().settings;countInTrack=track;
            countIn.schedule(static_cast<double>(frame)/preparedRate,start,settings.bpm,settings.numerator,settings.countInAudio,settings.countIn);}
    }else if(action==LoopAction::stopAll||action==LoopAction::clearAll||
        (track==countInTrack&&(action==LoopAction::finish||action==LoopAction::stop||action==LoopAction::stopImmediate||action==LoopAction::clear)))countIn.cancel();
    return true;
}
void Engine::process(float* const* channels, int count, int frames,std::span<const MidiEvent> midiEvents, bool nonRealtime,ProcessorClockObservation processorEntry,DeviceCallbackObservation deviceEntry) noexcept {
    if (count < 0 || frames < 0 || (count > 0 && channels == nullptr)) return;
    const auto callbackBegin=frame;
    auto serial=callbackClock.serial+1;if(!serial)++serial;
    const bool hasHostTime=transport.hostValid&&transport.hasHostTimeNs&&transport.callbackFrame==callbackBegin;
    const CallbackClockStamp thisCallback{serial,callbackBegin,callbackBegin+static_cast<unsigned>(frames),hasHostTime?transport.hostTimeNs:0,preparedRate,generation(),hasHostTime,nonRealtime,
        outputLatency.available?static_cast<std::uint32_t>(outputLatency.samples):0,outputLatency.available,validatedProcessorClock(processorEntry),validatedDeviceCallback(deviceEntry,frames)};
    activeCallbackSerial=serial;
    loops.setMeterCallbackClock(thisCallback);
    float peak = 0.0f, inputPeak = 0.0f, masterPeak=0.0f, preClampPeak=0.0f;
    if(nonRealtime)loops.completeOfflineEdits();
    // A cancelled ready graph must lose its pending slot BEFORE bank adoption.
    cancelStaleArpPreparations();
    cancelStaleDelayEdits();
    cancelStaleReverbEdits();
    cancelStaleReverbBank();
    const auto projectOpenEpochBefore=loops.projectOpenEpochValue();
    loops.beginBlock();
    if(loops.projectOpenEpochValue()!=projectOpenEpochBefore){
        // Audio-owned cancellation fence for an accepted project install: even
        // a direct Engine caller cannot execute old tracker rows against the new
        // clips before message adoption. Queued starts are rejected too.
        trackerPlayback->requestStop();
        trackerPlayback->cancel(true);
    }
    trackerPlayback->beginBlock(frame,loops);
    inputMixer.begin();
    if(hostedInstrumentSource)hostedInstrumentSource->beginBlock();
    if(hostedEffectSource)hostedEffectSource->beginBlock(inputMixer.chainEpoch());
    consumePriorityPanic();
    const bool hostedInput=inputMixer.usesHostedInstrument();
    // D6 bounded alignment: only the hosted InputId 0 path reports prepared
    // plugin latency. The hosted instrument/effects already delay their own
    // output; DRY gets the hosted-effect-chain delay, and every zero-latency
    // native bus/stem plus the monitor-only click shifts by the total input
    // latency so master take, monitor and all stems share one timeline.
    bool effectLatencyValid=true;
    int instrumentLatency=0;
    if(hostedInput&&hostedInstrumentSource){
        const int reported=std::clamp(hostedInstrumentSource->activeLatencySamples(),
            0,hostedInputMaxLatencySamples);
        if(hostedInstrumentSource->latencyHoldForStateCapture()
            &&haveInstrumentLatencySnapshot&&reported==0){
            instrumentLatency=lastInstrumentLatencySamples;
        }else{
            instrumentLatency=reported;
            lastInstrumentLatencySamples=reported;
            haveInstrumentLatencySnapshot=true;
        }
    }else{
        lastInstrumentLatencySamples=0;
        haveInstrumentLatencySnapshot=false;
    }
    const int effectLatency=inputMixer.hostedChainLatencySamples(hostedEffectSource,effectLatencyValid);
    const int rawTotalLatency=instrumentLatency+effectLatency;
    latencyQuarantined=!effectLatencyValid||rawTotalLatency<0
        ||rawTotalLatency>hostedInputMaxLatencySamples;
    appliedEffectLatencySamples=latencyQuarantined?0:effectLatency;
    appliedTotalLatencySamples=latencyQuarantined?0:rawTotalLatency;
    const bool delayNative=appliedTotalLatencySamples>0;
    if(latencyDelay){
        if(delayNative){
            if(!latencyDelaysActive){latencyDelay->resetNativeHistory();latencyDelaysActive=true;}
        }else if(latencyDelaysActive){
            latencyDelay->resetNativeHistory();latencyDelaysActive=false;
        }
    }
    int hostedChunkStart=0,hostedChunkEnd=0;
    bool hostedValid=false;
    const bool chunkedInput=hostedEffectSource!=nullptr
        &&(hostedEffectSource->hasActiveEffect()||inputMixer.hasOrderedChain());
    int effectChunkBase=0,effectChunkEnd=0;
    bool effectChunkSourceValid=false;
    const InputTapSample* effectChunkTaps=nullptr;
    serviceAfxInstall();
    serviceArpPreparations();
    serviceDelayEdits();
    serviceReverbEdits();
    serviceReverbBank();
    for(unsigned id=0;id<LoopBank::trackCount;++id){
        const auto retired=sourceRetirements[id].load(std::memory_order_acquire);
        if(static_cast<std::uint32_t>(retired>>32)==thisCallback.generation)
            loops.retireQueuedSourceThrough(id,static_cast<std::uint32_t>(retired));
    }
    auto midiContext=midiDispatch();midi->begin(midiContext);
    const auto midiRevision=midiCancellation.load(std::memory_order_acquire);
    if(midiRevision!=seenMidiCancellation){midi->cancel(midiContext);seenMidiCancellation=midiRevision;}
    const auto learnRevision=midiLearnCancellation.load(std::memory_order_acquire);
    if(learnRevision!=seenMidiLearnCancellation){midi->cancelLearn();seenMidiLearnCancellation=learnRevision;}
    const auto overflowRevision=midiOverflowRevision.load(std::memory_order_acquire);
    if(overflowRevision!=seenMidiOverflow){midi->overflow(midiContext);seenMidiOverflow=overflowRevision;}
    if(midiEvents.size()>256){midi->overflow(midiContext);midiEvents={};}
    for(std::size_t n=0;n<midiEvents.size();++n)if((frames==0?midiEvents[n].offset!=0:midiEvents[n].offset>=static_cast<unsigned>(frames))||(n&&midiEvents[n].offset<midiEvents[n-1].offset)){midi->overflow(midiContext);midiEvents={};break;}
    std::size_t midiRead=0;
    ExportRequest exportRequest{};
    if(exportRequests.pop(exportRequest))
        (void)loops.requestExport(exportRequest.generation==generation()?exportRequest.track:LoopBank::trackCount,exportRequest.waveformId,exportRequest.floatPcm,exportRequest.encoding);
    LoopBank::LoadRequest* loadRequest=nullptr;
    if(loadRequests.pop(loadRequest)) {
        if(loadRequest&&loadRequest->generation==generation()
            &&loadRequest->sampleRate==preparedRate)loops.beginLoad(loadRequest);
        else loops.rejectLoad(loadRequest,LoopBank::LoadStatus::stale);
    }
    for(unsigned id=0;id<LoopBank::trackCount;++id){const auto revision=stutterRevisions[id].load(std::memory_order_acquire);
        if(revision!=seenStutterRevisions[id]){loops.apply(LoopAction::stutterStop,id);seenStutterRevisions[id]=revision;}
    }
    const auto metroClock=loops.syncView();
    metronome.configure(static_cast<float>(metroClock.settings.bpm),static_cast<float>(metroClock.origin/preparedRate),metroClock.settings.numerator);
    drones->setClock(metroClock.settings.bpm,metroClock.origin,metroClock.settings.mode!=SyncMode::off,metroClock.loopSeconds*preparedRate);
    {
        const auto fence=drones->latestFreezeFenceForAudio();
        if(fence.valid&&!fence.detached&&fence.serial){
            auto actual=fence.source;
            if(fence.source.source==DroneSpectralFreeze::SourceKind::loop
                &&fence.source.track<LoopBank::trackCount){
                const auto view=loops.trackView(fence.source.track);
                actual.revision=view.waveformId;
                actual.clearEpoch=view.clearEpoch;
                actual.sampleRate=preparedRate;
                drones->applyActualFreezeSource(actual,fence.serial);
            }else if(fence.source.source==DroneSpectralFreeze::SourceKind::sampler
                &&fence.source.track<samplerCapacity){
                actual.revision=samplers->adoptedClipId(fence.source.track);
                actual.clearEpoch=0;
                actual.sampleRate=preparedRate;
                drones->applyActualFreezeSource(actual,fence.serial);
            }
        }
    }
    drones->beginBlock(frame);
    samplers->setClock(metroClock.settings.bpm);
    samplers->beginBlock();
    int loopApplied = 0;
    int applied = 0; // Bound work even when many past-due commands arrive together.
    // Hosts may flush MIDI with no samples. Dispatch at the current frame,
    // without rendering PCM, advancing clocks or draining ordinary UI commands.
    if(frames==0&&!midiEvents.empty()){
        for(const auto& event:midiEvents){midi->event(event,midiContext);if(nonRealtime)loops.completeOfflineEdits();}
        midi->tick(midiContext,nonRealtime);
        if(nonRealtime)loops.completeOfflineEdits();
    }
    // A host flush may carry a start/stop at the current sample boundary.
    if(frames==0)masterRecorder.applyRequests(frame,generation());
    for (int i = 0; i < frames; ++i, ++frame) {
        trackerPlayback->tick(frame,loops,this,&Engine::applyTrackerEvent);
        masterRecorder.applyRequests(frame,generation());
        if (!hasPending) hasPending = commands.pop(pending);
        while (hasPending && pending.frame <= frame && applied < 128) {
            setTarget(pending.gain); ++applied; hasPending = commands.pop(pending);
        }
        MeterGraphStart dueStart{};
        while(loopApplied<128&&meterGraphStarts->popDue(frame,dueStart)){
            if(dueStart.clearEpoch==loops.trackView(dueStart.track).clearEpoch)(void)loops.startMeterGraph(dueStart.track,dueStart.ticket);
            ++loopApplied;
        }
        if (!hasPendingLoop) hasPendingLoop = loopCommands->pop(pendingLoop);
        if(hasPendingLoop&&pendingLoop.arpTransaction>seenArpTransaction)serviceArpPreparations();
        if(hasPendingLoop&&pendingLoop.delayTransaction>seenDelayTransaction)serviceDelayEdits();
        if(hasPendingLoop&&pendingLoop.reverbTransaction>seenReverbTransaction){serviceReverbEdits();serviceReverbBank();}
        while (hasPendingLoop && (!pendingLoop.arpTransaction||pendingLoop.arpTransaction<=seenArpTransaction)
            && (!pendingLoop.delayTransaction||pendingLoop.delayTransaction<=seenDelayTransaction)
            && (!pendingLoop.reverbTransaction||pendingLoop.reverbTransaction<=seenReverbTransaction)
            && (pendingLoop.frame <= frame||isMeterCommand(pendingLoop.action)||(pendingLoop.arpTransaction&&!currentArpEdit(pendingLoop))
                ||(pendingLoop.delayTransaction&&!currentDelayCommand(pendingLoop))
                ||(pendingLoop.reverbTransaction&&!currentReverbCommand(pendingLoop))) && loopApplied < 128) {
            if(pendingLoop.action==LoopAction::meterQueuedWindowStart||pendingLoop.action==LoopAction::meterQueuedWindowRequest||pendingLoop.action==LoopAction::meterQueuedGraphRequest){
                // The callback has already happened on the message owner.
                // Validate against current audio ownership, not its old view.
                if(pendingLoop.generation==generation()&&meterGraphEventsCurrent()){
                    const bool graph=pendingLoop.action==LoopAction::meterQueuedGraphRequest;
                    if(graph)loops.submitQueuedMeterGraph(pendingLoop.track,pendingLoop.meterGraphTicket,pendingLoop.meterQueueId,pendingLoop.meterBufferId,generation());
                    else {
                        const bool accepted=loops.startQueuedMeterWindow(pendingLoop.track,pendingLoop.meterGraphTicket,pendingLoop.meterQueueId,pendingLoop.meterBufferId);
                        if(pendingLoop.action==LoopAction::meterQueuedWindowRequest)
                            loops.reportQueuedMeterWindow(accepted,pendingLoop.track,pendingLoop.meterGraphTicket,pendingLoop.meterQueueId,pendingLoop.meterBufferId);
                    }
                }
            }else if(pendingLoop.action==LoopAction::meterGraphStart){
                // Internal telemetry must not acknowledge or reject a UI action.
                if(pendingLoop.generation==generation()){
                    if(pendingLoop.frame>frame)(void)meterGraphStarts->push(pendingLoop.frame,loops.trackView(pendingLoop.track).clearEpoch,pendingLoop.track,pendingLoop.meterGraphTicket);
                    else (void)loops.startMeterGraph(pendingLoop.track,pendingLoop.meterGraphTicket);
                }
            }else if(pendingLoop.action==LoopAction::delayBank){
                applyDelayBank(pendingLoop);
            }else if(pendingLoop.action==LoopAction::delay){
                applyDelayEdit(pendingLoop); // Exact terminal receipt; never hijack ordinary UI acknowledgement.
            }else if(pendingLoop.action==LoopAction::reverb){
                applyReverbEdit(pendingLoop);
            }else if(pendingLoop.action==LoopAction::reverbBank){
                applyReverbBank(pendingLoop);
            }else{
                lastRequestId = pendingLoop.requestId;
                lastAppliedAction = static_cast<std::uint8_t>(pendingLoop.action);
                lastAppliedTrack = static_cast<std::uint8_t>(pendingLoop.track);
                lastAppliedFrame = frame;
                const bool cancelledStutter=pendingLoop.action==LoopAction::stutterStart&&pendingLoop.stutterRevision!=stutterRevisions[pendingLoop.track].load(std::memory_order_acquire);
                // Tracked FX edits carry their own never-reused transaction and
                // clear/settings identity receipts; let those owners reject a
                // pre-install edit instead of abandoning its preparation.
                const bool trackedFx=pendingLoop.arpTransaction||pendingLoop.delayTransaction||pendingLoop.reverbTransaction;
                rejected = pendingLoop.generation != generation()
                    || (!trackedFx&&pendingLoop.installEpoch != loops.projectOpenEpochValue()) || (!cancelledStutter&&
                    !(pendingLoop.action==LoopAction::equalizer
                      ?loops.setEqualizer(pendingLoop.track,pendingLoop.equalizer,pendingLoop.eqMask,pendingLoop.requestId,pendingLoop.eqClearEpoch,pendingLoop.eqCheckEpoch)
                      :pendingLoop.action==LoopAction::arpDelay
                      ?(pendingLoop.arpTransaction?applyArpEdit(pendingLoop):loops.setArp(pendingLoop.track,pendingLoop.arp,pendingLoop.arpMask,pendingLoop.requestId,pendingLoop.arpClearEpoch,pendingLoop.arpSettingsRevision,pendingLoop.arpPreset))
                      :pendingLoop.action==LoopAction::signalChain
                      ?loops.setSignalChain(pendingLoop.track,pendingLoop.signalChain,pendingLoop.requestId,pendingLoop.chainClearEpoch,pendingLoop.chainCheckEpoch)
                      :pendingLoop.action==LoopAction::compressor
                      ?loops.setCompressor(pendingLoop.track,pendingLoop.compressor,pendingLoop.compressorMask,pendingLoop.requestId,pendingLoop.compressorClearEpoch,pendingLoop.compressorCheckEpoch,!pendingLoop.compressorImmediate)
                      :pendingLoop.action==LoopAction::drive
                      ?loops.setDrives(pendingLoop.track,pendingLoop.drives,pendingLoop.requestId,pendingLoop.driveClearEpoch,pendingLoop.driveCheckEpoch,pendingLoop.driveMask)
                      :pendingLoop.action==LoopAction::dusk
                      ?loops.setDusk(pendingLoop.track,pendingLoop.dusk,pendingLoop.requestId,pendingLoop.duskClearEpoch,pendingLoop.duskCheckEpoch,pendingLoop.duskMidi,pendingLoop.duskMask)
                      :pendingLoop.action==LoopAction::zigZ
                      ?loops.setZigZ(pendingLoop.track,pendingLoop.zigZ,pendingLoop.requestId,pendingLoop.zigZClearEpoch,pendingLoop.zigZCheckEpoch,pendingLoop.zigZMidi,pendingLoop.zigZMask)
                      :pendingLoop.action==LoopAction::griz
                      ?loops.setGriz(pendingLoop.track,pendingLoop.griz,pendingLoop.requestId,pendingLoop.grizClearEpoch,pendingLoop.grizCheckEpoch,pendingLoop.grizMidi,pendingLoop.grizMask)
                      :applyLoop(pendingLoop.action,pendingLoop.track,pendingLoop.value,pendingLoop.preserveTracker)));
                // A durable clear/clearAll receipt names the exact command that
                // was applied. Rejected, unrelated, telemetry or panic commands
                // never advance it, so admission alone cannot fake ownership.
                if(!rejected&&pendingLoop.requestId){
                    if(pendingLoop.action==LoopAction::clear&&pendingLoop.track<clearRequestReceipts.size())
                        clearRequestReceipts[pendingLoop.track]=pendingLoop.requestId;
                    else if(pendingLoop.action==LoopAction::clearAll)
                        clearRequestReceipts.fill(pendingLoop.requestId);
                }
            }
            if(nonRealtime)loops.completeOfflineEdits();
            ++loopApplied; hasPendingLoop = loopCommands->pop(pendingLoop);
            if(hasPendingLoop&&pendingLoop.arpTransaction>seenArpTransaction)serviceArpPreparations();
            if(hasPendingLoop&&pendingLoop.delayTransaction>seenDelayTransaction)serviceDelayEdits();
            if(hasPendingLoop&&pendingLoop.reverbTransaction>seenReverbTransaction){serviceReverbEdits();serviceReverbBank();}
        }
        midiContext.frame=frame;
        while(midiRead<midiEvents.size()&&midiEvents[midiRead].offset<=static_cast<unsigned>(i)){
            midi->event(midiEvents[midiRead++],midiContext);
            if(nonRealtime)loops.completeOfflineEdits();
        }
        midi->tick(midiContext,nonRealtime);
        if(nonRealtime)loops.completeOfflineEdits();
        serviceAfxValues(frame);
        float left=0.0f,right=0.0f;
        if(chunkedInput){
            if(i>=effectChunkEnd){
                effectChunkBase=i;
                const int chunk=std::min(frames-i,hostedBlockFrames);
                if(hostedInput){
                    effectChunkSourceValid=hostedInstrumentSource!=nullptr
                        &&hostedInstrumentSource->render(hostedLeft.data(),hostedRight.data(),chunk,
                            midiEvents.data(),midiEvents.size(),static_cast<std::uint32_t>(i));
                    if(!effectChunkSourceValid){
                        for(int n=0;n<chunk;++n){
                            hostedLeft[static_cast<std::size_t>(n)]=0.0f;
                            hostedRight[static_cast<std::size_t>(n)]=0.0f;
                        }
                    }
                }else{
                    effectChunkSourceValid=true;
                    for(int n=0;n<chunk;++n){
                        const int sample=i+n;
                        const auto index=static_cast<std::size_t>(n);
                        const float channelLeft=count>0&&channels[0]&&std::isfinite(channels[0][sample])?channels[0][sample]:0.0f;
                        const float channelRight=count>1&&channels[1]&&std::isfinite(channels[1][sample])?channels[1][sample]:channelLeft;
                        hostedLeft[index]=channelLeft;
                        hostedRight[index]=channelRight;
                    }
                }
                effectChunkTaps=inputMixer.processChunk(hostedLeft.data(),hostedRight.data(),
                    chunk,hostedEffectSource);
                effectChunkEnd=i+chunk;
            }
            const auto index=static_cast<std::size_t>(i-effectChunkBase);
            left=effectChunkSourceValid&&std::isfinite(hostedLeft[index])?hostedLeft[index]:0.0f;
            right=effectChunkSourceValid&&std::isfinite(hostedRight[index])?hostedRight[index]:0.0f;
        }else if(hostedInput){
            if(i>=hostedChunkEnd){
                hostedChunkStart=i;
                const int chunk=std::min(frames-i,hostedBlockFrames);
                hostedValid=hostedInstrumentSource!=nullptr
                    &&hostedInstrumentSource->render(hostedLeft.data(),hostedRight.data(),chunk,
                        midiEvents.data(),midiEvents.size(),static_cast<std::uint32_t>(i));
                hostedChunkEnd=i+chunk;
            }
            if(hostedValid){
                const auto index=static_cast<std::size_t>(i-hostedChunkStart);
                left=std::isfinite(hostedLeft[index])?hostedLeft[index]:0.0f;
                right=std::isfinite(hostedRight[index])?hostedRight[index]:0.0f;
            }
        }else{
            left = count > 0 && channels[0] && std::isfinite(channels[0][i]) ? channels[0][i] : 0.0f;
            right = count > 1 && channels[1] && std::isfinite(channels[1][i]) ? channels[1][i] : left;
        }
        inputPeak = std::max(inputPeak, std::max(std::abs(left), std::abs(right)));
        if(latencyQuarantined){left=0.0f;right=0.0f;}
        const bool inputSourceAvailable=!hostedInput
            ||(chunkedInput?effectChunkSourceValid:hostedValid);
        InputTapSample taps = chunkedInput&&effectChunkTaps
            ? effectChunkTaps[static_cast<std::size_t>(i-effectChunkBase)]
            : inputMixer.process(left,right);
        if(!inputSourceAvailable)taps=InputTapSample{};
        if(latencyDelay){
            if(!inputSourceAvailable)latencyDelay->dry.resetHistory();
            const auto alignedDry=latencyDelay->dry.tick(taps.dry.left,taps.dry.right,
                static_cast<std::uint32_t>(appliedEffectLatencySamples));
            taps.dry=alignedDry;
        }
        if(latencyQuarantined)taps=InputTapSample{};
        liveInput->push(left,right);
        // Armed-loop capture uses the strip's explicit DRY/WET tap (default
        // WET): after source/trim/FX, before fader/pan/mute/solo/monitor.
        const Stereo captureInput = inputMixer.captureWet() ? taps.wet : taps.dry;
        // Exclusive drone/loop solo interaction (reference DroneSynth.toggleSolo
        // and SoloManager): a drone solo owns the performance and stops any
        // loop solo; an active loop solo silences every drone bus.
        const bool droneSoloActive = drones->soloActive();
        if (droneSoloActive) loops.clearSolo();
        loops.setDroneSolo(droneSoloActive);
        const auto loopStemMask=masterRecorder.activeLoopStemMask();
        const auto loopCaptureMask=delayNative?allLoopTracks:loopStemMask;
        // Armed-loop capture sees the hosted-latency-shifted tap. Pass the
        // current total so LoopBank can place the finalized loop PCM on the
        // transport/grid timeline before Engine delays playback once.
        const auto captureLatency=static_cast<std::uint32_t>(appliedTotalLatencySamples);
        Stereo loopOutput = loopCaptureMask
            ? loops.tick(captureInput,nonRealtime,
                masterLoopStemDryLeft.data(),masterLoopStemDryRight.data(),
                masterLoopStemWetLeft.data(),masterLoopStemWetRight.data(),loopCaptureMask,
                captureLatency)
            : loops.tick(captureInput,nonRealtime,nullptr,nullptr,nullptr,nullptr,0,captureLatency);
        if(delayNative&&latencyDelay){
            const auto delay=static_cast<std::uint32_t>(appliedTotalLatencySamples);
            loopOutput=latencyDelay->loopSum.tick(loopOutput.left,loopOutput.right,delay);
            for(std::size_t id=0;id<LoopBank::trackCount;++id){
                const auto dry=latencyDelay->loopDry[id].tick(
                    masterLoopStemDryLeft[id],masterLoopStemDryRight[id],delay);
                masterLoopStemDryLeft[id]=dry.left;masterLoopStemDryRight[id]=dry.right;
                const auto wet=latencyDelay->loopWet[id].tick(
                    masterLoopStemWetLeft[id],masterLoopStemWetRight[id],delay);
                masterLoopStemWetLeft[id]=wet.left;masterLoopStemWetRight[id]=wet.right;
            }
        }
        // Monitor-only, like the original direct-to-destination worklet: never
        // feed clicks to capture, and keep its volume independent of MASTER.
        float click=metronome.tick(frame)+countIn.tick(frame);
        if(delayNative&&latencyDelay){
            const auto delayed=latencyDelay->click.tick(click,click,
                static_cast<std::uint32_t>(appliedTotalLatencySamples));
            click=delayed.left;
        }
        const bool panicMuted=panicMuteRemaining>0;
        if(panicMuted)--panicMuteRemaining;
        if (remaining > 0) { gain += increment; if (--remaining == 0) gain = target; }
        // Input solo is monitor-only: it mutes the loop bus in MON while
        // monitoring is enabled, and is a no-op when input monitoring is off.
        const float loopGateTarget=inputMixer.solo()&&monitoring?0.0f:1.0f;
        if(!monitorLoopGateInitialized){monitorLoopGate=loopGateTarget;monitorLoopGateInitialized=true;}
        else{
            const float gateStep=rampLength?1.0f/static_cast<float>(rampLength):1.0f;
            if(monitorLoopGate<loopGateTarget)monitorLoopGate=std::min(loopGateTarget,monitorLoopGate+gateStep);
            else if(monitorLoopGate>loopGateTarget)monitorLoopGate=std::max(loopGateTarget,monitorLoopGate-gateStep);
        }
        float recordLeft=0.0f,recordRight=0.0f;
        const float monitorLevel=inputMixer.monitorLevel();
        // Native drone bus: one bounded render per sample, mixed into both the
        // performed-master take and the monitor path. It is not an input, so
        // input mute/solo/monitoring do not gate it, matching the reference bus.
        const auto droneStemMask=masterRecorder.activeDroneStemMask();
        drones->setLoopSolo(loops.soloActive());
        const auto droneCaptureMask=delayNative?allDroneStemTracks:droneStemMask;
        auto droneSample = droneCaptureMask
            ? drones->renderWithStems(frame,droneCaptureMask,
                masterDroneStemDryLeft.data(),masterDroneStemDryRight.data(),
                masterDroneStemWetLeft.data(),masterDroneStemWetRight.data())
            : drones->render(frame);
        const auto samplerStemMask=masterRecorder.activeSamplerStemMask();
        const auto samplerCaptureMask=delayNative?allSamplerStemTracks:samplerStemMask;
        auto samplerSample = samplerCaptureMask
            ? samplers->renderWithStems(frame,samplerCaptureMask,
                masterSamplerStemDryLeft.data(),masterSamplerStemDryRight.data(),
                masterSamplerStemWetLeft.data(),masterSamplerStemWetRight.data())
            : samplers->render(frame);
        if(delayNative&&latencyDelay){
            const auto delay=static_cast<std::uint32_t>(appliedTotalLatencySamples);
            const auto delayedDrone=latencyDelay->droneSum.tick(droneSample.left,droneSample.right,delay);
            droneSample.left=delayedDrone.left;droneSample.right=delayedDrone.right;
            const auto delayedSampler=latencyDelay->samplerSum.tick(samplerSample.left,samplerSample.right,delay);
            samplerSample.left=delayedSampler.left;samplerSample.right=delayedSampler.right;
            for(std::size_t id=0;id<droneCapacity;++id){
                const auto dry=latencyDelay->droneDry[id].tick(
                    masterDroneStemDryLeft[id],masterDroneStemDryRight[id],delay);
                masterDroneStemDryLeft[id]=dry.left;masterDroneStemDryRight[id]=dry.right;
                const auto wet=latencyDelay->droneWet[id].tick(
                    masterDroneStemWetLeft[id],masterDroneStemWetRight[id],delay);
                masterDroneStemWetLeft[id]=wet.left;masterDroneStemWetRight[id]=wet.right;
            }
            for(std::size_t id=0;id<samplerCapacity;++id){
                const auto dry=latencyDelay->samplerDry[id].tick(
                    masterSamplerStemDryLeft[id],masterSamplerStemDryRight[id],delay);
                masterSamplerStemDryLeft[id]=dry.left;masterSamplerStemDryRight[id]=dry.right;
                const auto wet=latencyDelay->samplerWet[id].tick(
                    masterSamplerStemWetLeft[id],masterSamplerStemWetRight[id],delay);
                masterSamplerStemWetLeft[id]=wet.left;masterSamplerStemWetRight[id]=wet.right;
            }
        }
        const float droneLeft = droneSample.left + samplerSample.left;
        const float droneRight = droneSample.right + samplerSample.right;
        for (int c = 0; c < count; ++c) {
            if (channels[c] == nullptr) continue;
            const float loopValue = c == 0 ? loopOutput.left : (c == 1 ? loopOutput.right : 0.0f);
            const float inputValue = c == 0 ? taps.performed.left : (c == 1 ? taps.performed.right : 0.0f);
            const float droneValue = c == 0 ? droneLeft : (c == 1 ? droneRight : 0.0f);
            // Performed master tap M: input mute applies, input solo and
            // monitoring do not; existing loop fader/pan/mute/solo still apply.
            const double recordScaled=(static_cast<double>(inputValue)+loopValue+droneValue)*gain;
            // Monitor branch MON: mute applies on the strip; inputMonitor gates
            // only this listening branch; input solo mutes loops monitor-only.
            // The drone bus is a master source, so monitor level does not gate it.
            const double monitorScaled=(static_cast<double>(monitoring ? inputValue : 0.0f)
                +static_cast<double>(loopValue)*monitorLoopGate)*gain*monitorLevel
                +static_cast<double>(droneValue)*gain;
            const double combined=panicMuted?0.0:monitorScaled+(c<2?click:0.0f);
            preClampPeak=std::max(preClampPeak,static_cast<float>(std::abs(combined)));
            const float mainOutput=panicMuted?0.0f:(hardClampForTest
                ? static_cast<float>(std::clamp(monitorScaled,-1.0,1.0))
                : softLimit(static_cast<float>(monitorScaled)));
            masterPeak=std::max(masterPeak,std::abs(mainOutput));
            const float output=panicMuted?0.0f:(hardClampForTest
                ? static_cast<float>(std::clamp(combined,-1.0,1.0))
                : softLimit(static_cast<float>(combined)));
            channels[c][i] = output;
            peak = std::max(peak, std::abs(channels[c][i]));
            if(c==0)recordLeft=static_cast<float>(recordScaled);
            else if(c==1)recordRight=static_cast<float>(recordScaled);
        }
        if(count<2)recordRight=recordLeft;
        inputMixer.pushRecordMeter(recordLeft,recordRight);
        // Performed master mix after fader/pan/mute and master gain, before the
        // monitor-only click/count-in and before the output limiter. This keeps
        // the take unmastered and independent of the click. The input 0 DRY/WET
        // stems are written in the same sample frame from the approved taps
        // (DRY pre-trim/FX; WET post-trim/FX, pre-fader/pan/mute/solo/monitor).
        masterRecorder.write(recordLeft,recordRight,taps.dry.left,taps.dry.right,
            taps.wet.left,taps.wet.right,
            masterLoopStemDryLeft.data(),masterLoopStemDryRight.data(),
            masterLoopStemWetLeft.data(),masterLoopStemWetRight.data(),
            masterDroneStemDryLeft.data(),masterDroneStemDryRight.data(),
            masterDroneStemWetLeft.data(),masterDroneStemWetRight.data(),
            masterSamplerStemDryLeft.data(),masterSamplerStemDryRight.data(),
            masterSamplerStemWetLeft.data(),masterSamplerStemWetRight.data(),frame);
    }
    // Telemetry is lossy by design; never wait when the editor is closed/slow.
    renderedMasterPeak=masterPeak;
    renderedPreClampPeak=preClampPeak;
    LoopTrackMask ready=0;for(unsigned id=0;id<LoopBank::trackCount;++id)if(loops.fullPresetReady(id))ready|=singleLoopTrack(id);loopFxReadyMask.store(ready,std::memory_order_release);
    callbackClock=thisCallback;callbackClock.endFrame=frame;
    afxScheduleFrame.store(frame,std::memory_order_release);
    for(unsigned track=0;track<LoopBank::trackCount;++track)
        afxTrackEpochs[track].store(loops.afxEpochValue(track),std::memory_order_release);
    (void) meters.push({frame, peak});
    const auto tracks=loops.view();
    meterTransfer->publish(generation(),frame,preparedRate,[&](unsigned id,MeterWindowEvent& event) noexcept {
        event.clearEpoch=tracks[id].clearEpoch;event.waveformId=tracks[id].waveformId;event.sourceRevision=tracks[id].sourceRevision;
        event.callbackClock=callbackClock;
        event.windowGraphTicket=loops.meterGraphTicket(id);event.graphStartFrame=loops.meterGraphFrame(id);
        (void)loops.copyMeterWindow(id,event.samples);
    });
    if(liveInput->running()){
        const auto& track=tracks[liveInput->track()];
        if(track.state==LoopState::recording&&track.dynamicRecorded)(void)liveInput->publish(frame);
        else liveInput->cancel();
    }
    unsigned emitted=0;
    for(unsigned n=0;n<LoopBank::trackCount&&emitted<2;++n){
        const auto id=waveformCursor;waveformCursor=(waveformCursor+1)%LoopBank::trackCount;
        const auto revision=tracks[id].waveformId;
        if(!revision){sentWaveforms[id]=0;continue;}
        if(revision==sentWaveforms[id])continue;
        WaveformEvent event{};event.generation=generation();event.track=id;event.id=revision;
        if(loops.copyWaveform(id,revision,event.peaks)&&waveforms->push(event)){sentWaveforms[id]=revision;++emitted;}
        else break; // Closed/slow editor: retry later, never wait.
    }
    (void) views->push({tracks, frame, preparedRate, generation(), lastRequestId, loops.available(), inputPeak, peak, rejected, loops.exhausted(), audioReset, loops.nextUndo(), loops.nextRedo(), loops.syncView(), metronome.flash(frame), masterPeak, preClampPeak, countIn.flash(frame),midi->view(),transport,callbackClock,trackerPlayback->view(),lastAppliedAction,lastAppliedTrack,lastAppliedFrame,clearRequestReceipts,inputMixer.view(),inputMixer.inputMeterReading(),inputMixer.recordMeterReading()});
    if(hostedInstrumentSource)hostedInstrumentSource->endBlock();
    if(hostedEffectSource)hostedEffectSource->endBlock();
    loops.setMeterCallbackClock({}); // A direct action outside this callback has no captured correlation.
    activeCallbackSerial=0;
}
bool Engine::enqueueLoad(std::uint32_t track,std::uint64_t clearEpoch,std::uint32_t generation,
                         double sampleRate,unsigned channels,std::vector<float>&& left,
                         std::vector<float>&& right,std::uint32_t requestId,
                         std::uint64_t cancellation) noexcept {
    if(!generation||generation!=this->generation()||!requestId||track>=LoopBank::trackCount
        ||channels<1||channels>2||!std::isfinite(sampleRate)||preparedRate<=0
        ||sampleRate!=preparedRate||left.empty()||left.size()>loops.capacity()
        ||(channels==2&&right.size()!=left.size())||(channels==1&&!right.empty()))return false;
    try {
        auto request=std::make_unique<LoopBank::LoadRequest>();
        auto clip=std::make_unique<LoopBank::Clip>();
        clip->length=static_cast<std::uint32_t>(left.size());
        clip->sourceChannels=static_cast<std::uint8_t>(channels);
        clip->channels[0]=std::move(left);
        if(channels==2)clip->channels[1]=std::move(right);
        else clip->channels[1]=clip->channels[0];
        if(clip->channels[0].size()!=clip->length||clip->channels[1].size()!=clip->length)return false;
        request->requestId=requestId;request->generation=generation;request->sampleRate=sampleRate;
        request->track=track;request->clearEpoch=clearEpoch;request->cancellation=cancellation;
        request->clip=clip.release();
        if(!loadRequests.push(request.get())){delete request->clip;return false;}
        (void)request.release();
        return true;
    } catch(...) {return false;}
}
bool Engine::enqueueExport(ExportRequest request) noexcept {
    if(exportOutstanding||request.generation!=generation()||!request.generation||request.track>=LoopBank::trackCount||!request.waveformId)return false;
    if(!exportRequests.push(request))return false;
    outstandingExport=request;
    exportOutstanding=true;return true;
}
bool Engine::requestProjectSnapshot(std::uint32_t requestId,
                                    const std::array<LoopBank::ProjectSnapshotPin,LoopBank::trackCount>& pins) noexcept {
    if(!generation()||preparedRate<=0)return false;
    return loops.requestProjectSnapshot(requestId,generation(),preparedRate,pins);
}
bool Engine::requestProjectOpen(std::uint32_t requestId,
                                const std::array<LoopBank::ProjectOpenPin,LoopBank::trackCount>& pins,
                                std::array<LoopBank::ProjectOpenTrack,LoopBank::trackCount>&& tracks) noexcept {
    return requestProjectOpen(requestId,generation(),preparedRate,loops.loadCancellationValue(),
        pins,std::move(tracks));
}
bool Engine::requestProjectOpen(std::uint32_t requestId,std::uint32_t generation,double sampleRate,
                                std::uint64_t cancellation,
                                const std::array<LoopBank::ProjectOpenPin,LoopBank::trackCount>& pins,
                                std::array<LoopBank::ProjectOpenTrack,LoopBank::trackCount>&& tracks,
                                const LoopBank::ProjectOpenEffects* effects,
                                const MidiSettings* midi,
                                LoopBank::ProjectOpenPolicy policy,
                                std::uint64_t editRevision,bool editFence,
                                const MixerSettings* mixer) noexcept {
    if(!generation||!std::isfinite(sampleRate)||sampleRate<=0)return false;
    LoopBank::ProjectOpenEffects prepared{};
    if(effects)prepared=*effects;
    // Validate/check both pending intents before mutating either flag, so an
    // early mixer refusal cannot strand a MIDI pending intent.
    if(midi&&(!MidiController::valid(*midi)||projectOpenMidiPending))return false;
    if(mixer&&(!validMixerSettings(*mixer)||projectOpenMixerPending))return false;
    if(mixer&&!inputMixer.prepareAdopt(*mixer,sampleRate))return false;
    if(midi){
        // The saved intent is validated and fixed before audio admission. The
        // install callback cannot fail, so there is no capacity-limited push
        // after the PCM/FX commit.
        projectOpenMidi=*midi;
        projectOpenMidiPending=true;
        prepared.commitMidi=&Engine::commitProjectOpenMidi;
        prepared.midiContext=this;
        prepared.midiRevision=0;prepared.midiLearnToken=0;
    }
    if(mixer){
        projectOpenMixer=*mixer;
        projectOpenMixerPending=true;
        prepared.commitMixer=&Engine::commitProjectOpenMixer;
        prepared.mixerContext=this;
    }
    const bool admitted=loops.requestProjectOpen(requestId,generation,sampleRate,cancellation,
        pins,std::move(tracks),(effects||midi||mixer)?&prepared:nullptr,policy,editRevision,editFence);
    if(!admitted&&midi)projectOpenMidiPending=false;
    if(!admitted&&mixer){projectOpenMixerPending=false;inputMixer.cancelAdopt();}
    return admitted;
}
void Engine::commitProjectOpenMidi(void* context,std::uint32_t& revision,std::uint32_t& learnToken) noexcept {
    auto& engine=*static_cast<Engine*>(context);
    if(!engine.projectOpenMidiPending){revision=0;learnToken=0;return;}
    revision=engine.midi->adoptProjectOpen(engine.projectOpenMidi,learnToken);
    engine.projectOpenMidiPending=false;
}
void Engine::commitProjectOpenMixer(void* context) noexcept {
    auto& engine=*static_cast<Engine*>(context);
    if(!engine.projectOpenMixerPending)return;
    engine.inputMixer.adopt(engine.projectOpenMixer);
    engine.projectOpenMixerPending=false;
}
bool Engine::popProjectOpen(LoopBank::ProjectOpenResult& result) noexcept {
    if(!loops.popProjectOpen(result))return false;
    // A rejected/cancelled request never runs the install callback; do not keep
    // its intent for a later open.
    projectOpenMidiPending=false;
    projectOpenMixerPending=false;
    inputMixer.cancelAdopt();
    return true;
}
bool Engine::popExport(WavExport& output) noexcept {
    if(!exportOutstanding||!loops.popExport(output))return false;
    output.generation=outstandingExport.generation;
    exportOutstanding=false;return true;
}
bool Engine::enqueueAfxInstall(AfxInstallRequest request) noexcept {
    if(afxOutstandingRequest)return false;
    if(!request.requestId||!generation()||request.generation!=generation())return false;
    if(!afx::validSnapshot(request.snapshot))return false;
    request.cancellation=afxInstallCancellation.load(std::memory_order_acquire);
    if(!afxRequests->push(request))return false;
    afxOutstandingRequest=request.requestId;
    return true;
}
bool Engine::popAfxInstallResult(AfxInstallResult& result) noexcept {
    if(!afxOutstandingRequest)return false;
    if(!afxResults->pop(result))return false;
    if(result.requestId!=afxOutstandingRequest){afxOutstandingRequest=0;return false;}
    afxOutstandingRequest=0;
    return true;
}
void Engine::serviceAfxInstall() noexcept {
    AfxInstallRequest request{};
    if(!afxRequests->pop(request))return;
    AfxInstallResult result{};
    result.requestId=request.requestId;result.generation=request.generation;result.transaction=request.transaction;
    if(request.generation!=generation()||!request.requestId)result.status=AfxInstallStatus::stale;
    else if(request.cancellation!=afxInstallCancellation.load(std::memory_order_acquire))result.status=AfxInstallStatus::cancelled;
    else if(!loops.setAfxRegistry(request.snapshot))result.status=AfxInstallStatus::failed;
    else {result.status=AfxInstallStatus::ready;result.revision=loops.afxRevisionValue();result.letterMask=loops.afxLetterMaskValue();}
    // A rejected install leaves the previous registry, routing and PCM intact;
    // the message owner rolls its intent back on this terminal receipt.
    (void)afxResults->push(result);
}
bool Engine::enqueueAfxValueEdit(AfxValueEdit edit) noexcept {
    if(afxValueOutstanding>=afxValueQueueCapacity-1)return false;
    if(!edit.requestId||!generation()||edit.generation!=generation())return false;
    if(edit.letter<'A'||edit.letter>'Z'||!edit.instance)return false;
    if(edit.track!=afx::allTracks&&edit.track>=LoopBank::trackCount)return false;
    // A per-track edit is bound to the audio-owned take it was prepared against.
    // Capturing the epoch here (message thread) means a clear/re-record that lands
    // before the edit's sample rejects it instead of writing the new take.
    if(edit.track!=afx::allTracks)
        edit.trackEpoch=afxTrackEpochs[edit.track].load(std::memory_order_acquire);
    // Non-decreasing frames keep the single-consumer queue ordered; a stale frame
    // is never silently clamped. Equal frames apply in submission order.
    if(edit.frame<lastAfxValueFrame)return false;
    for(float value:edit.values)if(!std::isfinite(value))return false;
    edit.cancellation=afxValueCancellation.load(std::memory_order_acquire);
    if(!afxValueEdits->push(edit))return false;
    ++afxValueOutstanding;
    lastAfxValueFrame=edit.frame;
    return true;
}
bool Engine::popAfxValueResult(AfxValueResult& result) noexcept {
    if(!afxValueResults->pop(result))return false;
    --afxValueOutstanding;
    return true;
}
void Engine::serviceAfxValues(std::uint64_t sample) noexcept {
    for(unsigned n=0;n<afxValuePerSample;++n){
        if(!hasPendingAfxValue){
            if(!afxValueEdits->pop(pendingAfxValue))return;
            hasPendingAfxValue=true;
        }
        const bool cancelled=pendingAfxValue.cancellation!=afxValueCancellation.load(std::memory_order_acquire);
        // A clear/re-record retires the queued head immediately instead of making
        // it wait for a deadline that can no longer own this take.
        const bool staleTrack=pendingAfxValue.track!=afx::allTracks
            &&pendingAfxValue.trackEpoch!=loops.afxEpochValue(pendingAfxValue.track);
        if(!cancelled&&!staleTrack&&pendingAfxValue.frame>sample)return;
        const auto edit=pendingAfxValue;
        hasPendingAfxValue=afxValueEdits->pop(pendingAfxValue);
        AfxValueResult result{};
        result.requestId=edit.requestId;result.generation=edit.generation;
        result.transaction=edit.transaction;result.frame=sample;
        result.letter=edit.letter;result.instance=edit.instance;result.track=edit.track;
        if(!edit.requestId||edit.generation!=generation())result.status=AfxValueStatus::staleGeneration;
        // A frame older than this sample was never serviced on time: reject it
        // instead of applying it late (no silent clamping).
        else if(cancelled)result.status=AfxValueStatus::cancelled;
        else if(edit.track!=afx::allTracks&&edit.trackEpoch!=loops.afxEpochValue(edit.track))
            result.status=AfxValueStatus::staleTrack;
        else if(edit.frame<sample)result.status=AfxValueStatus::pastDeadline;
        else switch(loops.setAfxDspValues(edit.track,edit.letter,edit.instance,edit.values,edit.enabled)){
        case afx::ValueApply::ready:result.status=AfxValueStatus::ready;break;
        case afx::ValueApply::staleIdentity:result.status=AfxValueStatus::staleIdentity;break;
        case afx::ValueApply::invalidValue:result.status=AfxValueStatus::invalidValue;break;
        }
        (void)afxValueResults->push(result);
    }
}
}
