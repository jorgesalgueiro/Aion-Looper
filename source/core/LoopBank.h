#pragma once
#include "core/CompressorSettings.h"
#include "core/ArpDelayStorage.h"
#include "core/DelayStorage.h"
#include "core/ReverbStorage.h"
#include <array>
#include <algorithm>
#include <cstdint>
#include <vector>
#include <atomic>
#include <memory>
#include <thread>
#include "core/SpscQueue.h"
#include "core/SyncClock.h"
#include "core/Wav.h"
#include "core/MeterWindow.h"
#include "core/LoopMeter.h"
#include "core/MeterGraphEvents.h"
#include "core/EqSettings.h"
#include "core/LoopTrackMask.h"
#include "core/SignalChain.h"
#include "core/Drive.h"
#include "core/ArpRenderSettings.h"
#include "core/Dusk.h"
#include "core/ZigZ.h"
#include "core/Griz.h"
#include "core/AfxBackend.h"

namespace aion {
// Application queues wait for explicit source creation; direct DSP clients may schedule at the grid.
enum class QueuedStartMode { sampleGrid, messageCallback };
enum class LoopState : std::uint8_t { empty, recording, playing, stopped, overdubbing, substituting, finalizing, multiplying, armed, queued, stopping };
enum class LoopAction : std::uint8_t { record, finish, play, stop, overdub, substitute, clear, stopAll, volume, feedback, mute, clearAll, solo, retrigger, pan, speed, normalize, reverse, undo, redo, undoGlobal, redoGlobal, multiply, stopImmediate, startDelay, applyStart, quantizeStart, nudgeStart, stutterStart, stutterStop, merge, clearMergedSource, sourceRestart, meterGraphStart, meterQueuedWindowStart, meterQueuedWindowRequest, meterQueuedGraphRequest, equalizer, compressor, signalChain, arpDelay, drive, delay, delayBank, reverb, reverbBank, dusk, zigZ, griz, trackerPlay, trackerRestart }; // Append-only. Source/reset primitives remain core-only.
constexpr bool isMeterCommand(LoopAction action) noexcept {return action==LoopAction::meterGraphStart||action==LoopAction::meterQueuedWindowStart||action==LoopAction::meterQueuedWindowRequest||action==LoopAction::meterQueuedGraphRequest;}
struct Stereo { float left = 0, right = 0; };
// Audio-owned live compressor transition receipt. startFrame/endFrame and the
// actual accepted duration describe what the audio thread really ran; a partial
// reversal therefore reports only the remaining fraction, while nominalTotal
// keeps the full rate-scaled glide length separate. Two entries retain the
// current/last transition and the one it interrupted or replaced. Transient
// evidence for GUI/CLI capture correlation, never session state.
struct CompressorTransition {
    std::uint32_t request=0,nominalTotal=0,total=0,remaining=0;
    std::uint64_t startFrame=0,endFrame=0;
    int direction=0;
    bool active=false,removal=false,cancelled=false,completed=false;
};
struct LoopView {
    LoopState state = LoopState::empty;
    std::uint32_t length = 0, position = 0, undoCount = 0, redoCount = 0;
    std::uint8_t sourceChannels = 2; // Stored WAV channel count; playback stays stereo.
    std::uint64_t scheduledFrame = 0, clearEpoch = 0;
    std::uint64_t waveformId = 0, captureStartFrame = 0;
    std::uint64_t sourceRevision = 0; // Native source transitions, not analyser identity.
    // AFX D2: bumps when this track's recorded/cleared PCM identity changes, so a
    // queued per-loop control edit cannot land on a different take or a cleared
    // loop. Stop/play and an ordinary NORM edit do not bump it.
    std::uint64_t afxEpoch = 0;
    std::uint64_t mergeSerial = 0, mergeSourceWaveform = 0, mergeSourceClearEpoch = 0;
    std::uint32_t mergeSource = 20;
    double originalBpm = 0, startDelay = 0;
    bool stuttering = false, stutterClock = false;
    double clockProgress = 0;
    double stutterStart = 0, stutterEnd = 0; // Source region in frames.
    std::uint64_t phaseApplyFrame = 0;
    float effectiveRate = 1;
    bool dynamicRecorded = false, stopPending = false;
    bool queuedSourceReady = false; // Transient audio-owned readiness, never persisted.
    float volume = 1, feedback = 0.8f, peak = 0, pan = 5, playbackRate = 1;
    // Transient audio-owned stereo strip meter. RMS and held sample peak are
    // measured on the actual loop output after gain/pan and before MASTER,
    // monitor and click. Never saved as project/parameter state.
    float meterRmsLeft = 0, meterRmsRight = 0, meterPeakLeft = 0, meterPeakRight = 0;
    bool meterClipped = false;
    bool muted = false, solo = false, finalizationFailed = false, reverse = false;
    EqSettings equalizer{};
    std::uint32_t eqRequest=0;
    CompressorSettings compressor{};
    std::uint32_t compressorRequest=0;
    DriveBank drives=defaultDriveBank();
    std::uint32_t driveRequest=0;
    SignalChain signalChain{};
    std::uint32_t chainRequest=0;
    ArpRenderSettings arp{};
    std::uint64_t arpSettingsRevision=0;
    std::uint32_t arpRequest=0;
    DelaySettings delay{};
    std::uint64_t delaySettingsRevision=0;
    std::uint32_t delayRequest=0;
    bool delayTransitioning=false; // Audio-owned readiness only; never persisted.
    ReverbSettings reverb{};
    std::uint64_t reverbSettingsRevision=0;
    std::uint32_t reverbRequest=0;
    bool reverbTransitioning=false; // Audio-owned readiness only; never persisted.
    std::array<CompressorTransition,2> compressorTransitions{}; // current/last, previous
    DuskSettings dusk{};
    std::uint64_t duskSettingsRevision=0;
    std::uint32_t duskRequest=0;
    ZigZSettings zigZ{};
    std::uint64_t zigZSettingsRevision=0;
    std::uint32_t zigZRequest=0;
    GrizSettings griz{};
    std::uint64_t grizSettingsRevision=0;
    std::uint32_t grizRequest=0;
    std::uint64_t fxScalarSerial=0; // Published scalar/queued-shape intent fence.
    // Passive audio-owned boundary diagnostics copied into views only while a
    // bridge STOP/CLEAR's pinned 5 ms output tail is active. They are never part
    // of Track::info, restored state or preset settings.
    float stopTailLeft=0, stopTailRight=0;
    std::uint32_t stopTailRemaining=0;
};
// Audio owns capture blocks/state; the worker borrows pinned takes and owns immutable clips.
// Capture storage is allocated in prepare; clip allocation/deletion stays off the callback.
class LoopBank {
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
    friend class Engine;
public:
    static constexpr std::uint32_t trackCount = 20, blockFrames = 4096, maxBlocks = 2048;
    static_assert(trackCount==MeterGraphEvents::trackCount);
    static_assert(trackCount==afx::trackCapacity,"AFX per-track storage must match the loop bank");
    static constexpr std::uint32_t defaultFrames = blockFrames * maxBlocks; // 64 MiB stereo
    explicit LoopBank(MeterEventScope scope=MeterEventScope::rawWindows,QueuedStartMode startMode=QueuedStartMode::sampleGrid) :meterScope(scope),queuedStartMode(startMode){}
    ~LoopBank();
    LoopBank(const LoopBank&) = delete;
    LoopBank& operator=(const LoopBank&) = delete;
    void prepare(std::uint32_t frames = defaultFrames, std::uint32_t fadeFrames = 240, double sampleRate = 48000);
    bool finalizationPending() const noexcept { return jobState.load(std::memory_order_acquire) != 0; }
    // Native drone solo and loop-solo interaction (reference
    // DroneSynth.toggleSolo / SoloManager): activating a drone solo stops loop
    // solo and silences every loop; active loop solo silences every drone.
    void clearSolo() noexcept { soloTrack = -1; }
    bool soloActive() const noexcept { return soloTrack >= 0; }
    void setDroneSolo(bool active) noexcept { droneSolo = active; }
    bool apply(LoopAction, std::uint32_t track, float value = 0) noexcept;
    bool setEqualizer(std::uint32_t,const EqSettings&,std::uint32_t mask,std::uint32_t request,
                      std::uint64_t clearEpoch,bool checkEpoch=true) noexcept;
    bool setCompressor(std::uint32_t,const CompressorSettings&,std::uint32_t mask,std::uint32_t request,
                       std::uint64_t clearEpoch,bool checkEpoch=true,bool smooth=true) noexcept;
    bool setSignalChain(std::uint32_t,const SignalChain&,std::uint32_t request,
                        std::uint64_t clearEpoch,bool checkEpoch=true) noexcept;
    // Validate the complete merged result before changing any state or targets.
    bool setDrives(std::uint32_t,const DriveBank&,std::uint32_t request,std::uint64_t clearEpoch,bool checkEpoch=true,std::uint32_t mask=allDriveFields) noexcept;
    // Internal audio-owner D integration; product bridge/CLI/state remain gated.
    bool requestDelay(unsigned,const DelaySettings&,std::uint64_t clearEpoch,std::uint64_t revision,std::uint32_t request) noexcept;
    bool setDelay(unsigned,const DelaySettings&,std::uint64_t clearEpoch,std::uint64_t revision,std::uint32_t request,bool midi=false) noexcept;
    void cancelDelay(unsigned) noexcept;
    DelayStorage::View delayStorageView(unsigned id) const noexcept {return delayStorage->view(id);}
    // Internal audio-owner B integration; product bridge/CLI/state/MIDI remain gated.
    bool requestReverb(unsigned,const ReverbSettings&,std::uint64_t clearEpoch,std::uint64_t revision,std::uint32_t request,std::uint32_t seed=0) noexcept;
    bool setReverb(unsigned,const ReverbSettings&,std::uint64_t clearEpoch,std::uint64_t revision,std::uint32_t request,bool midi=false) noexcept;
    void cancelReverb(unsigned) noexcept;
    // K is live/scalar: no prepared replacement is needed. The audio owner
    // validates epoch/request, applies the full settings atomically and bumps
    // the per-track revision.
    bool setDusk(unsigned,const DuskSettings&,std::uint32_t request,std::uint64_t clearEpoch=0,bool checkEpoch=true,bool midi=false,std::uint16_t mask=0x1ff) noexcept;
    void resetDusk(unsigned) noexcept;
    const Dusk* duskOwner(unsigned id) const noexcept {return id<trackCount?&(*dusks)[id]:nullptr;}
    bool setZigZ(unsigned,const ZigZSettings&,std::uint32_t request,std::uint64_t clearEpoch=0,bool checkEpoch=true,bool midi=false,std::uint16_t mask=0xf) noexcept;
    void resetZigZ(unsigned) noexcept;
    const ZigZ* zigZOwner(unsigned id) const noexcept {return id<trackCount?&(*zigzs)[id]:nullptr;}
    bool setGriz(unsigned,const GrizSettings&,std::uint32_t request,std::uint64_t clearEpoch=0,bool checkEpoch=true,bool midi=false,std::uint16_t mask=0x3ff) noexcept;
    void resetGriz(unsigned) noexcept;
    const Griz* grizOwner(unsigned id) const noexcept {return id<trackCount?&(*grizs)[id]:nullptr;}
    // AFX D1: file-defined effects. One bounded registry of compiled native
    // kernels installed all-or-nothing from an audio-owned snapshot. The letter
    // is routing (any free A..Z); identity and descriptors never reach audio.
    // `setAfxRegistry` validates the whole snapshot first and never applies a
    // prefix. It is called by the audio owner or a stopped prepare, never by IPC.
    bool setAfxRegistry(const afx::RegistrySnapshot&) noexcept;
    // Scheduled control edit: retarget one installed effect's kernel at the
    // exact sample the Engine scheduler accepted. Identity is the letter plus
    // the prepared instance, so an edit aimed at a replaced effect is refused.
    // `track` selects one loop track or `afx::allTracks` for the documented
    // legacy unscoped edit; per-track state is independent either way.
    afx::ValueApply setAfxDspValues(unsigned track,char letter,std::uint32_t instance,
                                    const std::array<float,afx::parameterCapacity>& values,
                                    bool enabled) noexcept;
    std::uint64_t afxEpochValue(unsigned track) const noexcept {
        return track<trackCount?tracks[track].afxEpoch:0;
    }
    std::uint32_t afxLetterMaskValue() const noexcept {return afxLetterMask.load(std::memory_order_acquire);}
    std::uint64_t afxRevisionValue() const noexcept {return afxRevision;}
    std::uint64_t afxValueRevisionValue() const noexcept {return afxValueRevision;}
    struct AfxInspection {
        std::uint64_t revision=0,valueRevision=0;std::uint8_t count=0;std::uint32_t letterMask=0;
        std::array<afx::AudioEffect,afx::effectCapacity> effects{};
    };
    AfxInspection inspectAfx() const noexcept {return {afxRevision,afxValueRevision,afxCount,afxLetterMaskValue(),afxEffects};}
    ReverbStorage::View reverbStorageView(unsigned id) const noexcept {return reverbStorage->view(id);}
    // All-or-nothing coordinated B restore across all twenty tracks. Product
    // state/GUI/CLI remain gated; this is the internal transaction used by them.
    using ReverbBank=ReverbStorage::Bank;
    using ReverbEpochs=std::array<std::uint64_t,trackCount>;
    enum class ReverbBankStatus {none,pending,ready,failed,cancelled};
    struct ReverbBankResult {std::uint32_t request=0;std::uint64_t transaction=0;ReverbBankStatus status=ReverbBankStatus::none;};
    bool requestReverbBank(const ReverbBank&,const ReverbEpochs&,const ReverbEpochs&,std::uint32_t request,std::uint64_t transaction) noexcept;
    void cancelReverbBank(unsigned track=trackCount) noexcept;
    ReverbBankResult reverbBankResult() const noexcept {return bankReverbResult;}
    using DelayBank=DelayStorage::Bank;
    using DelayEpochs=std::array<std::uint64_t,trackCount>;
    enum class DelayBankStatus {none,pending,ready,failed,cancelled};
    struct DelayBankResult {std::uint32_t request=0;std::uint64_t transaction=0;DelayBankStatus status=DelayBankStatus::none;};
    bool requestDelayBank(const DelayBank&,const DelayEpochs&,const DelayEpochs&,std::uint32_t request,std::uint64_t transaction) noexcept;
    void cancelDelayBank(unsigned track=trackCount) noexcept;
    DelayBankResult delayBankResult() const noexcept {return bankDelayResult;}
    void resetDrives(unsigned)noexcept;
    using DriveBanks=std::array<DriveBank,trackCount>;
    static DriveBanks defaultDriveBanks()noexcept{DriveBanks b;for(auto& v:b)v=defaultDriveBank();return b;}
    // Internal storage/render admission. Product A and its GUI/CLI/state/MIDI
    // remain disabled until product-level connected acceptance.
    bool requestArpStorage(unsigned id,const ArpModValues&,std::uint32_t seed,std::uint64_t clearEpoch,
                           bool activate=false,std::uint64_t settingsRevision=0,std::uint32_t request=0,ArpVoicing=ArpVoicing::original) noexcept;
    void cancelArpStorage(unsigned id) noexcept {if(id<trackCount){cancelArpBank(id);arpStorage->cancel(id);pendingArpSettings[id]={};}}
    bool setArp(unsigned id,const ArpRenderSettings&,std::uint32_t mask,std::uint32_t request,
                std::uint64_t clearEpoch,std::uint64_t settingsRevision,bool preset=false) noexcept;
    using ArpBank=ArpDelayStorage::Bank;
    using ArpEpochs=std::array<std::uint64_t,trackCount>;
    struct EffectsBank {
        std::array<EqSettings,trackCount> equalizers{};
        std::array<CompressorSettings,trackCount> compressors{};
        std::array<SignalChain,trackCount> chains{};
        DriveBanks drives=defaultDriveBanks();
        DelayStorage::Bank delays{};
        ArpEpochs delayRevisions{};
        bool restoreDelays=false; // Opt-in; historical Arp-only/effects callers retain D.
        ReverbBank reverbs{};
        ArpEpochs reverbRevisions{};
        bool restoreReverbs=false; // Opt-in; historical/Delay callers retain separate B.
        std::array<DuskSettings,trackCount> dusks{};
        ArpEpochs duskRevisions{};
        bool restoreDusks=false;
        std::array<ZigZSettings,trackCount> zigZs{};
        ArpEpochs zigZRevisions{};
        bool restoreZigZs=false;
        std::array<GrizSettings,trackCount> grizs{};
        ArpEpochs grizRevisions{};
        bool restoreGrizs=false;
        LoopTrackMask restoreMask=allLoopTracks;
        ArpEpochs scalarSerials{};
        bool scalarFence=false;
        // D2b31-1: staged project chains may name letters installed by the same
        // atomic commit. Zero keeps the historical live-registry alphabet.
        std::uint32_t chainLetters=0;
        bool operator==(const EffectsBank&) const noexcept=default;
    };
    bool validEffectsBank(const EffectsBank&,LoopTrackMask mask=allLoopTracks) noexcept;
    enum class ArpBankStatus {none,pending,ready,failed,cancelled};
    struct ArpBankResult {std::uint32_t request=0;ArpBankStatus status=ArpBankStatus::none;};
    bool requestArpBank(const ArpBank&,const ArpEpochs& clearEpochs,const ArpEpochs& revisions,std::uint32_t request,const EffectsBank* effects=nullptr,LoopTrackMask tracks=allLoopTracks,bool deferCommit=false) noexcept;
    // D2b31-1 deferred project bank. Audio owner only; the bank was admitted by
    // requestArpBank(deferCommit=true) and must still match the request identity.
    // Nothing audible changes before commitDeferredProjectBank.
    bool projectBankReady(std::uint32_t request) const noexcept;
    bool prepareDeferredProjectBank(std::uint32_t request) noexcept;
    bool commitDeferredProjectBank(std::uint32_t request) noexcept;
    void cancelDeferredProjectBank() noexcept;
    // Sole commit of an already-prepared coordinated Arp/effects bank. The
    // non-deferred path is the ordinary pollArps commit; the deferred path is
    // entered from the one project install boundary.
    bool commitPreparedArpBank(std::uint32_t request) noexcept;
    std::uint64_t fxSerial(unsigned id) const noexcept {return id<trackCount?fxSerials[id]:UINT64_MAX;}
    bool fullPresetReady(unsigned id) const noexcept {return id<trackCount&&!pendingArpBank.active&&arpStorage->readyForTrack(id)&&delayStorage->readyForTrack(id)&&reverbStorage->readyForTrack(id);}
    std::uint64_t noteFxIntent(unsigned id) noexcept {return id<trackCount?++fxSerials[id]:0;} // Audio-only accepted queued control.
    bool applyArpTempoBank(const ArpBank&,const ArpEpochs&,const ArpEpochs&,std::uint32_t request) noexcept;
    void cancelArpBank(unsigned track=trackCount) noexcept;
    ArpBankResult arpBankResult() const noexcept {return bankArpResult;}
    ArpDelayStorage::View arpStorageView(unsigned id) const noexcept {return arpStorage->view(id);}
    ArpDelayGraph* preparedArp(unsigned id) noexcept {return arpStorage->graph(id);} // audio-local borrow
    bool setStartDelay(std::uint32_t track,double value) noexcept;
    bool clearMergedSource(std::uint32_t track,double serial) noexcept;
    // Optional EXP ALL loop stem taps: dry is the pre-FX loop source bus and
    // wet is post-FX, both before fader/pan/mute/solo and queued gain gating.
    // Taps are written only for tracks selected by `stemMask`; buffers are
    // caller-owned prepared storage on the audio path.
    Stereo tick(Stereo input, bool nonRealtime = false,
                float* stemDryLeft = nullptr, float* stemDryRight = nullptr,
                float* stemWetLeft = nullptr, float* stemWetRight = nullptr,
                LoopTrackMask stemMask = 0,
                std::uint32_t captureLatencyFrames = 0) noexcept;
    // Offline render owner only: never call on a live audio callback.
    void completeOfflineEdits() noexcept;
    static constexpr unsigned waveformWidth=720;
    bool copyWaveform(std::uint32_t,std::uint64_t,std::array<float,waveformWidth>&) const noexcept;
    // Audio pins one immutable clip; worker encodes it; message thread takes bytes.
    // One outstanding request, including failures, until popExport consumes it.
    bool requestExport(std::uint32_t track,std::uint64_t waveformId,bool floatPcm=false,
                       WavEncoding encoding=WavEncoding::pcm16) noexcept;
    bool popExport(WavExport&) noexcept;
    // Bounded immutable spectral-freeze region capture. Audio validates the
    // exact clip/clear identity and pins one clip lease; the worker copies the
    // requested stereo frames off audio and releases that lease.
    enum class FreezeRegionStatus : std::uint8_t {
        none=0,accepted,stale,empty,busy,outOfMemory,cancelled,invalid };
    struct FreezeRegionResult {
        std::uint32_t requestId=0,generation=0,track=0,frames=0;
        std::uint64_t waveformId=0,clearEpoch=0,regionStart=0;
        std::uint8_t sourceChannels=2;
        FreezeRegionStatus status=FreezeRegionStatus::none;
        std::vector<float> left,right;
    };
    bool requestFreezeRegion(std::uint32_t requestId,std::uint32_t generation,
                             std::uint32_t track,std::uint64_t waveformId,
                             std::uint64_t clearEpoch,std::uint64_t regionStart,
                             std::uint32_t frames) noexcept;
    bool popFreezeRegion(FreezeRegionResult&) noexcept;
    // D2b20 bounded WAV adoption. The message-owned preparation worker decodes
    // and allocates the complete immutable clip; audio admits only while the
    // target's pinned clear epoch and admitted generation/rate are current and
    // the track is genuinely empty. The worker assigns the waveform identity
    // and registers ownership before audio installs the clip.
    enum class LoadStatus : std::uint8_t {accepted,stale,busy,nonempty,outOfMemory,cancelled,invalid,failed};
    struct LoadResult {
        std::uint32_t requestId=0,generation=0,track=0,length=0;
        std::uint64_t clearEpoch=0,waveformId=0;
        std::uint8_t sourceChannels=2;
        LoadStatus status=LoadStatus::failed;
    };
    bool popLoadResult(LoadResult&) noexcept;
    // D2b27 persistence S0: one coherent snapshot of every stored loop clip and
    // its audio-owned metadata. A caller pins its expected generation, sample
    // rate, and per-track clear/waveform identities. A single audio boundary
    // validates every identity, rejects any capture/finalization/pending source
    // ownership, then pins every stored clip lease before copying fixed metadata.
    // The worker copies exact PCM into owned buffers outside the callback and
    // releases the leases; no raw clip pointer is published. At most one request
    // and result is outstanding; admission is refused while three unreclaimed
    // rejections are still owned, so recovery cannot drop a request or overflow
    // the worker disposal queue. Prepare/destruction cancel/release everything.
    struct ProjectSnapshotPin {
        std::uint64_t clearEpoch=0;
        std::uint64_t waveformId=0; // Zero for an empty track.
    };
    enum class ProjectSnapshotStatus : std::uint8_t {
        accepted,busy,stale,cancelled,outOfMemory,failed
    };
    struct ProjectSnapshotTrack {
        std::uint32_t id=0,length=0;
        std::uint8_t sourceChannels=2;
        LoopState state=LoopState::empty; // Diagnostic only; never a saved transport state.
        std::uint64_t clearEpoch=0,waveformId=0,sourceRevision=0,afxEpoch=0;
        // Exact audio-owned revision fence for every persisted per-loop FX/control
        // cache. The message owner compares these with the view it pinned before
        // requesting the snapshot, so an archive cannot silently combine
        // pre-change state with post-change audio (or the reverse).
        std::uint64_t fxSerial=0,arpRevision=0,delayRevision=0,reverbRevision=0;
        std::uint64_t duskRevision=0,zigZRevision=0,grizRevision=0;
        std::uint32_t eqRequest=0,compressorRequest=0,driveRequest=0,chainRequest=0;
        std::uint32_t arpRequest=0,delayRequest=0,reverbRequest=0;
        std::uint32_t duskRequest=0,zigZRequest=0,grizRequest=0;
        float volume=1,feedback=0.8f,pan=5,playbackRate=1;
        double startDelay=0,originalBpm=0;
        bool present=false,muted=false,reverse=false,dynamicRecorded=false;
    };
    struct ProjectSnapshotResult {
        std::uint32_t requestId=0,generation=0;
        ProjectSnapshotStatus status=ProjectSnapshotStatus::failed;
        std::uint64_t frame=0;
        double sampleRate=0;
        std::array<ProjectSnapshotTrack,trackCount> tracks{};
        std::array<std::vector<float>,trackCount> left,right;
    };
    bool requestProjectSnapshot(std::uint32_t requestId,std::uint32_t generation,double sampleRate,
                                const std::array<ProjectSnapshotPin,trackCount>& pins) noexcept;
    bool popProjectSnapshot(ProjectSnapshotResult&) noexcept;
    // Ask the in-flight snapshot to terminate without discarding a result that a
    // consumer has not popped yet. Service/prepare use the discarding form below.
    void requestProjectSnapshotCancellation() noexcept {
        projectSnapshotCancel.store(true,std::memory_order_release);
    }
    void cancelProjectSnapshot() noexcept;
    // True only when no request is pending, capturing or waiting to be consumed.
    bool projectSnapshotIdle() const noexcept {
        return projectSnapshotState.load(std::memory_order_acquire)==0;
    }
    // Test-only view of the ready-but-unconsumed terminal result.
    bool projectSnapshotReadyForTest() const noexcept {
        return projectSnapshotState.load(std::memory_order_acquire)==3;
    }
    // Test-only accounting: every request allocation retained between admission
    // and reclamation. The admission bound below keeps a disposal slot free.
    unsigned projectSnapshotOutstandingForTest() const noexcept {
        return projectSnapshotOutstanding.load(std::memory_order_acquire);
    }
    // D2b30 persistence S2b: bounded all-loop install into an entirely empty,
    // idle session. The message owner supplies already-prepared exact PCM and
    // validated loop metadata for the stable IDs plus the pinned generation,
    // rate, cancellation revision and current empty-session identities. Worker
    // preparation builds and registers every immutable clip and waveform peak or
    // none; one audio boundary revalidates the pins and installs every clip and
    // persisted loop control together. It never replaces nonempty audio and does
    // not expose APVTS/FX/names or claim full project restoration. At most one
    // active request/result is exposed; terminal request storage is bounded
    // separately until the worker reclaims it, and terminal results carry the
    // exact request/generation identity.
    // The default policy preserves the historical empty-session contract. The
    // opt-in replacement policy replaces an entirely idle empty/stopped session
    // and retires its current/history/transient clip leases at the same audio
    // boundary; it never stops or clears a playing/scheduled session for us.
    enum class ProjectOpenPolicy : std::uint8_t {emptySession,replaceStopped};
    struct ProjectOpenPin {
        std::uint64_t clearEpoch=0;
        std::uint64_t waveformId=0; // Must be zero for emptySession; 0 for an empty replacement track.
        // Replacement pins the admitted stored take and both history stacks. The
        // stacks are LIFO, so count plus current identity fixes their contents.
        std::uint32_t undoCount=0,redoCount=0;
    };
    enum class ProjectOpenStatus : std::uint8_t {
        accepted,busy,stale,cancelled,nonempty,outOfMemory,invalid,failed
    };
    struct ProjectOpenTrack {
        bool present=false;
        std::uint32_t length=0;
        std::uint8_t sourceChannels=2;
        std::vector<float> left,right;
        float volume=1,feedback=0.8f,pan=5,playbackRate=1;
        double startDelay=0,originalBpm=0;
        bool muted=false,reverse=false,dynamicRecorded=false;
    };
    // D2b31-1: a deferred effects/Arp bank is prepared by the existing bounded
    // owners before this install is admitted. The audio boundary commits that
    // already-prepared bank together with the clip/control install; no live state
    // is touched while preparation is still in flight.
    struct ProjectOpenEffects {
        std::uint32_t bankRequest=0;
        afx::RegistrySnapshot afx{};
        bool commitAfx=false;
        // D2b31-2: the saved MIDI intent is validated before admission and
        // committed by this non-failing callback inside the same audio boundary
        // that installs the clips/FX. It returns the exact revision and learn
        // token the message owner adopts without queueing another config.
        void (*commitMidi)(void*,std::uint32_t&,std::uint32_t&) noexcept=nullptr;
        void* midiContext=nullptr;
        std::uint32_t midiRevision=0,midiLearnToken=0;
        // Prevalidated legacy mixer state joins the same non-failing install
        // boundary; it has no revision receipt because the message owner adopts
        // the same staged values without queueing another configuration.
        void (*commitMixer)(void*) noexcept=nullptr;
        void* mixerContext=nullptr;
    };
    struct ProjectOpenResult {
        std::uint32_t requestId=0,generation=0;
        ProjectOpenStatus status=ProjectOpenStatus::failed;
        std::uint64_t frame=0;
        double sampleRate=0;
        std::array<std::uint64_t,trackCount> clearEpochs{},waveformIds{};
        // Immutable audio-owned identities of the settings adopted in the same
        // boundary. The message owner uses these for its non-submitting
        // AFX/Arp/Delay/Reverb adoption instead of inventing revisions.
        ArpEpochs arpRevisions{},delayRevisions{},reverbRevisions{};
        ArpEpochs duskRevisions{},zigZRevisions{},grizRevisions{};
        std::array<std::uint64_t,trackCount> fxSerials{};
        std::uint32_t effectsRequest=0;
        bool effectsCommitted=false,afxCommitted=false;
        std::uint64_t afxRevision=0;
        std::uint32_t afxLetterMask=0;
        // D2b31-2: exact MIDI identity committed by the same install, or zero
        // when the request carried no MIDI intent. The message owner adopts it
        // without an ordinary queue push.
        std::uint32_t midiRevision=0,midiLearnToken=0;
    };
    bool requestProjectOpen(std::uint32_t requestId,std::uint32_t generation,double sampleRate,
                            std::uint64_t cancellation,
                            const std::array<ProjectOpenPin,trackCount>& pins,
                            std::array<ProjectOpenTrack,trackCount>&& projectTracks,
                            const ProjectOpenEffects* effects=nullptr,
                            ProjectOpenPolicy policy=ProjectOpenPolicy::emptySession,
                            std::uint64_t editRevision=0,bool editFence=false) noexcept;
    bool popProjectOpen(ProjectOpenResult&) noexcept;
    // Message-owned edit revision. The audio install compares the admitted value
    // at the transaction boundary, so an accepted rename/parameter/MIDI/FX/loop
    // edit during preparation or between submission and install rejects the
    // replacement instead of silently overwriting that edit. Lock-free; only a
    // monotonic counter crosses threads.
    void noteProjectOpenEdit() noexcept {
        projectOpenEditRevision.fetch_add(1,std::memory_order_acq_rel);
    }
    std::uint64_t projectOpenEditRevisionValue() const noexcept {
        return projectOpenEditRevision.load(std::memory_order_acquire);
    }
    void requestProjectOpenCancellation() noexcept {
        projectOpenCancel.store(true,std::memory_order_release);
    }
    void cancelProjectOpen() noexcept;
    bool projectOpenIdle() const noexcept {
        return projectOpenState.load(std::memory_order_acquire)==0;
    }
    bool projectOpenReadyForTest() const noexcept {
        return projectOpenState.load(std::memory_order_acquire)==4;
    }
    unsigned projectOpenOutstandingForTest() const noexcept {
        return projectOpenOutstanding.load(std::memory_order_acquire);
    }
    // Audio-owned install boundary. Ordinary commands admitted before an install
    // carry the previous value and can never mutate the newly opened project.
    std::uint64_t projectOpenEpochValue() const noexcept {
        return projectOpenEpoch.load(std::memory_order_acquire);
    }
    // Deterministic worker-prepare failure seams. `track` is the stable 0..19 ID;
    // an out-of-range value leaves both seams clear.
    void failNextProjectOpenAllocationForTest(unsigned track) noexcept {
        projectOpenAllocationFailure.store(track<trackCount?track+1:0,std::memory_order_release);
    }
    void failNextProjectOpenRegistrationForTest(unsigned track) noexcept {
        projectOpenRegistrationFailure.store(track<trackCount?track+1:0,std::memory_order_release);
    }
    // Deterministic seam for the replacement boundary's bounded retirement
    // capacity check. A rejected replacement must leave the old session intact.
    void failNextProjectOpenRetirementForTest() noexcept {
        projectOpenRetirementFailure.store(true,std::memory_order_release);
    }
    // Direct-core tests need a non-zero adopted audio generation without an
    // Engine wrapper. Product callers never use this; Engine owns the real value.
    void setAudioGenerationForTest(std::uint32_t value) noexcept {
        audioGeneration.store(value,std::memory_order_release);
    }
    // Monotonic WAV-load cancellation barrier. Audio publishes a revision on
    // STOP ALL / MIDI panic / reconfigure; admission pins it and every load
    // handoff compares against the pinned value.
    std::uint64_t loadCancellationValue() const noexcept {return loadCancellation.load(std::memory_order_acquire);}
    void cancelLoads() noexcept {loadCancellation.fetch_add(1,std::memory_order_release);}
    // Deterministic worker-registration allocation failure. Worker thread only;
    // the next accepted load registration throws before taking clip ownership.
    void failNextLoadRegistrationForTest() noexcept {loadRegistrationFailure.store(true,std::memory_order_release);}
    void beginBlock() noexcept;
    void setAutoPlay(bool enabled) noexcept { autoPlay = enabled; }
    std::array<LoopView, trackCount> view() const noexcept;
    // Test-only reproducer switch for the live pre-compressor handoff. Product
    // default is enabled; the native before/after regression disables it.
    void setCompressorHandoffForTest(bool enabled) noexcept {compressorHandoffForTest=enabled;}
    // Audio owner only, at a callback boundary. Never read this storage from IPC.
    bool copyMeterWindow(std::uint32_t id,std::span<float,MeterWindow::size> output) const noexcept {
        if(id>=trackCount)return false;
        (*meterWindows)[id].copy(output);return true;
    }
    // Explicit audio-owner notification. Increasing tickets prevent repeats
    // from erasing healthy history; source revisions never choose this identity.
    bool startMeterGraph(std::uint32_t id,std::uint32_t ticket) noexcept {
        if(id>=trackCount||!ticket||ticket<=meterGraphHighWater[id]||!tracks[id].clip)return false;
        meterGraphHighWater[id]=meterGraphTickets[id]=ticket;meterGraphFrames[id]=frame;
        meterImmediateTickets[id]=0; // A raw component reset does not prove a playback graph.
        meterPanicKnown[id]=false;
        meterQueuedIds[id]=meterQueuedBufferIds[id]=0;
        (*meterWindows)[id].reset();
        meterGraphEvents->publish(MeterGraphEventKind::started,id,ticket,frame,tracks[id].clearEpoch);return true;
    }
    // Audio-owned validation for a queued message callback. This only resets a
    // raw window; it neither creates a message analyser nor starts audio early.
    // A successfully enqueued request is not an acceptance receipt.
    bool startQueuedMeterWindow(std::uint32_t id,std::uint32_t ticket,std::uint64_t queueId,std::uint64_t bufferId) noexcept {
        if(meterScope!=MeterEventScope::acceptedPlayback||id>=trackCount||!ticket||!queueId||!bufferId
            ||ticket<=meterGraphHighWater[id]||queueId!=meterQueuedIds[id]||queueId==meterQueuedWindowIds[id]
            ||!tracks[id].clip||meterQueuedBufferIds[id]!=bufferId
            ||(!waitingQueuedSource(tracks[id])&&tracks[id].info.state!=LoopState::playing
                &&!(tracks[id].info.state==LoopState::finalizing&&job.normalize&&job.track==id&&tracks[id].finalPlay)))return false;
        meterQueuedWindowIds[id]=queueId;
        meterGraphHighWater[id]=meterGraphTickets[id]=ticket;meterGraphFrames[id]=frame;
        meterImmediateTickets[id]=0;meterPanicKnown[id]=false;
        (*meterWindows)[id].reset();
        meterGraphEvents->publish(MeterGraphEventKind::started,id,ticket,frame,tracks[id].clearEpoch,bufferId,0,queueId);
        return true;
    }
    void reportQueuedMeterWindow(bool accepted,std::uint32_t id,std::uint32_t ticket,std::uint64_t queueId,std::uint64_t bufferId) noexcept {
        if(id<trackCount)meterGraphEvents->publish(accepted?MeterGraphEventKind::queuedWindowAccepted:MeterGraphEventKind::queuedWindowRejected,id,ticket,frame,tracks[id].clearEpoch,bufferId,0,queueId);
    }
    // A pre-birth MULT worker owns one bounded deferred graph request. The
    // request stays pending until PCM commits; cancellation is revalidated then.
    void submitQueuedMeterGraph(std::uint32_t id,std::uint32_t ticket,std::uint64_t queueId,std::uint64_t bufferId,std::uint32_t generation) noexcept;
    bool startQueuedMeterGraph(std::uint32_t id,std::uint32_t ticket,std::uint64_t queueId,std::uint64_t bufferId) noexcept {
        if(id<trackCount&&tracks[id].info.state==LoopState::finalizing&&tracks[id].multiplyQueued)return false;
        if(!startQueuedMeterWindow(id,ticket,queueId,bufferId))return false;
        // This explicit callback origin, unlike a raw reset, owns later stops.
        meterImmediateTickets[id]=ticket;meterPanicKnown[id]=true;meterQueuedIds[id]=meterQueuedBufferIds[id]=0;
        tracks[id].queuedSourceTicket=ticket;
        if(queuedStartMode==QueuedStartMode::messageCallback&&ticket<=retiredSourceTickets[id])cutQueuedSource(tracks[id]);
        else admitQueuedSource(tracks[id]);
        return true;
    }
    void retireQueuedSourceThrough(unsigned id,std::uint32_t ticket) noexcept {
        if(queuedStartMode!=QueuedStartMode::messageCallback||id>=trackCount||!ticket)return;
        retiredSourceTickets[id]=std::max(retiredSourceTickets[id],ticket);
        auto& track=tracks[id];
        if(track.queuedSourceTicket&&track.queuedSourceTicket<=retiredSourceTickets[id])cutQueuedSource(track);
    }
    void reportQueuedMeterGraph(bool accepted,std::uint32_t id,std::uint32_t ticket,std::uint64_t queueId,std::uint64_t bufferId) noexcept {
        if(id<trackCount)meterGraphEvents->publish(accepted?MeterGraphEventKind::queuedGraphAccepted:MeterGraphEventKind::queuedGraphRejected,id,ticket,frame,tracks[id].clearEpoch,bufferId,0,queueId);
    }
    // Prepare barrier/audio producer; message owner consumes the same stream.
    void resetMeterGraphEvents(std::uint32_t generation) noexcept {
        meterGraphEvents->reset(generation);
        for(unsigned id=0;id<trackCount;++id)publishMeterBuffer(id); // Explicit retained-clip prepare handoff.
    }
    bool popMeterGraphEvent(MeterGraphEvent& event,std::uint32_t generation) noexcept {return meterGraphEvents->pop(event,generation);}
    bool popMeterGraphEvent(MeterGraphEvent& event,std::uint32_t generation,unsigned& budget) noexcept {return meterGraphEvents->pop(event,generation,budget);}
    bool meterGraphEventsCurrent(std::uint32_t generation) const noexcept {return meterGraphEvents->current(generation);}
    bool meterGraphCurrent(std::uint32_t generation,unsigned id,std::uint32_t ticket) const noexcept {return meterGraphEvents->owns(generation,id,ticket);}
    std::uint32_t meterGraphTicket(unsigned id) const noexcept {return id<trackCount?meterGraphTickets[id]:0;}
    std::uint64_t meterGraphFrame(unsigned id) const noexcept {return id<trackCount?meterGraphFrames[id]:0;}
    LoopView trackView(std::uint32_t id) const noexcept {if(id>=trackCount)return {};auto v=tracks[id].info;v.fxScalarSerial=fxSerials[id];v.clearEpoch=tracks[id].clearEpoch;v.sourceRevision=tracks[id].sourceRevision;v.afxEpoch=tracks[id].afxEpoch;v.waveformId=tracks[id].clip?tracks[id].clip->waveformId:0;v.sourceChannels=tracks[id].clip?tracks[id].clip->sourceChannels:2;v.delayTransitioning=delayStorage->view(id).transitioning;v.reverbTransitioning=reverbStorage->view(id).transitioning;return v;}
    std::uint32_t capacity() const noexcept { return totalBlocks * blockFrames; }
    std::uint32_t available() const noexcept;
    int nextUndo() const noexcept { return undoSize?undoOrder[undoSize-1]:-1; }
    int nextRedo() const noexcept { return redoSize?redoOrder[redoSize-1]:-1; }
    bool exhausted() const noexcept { return poolFull; }
    void configureSync(SyncSettings settings) noexcept;
    void resetEqualizers() noexcept;
    void resetTimeline() noexcept { resetArps(0);resetEqualizers();deferredMultiplyGraph={};meterCallbackClock={};retiredSourceTickets.fill(0);for(auto& window:*meterWindows)window.reset();meterGraphTickets.fill(0);meterGraphHighWater.fill(0);meterImmediateTickets.fill(0);meterPanicKnown.fill(false);meterQueuedIds.fill(0);meterQueuedBufferIds.fill(0);meterQueuedWindowIds.fill(0);meterQueueHighWater=0;meterGraphFrames.fill(0);frame=0;sync.reset(rate);resetDelays();resetReverbs();while(phaseRead!=phaseWrite){retire(phaseEvents[phaseRead].reverseClip);retire(phaseEvents[phaseRead].forwardClip);phaseRead=(phaseRead+1)%phaseCapacity;}phaseRead=phaseWrite=0;for(auto& track:tracks){clearRetained(track);resetMeter(track);track.queuedSourceTicket=0;track.queuedGainAt=0;++track.phaseEpoch;++track.sourceRevision;track.info.phaseApplyFrame=0;} }
    SyncView syncView() const noexcept {return sync.view(frame);}
    void setMeterCallbackClock(const CallbackClockStamp& callback) noexcept {meterCallbackClock=callback;}
    double armedStartSeconds(std::uint32_t id) const noexcept {return id<trackCount&&tracks[id].info.state==LoopState::armed?tracks[id].recordStartSeconds:-1;}
private:
    const MeterEventScope meterScope;
    const QueuedStartMode queuedStartMode;
    CallbackClockStamp meterCallbackClock{}; // Audio owner, supplied once before dispatch in this callback.
    void publishMeterBuffer(unsigned id,bool preserveQueue=false) noexcept {
        if(meterScope!=MeterEventScope::rawWindows&&tracks[id].clip)
            meterGraphEvents->publish(MeterGraphEventKind::bufferInstalled,id,0,frame,tracks[id].clearEpoch,tracks[id].clip->waveformId,0,preserveQueue?meterQueuedIds[id]:0);
    }
    // Only successful immediate Loop.play origins call this. A raw-window reset,
    // buffer install, healthy retrigger or queued grid transition is not a birth.
    void publishImmediateMeterPlay(unsigned id) noexcept {
        tracks[id].queuedSourceTicket=0;
        if(meterScope!=MeterEventScope::acceptedPlayback)return;
        if(meterGraphHighWater[id]==std::numeric_limits<std::uint32_t>::max()){meterGraphEvents->invalidate();return;}
        const auto ticket=++meterGraphHighWater[id];
        meterImmediateTickets[id]=ticket;
        meterPanicKnown[id]=true;
        meterQueuedIds[id]=meterQueuedBufferIds[id]=0;
        meterGraphTickets[id]=ticket;meterGraphFrames[id]=frame;(*meterWindows)[id].reset();
        meterGraphEvents->publish(MeterGraphEventKind::immediatePlay,id,ticket,frame,tracks[id].clearEpoch,tracks[id].clip->waveformId);
    }
    // Explicit immediate stop requests only. Retain the originating ticket after
    // audio stops so repeated taps can replace a still-pending message timer.
    // A detached message owner accepts later taps as no-ops, never new teardown.
    void publishImmediateMeterStop(unsigned id) noexcept {
        publishMeterStop(id,MeterGraphEventKind::immediateStop,0);
    }
    void publishMeterStop(unsigned id,MeterGraphEventKind kind,double lead) noexcept {
        if(meterScope!=MeterEventScope::acceptedPlayback||!tracks[id].clip||!meterImmediateTickets[id]
            ||meterImmediateTickets[id]!=meterGraphTickets[id])return;
        // Native worker/finalizing state cannot decide whether the JS-style
        // graph remains attached. Its explicit origin and message owner do.
        meterGraphEvents->publish(kind,id,meterImmediateTickets[id],frame,tracks[id].clearEpoch,tracks[id].clip->waveformId,lead,0,0,meterCallbackClock);
    }
    void publishMeterPanic(unsigned id) noexcept {
        // A queued PLAY introduces an unmapped message-time graph transition.
        // Until its 100ms lead is mapped, never infer panic policy from the
        // audible queued/playing snapshot or revive its old immediate origin.
        if(meterPanicKnown[id])publishMeterStop(id,MeterGraphEventKind::stopAll,.015);
    }
    void publishMeterQueue(unsigned id,double delay) noexcept {
        if(meterScope!=MeterEventScope::acceptedPlayback)return;
        if(meterQueueHighWater==std::numeric_limits<std::uint64_t>::max()){meterGraphEvents->invalidate();return;}
        meterQueuedIds[id]=++meterQueueHighWater;
        meterQueuedBufferIds[id]=tracks[id].clip?tracks[id].clip->waveformId:0;
        publishMeterQueueFact(id,MeterGraphEventKind::queuedPlay,delay);
    }
    void publishMeterQueueEnd(unsigned id,MeterGraphEventKind kind) noexcept {
        if(meterScope!=MeterEventScope::acceptedPlayback||!meterQueuedIds[id])return;
        publishMeterQueueFact(id,kind);meterQueuedIds[id]=meterQueuedBufferIds[id]=0;
    }
    void publishMeterQueueFact(unsigned id,MeterGraphEventKind kind,double delay=0) noexcept {
        const auto ticket=meterImmediateTickets[id]==meterGraphTickets[id]?meterImmediateTickets[id]:0u;
        meterGraphEvents->publish(kind,id,ticket,frame,tracks[id].clearEpoch,tracks[id].clip?tracks[id].clip->waveformId:0,0,meterQueuedIds[id],delay,
            kind==MeterGraphEventKind::queuedPlay||kind==MeterGraphEventKind::queuedStop?meterCallbackClock:CallbackClockStamp{});
    }
    struct Clip {
        std::atomic<std::uint32_t> leases{1};
        std::array<std::vector<float>,2> channels;
        std::uint32_t length = 0;
        std::uint8_t sourceChannels = 2;
        std::uint64_t waveformId=0;
        std::array<float,waveformWidth> peaks{};
    };
    std::uint64_t nextWaveformId=1; // Worker-only, survives prepare after join.
    std::uint64_t nextMergeSerial=1; // Audio-only, survives prepare.
    struct SourceMetadata {double startDelay=0;bool reverse=false;double rate=1,origin=0;bool master=false;};
    struct Track {
        LoopView info{};
        LoopMeter meter{}; // Audio-owned transient strip meter; fixed storage, never persisted.
        Clip* clip = nullptr; // Immutable samples; one audio lease plus any in-flight job lease.
        std::array<Clip*,5> undo{},redo{}; // Immutable history leases, matching the reference depth.
        Clip* reverseHold = nullptr; // Independent reversed source snapshot.
        Clip* forwardHold = nullptr; // Forward source buffer retained across a stored-buffer history swap.
        std::uint64_t storageVersion=1,forwardVersion=0; // Logical buffer identity; history clones can reuse immutable PCM.
        bool activeReverse = false;
        bool historyClock = false; // Stopping history/MULT change visual duration without replacing the source.
        bool queuedSourcePending = false; // Audio-owned source admission, independent of raw meter resets.
        double queuedSourcePhase=0,queuedStartFraction=0; // Fractional source time retained across inaudible rate edits.
        bool queuedSourceReverse=false; // Source controls captured at early graph birth, not at its grid.
        std::uint32_t queuedSourceTicket=0; // Explicit graph callback identity; raw window resets never replace it.
        std::uint64_t revision = 0, clearEpoch = 0, sourceRevision = 0;
        // Bumped only when the audible/recorded take is replaced or cleared.
        std::uint64_t afxEpoch = 0;
        std::uint32_t captureLength = 0, captureOffset = 0;
        // Hosted input/effect latency observed when this capture began. The
        // worker shifts the captured take left by this many frames so the
        // stored clip sits on the transport/grid timeline; callbacks never
        // allocate, and native zero-latency paths keep offset zero.
        std::uint32_t captureLatencyOffset = 0;
        bool captureLatencyInitialized = false;
        bool finalPlay = false, playWhileFinalizing = false;
        bool queuedStoredEdit = false; // NORM/MERGE/stopping MULT preserve owned deadlines while the worker runs.
        bool multiplyQueued = false; // Pre-birth doubling preserves the original PLAY receipt/grid until commit.
        bool multiplySource = false; // MULT retains the constructed source until its 5ms replacement.
        bool multiplyCaptureSource = false; // Input capture begun on a constructed, future grid-gated source.
        SyncMode recordMode=SyncMode::off;
        double recordBarFrames=0,recordOrigin=0,recordStartSeconds=0;
        std::uint32_t plannedFrames=0,recordPrefix=0;
        std::uint64_t startAt=0,endAt=0;
        std::uint64_t queuedGainAt=0; // Retained graph volume start while a replacement source runs early.
        std::array<std::uint16_t, maxBlocks> blocks{};
        std::uint32_t blockCount = 0, blendRemaining = 0, tailRemaining = 0;
        Stereo last{}, blendFrom{}, tail{};
        float gain = 1;
        double phase = 0, phaseRate = 1, sourceStartFrame = 0, sourceOffset = 0;
        std::uint64_t phaseEpoch = 0;
        float rate = 1, targetRate = 1, rateIncrement = 0;
        std::uint32_t rateRemaining = 0, panRemaining = 0;
        Stereo panGain{0.7071067811865475f, 0.7071067811865475f};
        Stereo panTarget = panGain, panIncrement{};
        float zigZRoute = 0; // Audio-owned smoothed crossfade from manual-pan to Z stereo route.
        // Full-preset/effects-bank install crossfade. A live bank swap otherwise
        // steps from the old chain to the new chain at one sample; the audio owner
        // fills these from the last audible output and tick() ramps into the new
        // chain over a bounded fade. Stopped installs never start it.
        Stereo lastOutput{}, presetFadeFrom{};
        std::uint32_t presetFadeRemaining = 0, presetFadeLength = 0;
        // If STOP/DEL cancels a moving C tap, retain only the last post-effect
        // output for the existing short stop fade. Never jump to the steady tap.
        Stereo stoppedOutputFrom{};
        std::uint32_t stoppedOutputRemaining=0,stoppedOutputLength=0;
        // A live full-preset chain change can remove a drive that sits before the
        // compressor. The compressor's 6 ms lookahead holds the old saturated
        // input for 288 samples, so dropping that drive at one sample produces a
        // delayed step. Keep the removed pre-compressor drive in the runtime chain
        // briefly and let its own 10 ms bypass ramp reach dry; the compressor input
        // then changes smoothly and dropping the dry drive is seamless. Audio-owned,
        // bounded and never persisted.
        std::uint8_t handoffDriveMask=0;
        // Original pre-compressor drive order, preserved for the bounded handoff so
        // a multi-drive removal is not silently reordered to the built-in T/O/F
        // order. Entries are drive indexes 0..2; only bits still in the mask tick.
        std::array<std::uint8_t,3> handoffDriveOrder{};
        std::uint8_t handoffDriveOrderCount=0;
        std::uint32_t handoffDriveRemaining=0;

    };
    struct Job {
        std::array<std::uint16_t,maxBlocks> blocks{};
        std::uint32_t blockCount = 0, length = 0, offset = 0, track = 0, baseLength = 0;
        std::uint64_t revision = 0, baseVersion = 0; // Storage generation the immutable base belonged to.
        Clip* base = nullptr;
        double feedback = 0.8;
        SyncMode recordMode=SyncMode::off;
        std::uint32_t outputFrames=0, captureLatency=0;
        bool edit = false, normalize = false, multiply = false, doubling = false;
        SourceMetadata multiplyMetadata{}; // Audio-owned command snapshot, immutable while the worker runs.
        bool merge = false, mergeNotify = false, sourceDynamic = false;
        Clip* mergeSource = nullptr;
        std::uint32_t sourceTrack = 20;
        std::uint64_t sourceClearEpoch = 0, sourceWaveform = 0;
        double sourceBpm = 0;
    };
    // A reversed source snapshots the raw PCM at construction; its event owns
    // one lease until activation/retention transfer or cancellation. History
    // freezes forward event buffer identity; NORM redirects only matching buffers.
    struct PhaseEvent {std::uint64_t frame=0,epoch=0;double phase=0;std::uint32_t track=0;bool reverse=false,retrigger=false;double sourceStartSeconds=0,sourceOffset=0;float rate=1;unsigned retainedSlot=128;Clip* reverseClip=nullptr;Clip* forwardClip=nullptr;std::uint64_t bufferVersion=0;};
    static constexpr unsigned phaseCapacity=128;
    std::array<PhaseEvent,phaseCapacity> phaseEvents{};
    unsigned phaseRead=0,phaseWrite=0;
    // Fixed overlap leases, reserved before accepting an overtaking command.
    // A reservation has no clip until its event starts; exhaustion rejects it.
    struct RetainedSource {
        Clip* clip=nullptr;
        bool used=false,reverse=false,stuttering=false;
        unsigned track=0;
        std::uint64_t epoch=0,startAt=0,stopAt=0,bufferVersion=0;
        double phase=0,stutterStart=0,stutterEnd=0;
        float rate=1,targetRate=1,rateIncrement=0;
        unsigned rateRemaining=0,blendRemaining=0;
        Stereo last{},blendFrom{};
    };
    std::array<RetainedSource,phaseCapacity> retainedSources{};
    std::array<unsigned,trackCount> retainedCounts{};
    void releaseRetained(unsigned slot) noexcept;
    void clearRetained(const Track&) noexcept;
    void resetMeter(Track&) noexcept;
    void publishMeter(Track&) noexcept;
    Stereo tickRetained(const Track&) noexcept;

