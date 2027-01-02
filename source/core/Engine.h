#pragma once
#include "core/SpscQueue.h"
#include "core/DroneBank.h"
#include "core/SamplerBank.h"
#include "core/Transport.h"
#include "core/OutputLatency.h"
#include "core/LoopBank.h"
#include "core/Tracker.h"
#include "core/InputMixer.h"
#include "core/MasterRecorder.h"
#include "core/ArpSettings.h"
#include "core/Metronome.h"
#include "core/CountIn.h"
#include "core/LiveInput.h"
#include "core/MeterTransfer.h"
#include "core/MeterGraphStarts.h"
#include "core/MidiController.h"
#include "core/HostedInstrument.h"
#include <cstdint>
namespace aion {
struct GainCommand { std::uint64_t frame; float gain; };
struct ArpMidiReceipt {
    unsigned track=0,parameter=0;double value=0,bpm=120;
    std::uint32_t generation=0;std::uint64_t epoch=0,before=0,revision=0;
};
struct DelayMidiReceipt {unsigned track=0,parameter=0;double value=0;std::uint32_t generation=0;std::uint64_t epoch=0,before=0,revision=0;};
struct ReverbMidiReceipt {unsigned track=0,parameter=0;double value=0;std::uint32_t generation=0;std::uint64_t epoch=0,before=0,revision=0;};
// Shape controls (duration/decay) need off-audio IR preparation; the audio
// callback only publishes the latest intent for the message owner.
struct ReverbMidiShapeRequest {unsigned track=0,parameter=0;double value=0;std::uint32_t generation=0;std::uint64_t epoch=0,revision=0,cancellation=0,midiCancellation=0,intent=0,fxSerial=0;};
struct Meter { std::uint64_t frame; float peak; };
struct LoopCommand {
    LoopAction action{};
    std::uint32_t track = 0, requestId = 0, generation = 0;
    std::uint64_t frame = 0;
    double value = 0;
    std::uint32_t stutterRevision = 0;
    std::uint32_t meterGraphTicket = 0; // Internal only; never rounded through float value.
    std::uint64_t meterQueueId = 0, meterBufferId = 0; // Conditional raw reset only, never JS numbers/float values.
    EqSettings equalizer{};
    std::uint32_t eqMask=eqAllParameters;
    std::uint64_t eqClearEpoch=0;
    bool eqCheckEpoch=true;
    CompressorSettings compressor{};
    std::uint32_t compressorMask=compressorAllParameters;
    std::uint64_t compressorClearEpoch=0;
    bool compressorCheckEpoch=true;
    // Transient diagnostic-only immediate enable/disable path (never persisted or
    // reachable from the GUI/CLI). Production manual toggles use the short dezipper.
    bool compressorImmediate=false;
    DriveBank drives=defaultDriveBank();
    // Six mask bits per family: five original controls, then enable. Partial
    // message-owner edits merge with current audio-owned MIDI controls.
    std::uint32_t driveMask=allDriveFields;
    std::uint64_t driveClearEpoch=0;
    bool driveCheckEpoch=true;
    SignalChain signalChain{};
    std::uint64_t chainClearEpoch=0;
    bool chainCheckEpoch=true;
    ArpRenderSettings arp{};
    std::uint32_t arpMask=arpAllParameters;
    std::uint64_t arpClearEpoch=0,arpSettingsRevision=0;
    bool arpPreset=false; // Internal ordered 22-write gesture; not a product preset ID.
    std::uint64_t arpTransaction=0; // Internal tracked edit identity, never a product ID.
    DelaySettings delay{};
    std::uint64_t delayClearEpoch=0,delaySettingsRevision=0,delayTransaction=0;
    ReverbSettings reverb{};
    std::uint64_t reverbClearEpoch=0,reverbSettingsRevision=0,reverbTransaction=0;
    DuskSettings dusk{};
    std::uint64_t duskClearEpoch=0;
    bool duskCheckEpoch=true,duskMidi=false;
    std::uint16_t duskMask=0x1ff;
    ZigZSettings zigZ{};
    std::uint64_t zigZClearEpoch=0;
    bool zigZCheckEpoch=true,zigZMidi=false;
    std::uint16_t zigZMask=0xf;
    GrizSettings griz{};
    std::uint64_t grizClearEpoch=0;
    bool grizCheckEpoch=true,grizMidi=false;
    std::uint16_t grizMask=0x3ff;
    // Installed-project boundary captured at admission. A project-open install
    // bumps it, so ordinary transport/control work admitted before that
    // boundary is refused at dispatch instead of mutating the new clips.
    std::uint64_t installEpoch=0;
    // Internal tracker-import loop stop already cancelled tracker ownership on
    // the message thread; applying it must not cancel a newer admitted start.
    bool preserveTracker=false;
};
// AFX D1: bounded file-defined effect registry transaction. The payload is a
// fixed snapshot (no strings, no heap) so the audio owner can install or reject
// it without allocation. One outstanding request, including its unread receipt.
enum class AfxInstallStatus : std::uint8_t {ready,cancelled,stale,busy,failed};
struct AfxInstallRequest {
    afx::RegistrySnapshot snapshot{};
    std::uint32_t requestId=0,generation=0;
    std::uint64_t cancellation=0,transaction=0; // cancellation is captured by enqueue
};
struct AfxInstallResult {
    std::uint32_t requestId=0,generation=0;
    AfxInstallStatus status=AfxInstallStatus::failed;
    std::uint64_t transaction=0,revision=0;
    std::uint32_t letterMask=0;
};
// AFX D1.1: one scheduled control edit. `frame` is an absolute engine sample in
// the same clock domain as the ordinary command scheduler; the effect identity
// is the chain letter plus the prepared instance, so an edit prepared for a
// previous instance can never retarget a replacement. `track` selects one loop
// (0..19) or `afx::allTracks` for the legacy unscoped edit; a per-track edit also
// carries the audio-owned take epoch it was prepared against, so a cleared or
// re-recorded loop never receives a stale control value. The payload is POD.
enum class AfxValueStatus : std::uint8_t {ready,pastDeadline,staleIdentity,invalidValue,cancelled,staleGeneration,staleTrack};
struct AfxValueEdit {
    std::uint64_t frame=0,cancellation=0,transaction=0,trackEpoch=0;
    std::array<float,afx::parameterCapacity> values{};
    char letter=0;
    bool enabled=true;
    unsigned track=afx::allTracks;
    std::uint32_t instance=0,requestId=0,generation=0;
};
struct AfxValueResult {
    std::uint32_t requestId=0,generation=0;
    AfxValueStatus status=AfxValueStatus::invalidValue;
    std::uint64_t transaction=0,frame=0; // accepted sample, or the rejecting sample
    char letter=0;
    unsigned track=afx::allTracks;
    std::uint32_t instance=0;
};
inline constexpr unsigned afxValueQueueCapacity=32; // bounded scheduling storage
inline constexpr unsigned afxValuePerSample=2;      // bounded callback work
struct WaveformEvent {std::uint32_t generation=0,track=0;std::uint64_t id=0;std::array<float,LoopBank::waveformWidth> peaks{};};
struct ExportRequest {std::uint32_t track=0,generation=0;std::uint64_t waveformId=0;bool floatPcm=false;WavEncoding encoding=WavEncoding::pcm16;};
enum class DelayEditStatus : std::uint8_t {ready,cancelled,stale,busy,failed};
struct DelayEditRequest {
    std::uint32_t track=0,requestId=0,generation=0;
    std::uint64_t clearEpoch=0,settingsRevision=0,transaction=0,cancellation=0;
};
struct DelayEditResult {
    std::uint32_t track=0,requestId=0,generation=0;
    DelayEditStatus status=DelayEditStatus::failed;
    std::uint64_t transaction=0,settingsRevision=0,clearEpoch=0,frame=0;
};
// Internal per-loop B transaction. Live same-shape/disabled edits commit in the
// ordered callback; an enable that needs a new impulse/graph defers its receipt
// until the worker installs it. Product bridge/CLI/GUI/state/MIDI remain gated.
enum class ReverbEditStatus : std::uint8_t {ready,cancelled,stale,busy,failed};
struct ReverbEditRequest {
    std::uint32_t track=0,requestId=0,generation=0;
    std::uint64_t clearEpoch=0,settingsRevision=0,transaction=0,cancellation=0;
};
struct ReverbEditResult {
    std::uint32_t track=0,requestId=0,generation=0;
    ReverbEditStatus status=ReverbEditStatus::failed;
    std::uint64_t transaction=0,settingsRevision=0,clearEpoch=0,frame=0;
};
// Internal coordinated B-only restore bank. One outstanding (including unread
// terminal result), mutually exclusive with per-track B edits. Payload is kept
// out of LoopCommand so ordinary performance FIFO entries do not grow.
struct ReverbBankRequest {
    LoopBank::ReverbBank settings{};LoopBank::ReverbEpochs clearEpochs{},settingsRevisions{};
    std::uint32_t requestId=0,generation=0;
    std::uint64_t frame=0,transaction=0,cancellation=0;
};
struct ReverbBankResult {
    std::uint32_t requestId=0,generation=0;ReverbEditStatus status=ReverbEditStatus::failed;
    std::uint64_t transaction=0,frame=0;
    LoopBank::ReverbEpochs clearEpochs{},settingsRevisions{};
};
// Internal D-only restore bank. One outstanding (including unread terminal
// result), mutually exclusive with per-track D edits. Payload is kept out of
// LoopCommand so ordinary performance FIFO entries do not grow by 20 tracks.
struct DelayBankRequest {
    LoopBank::DelayBank settings{};LoopBank::DelayEpochs clearEpochs{},settingsRevisions{};
    std::uint32_t requestId=0,generation=0;
    std::uint64_t frame=0,transaction=0,cancellation=0;
};
struct DelayBankResult {
    std::uint32_t requestId=0,generation=0;DelayEditStatus status=DelayEditStatus::failed;
    std::uint64_t transaction=0,frame=0;
    LoopBank::DelayEpochs clearEpochs{},settingsRevisions{};
};
// Internal prepared-storage transaction, not a product A toggle/preset/state
// command. Values/seed are explicit DSP inputs; product voicing is still pending.
struct ArpPreparationRequest {
    std::uint32_t track=0,requestId=0,generation=0,seed=0;
    std::uint64_t clearEpoch=0,cancellation=0; // cancellation captured by enqueue
    ArpModValues values=arpModDefaults();
    bool activate=false; // Internal connected-stage install; product UI still disabled.
    std::uint64_t settingsRevision=0;
    bool edit=false,enabled=false,preset=false;
    std::uint32_t mask=arpAllParameters;
    std::uint64_t transaction=0;
    ArpVoicing voicing=ArpVoicing::original;
};
enum class ArpPreparationStatus : std::uint8_t {ready,cancelled,stale,busy,failed};
struct ArpPreparationResult {
    std::uint32_t track=0,requestId=0,generation=0;
    ArpPreparationStatus status=ArpPreparationStatus::failed;
    std::uint64_t transaction=0,settingsRevision=0,clearEpoch=0;
};
// Internal atomic Arp-only bank. One outstanding including unread receipt;
// mutually exclusive with per-track preparations. Not a full session restore.
struct ArpBankRequest {
    LoopBank::ArpBank settings{};
    LoopBank::ArpEpochs clearEpochs{},settingsRevisions{};
    std::uint32_t requestId=0,generation=0;
    std::uint64_t cancellation=0;
    LoopBank::EffectsBank effects{};
    bool restoreEffects=false; // Internal coordinated Q/C/chain/A restore; default preserves Arp-only callers.
    bool tempoOnly=false; // Immediate existing-graph BPM gesture; no allocation or graph replacement.
    // D2b31-1: prepared but not audible until the project install boundary. The
    // sole owner keeps this bank exclusive; project open either commits it in the
    // same audio callback as the clips or cancels it without live mutation.
    bool deferCommit=false;
    LoopTrackMask trackMask=allLoopTracks; // D1 transaction target; legacy callers restore all twenty.
};
struct ArpBankResult {
    std::uint32_t requestId=0,generation=0;
    ArpPreparationStatus status=ArpPreparationStatus::failed;
    LoopBank::ArpEpochs clearEpochs{},settingsRevisions{}; // Immutable terminal audio ownership.
    std::uint64_t callbackSerial=0; // Zero for stopped prepare cancellation, otherwise exact producing callback.
    LoopBank::ArpEpochs delaySettingsRevisions{};
    LoopBank::ReverbEpochs reverbSettingsRevisions{};
    bool includesDelays=false,includesReverbs=false;
    LoopBank::ArpEpochs duskSettingsRevisions{};
    bool includesDusks=false;
    LoopBank::ArpEpochs zigZSettingsRevisions{};
    bool includesZigZs=false;
    LoopBank::ArpEpochs grizSettingsRevisions{};
    bool includesGrizs=false;
    LoopTrackMask trackMask=allLoopTracks;
    LoopBank::ArpEpochs scalarSerials{};
};
struct LoopFxSettings {
 EqSettings eq{};CompressorSettings compressor{};SignalChain chain{};DriveBank drives=defaultDriveBank();
 DelaySettings delay{};ReverbSettings reverb{};DuskSettings dusk{};ZigZSettings zigZ{};GrizSettings griz{};ArpRenderSettings arp{};
};
struct PreparedArpInspection {bool active=false;ArpModValues targets{};ArpState state{};std::uint64_t frame=0;};
struct AudioInspection {
    LoopView track{};std::uint64_t frame=0;float masterPeak=0;unsigned countInFlash=0;float preClampPeak=0;
    InputStripView inputStrip{};
    LoopMeter::Reading inputMeter{},recordMeter{};
    InputTapSample inputTaps{};
};
struct EngineView {
    std::array<LoopView, LoopBank::trackCount> tracks{};
    std::uint64_t frame = 0;
    double sampleRate = 48000;
    std::uint32_t generation = 0, lastRequestId = 0, freeFrames = 0;
    float inputPeak = 0, outputPeak = 0;
    bool rejected = false, poolFull = false, audioReset = false;
    int nextUndo=-1,nextRedo=-1;
    SyncView sync{};
    bool metronomeFlash=false;
    float masterPeak=0;
    float preClampPeak=0;
    unsigned countInFlash=0;
    MidiView midi{};
    Transport hostTransport{};
    CallbackClockStamp callbackClock{};
    TrackerView tracker{};
    // Passive dispatched-command identity for boundary acceptance. lastRequestId
    // alone cannot distinguish the own STOP from an unrelated queued preset edit
    // presented in the same callback; these fields describe the last ordinary
    // command presented to the owner (LoopAction value and target track).
    std::uint8_t lastAppliedAction=0, lastAppliedTrack=0;
    std::uint64_t lastAppliedFrame=0;
    // Exact durable-clear receipt per track: highest FIFO clear/clearAll request
    // actually applied in this generation. Only a real command execution advances
    // it, so an owner guard can prove its own admitted command ran instead of
    // inferring success from a generic clear-epoch change.
    std::array<std::uint32_t,LoopBank::trackCount> clearRequestReceipts{};
    // Transient audio-owned meters and applied input-strip settings. Never
    // part of saved state or parameter automation.
    InputStripView inputStrip{};
    LoopMeter::Reading inputMeter{},recordMeter{};
};
// Identity validation only: not an analyser reset decision or audible-time gate.
inline bool sameLoopMeterSource(const MeterWindowEvent& event,const EngineView& view) noexcept {
    if(!event.generation||event.generation!=view.generation||event.track>=LoopBank::trackCount)return false;
    const auto& track=view.tracks[event.track];
    return event.clearEpoch==track.clearEpoch&&event.waveformId==track.waveformId&&event.sourceRevision==track.sourceRevision;
}
// Exact callback pairing only; source/graph availability and audible-time
// selection remain separate checks. Offline stamps may match without being a
// live output clock. Never combine a packet with a newer callback's timestamp.
inline bool sameLoopMeterCallback(const MeterWindowEvent& event,const EngineView& view) noexcept {
    const auto& clock=view.callbackClock;
    return validCallbackClock(clock)&&event.generation==view.generation&&clock.generation==view.generation
        &&event.track<LoopBank::trackCount&&event.callbackClock==clock
        &&event.endFrame==clock.endFrame&&view.frame==clock.endFrame
        &&event.sampleRate==clock.sampleRate&&view.sampleRate==clock.sampleRate;
}
// Audio owner only for prepare/process/target/transport. The message thread is
// the sole producer of commands; the message thread alone consumes meters.
class Engine {
public:
    explicit Engine(MeterEventScope scope=MeterEventScope::rawWindows,QueuedStartMode queuedStart=QueuedStartMode::sampleGrid);
    ~Engine();
    void prepare(double sampleRate, std::uint32_t poolFrames = LoopBank::defaultFrames,DeviceOutputLatency outputLatency = {});
    void configureSync(SyncSettings settings) noexcept {loops.configureSync(settings);inputMixer.setTempo(settings.bpm);}
    // Message owner only: publish one complete drone settings snapshot to the
    // audio owner through the wait-free triple buffer. Never touches audio state.
    void publishDroneSettings(const DroneBank::Settings& settings) noexcept {drones->publish(settings);}
    DroneBank& droneBank() noexcept {return *drones;}
    // Message-owned sampler foundation: clip storage, bounded commands and the
    // audio-published adoption bookkeeping share one owner.
    SamplerBank& samplerBank() noexcept {return *samplers;}
    void publishSamplerFx(const SamplerBank::FxBank& settings) noexcept {samplers->publishFx(settings);}
    void setMonitoring(bool enabled) noexcept { monitoring = enabled; }
    void setHostedInstrumentSource(HostedInstrumentSource* source) noexcept { hostedInstrumentSource=source; }
    void setHostedEffectSource(HostedEffectSource* source) noexcept { hostedEffectSource=source; }
    // Audio-owner diagnostics for the D6 alignment applied in the last callback.
    int appliedHostedInputLatencySamples() const noexcept {return appliedTotalLatencySamples;}
    int appliedHostedEffectLatencySamples() const noexcept {return appliedEffectLatencySamples;}
    bool appliedHostedLatencyQuarantined() const noexcept {return latencyQuarantined;}
    bool configureMixer(const MixerSettings& settings) noexcept {return inputMixer.configure(settings);}
    bool canConfigureMixer() const noexcept {return inputMixer.canConfigure();}
    void setMetronome(bool enabled,float volume) noexcept {metronome.setEnabled(enabled);metronome.setVolume(volume);}
    void setAutoPlay(bool enabled) noexcept { loops.setAutoPlay(enabled); }
    // Native tracker. The message owner compiles its complete bounded song into
    // the unpublished snapshot slot; nothing reaches audio on a failed compile.
    bool stageTrackerSong(const TrackerSong& song,bool songMode,unsigned selectedPattern,std::uint32_t revision) noexcept {
        return compileTrackerSnapshot(song,songMode,selectedPattern,revision,generation(),trackerPlayback->writeSnapshot());
    }
    void publishStagedTrackerSong() noexcept { trackerPlayback->publishSnapshot(); }
    bool publishTrackerSong(const TrackerSong& song,bool songMode,unsigned selectedPattern,std::uint32_t revision) noexcept {
        if(!stageTrackerSong(song,songMode,selectedPattern,revision))return false;
        publishStagedTrackerSong();return true;
    }
    bool startTracker(bool songMode,unsigned pattern,unsigned startRow=0,unsigned startPlaylist=0,
                      bool resumeRow=false,bool resumePlaylist=false) noexcept {
        return trackerPlayback->requestStart(generation(),songMode,pattern,startRow,startPlaylist,resumeRow,resumePlaylist);
    }
    enum class TrackerStartResult : std::uint8_t {accepted,queueFull,songTooLarge};
    // One message owner transaction: check queue room, compile into the
    // unpublished slot, publish and enqueue without a partial snapshot on
    // rejection. Single-producer SPSC room cannot shrink before requestStart.
    TrackerStartResult startTrackerSong(const TrackerSong& song,bool songMode,unsigned selectedPattern,
                                        std::uint32_t revision,unsigned pattern,unsigned startRow,
                                        unsigned startPlaylist,bool resumeRow,bool resumePlaylist) noexcept {
        if(!trackerPlayback->canRequestStart())return TrackerStartResult::queueFull;
        if(!compileTrackerSnapshot(song,songMode,selectedPattern,revision,generation(),trackerPlayback->writeSnapshot()))
            return TrackerStartResult::songTooLarge;
        trackerPlayback->publishSnapshot();
        if(!trackerPlayback->requestStart(generation(),songMode,pattern,startRow,startPlaylist,resumeRow,resumePlaylist))
            return TrackerStartResult::queueFull;
        return TrackerStartResult::accepted;
    }
    void stopTracker() noexcept {trackerPlayback->requestStop();}
    void pauseTracker() noexcept {trackerPlayback->requestPause();}
    // Priority non-destructive live panic. Lock-free message-owner admission;
    // the audio owner consumes it before any ordinary FIFO work in the next
    // callback, discarding only entries admitted at or before this boundary.
    void requestPanic(std::uint32_t boundaryRequestId = ~std::uint32_t{0}) noexcept {
        panicBoundary.store(boundaryRequestId, std::memory_order_relaxed);
        panicCount.fetch_add(1, std::memory_order_release);
    }
    TrackerView trackerView() const noexcept {return trackerPlayback->view();}
    bool canEnqueueLoop() const noexcept {return loopCommands->canPush();}
    bool enqueueLoop(LoopCommand command) noexcept;
    // Sole message owner. Compile original controls; one FIFO entry admits the
    // complete preset and consumes one dispatch budget slot, never a prefix.
    // Caller supplies arpDelay identity/epoch/revision/frame and explicit seed.
    bool enqueueArpPreset(LoopCommand,const ArpSettings&,double bpm) noexcept;
    // Sole message producer; shares the preparation receipt/admission bound.
    // Publish an exact receipt descriptor plus one ordered performance command.
    // Failure leaves transaction/output and both queues unchanged.
    bool enqueueArpEdit(LoopCommand,std::uint64_t& transaction) noexcept;
    // Same sole message owner as the performance FIFO. Descriptor + ordered
    // command admission is atomic; one outstanding per track includes unread
    // terminal receipts. Live edits and worker preparations share this result.
    bool enqueueDelayEdit(LoopCommand,std::uint64_t& transaction) noexcept;
    bool popDelayEdit(DelayEditResult&) noexcept;
    void cancelDelayEdit(unsigned track=LoopBank::trackCount) noexcept;
    // Same sole message owner and receipt bound for B. One outstanding edit per
    // track (including unread terminal receipts); never a bare LoopCommand path.
    bool enqueueReverbEdit(LoopCommand,std::uint64_t& transaction) noexcept;
    bool popReverbEdit(ReverbEditResult&) noexcept;
    void cancelReverbEdit(unsigned track=LoopBank::trackCount) noexcept;
    // Same sole message owner for the coordinated B restore bank.
    bool enqueueReverbBank(ReverbBankRequest,std::uint64_t& transaction) noexcept;
    bool popReverbBank(ReverbBankResult&) noexcept;
    void cancelReverbBank(unsigned track=LoopBank::trackCount) noexcept;
    bool enqueueDelayBank(DelayBankRequest,std::uint64_t& transaction) noexcept;
    bool popDelayBank(DelayBankResult&) noexcept;
    void cancelDelayBank(unsigned track=LoopBank::trackCount) noexcept;
    bool enqueueEqBank(const std::array<EqSettings,LoopBank::trackCount>&,std::uint32_t firstRequest) noexcept;
    bool enqueueEffectsBank(const std::array<EqSettings,LoopBank::trackCount>&,
                            const std::array<CompressorSettings,LoopBank::trackCount>&,std::uint32_t firstRequest) noexcept;
    bool enqueueEffectsBank(const std::array<EqSettings,LoopBank::trackCount>&,
                            const std::array<CompressorSettings,LoopBank::trackCount>&,
                            const std::array<SignalChain,LoopBank::trackCount>&,std::uint32_t firstRequest) noexcept;
    void prepareChainBank(const std::array<SignalChain,LoopBank::trackCount>& settings) noexcept {
        for(unsigned i=0;i<settings.size();++i)(void)loops.setSignalChain(i,settings[i],0,0,false);
    }
    void prepareDuskBank(const std::array<DuskSettings,LoopBank::trackCount>& settings) noexcept {
        for(unsigned id=0;id<settings.size();++id){(void)loops.setDusk(id,settings[id],0,0,false,true);loops.resetDusk(id);}
    } // Stopped lifecycle only; all buffers already prepared by LoopBank.
    void enableDuskMidi(bool on) noexcept {duskMidiGeneration.store(on?generation():0,std::memory_order_release);}
    bool duskMidiEnabled() const noexcept {return generation()&&duskMidiGeneration.load(std::memory_order_acquire)==generation();}
    void enableZigZMidi(bool on) noexcept {zigZMidiGeneration.store(on?generation():0,std::memory_order_release);}
    bool zigZMidiEnabled() const noexcept {return generation()&&zigZMidiGeneration.load(std::memory_order_acquire)==generation();}
    void enableGrizMidi(bool on) noexcept {grizMidiGeneration.store(on?generation():0,std::memory_order_release);}
    bool grizMidiEnabled() const noexcept {return generation()&&grizMidiGeneration.load(std::memory_order_acquire)==generation();}
    bool applyGrizMidi(unsigned,unsigned,unsigned) noexcept; // Audio owner only, like MIDI dispatch.
    void prepareEqBank(const std::array<EqSettings,LoopBank::trackCount>& settings) noexcept {
        for(unsigned i=0;i<settings.size();++i)(void)loops.setEqualizer(i,settings[i],eqAllParameters,0,0,false);
    } // Stopped prepare owner only; never a message-thread shortcut into audio.
    void prepareCompressorBank(const std::array<CompressorSettings,LoopBank::trackCount>& settings) noexcept {
        for(unsigned i=0;i<settings.size();++i)(void)loops.setCompressor(i,settings[i],compressorAllParameters,0,0,false,false);
    }
    void prepareDriveBank(const LoopBank::DriveBanks& settings)noexcept{for(unsigned i=0;i<settings.size();++i)(void)loops.setDrives(i,settings[i],0,0,false);}
    // Single message owner publishes a cumulative source-retirement fence.
    // Independent of the performance FIFO, so cleanup cannot be lost on overflow.
    bool retireQueuedSourceThrough(std::uint32_t requestedGeneration,unsigned track,std::uint32_t ticket) noexcept {
        if(!requestedGeneration||!ticket||track>=LoopBank::trackCount||requestedGeneration!=generation())return false;
        const auto previous=sourceRetirements[track].load(std::memory_order_relaxed);
        if(static_cast<std::uint32_t>(previous>>32)!=requestedGeneration||static_cast<std::uint32_t>(previous)<ticket)
            sourceRetirements[track].store((static_cast<std::uint64_t>(requestedGeneration)<<32)|ticket,std::memory_order_release);
        return requestedGeneration==generation();
    }
    bool enqueueExport(ExportRequest request) noexcept; // Message owner, separate from performance FIFO.
    // Per-take frame cap: the shorter of 30 minutes at the prepared rate and the
    // canonical float32 WAV's 32-bit frame capacity. Pure and allocation-free.
    static std::uint64_t masterRecordMaxFramesForRate(double sampleRate) noexcept;
    // Explicit RECORD MASTER. The audio owner applies start/stop at the exact
    // rendered sample; the message owner drains bounded prepared storage and
    // writes the WAV off audio. Never a second DSP graph or a background recorder.
    bool startMasterRecord(std::uint64_t token) noexcept { return masterRecorder.enqueueStart(token,generation()); }
    bool startMasterRecord(std::uint64_t token,LoopTrackMask loopStems) noexcept {
        return masterRecorder.enqueueStart(token,generation(),loopStems);
    }
    bool startMasterRecord(std::uint64_t token,LoopTrackMask loopStems,DroneStemMask droneStems) noexcept {
        return masterRecorder.enqueueStart(token,generation(),loopStems,droneStems);
    }
    bool startMasterRecord(std::uint64_t token,LoopTrackMask loopStems,DroneStemMask droneStems,
                           SamplerStemMask samplerStems) noexcept {
        return masterRecorder.enqueueStart(token,generation(),loopStems,droneStems,samplerStems);
    }
    bool prepareMasterRecordLoopStems(LoopTrackMask loopStems) {
        return masterRecorder.prepareLoopStems(loopStems);
    }
    bool prepareMasterRecordDroneStems(DroneStemMask droneStems) {
        return masterRecorder.prepareDroneStems(droneStems);
    }
    bool prepareMasterRecordSamplerStems(SamplerStemMask samplerStems) {
        return masterRecorder.prepareSamplerStems(samplerStems);
    }
    void discardPreparedMasterRecordLoopStems() noexcept { masterRecorder.discardPreparedLoopStems(); }
    void discardPreparedMasterRecordDroneStems() noexcept { masterRecorder.discardPreparedDroneStems(); }
    void discardPreparedMasterRecordSamplerStems() noexcept { masterRecorder.discardPreparedSamplerStems(); }
    void retireMasterRecordLoopStems(std::uint64_t token) noexcept { masterRecorder.retireLoopStems(token); }
    void retireMasterRecordDroneStems(std::uint64_t token) noexcept { masterRecorder.retireDroneStems(token); }
    void retireMasterRecordSamplerStems(std::uint64_t token) noexcept { masterRecorder.retireSamplerStems(token); }
    void retireMasterRecordStems(std::uint64_t token) noexcept { masterRecorder.retireStems(token); }
    void noteMasterRecordEvent(const MasterRecordEvent& event) noexcept { masterRecorder.noteEvent(event); }
    bool stopMasterRecord(std::uint64_t token) noexcept { return masterRecorder.enqueueStop(token,generation()); }
    void cancelMasterRecord(std::uint64_t token) noexcept { masterRecorder.enqueueCancel(token,generation()); }
    bool popMasterRecordEvent(MasterRecordEvent& event) noexcept { return masterRecorder.popEvent(event); }
    bool drainMasterRecord(float* left,float* right,unsigned capacity,unsigned& frames) noexcept {
        return masterRecorder.drain(left,right,capacity,frames);
    }
    bool drainMasterRecordWithStems(float* left,float* right,float* dryLeft,float* dryRight,
            float* wetLeft,float* wetRight,unsigned capacity,unsigned& frames) noexcept {
        return masterRecorder.drainStems(left,right,dryLeft,dryRight,wetLeft,wetRight,capacity,frames);
    }
    bool drainMasterRecordWithAllStems(float* left,float* right,float* dryLeft,float* dryRight,
            float* wetLeft,float* wetRight,
            float* const* loopDryLeft,float* const* loopDryRight,
            float* const* loopWetLeft,float* const* loopWetRight,
            unsigned loopSlots,unsigned capacity,unsigned& frames) noexcept {
        return masterRecorder.drainAll(left,right,dryLeft,dryRight,wetLeft,wetRight,
            loopDryLeft,loopDryRight,loopWetLeft,loopWetRight,loopSlots,capacity,frames);
    }
    bool drainMasterRecordWithAllStems(float* left,float* right,float* dryLeft,float* dryRight,
            float* wetLeft,float* wetRight,
            float* const* loopDryLeft,float* const* loopDryRight,
            float* const* loopWetLeft,float* const* loopWetRight,
            unsigned loopSlots,
            float* const* droneDryLeft,float* const* droneDryRight,
            float* const* droneWetLeft,float* const* droneWetRight,
            unsigned droneSlots,unsigned capacity,unsigned& frames) noexcept {
        return masterRecorder.drainAllWithDroneStems(left,right,dryLeft,dryRight,wetLeft,wetRight,
            loopDryLeft,loopDryRight,loopWetLeft,loopWetRight,loopSlots,
            droneDryLeft,droneDryRight,droneWetLeft,droneWetRight,droneSlots,capacity,frames);
    }
    bool drainMasterRecordWithAllStems(float* left,float* right,float* dryLeft,float* dryRight,
            float* wetLeft,float* wetRight,
            float* const* loopDryLeft,float* const* loopDryRight,
            float* const* loopWetLeft,float* const* loopWetRight,
            unsigned loopSlots,
            float* const* droneDryLeft,float* const* droneDryRight,
            float* const* droneWetLeft,float* const* droneWetRight,
            unsigned droneSlots,
            float* const* samplerDryLeft,float* const* samplerDryRight,
            float* const* samplerWetLeft,float* const* samplerWetRight,
            unsigned samplerSlots,unsigned capacity,unsigned& frames) noexcept {
        return masterRecorder.drainAllWithDroneAndSamplerStems(left,right,dryLeft,dryRight,wetLeft,wetRight,
            loopDryLeft,loopDryRight,loopWetLeft,loopWetRight,loopSlots,
            droneDryLeft,droneDryRight,droneWetLeft,droneWetRight,droneSlots,
            samplerDryLeft,samplerDryRight,samplerWetLeft,samplerWetRight,samplerSlots,capacity,frames);
    }
    void discardMasterRecord() noexcept { masterRecorder.discard(); }
    std::uint64_t availableMasterRecord() const noexcept { return masterRecorder.available(); }
    double masterRecordRate() const noexcept { return masterRecorder.sampleRate(); }
    // Stopped message-owner test seam for bounded-ring/limit checks.
    void prepareMasterRecorderForTest(double rate,std::uint32_t ringFrames,std::uint64_t maxFrames) noexcept {
        masterRecorder.prepare(rate,ringFrames,maxFrames);
    }
    // D2b20: message owner supplies fully decoded PCM. `generation` and
    // `sampleRate` are the immutable values admitted before preparation, never
    // recaptured as current; submission and audio adoption reject a mismatch.
    // `cancellation` is the audio-published load barrier pinned at the original
    // admission. The legacy overload pins it at enqueue for direct core callers.
    // Audio validates the captured clear epoch/nonempty state and adopts the
    // immutable lease; the worker assigns the waveform identity. One
    // outstanding load at a time.
    bool enqueueLoad(std::uint32_t track,std::uint64_t clearEpoch,std::uint32_t generation,double sampleRate,
                     unsigned channels,std::vector<float>&& left,std::vector<float>&& right,
                     std::uint32_t requestId,std::uint64_t cancellation) noexcept;
    bool enqueueLoad(std::uint32_t track,std::uint64_t clearEpoch,std::uint32_t generation,double sampleRate,
                     unsigned channels,std::vector<float>&& left,std::vector<float>&& right,
                     std::uint32_t requestId) noexcept {
        return enqueueLoad(track,clearEpoch,generation,sampleRate,channels,std::move(left),
            std::move(right),requestId,loops.loadCancellationValue());
    }
    std::uint64_t loadCancellation() const noexcept {return loops.loadCancellationValue();}
    bool popLoadResult(LoopBank::LoadResult& result) noexcept {return loops.popLoadResult(result);}
    // D2b27 persistence S0: the message owner pins the current generation/rate
    // and supplies caller-captured clear/waveform identities. Audio captures the
    // coherent all-loop snapshot and the worker returns owned PCM; no archive is
    // written here. One outstanding request/result.
    bool requestProjectSnapshot(std::uint32_t requestId,
                                const std::array<LoopBank::ProjectSnapshotPin,LoopBank::trackCount>& pins) noexcept;
    bool popProjectSnapshot(LoopBank::ProjectSnapshotResult& result) noexcept {return loops.popProjectSnapshot(result);}
    void requestProjectSnapshotCancellation() noexcept {loops.requestProjectSnapshotCancellation();}
    void cancelProjectSnapshot() noexcept {loops.cancelProjectSnapshot();}
    bool projectSnapshotIdle() const noexcept {return loops.projectSnapshotIdle();}
    bool projectSnapshotReadyForTest() const noexcept {return loops.projectSnapshotReadyForTest();}
    unsigned projectSnapshotOutstandingForTest() const noexcept {return loops.projectSnapshotOutstandingForTest();}
    // D2b30 persistence S2b: one bounded all-loop install into an entirely empty,
    // idle session. The caller supplies prepared PCM/metadata plus the current
    // empty-session pins; the worker prepares/registers all clips and the audio
    // boundary installs all clips/controls or none. No APVTS/FX/names are
    // applied here and a nonempty session is never replaced.
    bool requestProjectOpen(std::uint32_t requestId,
                            const std::array<LoopBank::ProjectOpenPin,LoopBank::trackCount>& pins,
                            std::array<LoopBank::ProjectOpenTrack,LoopBank::trackCount>&& tracks) noexcept;
    // Product open pins the admission generation/rate/cancellation fence captured
    // before the bounded archive read. A reconfigure or clear while the reader or
    // effect preparation runs therefore rejects the whole install instead of
    // retargeting a newer session.
    bool requestProjectOpen(std::uint32_t requestId,std::uint32_t generation,double sampleRate,
                            std::uint64_t cancellation,
                            const std::array<LoopBank::ProjectOpenPin,LoopBank::trackCount>& pins,
                            std::array<LoopBank::ProjectOpenTrack,LoopBank::trackCount>&& tracks,
                            const LoopBank::ProjectOpenEffects* effects=nullptr,
                            const MidiSettings* midi=nullptr,
                            LoopBank::ProjectOpenPolicy policy=LoopBank::ProjectOpenPolicy::emptySession,
                            std::uint64_t editRevision=0,bool editFence=false,
                            const MixerSettings* mixer=nullptr) noexcept;
    bool popProjectOpen(LoopBank::ProjectOpenResult& result) noexcept;
    void noteProjectOpenEdit() noexcept {loops.noteProjectOpenEdit();}
    std::uint64_t projectOpenEditRevision() const noexcept {return loops.projectOpenEditRevisionValue();}
    void requestProjectOpenCancellation() noexcept {loops.requestProjectOpenCancellation();}
    // Cancellation must not withdraw the staged MIDI payload from an audio
    // commit that has already passed its cancellation check. The terminal
    // receipt (or stopped prepare) releases the reservation.
    void cancelProjectOpen() noexcept {loops.cancelProjectOpen();}
    // D2b31-1 audio-published readiness of the one deferred project effects/Arp
    // bank. Message code only uses this to sequence the install; the audio owner
    // revalidates the exact bank identity at the commit boundary.
    bool projectBankPrepared() const noexcept {return projectBankPreparedFlag.load(std::memory_order_acquire);}
    bool projectOpenIdle() const noexcept {return loops.projectOpenIdle();}
    bool projectOpenReadyForTest() const noexcept {return loops.projectOpenReadyForTest();}
    unsigned projectOpenOutstandingForTest() const noexcept {return loops.projectOpenOutstandingForTest();}
    void failNextProjectOpenAllocationForTest(unsigned track) noexcept {loops.failNextProjectOpenAllocationForTest(track);}
    void failNextProjectOpenRegistrationForTest(unsigned track) noexcept {loops.failNextProjectOpenRegistrationForTest(track);}
    void failNextProjectOpenRetirementForTest() noexcept {loops.failNextProjectOpenRetirementForTest();}
    double sampleRate() const noexcept {return preparedRate;}
    std::uint32_t loadCapacityFrames() const noexcept {return loops.capacity();}
    void failNextLoadRegistrationForTest() noexcept {loops.failNextLoadRegistrationForTest();}
    // AFX D1: sole message producer/consumer for the bounded file-defined effect
    // registry. One outstanding install including its unread receipt; the audio
    // owner validates generation/cancellation and installs all-or-nothing.
    bool enqueueAfxInstall(AfxInstallRequest) noexcept;
    bool popAfxInstallResult(AfxInstallResult&) noexcept;
    void cancelAfxInstall() noexcept {afxInstallCancellation.fetch_add(1,std::memory_order_release);}
    // Message-side admission mask for chain commands that name a registered
    // file-defined letter. Audio still validates against its installed registry:
    // admission is not acceptance.
    void admitAfxLetters(std::uint32_t mask) noexcept {admittedAfxLetterMask.store(mask,std::memory_order_release);}
    std::uint32_t admittedAfxLetters() const noexcept {return admittedAfxLetterMask.load(std::memory_order_acquire);}
    std::uint32_t installedAfxLetters() const noexcept {return loops.afxLetterMaskValue();}
    std::uint64_t afxRegistryRevision() const noexcept {return loops.afxRevisionValue();}
    // AFX D1.1: sole message producer of scheduled control edits. Frames must be
    // non-decreasing per producer; the audio applies each at its exact sample.
    bool enqueueAfxValueEdit(AfxValueEdit) noexcept;
    bool popAfxValueResult(AfxValueResult&) noexcept;
    std::uint64_t afxScheduleAnchor() const noexcept {return afxScheduleFrame.load(std::memory_order_acquire);}
    // Audio-owned take identity for one track (see AfxValueEdit::trackEpoch).
    std::uint64_t afxTrackEpoch(unsigned track) const noexcept {
        return track<LoopBank::trackCount?afxTrackEpochs[track].load(std::memory_order_acquire):0;
    }
    void cancelAfxValueEdits() noexcept {
        afxValueCancellation.fetch_add(1,std::memory_order_release);
        lastAfxValueFrame=0; // A new cancellation epoch may start an earlier schedule.
    }
    std::uint64_t afxValueRevision() const noexcept {return loops.afxValueRevisionValue();}
    LoopBank::AfxInspection inspectAfxAudioThread() const noexcept {return loops.inspectAfx();}
    // Single message producer/consumer. One outstanding transaction per track,
    // INCLUDING unread terminal receipts. No ordinary loop acknowledgement is
    // changed; shared GUI/CLI product integration must retain gesture ordering.
    bool enqueueArpPreparation(ArpPreparationRequest) noexcept;
    bool popArpPreparation(ArpPreparationResult&) noexcept;
    void cancelArpPreparation(unsigned track=LoopBank::trackCount) noexcept;
    // Same sole message producer/consumer as the per-track protocol. An unread
    // receipt excludes either kind of preparation. Commit occurs at beginBlock,
    // before ordinary FIFO commands, not as an ordered product restore command.
    bool enqueueArpBank(ArpBankRequest) noexcept;
    // Sole message owner supplies a published snapshot, never reads LoopBank.
    bool enqueueLoopFxTransaction(unsigned track,const LoopFxSettings&,std::uint32_t request,const EngineView& observed) noexcept;
    bool popArpBank(ArpBankResult&) noexcept;
    // D2b31-2: the deferred project bank has its own bounded result channel so
    // unrelated owner services cannot consume its ordinal receipt.
    bool popProjectArpBank(ArpBankResult&) noexcept;
    void cancelArpBank(unsigned track=LoopBank::trackCount) noexcept;
    PreparedArpInspection inspectPreparedArpAudioThread(unsigned track) noexcept;
    bool popExport(WavExport& output) noexcept;
    bool requestLoopFreezeRegion(std::uint32_t requestId,std::uint32_t track,
                                 std::uint64_t waveformId,std::uint64_t clearEpoch,
                                 std::uint64_t regionStart,std::uint32_t frames) noexcept {
        return generation()&&requestId&&loops.requestFreezeRegion(requestId,generation(),track,
            waveformId,clearEpoch,regionStart,frames);
    }
    bool popLoopFreezeRegion(LoopBank::FreezeRegionResult& result) noexcept {
        return loops.popFreezeRegion(result);
    }
    void cancelStutter(std::uint32_t track = LoopBank::trackCount) noexcept {
        if(track<LoopBank::trackCount)stutterRevisions[track].fetch_add(1,std::memory_order_release);
        else for(auto& revision:stutterRevisions)revision.fetch_add(1,std::memory_order_release);
    }
    bool finalizationPending() const noexcept { return loops.finalizationPending(); }
    bool popLiveInput(LiveInputEvent& event) noexcept {return liveInput->pop(event);}
    // Message owner only. On-request raw telemetry, not enabled visible metering.
    bool requestLoopMeterWindow(std::uint32_t track) noexcept {return meterTransfer->request(track);}
    bool requestLoopMeterWindow(std::uint32_t track,std::uint32_t requestedGeneration,std::uint32_t graphTicket) noexcept {
        return requestedGeneration==generation()&&meterTransfer->request(track,requestedGeneration,graphTicket);
    }
    bool popLoopMeterWindow(MeterWindowEvent& event) noexcept {return meterTransfer->pop(event,generation());}
    // Window and subscribed committed-buffer receipts, not full graph lifecycle.
    // Recheck stream validity before using retained receipts.
    bool popMeterGraphEvent(MeterGraphEvent& event) noexcept {return loops.popMeterGraphEvent(event,generation());}
    bool popMeterGraphEvent(MeterGraphEvent& event,std::uint32_t requestedGeneration,unsigned& budget) noexcept {return loops.popMeterGraphEvent(event,requestedGeneration,budget);}
    bool meterGraphEventsCurrent() const noexcept {return loops.meterGraphEventsCurrent(generation());}
    bool loopMeterGraphCurrent(std::uint32_t requestedGeneration,unsigned track,std::uint32_t ticket) const noexcept {
        return requestedGeneration==generation()&&loops.meterGraphCurrent(requestedGeneration,track,ticket)&&requestedGeneration==generation();
    }
    bool popWaveform(WaveformEvent& event) noexcept {return waveforms->pop(event);}
    bool popView(EngineView& view) noexcept { return views->pop(view); }
    std::uint32_t generation() const noexcept { return epoch.load(std::memory_order_acquire); }
    void setTarget(float value) noexcept;
    bool enqueue(GainCommand command) noexcept;
    void process(float* const* channels, int channelCount, int frames,std::span<const MidiEvent> midiEvents={}, bool nonRealtime = false,ProcessorClockObservation processorEntry = {},DeviceCallbackObservation deviceEntry = {}) noexcept;
    bool configureMidi(const MidiSettings& settings) noexcept {return midi->configure(settings);}
    // Paired host-restore publication: sole-producer preflight ensures both
    // bounded queues have room before either value can become visible to audio.
    bool canConfigureMidiAndMixer(const MidiSettings& settings,const MixerSettings& mixerSettings) const noexcept {
        return MidiController::valid(settings)&&validMixerSettings(mixerSettings)
            &&midi->canConfigure()&&inputMixer.canConfigure();
    }
    bool configureMidiAndMixer(const MidiSettings& settings,const MixerSettings& mixerSettings) noexcept {
        if(!canConfigureMidiAndMixer(settings,mixerSettings))return false;
        // Both pushes are guaranteed by the sole-producer capacity checks; the
        // consumer can only increase available room.
        const bool midiPushed=midi->configure(settings);
        const bool mixerPushed=inputMixer.configure(mixerSettings);
        return midiPushed&&mixerPushed;
    }
    bool popMidiLearn(MidiLearnResult& result) noexcept {return midi->popLearn(result);}
    // Sole message consumer of audio-produced INPUT strip MIDI intents.
    bool popInputMidi(MidiInputIntent& result) noexcept {return inputMidiIntents->pop(result);}
    bool popArpMidi(ArpMidiReceipt& result) noexcept {return arpMidiResults->pop(result);}
    bool popDelayMidi(DelayMidiReceipt& result) noexcept {return delayMidiResults->pop(result);}
    void delayMidiOwner(std::uint32_t generation) noexcept {delayMidiGeneration.store(generation,std::memory_order_release);}
    bool popReverbMidi(ReverbMidiReceipt& result) noexcept {return reverbMidiResults->pop(result);}
    bool popReverbMidiShape(ReverbMidiShapeRequest& result) noexcept {return reverbMidiShapeRequests->pop(result);}
    bool reverbMidiShapeCurrent(const ReverbMidiShapeRequest& r) const noexcept {
        if(r.track>=LoopBank::trackCount)return false;
        const auto fence=reverbPresetFences[r.track].load(std::memory_order_acquire);
        return r.track<LoopBank::trackCount&&r.generation==generation()
            &&(!fence||r.fxSerial>fence)
            &&r.cancellation==reverbCancellations[r.track].load(std::memory_order_acquire)
            &&r.midiCancellation==midiCancellation.load(std::memory_order_acquire)
            &&r.intent==reverbShapeIntents[r.track].load(std::memory_order_acquire);
    }
    void cancelReverbMidiShapes(unsigned track=LoopBank::trackCount) noexcept {
        if(track<LoopBank::trackCount)reverbShapeIntents[track].fetch_add(1,std::memory_order_release);
        else if(track==LoopBank::trackCount)for(auto& serial:reverbShapeIntents)serial.fetch_add(1,std::memory_order_release);
    }
    void reverbMidiOwner(std::uint32_t generation) noexcept {reverbMidiGeneration.store(generation,std::memory_order_release);}
    bool midiLearnCurrent(const MidiLearnResult& result) const noexcept {return midi->learnCurrent(result);}
    void cancelMidi() noexcept {midiCancellation.fetch_add(1,std::memory_order_release);}
    void cancelMidiLearn() noexcept {midiLearnCancellation.fetch_add(1,std::memory_order_release);}
    void midiOverflow() noexcept {midiOverflowRevision.fetch_add(1,std::memory_order_release);}
    void setMidiInputAvailable(bool available) noexcept {midiInputAvailable=available;}
    bool popMeter(Meter& meter) noexcept { return meters.pop(meter); }
    std::uint64_t clock() const noexcept { return frame; }
    // Native output safety. Below the knee this is exactly the old signal; above
    // it, a C1 (value- and slope-continuous) soft ceiling replaces the hard
    // truncation. The test switch reproduces the retained hard-clamp failure in
    // the same production callback path.
    static float softLimit(float value) noexcept;
    void setHardClampForTest(bool hard) noexcept { hardClampForTest=hard; }
    void setCompressorHandoffForTest(bool enabled) noexcept { loops.setCompressorHandoffForTest(enabled); }
    // Audio owner only, after process. Passive diagnostics; never call from UI.
    AudioInspection inspectAudioThread(std::uint32_t track=0) const noexcept {
        return {track<LoopBank::trackCount?loops.view()[track]:LoopView{},frame,renderedMasterPeak,
                countIn.flash(frame),renderedPreClampPeak,inputMixer.view(),
                inputMixer.inputMeterReading(),inputMixer.recordMeterReading(),inputMixer.lastTaps()};
    }
    // Raw post-fader/pan loop PCM; audio owner only, no UI/IPC publication yet.
    bool copyLoopMeterWindow(std::uint32_t track,std::span<float,MeterWindow::size> output) const noexcept {return loops.copyMeterWindow(track,output);}
    Transport transport{}; // Audio-owned; never read directly from the editor.
    CallbackClockStamp inspectCallbackClockAudioThread() const noexcept {return callbackClock;}
    // Read-only view of the audio-published per-track admission readiness. The
    // audio owner refreshes the mask every callback; message-side callers must
    // still admit through enqueueLoopFxTransaction, never inspect storage.
    bool loopFxReady(unsigned track) const noexcept {return includesLoopTrack(loopFxReadyMask.load(std::memory_order_acquire),track);}
private:
    CallbackClockStamp callbackClock{}; // Last completed callback; audio owner only.
    std::uint64_t activeCallbackSerial=0; // Current processing scope, zero outside process.
    DeviceOutputLatency outputLatency{}; // Validated and replaced at prepare only.
    std::unique_ptr<MidiController> midi=std::make_unique<MidiController>();
    // D2b31-2: fixed project MIDI intent held from admission until the one audio
    // install callback. The callback only runs on acceptance and then clears it.
    MidiSettings projectOpenMidi{};
    std::atomic<bool> projectOpenMidiPending{false};
    static void commitProjectOpenMidi(void*,std::uint32_t&,std::uint32_t&) noexcept;
    MixerSettings projectOpenMixer{};
    std::atomic<bool> projectOpenMixerPending{false};
    static void commitProjectOpenMixer(void*) noexcept;
    std::atomic<std::uint32_t> midiCancellation{0};
    std::uint32_t seenMidiCancellation=0;
    std::atomic<std::uint32_t> midiLearnCancellation{0};
    std::uint32_t seenMidiLearnCancellation=0;
    std::atomic<std::uint32_t> midiOverflowRevision{0};
    std::uint32_t seenMidiOverflow=0;
    bool midiInputAvailable=true;
    bool applyLoop(LoopAction,std::uint32_t,double,bool preserveTracker=false) noexcept;
    void discardPendingLoopWork(std::uint32_t boundaryRequestId) noexcept;
    bool consumePriorityPanic() noexcept;
    static bool applyTrackerEvent(void* context,LoopAction action,std::uint32_t track,double value) noexcept {
        return static_cast<Engine*>(context)->applyLoop(action,track,value);
    }
    bool applyMidi(LoopAction,std::uint32_t,double) noexcept;
    bool applyInputMidi(unsigned control,int value) noexcept {return inputMidiIntents->push(MidiInputIntent{control,value,generation()});}
    // Construction-time heap storage: keeps Engine small for stack-heavy test
    // fixtures while the callback only performs a lock-free push.
    std::unique_ptr<SpscQueue<MidiInputIntent,256>> inputMidiIntents=std::make_unique<SpscQueue<MidiInputIntent,256>>();
    MidiController::Dispatch midiDispatch() noexcept {return {loops,frame,preparedRate,generation(),this,[](void* context,LoopAction action,std::uint32_t track,double value){return static_cast<Engine*>(context)->applyMidi(action,track,value);},[](void* context,unsigned track,unsigned p,unsigned cc){return static_cast<Engine*>(context)->applyArpMidi(track,p,cc);},[](void* context,unsigned track,unsigned p,unsigned cc){return static_cast<Engine*>(context)->applyDelayMidi(track,p,cc);},[](void* context,unsigned track,unsigned p,unsigned cc){return static_cast<Engine*>(context)->applyReverbMidi(track,p,cc);},[](void* context,unsigned track,unsigned p,unsigned cc){return static_cast<Engine*>(context)->applyDuskMidi(track,p,cc);},[](void* context,unsigned track,unsigned p,unsigned cc){return static_cast<Engine*>(context)->applyZigZMidi(track,p,cc);},[](void* context,unsigned track,unsigned p,unsigned cc){return static_cast<Engine*>(context)->applyGrizMidi(track,p,cc);},[](void* context,unsigned control,int value){return static_cast<Engine*>(context)->applyInputMidi(control,value);}};}
    bool applyDuskMidi(unsigned,unsigned,unsigned) noexcept;
    std::atomic<std::uint32_t> duskMidiGeneration{0};
    bool applyZigZMidi(unsigned,unsigned,unsigned) noexcept;
    std::atomic<std::uint32_t> zigZMidiGeneration{0};
    static constexpr LoopTrackMask loopFxTransactionFlag=LoopTrackMask{1}<<31;
    bool transactionOwnsTrack(unsigned track) const noexcept {return includesLoopTrack(coordinatedTransactionMask.load(std::memory_order_acquire),track);}
    bool transactionBlocksEdit(unsigned track) const noexcept {const auto state=coordinatedTransactionMask.load(std::memory_order_acquire);return includesLoopTrack(state,track)&&!(state&loopFxTransactionFlag);}
    void supersedeLoopFxEdit(unsigned track) noexcept;
    std::atomic<std::uint32_t> grizMidiGeneration{0};
    std::atomic<bool> coordinatedDuskBank{false};
    std::atomic<bool> coordinatedZigZBank{false};
    std::atomic<bool> coordinatedGrizBank{false};
    std::atomic<LoopTrackMask> coordinatedTransactionMask{0};
    std::atomic<LoopTrackMask> loopFxReadyMask{allLoopTracks}; // Audio-published admission readiness.
    bool applyDelayMidi(unsigned,unsigned,unsigned) noexcept;
    std::atomic<std::uint32_t> delayMidiGeneration{0};
    std::unique_ptr<SpscQueue<DelayMidiReceipt,512>> delayMidiResults=std::make_unique<SpscQueue<DelayMidiReceipt,512>>();
    bool applyReverbMidi(unsigned,unsigned,unsigned) noexcept;
    std::atomic<std::uint32_t> reverbMidiGeneration{0};
    std::unique_ptr<SpscQueue<ReverbMidiReceipt,512>> reverbMidiResults=std::make_unique<SpscQueue<ReverbMidiReceipt,512>>();
    std::unique_ptr<SpscQueue<ReverbMidiShapeRequest,64>> reverbMidiShapeRequests=std::make_unique<SpscQueue<ReverbMidiShapeRequest,64>>();
    bool applyArpMidi(unsigned,unsigned,unsigned) noexcept;
    std::unique_ptr<SpscQueue<ArpMidiReceipt,512>> arpMidiResults=std::make_unique<SpscQueue<ArpMidiReceipt,512>>();
    LoopBank loops;
    // Audio-owned voice bank; settings arrive via triple buffer. Heap-owned so
    // Engine stays small enough for the existing stack fixtures.
    std::unique_ptr<DroneBank> drones = std::make_unique<DroneBank>();
    // Audio-owned sampler voice bank with message-owned immutable clip storage.
    // Heap-owned so Engine stays small enough for the existing stack fixtures.
    std::unique_ptr<SamplerBank> samplers = std::make_unique<SamplerBank>();
    struct PendingDelayEdit {
        DelayEditRequest request{};bool active=false,preparing=false,finished=false;
        std::uint64_t installation=0;DelayEditResult completion{};
    };
    std::unique_ptr<std::array<PendingDelayEdit,LoopBank::trackCount>> pendingDelay=std::make_unique<std::array<PendingDelayEdit,LoopBank::trackCount>>();
    std::array<bool,LoopBank::trackCount> outstandingDelay{}; // sole message owner
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    std::array<std::atomic<std::uint64_t>,LoopBank::trackCount> delayCancellations{};
    std::uint64_t nextDelayTransaction=0,seenDelayTransaction=0; // message / audio owners, never reset
    std::unique_ptr<SpscQueue<DelayEditRequest,32>> delayRequests=std::make_unique<SpscQueue<DelayEditRequest,32>>();
    std::unique_ptr<SpscQueue<DelayEditResult,32>> delayResults=std::make_unique<SpscQueue<DelayEditResult,32>>();
    void finishDelayEdit(unsigned,DelayEditStatus) noexcept;
    void cancelStaleDelayEdits() noexcept;
    void serviceDelayEdits() noexcept;
    void cancelAllDelayEdits() noexcept;
    bool currentDelayEdit(const LoopCommand&) const noexcept;
    void applyDelayEdit(const LoopCommand&) noexcept;
    struct PendingDelayBank {
        DelayBankRequest request{};DelayBankResult completion{};
        bool active=false,started=false,finished=false;
    };
    std::unique_ptr<PendingDelayBank> pendingDelayBank=std::make_unique<PendingDelayBank>();
    std::unique_ptr<SpscQueue<DelayBankRequest,2>> delayBankRequests=std::make_unique<SpscQueue<DelayBankRequest,2>>();
    std::unique_ptr<SpscQueue<DelayBankResult,2>> delayBankResults=std::make_unique<SpscQueue<DelayBankResult,2>>();
    bool outstandingDelayBank=false; // message owner; retained across prepare
    std::atomic<std::uint64_t> delayBankCancellation{0};
    void finishDelayBank(DelayEditStatus) noexcept;
    void cancelStaleDelayBank() noexcept;
    void serviceDelayBank() noexcept;
    void cancelQueuedDelayBank() noexcept;
    bool currentDelayCommand(const LoopCommand&) const noexcept;
    void applyDelayBank(const LoopCommand&) noexcept;
    struct PendingReverbEdit {
        ReverbEditRequest request{};bool active=false,preparing=false,finished=false;
        std::uint64_t installation=0;ReverbEditResult completion{};
    };
    std::unique_ptr<std::array<PendingReverbEdit,LoopBank::trackCount>> pendingReverb=std::make_unique<std::array<PendingReverbEdit,LoopBank::trackCount>>();
    std::array<bool,LoopBank::trackCount> outstandingReverb{}; // sole message owner
    std::array<std::atomic<std::uint64_t>,LoopBank::trackCount> reverbCancellations{};
    std::array<std::atomic<std::uint64_t>,LoopBank::trackCount> reverbShapeIntents{};
    std::array<std::atomic<std::uint64_t>,LoopBank::trackCount> reverbPresetFences{}; // Message owner writes; never regress within a generation.
    std::uint64_t nextReverbTransaction=0,seenReverbTransaction=0; // message / audio owners, never reset
    std::unique_ptr<SpscQueue<ReverbEditRequest,32>> reverbRequests=std::make_unique<SpscQueue<ReverbEditRequest,32>>();
    std::unique_ptr<SpscQueue<ReverbEditResult,32>> reverbResults=std::make_unique<SpscQueue<ReverbEditResult,32>>();
    void finishReverbEdit(unsigned,ReverbEditStatus) noexcept;
    void cancelStaleReverbEdits() noexcept;
    void serviceReverbEdits() noexcept;
    void cancelAllReverbEdits() noexcept;
    bool currentReverbEdit(const LoopCommand&) const noexcept;
    void applyReverbEdit(const LoopCommand&) noexcept;
    struct PendingReverbBank {
        ReverbBankRequest request{};ReverbBankResult completion{};
        bool active=false,started=false,finished=false;
    };
    std::unique_ptr<PendingReverbBank> pendingReverbBank=std::make_unique<PendingReverbBank>();
    std::unique_ptr<SpscQueue<ReverbBankRequest,2>> reverbBankRequests=std::make_unique<SpscQueue<ReverbBankRequest,2>>();
    std::unique_ptr<SpscQueue<ReverbBankResult,2>> reverbBankResults=std::make_unique<SpscQueue<ReverbBankResult,2>>();
    bool outstandingReverbBank=false; // message owner; retained across prepare
    std::atomic<std::uint64_t> reverbBankCancellation{0};
    void finishReverbBank(ReverbEditStatus) noexcept;
    void cancelStaleReverbBank() noexcept;
    void serviceReverbBank() noexcept;
    void cancelQueuedReverbBank() noexcept;
    bool currentReverbCommand(const LoopCommand&) const noexcept;
    void applyReverbBank(const LoopCommand&) noexcept;
    struct PendingArpPreparation {
        ArpPreparationRequest request{};
        bool active=false,started=false,finished=false;
        ArpPreparationStatus status=ArpPreparationStatus::failed;
        std::uint64_t installation=0;
        ArpPreparationResult completion{}; // immutable once terminal, even if publication must retry
    };
    void cancelStaleArpPreparations() noexcept;
    void serviceArpPreparations() noexcept;
    void finishArpPreparation(unsigned,ArpPreparationStatus) noexcept;
    void cancelAllArpPreparations() noexcept; // stopped prepare owner
    bool currentArpEdit(const LoopCommand&) const noexcept;
    bool applyArpEdit(const LoopCommand&) noexcept;
    std::array<PendingArpPreparation,LoopBank::trackCount> pendingArp{}; // audio only
    std::array<bool,LoopBank::trackCount> outstandingArp{}; // message only
    std::uint64_t nextArpTransaction=0; // message only, never reset/reused at prepare
    std::uint64_t seenArpTransaction=0; // audio only; distinguishes unregistered vs obsolete FIFO entries
    std::array<std::atomic<std::uint64_t>,LoopBank::trackCount> arpCancellations{};
    std::unique_ptr<SpscQueue<ArpPreparationRequest,32>> arpRequests=std::make_unique<SpscQueue<ArpPreparationRequest,32>>();
    std::unique_ptr<SpscQueue<ArpPreparationResult,32>> arpResults=std::make_unique<SpscQueue<ArpPreparationResult,32>>();
    struct PendingArpBank {
        ArpBankRequest request{};bool active=false,started=false,finished=false;
        ArpPreparationStatus status=ArpPreparationStatus::failed;
        ArpBankResult completion{};
    };
    PendingArpBank pendingArpBank{}; // audio only
    bool outstandingArpBank=false; // sole message owner, retained across prepare
    std::atomic<bool> projectBankPreparedFlag{false}; // Audio-published deferred project bank readiness.
    static_assert(std::atomic<bool>::is_always_lock_free);
    std::atomic<bool> coordinatedDelayBank{false}; // Includes unread coordinated receipts; cancellation also runs on audio.
    std::atomic<bool> coordinatedReverbBank{false}; // Same lifetime rule for the opt-in joint B stage.
    std::atomic<std::uint64_t> arpBankCancellation{0};
    std::unique_ptr<SpscQueue<ArpBankRequest,2>> arpBankRequests=std::make_unique<SpscQueue<ArpBankRequest,2>>();
    std::unique_ptr<SpscQueue<ArpBankResult,2>> arpBankResults=std::make_unique<SpscQueue<ArpBankResult,2>>();
    std::unique_ptr<SpscQueue<ArpBankResult,2>> projectArpBankResults=std::make_unique<SpscQueue<ArpBankResult,2>>();
    void finishArpBank(ArpPreparationStatus) noexcept;
    void cancelStaleArpBank() noexcept;
    void serviceArpBank() noexcept;
    void cancelQueuedArpBank() noexcept; // stopped owner
    SpscQueue<ExportRequest,2> exportRequests;
    MasterRecorder masterRecorder; // Prepared storage/queues; never audio-allocated.
    static_assert(droneCapacity <= droneStemTrackCapacity);
    // Audio-owned EXP ALL loop stem tap scratch, filled only for selected tracks.
    std::array<float,LoopBank::trackCount> masterLoopStemDryLeft{},masterLoopStemDryRight{};
    std::array<float,LoopBank::trackCount> masterLoopStemWetLeft{},masterLoopStemWetRight{};
    // Audio-owned EXP ALL drone stem tap scratch, filled only for selected drones.
    std::array<float,droneCapacity> masterDroneStemDryLeft{},masterDroneStemDryRight{};
    std::array<float,droneCapacity> masterDroneStemWetLeft{},masterDroneStemWetRight{};
    // Audio-owned EXP ALL sampler stem tap scratch, filled only for selected samplers.
    static_assert(samplerCapacity <= samplerStemTrackCapacity);
    std::array<float,samplerCapacity> masterSamplerStemDryLeft{},masterSamplerStemDryRight{};
    std::array<float,samplerCapacity> masterSamplerStemWetLeft{},masterSamplerStemWetRight{};
    SpscQueue<LoopBank::LoadRequest*,2> loadRequests; // Message owner -> audio adoption.
    void clearPendingLoads() noexcept; // Stopped lifecycle only.
    bool exportOutstanding=false; // Message thread only, retained across prepare.
    ExportRequest outstandingExport{}; // Exact admitted identity for the published result.
    // AFX install transaction: fixed-capacity SPSC queues built at construction,
    // so the callback never allocates. The request/result payloads are POD.
    void serviceAfxInstall() noexcept;
    std::unique_ptr<SpscQueue<AfxInstallRequest,2>> afxRequests=std::make_unique<SpscQueue<AfxInstallRequest,2>>();
    std::unique_ptr<SpscQueue<AfxInstallResult,2>> afxResults=std::make_unique<SpscQueue<AfxInstallResult,2>>();
    std::atomic<std::uint64_t> afxInstallCancellation{0};
    std::atomic<std::uint32_t> admittedAfxLetterMask{0}; // Message owner writes; admission reads.
    std::uint32_t afxOutstandingRequest=0; // Message thread only.
    // Scheduled AFX control edits: fixed SPSC queues, construction heap. The
    // audio keeps one peeked head so a future frame blocks only this queue, never
    // the performance command FIFO.
    void serviceAfxValues(std::uint64_t sample) noexcept;
    std::unique_ptr<SpscQueue<AfxValueEdit,afxValueQueueCapacity>> afxValueEdits=std::make_unique<SpscQueue<AfxValueEdit,afxValueQueueCapacity>>();
    std::unique_ptr<SpscQueue<AfxValueResult,afxValueQueueCapacity>> afxValueResults=std::make_unique<SpscQueue<AfxValueResult,afxValueQueueCapacity>>();
    std::atomic<std::uint64_t> afxValueCancellation{0};
    AfxValueEdit pendingAfxValue{}; // Audio owner only.
    bool hasPendingAfxValue=false;
    std::uint64_t lastAfxValueFrame=0; // Message admission monotonicity; reset at prepare.
    unsigned afxValueOutstanding=0; // Message owner: queued + peeked + unread receipts.
    std::atomic<std::uint64_t> afxScheduleFrame{0}; // Next frame, independent of lossy views.
    // Audio-published per-track take epoch. The message owner captures it when it
    // admits a per-track control edit; audio rejects the edit if the take changed
    // before its scheduled sample. Initialized to zero and refreshed every
    // completed callback, independent of lossy telemetry.
    std::array<std::atomic<std::uint64_t>,LoopBank::trackCount> afxTrackEpochs{};
    std::array<std::atomic<std::uint32_t>,LoopBank::trackCount> stutterRevisions{};
    std::array<std::uint32_t,LoopBank::trackCount> seenStutterRevisions{};
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    std::array<std::atomic<std::uint64_t>,LoopBank::trackCount> sourceRetirements{};
    InputMixer inputMixer;
    HostedInstrumentSource* hostedInstrumentSource=nullptr;
    HostedEffectSource* hostedEffectSource=nullptr;
    // Construction/prepare-time heap storage for the bounded D6 alignment
    // delays (dry tap plus every native bus/stem/click). Never audio-allocated.
    struct LatencyDelayBank;
    std::unique_ptr<LatencyDelayBank> latencyDelay;
    int appliedEffectLatencySamples=0;
    int appliedTotalLatencySamples=0;
    int lastInstrumentLatencySamples=0;
    bool haveInstrumentLatencySnapshot=false;
    bool latencyDelaysActive=false;
    bool latencyQuarantined=false;
    static constexpr int hostedBlockFrames=4096;
    std::array<float,hostedBlockFrames> hostedLeft{},hostedRight{};
    float monitorLoopGate=1.0f;
    bool monitorLoopGateInitialized=false;
    std::unique_ptr<LiveInput> liveInput=std::make_unique<LiveInput>();
    static_assert(LoopBank::trackCount==MeterTransfer::trackCount);
    std::unique_ptr<MeterTransfer> meterTransfer=std::make_unique<MeterTransfer>();
    std::unique_ptr<MeterGraphStarts> meterGraphStarts=std::make_unique<MeterGraphStarts>();
    Metronome metronome;
    std::unique_ptr<TrackerPlayback> trackerPlayback = std::make_unique<TrackerPlayback>();
    CountIn countIn;
    std::uint32_t countInTrack=0;
    std::unique_ptr<SpscQueue<LoopCommand,256>> loopCommands=std::make_unique<SpscQueue<LoopCommand,256>>();
    std::unique_ptr<SpscQueue<EngineView,8>> views=std::make_unique<SpscQueue<EngineView,8>>(); // Construction-time storage, never allocate snapshots on audio.
    std::unique_ptr<SpscQueue<WaveformEvent,8>> waveforms=std::make_unique<SpscQueue<WaveformEvent,8>>(); // Allocate off callback, avoid large engine stack frames.
    std::array<std::uint64_t,LoopBank::trackCount> sentWaveforms{};
    unsigned waveformCursor=0;
    std::atomic<std::uint32_t> epoch{0};
    std::atomic<std::uint32_t> panicCount{0};
    std::atomic<std::uint32_t> panicBoundary{0};
    std::uint32_t seenPanicCount=0;
    std::uint64_t panicMuteRemaining=0;
    LoopCommand pendingLoop{};
    bool hasPendingLoop = false, monitoring = true, rejected = false, audioReset = false;
    double preparedRate = 0;
    std::uint32_t lastRequestId = 0;
    std::uint8_t lastAppliedAction = 0, lastAppliedTrack = 0;
    std::uint64_t lastAppliedFrame = 0;
    std::array<std::uint32_t,LoopBank::trackCount> clearRequestReceipts{}; // Audio owner; publish only.
    SpscQueue<GainCommand, 1024> commands;
    SpscQueue<Meter, 8> meters;
    GainCommand pending{};
    bool hasPending = false;
    std::uint64_t frame = 0;
    float gain = 0.0f, target = 0.0f, increment = 0.0f;
    float renderedMasterPeak=0;
    float renderedPreClampPeak=0;
    bool hardClampForTest=false;
    std::uint32_t rampLength = 960, remaining = 0;
};
}