    void invalidatePhase(Track&) noexcept;
    void applyPhaseEvents() noexcept;
    bool schedulePhase(Track&,std::uint32_t,double,bool,bool replacePending=false,Clip* sourceBuffer=nullptr,const SourceMetadata* metadata=nullptr) noexcept;
    float& sample(Track&, std::uint32_t frame, std::uint32_t channel) noexcept;
    bool finish(Track&) noexcept;
    void cancelArmed(Track&) noexcept;
    void acceptResult() noexcept;
    void workerLoop() noexcept;
    void shutdown();
    void retire(Clip*) noexcept;
    void releaseOnWorker(Clip*) noexcept;
    Job job{};
    // Audio publishes immutable jobs (1); worker owns them (2), then publishes result (3).
    std::atomic<unsigned> jobState{0};
    std::atomic<bool> stopping{false};
    std::thread worker;
    static_assert(trackCount==ArpDelayStorage::trackCount);
    std::unique_ptr<ArpDelayStorage> arpStorage=std::make_unique<ArpDelayStorage>();
    static_assert(trackCount==DelayStorage::trackCount);
    std::unique_ptr<DelayStorage> delayStorage=std::make_unique<DelayStorage>();
    struct PendingDelaySettings {
        DelaySettings settings{};std::uint64_t clearEpoch=0,revision=0;std::uint32_t request=0;bool active=false;
    };
    std::array<PendingDelaySettings,trackCount> pendingDelays{};
    struct PendingDelayBank {
        DelayBank settings{};DelayEpochs epochs{},revisions{};
        std::uint32_t request=0;std::uint64_t transaction=0;bool active=false;
    };
    std::unique_ptr<PendingDelayBank> pendingDelayBank=std::make_unique<PendingDelayBank>();
    DelayBankResult bankDelayResult{};
    void pollDelays() noexcept;
    void resetDelay(unsigned,bool fadeIn=false) noexcept;
    void resetDelays() noexcept;
    Stereo tickDelay(unsigned,Stereo,bool sourceActive) noexcept;
    static_assert(trackCount==ReverbStorage::trackCount);
    std::unique_ptr<ReverbStorage> reverbStorage=std::make_unique<ReverbStorage>();
    struct PendingReverbSettings {
        ReverbSettings settings{};std::uint64_t clearEpoch=0,revision=0;std::uint32_t request=0;bool active=false;
    };
    std::array<PendingReverbSettings,trackCount> pendingReverbs{};
    struct PendingReverbBank {
        ReverbBank settings{};ReverbEpochs epochs{},revisions{};
        std::uint32_t request=0;std::uint64_t transaction=0;bool active=false;
    };
    std::unique_ptr<PendingReverbBank> pendingReverbBank=std::make_unique<PendingReverbBank>();
    ReverbBankResult bankReverbResult{};
    void pollReverbs() noexcept;
    void resetReverb(unsigned) noexcept;
    void resetReverbs() noexcept;
    Stereo tickReverb(unsigned,Stereo,bool sourceActive) noexcept;
    struct PendingArpSettings {
        ArpRenderSettings settings{};
        std::uint64_t revision=0,clearEpoch=0;
        std::uint32_t request=0;
        bool active=false;
    };
    std::array<PendingArpSettings,trackCount> pendingArpSettings{}; // audio only
    struct PendingArpBank {ArpBank settings{};ArpEpochs epochs{},revisions{};std::uint32_t request=0;bool active=false;EffectsBank effects{};bool restoreEffects=false;LoopTrackMask trackMask=allLoopTracks;bool deferCommit=false;bool graphPrepared=false;};
    PendingArpBank pendingArpBank{}; // audio only; no graph ownership crosses queues
    ArpBankResult bankArpResult{};
    std::array<std::uint64_t,trackCount> fxSerials{};
    Stereo tickArp(unsigned,Stereo,bool sourceActive) noexcept;
    void pollArps() noexcept;
    void resetArps(std::uint64_t firstFrame) noexcept;
    void cancelEffectsRestore(unsigned id) noexcept {if(pendingArpBank.active&&pendingArpBank.restoreEffects&&includesLoopTrack(pendingArpBank.trackMask,id))cancelArpBank();}
    Clip* result = nullptr;
    bool resultChanged = true; // Worker publishes with result through jobState.
    SpscQueue<Clip*,512> retired; // Current/held/history/job leases plus at most 128 overlap /127 scheduled reverse leases.
    std::vector<std::unique_ptr<Clip>> owned; // Worker only, except stopped prepare/destruction.
    std::atomic<unsigned> exportState{0}; // 0 idle/message released; 1 worker; 2 message result.
    Clip* exportClip=nullptr;
    double exportRate=48000;
    bool exportFloat=false; // Test-only exact float reference; WAV route stays default.
    WavEncoding exportEncoding=WavEncoding::pcm16;
    WavExport exported;
    struct LoadRequest {
        std::uint32_t requestId=0,generation=0,track=0;
        std::uint64_t clearEpoch=0;
        std::uint64_t cancellation=0; // Audio-published revision pinned at admission.
        double sampleRate=0; // Immutable admission rate; never recaptured as current.
        // Owning lease until serviceLoadWorker transfers it to `owned`; afterwards
        // this is a non-owning adoption alias for the audio owner.
        Clip* clip=nullptr;
    };
    std::atomic<unsigned> loadState{0}; // 0 idle, 1 worker preparing, 2 worker terminal/ready.
    std::atomic<bool> loadCancel{false};
    // One monotonic cancellation barrier for every WAV-load stage. STOP ALL,
    // clearance of the loop transport and audio reconfiguration publish here;
    // admission pins the value and every handoff compares against it. It is
    // never reset, so an old pin cannot become valid again.
    std::atomic<std::uint64_t> loadCancellation{0};
    std::atomic<bool> loadRegistrationFailure{false}; // Test-only allocation-failure seam.
    LoadRequest* loadClaim=nullptr;
    LoadStatus loadWorkerStatus=LoadStatus::failed;
    SpscQueue<LoadRequest*,4> loadReturns;   // audio -> worker: terminal request deletion.
    SpscQueue<LoadRequest*,4> loadDisposals; // audio -> worker: request rejected before worker ownership.
    SpscQueue<LoadResult,8> loadResults;     // audio -> message owner.
    void beginLoad(LoadRequest*) noexcept;
    void rejectLoad(LoadRequest*,LoadStatus) noexcept;
    void serviceLoad() noexcept;
    void serviceLoadWorker() noexcept;
    void finishLoad(LoadRequest*,LoadStatus) noexcept;
    struct ProjectSnapshotRequest {
        std::uint32_t requestId=0,generation=0;
        double sampleRate=0;
        std::array<ProjectSnapshotPin,trackCount> pins{};
    };
    // Prepare/construction-time heap storage: the callback only writes fixed
    // values, pins leases, and publishes state, never allocates.
    struct ProjectSnapshotCapture {
        std::uint32_t requestId=0,generation=0;
        std::uint64_t frame=0;
        double sampleRate=0;
        std::array<Clip*,trackCount> clips{};
        std::array<ProjectSnapshotTrack,trackCount> tracks{};
    };
    std::unique_ptr<ProjectSnapshotCapture> projectSnapshotCapture=std::make_unique<ProjectSnapshotCapture>();
    std::unique_ptr<ProjectSnapshotResult> projectSnapshotResult=std::make_unique<ProjectSnapshotResult>();
    std::atomic<std::uint32_t> audioGeneration{0};
    std::atomic<unsigned> projectSnapshotState{0}; // 0 idle, 1 requested, 2 captured, 3 result ready.
    std::atomic<bool> projectSnapshotCancel{false};
    // SpscQueue<*,4> has three usable slots. Admission permits at most three
    // live request allocations, so while one request is active at most two
    // rejected requests can occupy disposals. Publishing that single rejection
    // therefore always finds a free slot instead of dropping the pointer.
    static constexpr unsigned projectSnapshotRequestLimit=3;
    std::atomic<unsigned> projectSnapshotOutstanding{0}; // Message allocates, worker reclaims.
    SpscQueue<ProjectSnapshotRequest*,4> projectSnapshotRequests;  // message -> audio
    SpscQueue<ProjectSnapshotRequest*,4> projectSnapshotDisposals; // audio -> worker deletion
    ProjectSnapshotRequest* projectSnapshotReclaim=nullptr; // Audio -> message, published under state 3.
    ProjectSnapshotRequest* projectSnapshotClaim=nullptr; // Worker-owned after audio capture.
    void setAudioGeneration(std::uint32_t value) noexcept {audioGeneration.store(value,std::memory_order_release);}
    void serviceProjectSnapshot() noexcept;
    void serviceProjectSnapshotWorker() noexcept;
    ProjectSnapshotStatus captureProjectSnapshot(ProjectSnapshotRequest*) noexcept;
    void publishProjectSnapshotRejection(ProjectSnapshotRequest*,ProjectSnapshotStatus) noexcept;
    void reclaimProjectSnapshotDisposals() noexcept;
    void releaseProjectSnapshotCapture() noexcept;
    struct FreezeRegionRequest {
        std::uint32_t requestId=0,generation=0,track=0,frames=0;
        std::uint64_t waveformId=0,clearEpoch=0,regionStart=0;
    };
    FreezeRegionRequest freezeRegionRequest{};
    FreezeRegionResult freezeRegionResult{};
    std::atomic<unsigned> freezeRegionState{0}; // 0 idle, 1 requested, 2 worker, 3 result, 4 filling
    Clip* freezeRegionClaim=nullptr;
    void serviceFreezeRegionRequest() noexcept;
    void serviceFreezeRegionWorker() noexcept;
    struct ProjectOpenRequest {
        std::uint32_t requestId=0,generation=0,totalBlocks=0;
        double sampleRate=0;
        std::uint64_t cancellation=0,editRevision=0;
        bool editFence=false;
        std::array<ProjectOpenPin,trackCount> pins{};
        std::array<ProjectOpenTrack,trackCount> tracks{};
        ProjectOpenEffects effects{};
        bool hasEffects=false;
        bool replace=false;
        // Non-owning adoption aliases after registration in `owned`; null means
        // an empty track or already installed/rolled-back ownership.
        std::array<Clip*,trackCount> clips{};
    };
    static_assert(std::atomic<ProjectOpenRequest*>::is_always_lock_free);
    std::unique_ptr<ProjectOpenResult> projectOpenResult=std::make_unique<ProjectOpenResult>();
    std::atomic<unsigned> projectOpenState{0}; // 0 idle, 1 requested, 2 worker, 3 prepared, 4 terminal.
    std::atomic<bool> projectOpenCancel{false};
    std::atomic<std::uint64_t> projectOpenEditRevision{0}; // Message edit fence, read by audio install.
    std::atomic<unsigned> projectOpenOutstanding{0};
    std::atomic<unsigned> projectOpenAllocationFailure{0};
    std::atomic<unsigned> projectOpenRegistrationFailure{0};
    std::atomic<bool> projectOpenRetirementFailure{false};
    // A replacement retires at most one current clip, five undo and five redo
    // leases plus the two independent reversed/forward source leases per stable
    // ID. The 512-entry retirement queue therefore always has room after this
    // compile-time bound; the install boundary still rechecks the live room so
    // an unrelated in-flight retirement can never make the handoff lossy.
    static constexpr unsigned projectOpenRetirementPerTrack=1+5+5+2;
    static constexpr unsigned projectOpenRetirementBound=trackCount*projectOpenRetirementPerTrack;
    static_assert(projectOpenRetirementBound<511);
    // Bound every live request allocation, including consumed terminal results
    // whose worker disposal is still outstanding. SpscQueue<*,4> has three
    // usable disposal slots, so the fourth rejected request uses the bounded
    // fallback below. A refused admission therefore always leaves room for the
    // handoff instead of overwriting or dropping an owned pointer.
    static constexpr unsigned projectOpenRequestLimit=4;
    SpscQueue<ProjectOpenRequest*,2> projectOpenRequests;   // message -> audio
    SpscQueue<ProjectOpenRequest*,4> projectOpenDisposals;  // audio -> worker cleanup
    SpscQueue<ProjectOpenRequest*,4> projectOpenReclaims;   // bounded audio -> worker cleanup fallback
    ProjectOpenRequest* projectOpenClaim=nullptr;   // Audio during claim/install, worker during prepare.
    std::atomic<std::uint64_t> projectOpenEpoch{0}; // Installed-project boundary for ordinary commands.
    void serviceProjectOpen() noexcept;
    void serviceProjectOpenWorker() noexcept;
    ProjectOpenStatus projectOpenTargetState(bool replace=false) const noexcept;
    bool projectOpenPinsCurrent(const ProjectOpenRequest&) const noexcept;
    static unsigned projectOpenRetirementLeases(const Track&) noexcept;
    ProjectOpenStatus prepareProjectOpen(ProjectOpenRequest*) noexcept;
    bool installProjectOpen(ProjectOpenRequest&) noexcept;
    void rollbackProjectOpenClips(ProjectOpenRequest*) noexcept;
    void publishProjectOpenResult(ProjectOpenStatus) noexcept;
    void handOffProjectOpenDisposal(ProjectOpenRequest*) noexcept;
    void reclaimProjectOpenDisposals() noexcept;
    double rate = 48000;
    std::uint64_t frame=0;
    SyncClock sync;
    Stereo previousInput{},olderInput{};
    double effectiveRateFor(const Track&,std::uint32_t length) const noexcept;
    static Clip* playbackClip(const Track& t) noexcept { return t.reverseHold?t.reverseHold:t.forwardHold?t.forwardHold:t.clip; }
    void freezeHistorySources(Track&,std::uint32_t) noexcept;
    void updateRate(Track&,bool directSpeedEdit=false) noexcept;
    void schedules(Track&) noexcept;
    std::uint32_t residentBlocks = 0;
    static bool hasPlaybackSource(const Track& t) noexcept {
        const auto s=t.info.state;return t.clip&&!t.queuedSourcePending&&(s==LoopState::playing||s==LoopState::stopping||s==LoopState::overdubbing||s==LoopState::substituting||s==LoopState::multiplying||(s==LoopState::finalizing&&t.playWhileFinalizing));
    }
    static bool waitingQueuedSource(const Track& t) noexcept {
        return t.info.state==LoopState::queued||(t.info.state==LoopState::multiplying&&t.multiplyCaptureSource&&t.startAt)||(t.info.state==LoopState::finalizing&&(t.queuedStoredEdit||t.multiplyQueued||t.multiplySource)&&t.finalPlay&&!t.playWhileFinalizing);
    }
    bool hasPreparedQueuedSource(const Track& t,bool includeStopping=false) const noexcept {
        return queuedStartMode==QueuedStartMode::messageCallback&&waitingQueuedSource(t)
            &&!t.queuedSourcePending&&t.queuedSourceTicket&&(includeStopping||!t.info.stopPending);
    }
    void startStoppedOutputTail(Track&) noexcept;
    void stop(Track&) noexcept;
    void clear(Track&,bool preserveArp=false) noexcept;
    void blend(Track&) noexcept;
    void restartSource(Track&,bool preparedQueue=false) noexcept;
    void admitQueuedSource(Track&) noexcept;
    void cutQueuedSource(Track&) noexcept;
    void saveUndo(Track&,std::uint32_t,bool global = true) noexcept;
    bool restore(Track&,std::uint32_t,bool redo) noexcept;
    std::array<std::uint8_t,50> undoOrder{},redoOrder{};
    std::uint32_t undoSize=0,redoSize=0;
    bool hasCapture() const noexcept;
    std::uint32_t growthRoom(const Track&) const noexcept;
    struct DeferredMultiplyGraph {std::uint32_t track=0,ticket=0,generation=0;std::uint64_t queueId=0,bufferId=0;};
    DeferredMultiplyGraph deferredMultiplyGraph{}; // One edit worker, one pending callback; no FIFO stall.
    // Construction-time heap storage; never grow the Windows audio stack.
    std::array<std::uint32_t,trackCount> meterGraphTickets{},meterGraphHighWater{},meterImmediateTickets{};
    std::array<std::uint32_t,trackCount> retiredSourceTickets{};
    std::array<bool,trackCount> meterPanicKnown{};
    std::array<std::uint64_t,trackCount> meterQueuedIds{};
    std::array<std::uint64_t,trackCount> meterQueuedBufferIds{}; // Immutable play receipt; pre-birth history/NORM change PCM, not this identity.
    std::array<std::uint64_t,trackCount> meterQueuedWindowIds{};
    std::uint64_t meterQueueHighWater=0;
    std::array<std::uint64_t,trackCount> meterGraphFrames{};
    std::unique_ptr<MeterGraphEvents> meterGraphEvents=std::make_unique<MeterGraphEvents>();
    std::unique_ptr<std::array<MeterWindow,trackCount>> meterWindows=std::make_unique<std::array<MeterWindow,trackCount>>();
    std::array<Track, trackCount> tracks{};
    struct TrackEq {
        SmoothedEqualizer filter{};
        bool prepared=false;
    };
    // Construction-time heap, not extra large audio stack frames/telemetry scans.
    std::unique_ptr<std::array<TrackEq,trackCount>> equalizers=std::make_unique<std::array<TrackEq,trackCount>>();
    Stereo tickEqualizer(unsigned,Stereo,bool sourceActive) noexcept;
    struct TrackCompressor { Compressor filter{}; bool prepared=false;
        // Bounded pre-compressor history for a live enable. It is updated every
        // chain tick even while the compressor is disabled, cleared on clear/stop/
        // source restart/prepare and whenever C leaves the chain, and used only to
        // prime the fixed lookahead.
        std::array<std::array<float,1024>,2> recent{};
        unsigned recentWrite=0,recentCount=0;
        // Live removal: the chain text no longer contains C, but the wet stage keeps
        // processing at its old position for a bounded out-ramp (its delay glides
        // from 6 ms to 0) so the output returns to dry without an abrupt latency
        // jump. The prefix is validated against the new chain before injection.
        bool removal=false;
        unsigned removalIndex=0;
        std::array<char,16> removalPrefix{};
        unsigned removalPrefixLength=0;
        // D2b5.9: manual bypass runs the short dezipper tail even though the
        // settings are already disabled; it owns no wet processing afterwards.
        bool manualOut=false;
        // Audio-owned transition receipts. [0] is the current/last transition,
        // [1] the one it interrupted or replaced; explicit cancellation/completion
        // and actual end frames live in the receipt itself.
        CompressorTransition transition{},previousTransition{};
    };
    std::unique_ptr<std::array<TrackCompressor,trackCount>> compressors=std::make_unique<std::array<TrackCompressor,trackCount>>();
    void resetCompressorPriming(unsigned) noexcept;
    void resetCompressorState(unsigned) noexcept;
    // True only while this track's C stage actually owns audible wet processing:
    // an enabled stage present in the chain, or a live bounded removal/manual tail
    // that is being ticked at the removed position. A disabled stage whose C letter
    // is absent, or whose dezipper already finished, owns nothing.
    bool compressorWetOwner(unsigned id) const noexcept;
    void beginCompressorLive(unsigned id,std::uint32_t request) noexcept;
    void beginCompressorRemoval(unsigned id,std::uint32_t request) noexcept;
    void stampCompressorTransition(unsigned id,std::uint32_t request,int direction) noexcept;
    void finishCompressorTransition(unsigned id,bool completed,bool cancelled) noexcept;
    Stereo tickCompressor(unsigned,Stereo,bool sourceActive) noexcept;
    Stereo tickCompressorRemoval(unsigned,Stereo,bool sourceActive) noexcept;
    struct TrackDrives {std::array<Drive,3> filters{};bool prepared=false;};
    std::unique_ptr<std::array<TrackDrives,trackCount>> drives=std::make_unique<std::array<TrackDrives,trackCount>>();
    Stereo tickDrive(unsigned,unsigned,Stereo,bool sourceActive)noexcept;
    std::unique_ptr<std::array<Dusk,trackCount>> dusks=std::make_unique<std::array<Dusk,trackCount>>();
    Stereo tickDusk(unsigned,Stereo)noexcept;
    std::unique_ptr<std::array<ZigZ,trackCount>> zigzs=std::make_unique<std::array<ZigZ,trackCount>>();
    Stereo tickZigZ(unsigned,Stereo)noexcept;
    std::unique_ptr<std::array<Griz,trackCount>> grizs=std::make_unique<std::array<Griz,trackCount>>();
    Stereo tickGriz(unsigned,Stereo)noexcept;
    // AFX registry and one prepared kernel per registered effect per track.
    // Construction-time heap storage: the callback only reads/mutates fixed
    // values. Kernels are matched by chain letter across installs, so replacing
    // one effect never shifts another track's smoothed state.
    using AfxKernels=std::array<std::array<afx::AfxKernel,afx::effectCapacity>,trackCount>;
    std::unique_ptr<AfxKernels> afxKernels=std::make_unique<AfxKernels>();
    std::array<afx::AudioEffect,afx::effectCapacity> afxEffects{};
    std::uint8_t afxCount=0;
    std::atomic<std::uint32_t> afxLetterMask{0}; // Audio install writes; admission reads.
    std::uint64_t afxRevision=0;
    std::uint64_t afxValueRevision=0; // Monotone accepted-edit counter (diagnostics/tests).
    int afxSlot(char code) const noexcept;
    void prepareAfxKernels() noexcept;
    void resetAfxKernels() noexcept;
    Stereo tickAfx(unsigned track,unsigned slot,Stereo input,bool sourceActive) noexcept;
    std::array<std::uint16_t, maxBlocks> freeBlocks{};
    std::vector<float> audio;
    std::uint32_t totalBlocks = 0, freeCount = 0, fadeLength = 240;
    bool poolFull = false, autoPlay = true;
    bool compressorHandoffForTest = true;
    int soloTrack = -1;
    bool droneSolo = false;
};
}
