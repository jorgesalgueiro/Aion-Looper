# Native architecture blueprint

For the audited current implementation versus planned modules, see
[MIGRATION_BLUEPRINT.md](MIGRATION_BLUEPRINT.md). The reference-to-native module
names in the initial design below include future components; they are not a claim
that synths, tracker, full clock sync or project persistence are already ported.

## Current development policy

Windows Standalone/VST3 and Linux Standalone/LV2 are the active delivery matrix.
CLAP remains optional/deferred; macOS Standalone/AU and iOS Standalone/AUv3 are
future work. Keep the shared JUCE processor and offline ASCII presentation.
Use native WSL storage for Linux source, dependencies and build files, with a
separate checkout from Windows. See [DEVELOPMENT_WORKFLOW.md](DEVELOPMENT_WORKFLOW.md).

Acceptance protects observable sound, timing, controls, state and real-time safety;
internal WebAudio node topology is not an architectural constraint. Retain relevant
behavior/ownership regressions and justify any implementation-coupled test changes.
Use affected checks while iterating and relevant cross-platform gates at feature
completion. Full selected-format release checks are not a per-documentation-edit
requirement. The detailed contracts below retain their safety/compatibility scope.

## Reference audit

Source: `.reference/Ascii-Looper`, version string `v0.76.16`. It is a browser
application, not a native engine: no native build system was present at restart.
The reference has 10 initial / 20 expanded loops and drone instances (README counts
and runtime limits differ), plus a global voice pool, tracker, sample lab, effects,
project files, MIDI learn, hotkeys and gamepad input. Runtime files are inventoried
in `resources/reference-manifest.json`; their original licence notices are retained.
The `.reference/input-debug` CPAL material is diagnostic background, not a dependency.

| Reference module | Native owner | Boundary |
| --- | --- | --- |
| `audioEngine.js`, recorder/worklets | `AudioEngine`, `CaptureRouter`, `BufferPool` | Callback owns PCM and frame clock |
| `loopTracks.js`, `AudioGraph` | `LoopBank`, `LoopVoice`, `LoopScheduler`, `HistoryManager` | Immutable worker-prepared edits; callback swaps handles |
| `droneSynth.js` | `DroneBank`, `VoicePool`, `Oscillators`, `Envelope`, `ModulationMatrix` | Preallocated voices; sample-rate independent DSP |
| `tracker.js` | `Tracker`, `EventScheduler` | Absolute sample timestamps, not JS timers |
| `effects.js` | `FxRack`, typed effect processors, `MasterBus` | Prebuilt routing plans and smoothed parameters |
| `scales.js` | `TransportArbiter`, `ClockPLL`, `Metronome`, `Tuning` | Host/MIDI/internal clock; fixed-point tick phase |
| `projectManager.js` | `ProjectService`, codecs, migration adapters | Worker parsing/validation; versioned state |
| `main.js` MIDI/gamepad | `MidiRouter`, `LearnManager`, `ControllerService` | Normalize hardware messages before DSP |
| Original HTML/CSS/render helpers | `WebEditor`, frontend view-model adapter | State/commands/decimated telemetry only |

## Module graph

```mermaid
flowchart LR
  UI[Original ASCII presentation + native view model] <-->|versioned RPC / telemetry| Bridge[Message-thread bridge + APVTS]
  Bridge -->|bounded SPSC commands| Engine[Audio owner: scheduler + loop/synth/FX DSP]
  Host[DAW audio / MIDI / transport] --> Engine
  Devices[Standalone device manager] --> Engine
  Controllers[Per-device MIDI queues + HID service] --> Router[MIDI router / learn / clock arbitration]
  Router --> Engine
  Worker[Worker: decode / edit / project / routing preparation] -->|prepared ownership handles| Engine
  Engine -->|retirement queue| Worker
  Engine -->|lossy meters / peaks / transport POD| Bridge
```

`aion_core` is JUCE-independent C++20. `AionLooper` owns JUCE wrappers, APVTS,
resource serving and platform services. `AionUi` contains the verified asset archive.
One shared processor produces all wrappers: do not fork DSP implementations by format.
IDs (`masterGain`, bundle ID, VST3 UID, AU codes, CLAP ID, LV2 URI) are compatibility
contracts; add explicit migrations before any incompatible state/parameter change.

## Real-time contract

- Allocate all capture storage, voices, delay lines, FFT workspaces, MIDI output storage
  and routing plans before activation or on workers. No `new`, `malloc`, delete,
  locks, filesystem, JSON, browser calls or device enumeration in `processBlock`.
- Audio thread is the sole mutable PCM/DSP owner. Message thread is the sole producer
  of its SPSC command queue. **Do not** put multiple MIDI callbacks onto that SPSC queue.
  Each standalone MIDI port gets its own bounded SPSC queue; a control-thread merger
  owns configuration. Plugin `MidiBuffer` events are consumed directly at sample offsets.
- Typed trivial commands carry absolute sample deadlines. Queue bounds, late-event
  policy and bounded per-block work are explicit. Current core caps execution at 128
  commands/block; excess pending commands become late, never trigger an unbounded loop.
  Producers must enqueue deadlines in order; this FIFO does not sort on the callback.
- Prepared buffer/routing/state swaps cross a bounded queue; old handles return to a
  worker retirement queue. Never free a last shared pointer on the audio thread.
- Telemetry may drop when full. Audio/MIDI commands must report overflow. MIDI note-off,
  sustain release and panic require reserved capacity to avoid stuck notes.
- Use 20 ms gain ramps initially; effect-specific smoothing must be validated against
  the reference. Avoid `-ffast-math` because it breaks finite-value protection.
- A 64/128-frame target is an acceptance test, not a latency guarantee. Stress-test
  all voices/effects and device/host paths at 44.1/48/96/192 kHz with worst-case CPU.
  Hardware/OS/device latency is measured separately from processor latency.
- Current core tests instrument C++ new/delete and audit allocation-free code; they do
  not certify all JUCE/host internals or interpose arbitrary C `malloc` calls.

## MIDI and controllers

Normalize source/device, channel, type, data1/data2, timestamp and generation into
fixed POD events. Preserve NoteOn velocity, NoteOff, CC, 14-bit pitch bend and Program
Change (including program 0). Handle sustain, all-notes-off and disconnect panic.

Learn runs on the control thread using a last-event mailbox. A mapping records target
stable ID, source filter, channel, kind, edge/toggle/momentary mode, range, curve,
inversion and soft takeover. Right-click/select-any-control arms learn via RPC.
Publish immutable bounded mapping tables; retire old tables outside audio. MIDI learn
never calls APVTS notifications from the callback. UI/host automation reconciliation
uses a message-thread dispatcher with begin/end gesture lifetimes.

FCB1010: PC selects scene/action, CC edge distinguishes press/release, expression
pedals use scaled continuous values. Oxygen: notes/velocity target voices, bend/mod
remain per-channel, knobs/faders use learn. HID/gamepads/dancepads use an optional
SDL3 service outside audio, mapping input edges to the same action schema; no synthetic
OS keystrokes are required. Add device-generation tokens and releases on disconnect.
Standalone MIDI routing uses explicit selected ports; plugin routing uses the host's
MIDI buses and never silently opens standalone hardware ports.

## Transport and timing

Priority: valid DAW host transport > selected external MIDI clock > internal master.
Capture host BPM, meter, PPQ, sample time, playing, recording, loop/cycle bounds once
per block; split scheduled events at exact offsets. Detect seeks, loop wraps and
source changes, rebase phase explicitly and never duplicate scheduled notes.

MIDI clock: 24 PPQN plus Start/Continue/Stop and Song Position Pointer. Input PLL needs
jitter rejection and a timeout/fallback policy. Output uses an audio-produced timestamp
queue and a dedicated dispatcher; no `MidiOutput::sendMessageNow` in the callback.
Prevent clock echo/feedback to its input source. Declare and test host limitations:
JUCE APVTS baseline parameter observation is block-level; sample-accurate automation
needs verified format-specific event paths (CLAP resolution is requested as 1 sample).
Current processor observes host BPM/PPQ/play only; **full synchronization is pending**.

## Web UI and IPC

Original runtime assets stay byte-for-byte preserved. Reuse layout, CSS, ASCII art,
control IDs and rendering code. Port behavior behind a view-model adapter; never
re-enable `AudioContext`, Worklets, MediaRecorder or Web MIDI in the native editor.
The preview therefore blocks legacy scripts and is read-only; dynamic panels are
pending adapter work. This is not 100% runtime UI or audio parity yet.

Use `juce::WebBrowserComponent`: forced WebView2 on Windows; native WebKit on Apple;
WebKitGTK on Linux with JUCE's embedded subprocess for plugin hosts. JUCE's resource
provider serves the ZIP in memory without a local HTTP listener or filesystem URL.
Navigation/new windows are denied outside the local resource origin. No remote CDN
or arbitrary `eval`/file APIs are allowed in the bridge.

Protocol 1 request/reply is `window.AionNative.request({operation,...})`, bounded to
128 outstanding requests, with timeout/session-close rejection. Implemented operations:
`hello` and `setParameter {id:"masterGain",value:0..2}`. JUCE marshals replies as values,
not concatenated JavaScript. Message thread validates IDs/types/ranges. Future commands
carry request/session/generation IDs and typed actions. Project/decoder jobs are async
workers, never message-thread blocking tasks. Visualizers receive decimated peaks,
not full-rate PCM or cloned recording buffers. Meter publication is lossy and bounded.

## State, parity and release sequence

1. **This commit:** pinned CMake formats, core/queue contract, APVTS master, hosted
   transport observation, resource preservation, read-only browser preview and bridge.
2. Native record/play/stop/overdub/substitute with deterministic PCM parity; complete
   original loop-card view adapter before enabling those controls.
3. Device routing, MIDI learn/controller profiles, panic and hardware reconnection.
4. Full transport arbitration, quantization, tracker and clock I/O.
5. Drone voices, sampler, FX algorithms/routing, sample lab and offline rendering.
6. `.alp`/JSON importer, native versioned projects, preset/state/undo parity.
7. Cross-host validators, sanitizers, allocation/latency stress, signing/notarization,
   Apple provisioning/AUv3 host lifecycle, installers and licensing review.

Do not label this a commercial release until every PARITY row has fixtures and host/
hardware validation. No Rust binary or code from the aborted migration is resurrected.

## Native loop milestone (0.2.0)

`LoopBank` uses 2,048 preallocated blocks of 4,096 stereo frames (64 MiB), shared
among 20 track slots. Metadata/free stacks are fixed arrays. The audio owner alone
acquires/recycles blocks; recording never resizes a vector. Free-space exhaustion
finishes the captured loop into playback and publishes a memory-full flag. Stored
samples are guarded to +/-8 for finite headroom; the output guard is +/-1. Overdub
uses stored PCM * feedback + input (default 80%); substitute replaces it. Edits become
audible on the next pass, independently of optional input monitoring. Start/wrap
blends and stop tails avoid abrupt boundary jumps; volume/mute move per sample.

Typed loop commands carry track, action, value, request ID, generation and optional
absolute sample deadline. GUI commands apply at the next audio callback. The queue
has 255 entries, executes at most 128 commands/block and rejects overflow. A prepare
increments generation; stale commands are rejected. Only the message thread drains
snapshot queues; prepare never acts as a second consumer. Same-rate prepare retains
PCM and stops transport. Rate changes currently clear session PCM and report that
reset; resampling is not implemented. Project persistence saves/inspects version-1
archives and opens one into an entirely empty idle session, or explicitly replaces
a fully idle stopped session after GUI confirmation (`--replace` for CLI), at the
exact same rate; legacy import remains separate work. Replacement pins every
stored take identity plus Undo/Redo depth and refuses playing/queued/capture/
finalizing/pending work. Open validates
the archive into detached staged banks/APVTS/MIDI/names, prepares the existing
Arp/Delay/Reverb graphs and AFX registry off audio, then one core transaction
revalidates the original pins and adopts prepared FX, AFX and PCM/controls
together. Names, global/MIDI/cache adoption follows the accepted audio receipt
through a bounded message fence; nothing is applied to the live session before
that receipt.

Native RPC adds `snapshot` and `loop {action, track, value, generation, expiresAt}`.
`expiresAt` is a short UNIX-millisecond deadline checked on the message thread, so
an old UI event cannot start recording after a long message-thread stall. Accepted
commands remain queued during an audio pause and acknowledge through a coherent
snapshot once processing resumes. The GUI permits one outstanding loop action;
there is no optimistic audio-state mutation. Protocol version remains 1.

Four pure presentation methods and effect colours are copied from the original
reference into `loop-view.js`; tests compare the method text (line endings normalized).
The generated cards retain the original controls and CSS. The adapter removes
inline handlers, enables only implemented controls and polls lossy snapshots.
No original recorder, AudioContext, Worklet, MIDI or CDN script is executed. This
foundation initially disabled project/export/history controls; current capability
and validation scope are listed in PARITY.md and the later sections below. DAW
parameter XML does not contain recorded audio.

## Reference UI contract (0.3.0)

Original assets remain byte-identical and presentation is adapted externally.
There is no separate native preview toolbar. Original session buttons, mode
shortcuts, module placement and workspace/manual navigation are reused. Native
input/monitor status lives inside INPUT MIXER and output volume inside MASTER
OUTPUT. New configuration surfaces must use the original ASCII styles and stay
limited to native audio/input/MIDI needs. Unported controls remain visible and
disabled, with no substitute browser DSP.

SOLO is audio-owned exclusive gating, preserving each loop's explicit mute and
continuing the phase of excluded loops; clearing the selected solo cancels solo.
RTRG resets Start to zero with sync off; with internal static/dynamic sync it
snaps Start from the current effective-rate master phase to the nearest sixteenth.
A playing source is replaced at +5ms, while a stopped source plays immediately,
bypassing the normal next-grid PLAY queue. This is internal sync, not DAW sync. Auto-play after Rec is a cached APVTS boolean read
at block boundaries. Clear-all recycles the bounded pool without freeing memory.
Live volume/feedback inputs coalesce their latest values while another native
command is awaiting acknowledgement; this queue is message-thread only.

The original physical `KeyX` shortcut shares DEL ALL's confirmation and native
clear path. Its fallback precedes repeat filtering, as in the reference. Text
editing/modifier guards remain; accepted confirmation cancels held STUT/loop
gestures and old frontend work before enqueuing the bank clear. Cancelled
confirmation sends no native clear command. Custom keyboard mappings and master
recording remain separate migration work.

Implementation research (22 October 2026): [JUCE WebView integration](https://juce.com/blog/juce-8-feature-overview-webview-uis/)
provides the embedded resource/native-call boundary; [KeyboardEvent.code](https://developer.mozilla.org/en-US/docs/Web/API/KeyboardEvent/code)
identifies physical keys independently of case/layout. Keep original KeyX routing,
not a character-only mapping. [JUCE's FIFO contract](https://docs.juce.com/master/classjuce_1_1AbstractFifo.html)
requires a single reader/writer: reuse the message-thread command producer and
existing C++ clear action, without calling DSP from the browser or adding an audio
queue producer. These sources guide the implementation; the unchanged JS remains
the behavioral oracle. No alternate UI or new JS behavior is introduced.

## Pan and varispeed (0.4.0)

The loop graph's `_addPanControl` in the reference connects both stereo GainNodes
to separate mono ChannelMerger inputs. Native output therefore computes
`mono=(L+R)/2`, then `L=mono*cos(pan*pi/20)` and `R=mono*sin(pan*pi/20)`.
This includes the original center attenuation. The downmix follows the
[Web Audio channel mixing specification](https://www.w3.org/TR/webaudio-1.0/#channel-up-mixing-and-down-mixing);
no Web Audio code runs in the native application. Stereo PCM in the pool is not
modified by pan or mute. Gain endpoints ramp independently over 20 ms, as in the
reference scheduled fades.

Each track owns a double-precision source-frame phase, fractional linear reader
and a bounded 20 ms rate ramp. Advance and wrap are per sample and independent
of host block size. Only the published integer source position goes to the UI;
source length remains unchanged and displayed duration divides by target rate.
The original manual rate range and half/reset semantics are retained. Unity-speed
overdub/substitute remain integer PCM writes; entry requires rate=1 with its ramp
settled, snaps phase to the current source frame and crossfades the transition.
Active capture rejects rate changes. Reference sync-dependent speed quantization
is not implemented because native sync is still off. Linear interpolation can
alias at increased rates; an antialiasing resampler and perceptual/browser audio
fixtures are required before claiming commercial DSP parity.

## Reference acceptance gates (0.4.1)

Single capture ownership follows LoopManager; all 20 slots still play together.
Clear preserves explicit mute as the reference does. Empty capture finalization
releases ownership without stranding the recorder. State parity now uses actual
unchanged JS classes, with VM stubs restricted to browser/audio IO.

State and sound acceptance are distinct. `AudioParityAudit.cjs` currently fails
against the unchanged circular mixer. Future capture processing must record into
preallocated take storage, transfer ownership for non-realtime finalization,
apply reference DC/crossfade/mix/clipping routines off the callback, and commit
an immutable result at an audio block boundary. Old PCM must survive exhaustion,
cancellation and reset. Undo/export/project persistence should use the same
ownership mechanism. This describes required work, not an implemented pipeline.

## Connected capture transactions (0.4.2, supersedes direct-write preview)

LoopBank now owns a setup-allocated capture pool and an offline worker. Fresh
recording and edit takes write only into that pool. The committed clip is immutable,
so an overdub never changes the playing samples before FINISH. FINISH transfers
pinned block IDs and immutable job metadata through a release/acquire state
handshake. No full-clip scan/copy/allocation happens in apply/processBlock.

The worker assembles planar take storage and executes the reference routines:
fresh take crossfade 15 ms then DC removal; edit DC removal then 8 ms crossfade,
then circular tapered/soft-clipped mix into a private copy of the old clip.
Successful results commit in beginBlock; stale revisions discard the result.
Stop during finalization prevents autoplay, clear cancels through a revision, and
prepare joins the worker before rate/storage reset. On allocation/processing failure
the old clip remains valid and the UI reports failure. SAVING reuses the original
main-button presentation, without adding a feature panel.

A committed clip has one audio lease; a processing job takes an independent atomic
lease before publication. Only the worker decrements/deletes released leases. This
protects a job queued immediately before clear: the old clip cannot be destroyed
before the worker starts reading it. A 64-entry SPSC retirement queue exceeds the
20 track leases plus the single transaction/commit backlog. On queue overflow the
worker retains storage until stopped prepare, never deleting on the audio owner.
Audio-owned track/job revisions and free-block lists are not read by the UI.

The logical committed-clip budget still follows the configured pool capacity,
rounded to blocks (64 MiB by default); edit capture has its own reusable take pool.
Actual memory is higher than the previous single-pool claim: immutable resident
PCM, a private result and planar worker scratch add transient memory. At maximum
size the data path can approach 224 MiB per instance, excluding JUCE/WebView/host
memory. Allocation failure is handled off the callback and rolls back edits.
Mobile/large-instance memory and hardware latency require platform validation.

Worker completion latency is asynchronous, matching the reference finalization
model. Sample-command/block invariance is tested after committed stopped clips
are ready; it is not a claim that arbitrary thread scheduling gives an identical
FINISH-to-play delay. Existing 64/128 playback/pan/rate command regressions remain.
Audio new/delete instrumentation now watches the simulated callback thread via
thread-local state; worker allocations are legitimate and are tested separately
with forced failure, ASan/UBSan and TSan.


### Native normalization transaction (0.4.3)

NORM reuses the single immutable-clip job slot with a retained base lease and zero
capture blocks. The worker clones both planar channels, finds their shared peak
and applies the reference normalization ratio. The audio owner swaps only a
completed clip pointer at beginBlock, retaining current phase and playback intent,
and applies the existing short transition blend. Clear invalidates its revision;
Stop suppresses playback; prepare joins before resetting storage. Failed worker
allocation keeps the old clip. Full scans, copies and allocation/deletion remain
off the callback. Like other jobs, this can temporarily require a second resident
clip; the existing peak transient memory budget already accounts for that copy.


### Reverse source identity

LoopView.reverse is the requested direction. Track.activeReverse is latched only
when a source starts/retriggers. The read maps source indices i and next(i) to
length-1-i and length-1-next(i), then uses the existing fractional interpolation,
wrap blend, pan and gain paths. The stored capture/edit PCM is never reversed.

When NORM replaces stored PCM while a reversed source is active, ownership of the
old audio clip lease transfers to Track.reverseHold. This preserves the reference
Web Audio reversed-buffer snapshot without a callback copy/allocation. Subsequent
NORM jobs still edit the current stored clip, while playback reads reverseHold.
The next play/retrigger, successful capture/edit restart, Stop, Clear and stopped
prepare release the hold through the existing worker retirement queue. Job base
leases remain independent, so Clear during a worker operation remains safe.

There is at most one held source per slot. These holds can add up to one extra
resident PCM budget (64 MiB at the default capacity) to the previous nominal
working set; allocator/JUCE/WebView and deferred retirement also consume memory.
Do not treat the earlier capture-pool size or transient estimates as a hard
process-memory cap. Twenty held sources and Clear All are exercised under the
callback allocation watch and sanitizers. No reverse caches grow with toggles.


### Immutable Undo/Redo ownership

Each track has fixed arrays for five undo and five redo handles; their combined
live depth never exceeds five. A successful overdub/substitute commit transfers
its old current-clip lease into undo. The worker result becomes current. Eviction
and redo-branch deletion enqueue leases for worker-only release. NORM does not
save history. Undo/Redo transfer the current lease into the opposite stack and
restore a saved handle without a copy, allocation or deletion on the callback.
Controls remain separate from audio history. Playing restores restart phase/source
and blend; stopped restores remain stopped. Same-track in-flight edits are guarded.

Global history consists of fixed 50-entry track-ID arrays. Append, latest removal,
eviction and clear use bounded scans/shifts, matching the JS order semantics.
A new edit clears global redo and only its own local redo branch. Snapshots carry
per-loop depths and global target IDs through the existing SPSC telemetry. Failed
or invalidated worker transactions never alter history or discard a redo branch.

Clear and stopped prepare release history with the existing ownership rules. The
retirement queue now has 256 entries, covering 20 current clips, 20 held reverse
sources, at most 100 history leases and an in-flight job/result. The registry is
worker-owned; any registry growth remains outside audio processing. Maximal-history
Clear All/cancellation and all 20 held sources are covered by sanitizer/allocation
checks. History copies are avoided by retaining immutable generations, so a
callback history operation performs pointer and metadata work only.

Snapshots consume memory beyond the 64 MiB capture pool. With fixed clip lengths,
five generations across the full resident budget can retain another 320 MiB.
With Multiply and unequal-length history, that estimate no longer bounds retained
PCM: up to 100 historical clip handles may refer to older, larger clips, each
limited individually by the resident capacity. A conservative 100 x 64 MiB bound
is 6.25 GiB, before current clips, held reverse sources, worker scratch/results,
deferred retirement, JUCE and WebView. This is not a hard process cap or a measured
working set. Memory-pressure/mobile acceptance remains pending. Same-rate engine reprepare stops and retains history; rate/capacity reset
joins the worker and clears it. No project/DAW PCM persistence is implied.

### Multiply and unequal clip lengths

`multiply` toggles an input capture on a playing loop at unity speed (the reference's
0.01 tolerance is retained; a native rate ramp must first settle). The command's
input-availability flag is resolved by C++: Standalone checks the active input
channels and JUCE's input mute, plugins check their enabled input bus. The UI
cannot override this routing decision. A stopped loop, or a playing loop without
input, instead requests a worker doubling transaction. No new UI is introduced.

Interactive capture keeps the old clip audible. Fewer than 128 frames return the
capture blocks and resume unchanged, with no checkpoint or source restart. Other
takes pass the unchanged DC-removal / 8ms crossfade order on the worker, then append
after the complete old clip without rounding to a multiple or replacing samples.
Doubling copies the original twice without additional DSP. The callback only
publishes/accepts the job; failed allocation and revision cancellation retain the
old clip/history. Stop suppresses late autoplay; successful playing commits reset
the source using the requested reverse direction. Stopped doubles remain stopped.

Multiply calls the equivalent of `Loop.saveStateForUndo`, not `pushUndoState`:
it adds a five-deep local checkpoint but does not append global undo or clear
global redo. This includes the reference's potentially stale global redo head
when its local branch is discarded. General overdub/substitute rules above are
unchanged. The per-loop history control is the reliable way to undo MULT.

The current-PCM budget now reserves rounded growth for captured/pending Multiply
jobs. Capture auto-finishes at the exact remaining frame limit; doubling and
restoring a longer history clip reject before changing ownership if other current
clips/captures/reserved growth leave insufficient room. The job caches its base
length so admission/telemetry never dereference a worker-released canceled base.
Retained history and reverse-source leases still consume additional memory beyond
the resident/capture budget; the limit is not a hard process working-set cap.

Like the existing NORM/edit path, one capture/finalization owns the worker lane;
MULT is guarded while another track captures or finalizes (including stopped
doubling). Undo/Redo and retrigger are unavailable on a track being captured or
finalized. These native transaction guards are explicit limits on interaction
parity; concurrent edits and full browser lifecycle behavior are not established.

### Native main workflow and master grid

`SyncClock` is owned by the audio thread. OFF is the low-level core default (the
older DSP probes therefore keep their contracts); the app's APVTS default is
DYNAMIC, matching the original HTML. BPM, bar count, numerator/denominator and
visual count-in now persist as parameters. The clock uses the reference bar/grid
formulas: beats-per-bar is the numerator, and the denominator is stored/displayed
without changing those formulas. Master BPM is the only enabled sync source.
Host tempo/PPQ observation remains separate from this internal master clock.

Each of 20 tracks has fixed start/end deadlines. STATIC reserves its planned
resident PCM before entering ARMED; another recording/edit cannot steal that lane.
The first future grid with the reference 30ms lead is selected; visual count-in
adds one bar when the lead is less than 75% of a bar. A second main press cancels
an arm, and queued PLAY/STOP use the same sample grid. STOP NOW, Stop All, clear
and reset cancel deadlines without allowing later playback/capture resurrection.
A deadline within four double-precision epsilons of an integer sample is snapped
to that integer before ceiling; actual fractional deadlines retain their ceiling.

STATIC captures its planned frames plus a maximum 20ms splice tail instead of
waiting for the browser's 200ms delivery padding. The worker executes the actual
reference extraction order: fixed-size zero-filled output, copied capture, at
most 20ms of tail folded/clamped at the start; otherwise the reference end fade
and 10ms crossfade; then DC removal. Prefix rounding follows the unchanged
floor((targetTime - firstCapturedTime) * sampleRate) expression. Two recent input
samples are retained as POD values so a floor boundary preceding the scheduled
sample is not lost; no full pre-roll buffer or callback allocation is needed.
The take pool still bounds physical capture, including tail/prefix. Failed worker
allocation returns the reservation and preserves existing audio atomically.

DYNAMIC starts at the tap, as the current reference does (its pre-buffer does not
recover pre-tap audio). The first FINISH schedules the next bar unless the bar
ends within 50ms; the second tap forces finish now. The worker rounds the raw
length to a bar count and trims only when that rounded length is shorter than
captured audio, then applies the original 15ms crossfade and DC pass. Short or
fractional-bar takes are not padded. Mode, BPM, bar duration and origin are latched
for the active capture; changed settings affect later takes and playback without
retiming an in-flight extraction. Stop All bypasses waiting and suppresses autoplay.

Source starts use shared-grid phase, including after asynchronous worker commit.
The reference effectivePlaybackRate rule is retained for non-dynamic recorded
clips; dynamic clips keep their manual rate. Tempo changes preserve elapsed beat
phase by moving the master origin. Undo/Redo recompute the rate for restored clip
lengths. Processing/scheduling remains bounded to 20 slots and uses no locks,
allocation, deletion or full-clip scans on the callback. Hardware latency, browser
resampling/envelopes and sample-accurate DAW/MIDI clock following are not implied.

The original main buttons, number keys and shifted bank call one performance
controller. Mouse pointer capture handles release outside the button; pointer
cancel, lost capture and blur discard holds. Browser timer calls use arrow wrappers
so the WebView's Window functions never receive the controller timer object as
`this`. A >=600ms release can recover a delayed timer exactly once; cancellation
never invents a hold. The subsequent browser click is ignored for real pointer
presses, while keyboard/assistive click activation still works. Original timeline
marker rendering is reused, and visual count-in pulses the existing master module.
The frontend submits intent; sample deadlines and capture state live in C++.


Held main gestures latch their starting state before dispatching the short action.
Two message-thread timers separate the 600ms playback cut from the user-requested
4000ms deletion. Only STOP/STOP NOW origins can delete; PLAY/FINISH/CANCEL/RECORD
cannot. At dispatch the queued resolver additionally checks current state.
Monotonic elapsed time prevents early deletion if a timer fires before 4000ms;
an early callback reschedules the remaining interval. Deferred timers recover
once on release only if the full threshold elapsed. Cancellation/blur/STOP ALL
clear both timers and never recover deletion. Original EN/ES/PT manual panels
explain this policy, which supersedes the old 600ms quick-delete threshold.
Only message-thread routing changes; DSP and sample scheduling are unchanged.

Queued hold commands carry a message-thread validity predicate capturing a global
interaction epoch and per-track epoch. Dispatch checks validity immediately before
producing a command. Cancel/blur/STOP ALL and audio-generation changes invalidate
global epochs, including holds already released into the queue. Pointer cancellation
invalidates its press; DEL increments only that track's epoch and cancels its active
presses before enqueuing CLEAR. Ordinary >=4s release retains authorization until
cancelled or dispatched, so a delayed but valid deletion still works. These tokens
cannot retract a command already sent to the audio owner. No C++/DSP changes occur.

An accepted main gesture resolving during finalization returns the queue wait
sentinel. Pump puts the same item back at the head and yields; the next snapshot
poll retries. This preserves rapid record/finish/play ordering without spinning,
new timers or changed expiry. Priority STOP ALL removes unsent/deferred gestures.
The SAVING control's original appearance/disabled state remains unchanged.

Each local queued intent carries its track ID; global actions are unscoped.
Explicit DEL first cancels the track's hold epoch, then enqueues a scoped clear.
Admission removes that track's unsent intents and places CLEAR ahead of ordinary
FIFO work, after any pending STOP ALL/earlier scoped clears. Thus a finalization
wait cannot block clearing. Other tracks retain their relative order, and a
command already dispatched still completes before CLEAR. Original 128-item
capacity, expiry and generation validation remain. Global STOP ALL discards all
unsent work as before. No audio-thread or preserved reference asset changes occur.


Static SOUND count-in (2026-10-19): `SyncSettings::countInAudio` is independent
of the existing VISUAL flag. Either requests the reference 75%-bar minimum lead.
The accepted record command transfers the exact fractional target time to a
bounded audio-owned `CountIn` schedule (at most 32 cues). Timing, BPM, meter and
flags latch at arm time; subsequent checkbox/grid changes apply to the next arm.
100ms 440/880 Hz triangle cues enter device output after MASTER, following loop
input capture; MASTER metering excludes them. Audio-owned 150ms flash telemetry
updates the existing master module without browser audio or musical timers.
Same-track CANCEL/STOP/DEL and global STOP ALL/DEL ALL cancel cues; reprepare
cancels them too. Unrelated or rejected actions preserve the accepted schedule.
The two persistent wavetables allocate and populate in prepare, not process.
No project PCM persistence or external/DAW clock acceptance is implied.

The original Start Q button sends one `quantizeStart` command to the audio owner.
It rounds recorded duration to a count of sixteenth notes at the current BPM,
then rounds the phase to that grid (JavaScript positive half-up semantics).
It retains endpoint 1, the short-clip no-op and the stopped-loop guard. Playing
clips use the existing 50 ms future-source FIFO with reverse/sync latching; a
full FIFO rejects Q atomically, preserving the prior phase. No clip copies,
allocations or locks are needed. The original left/right nudges dispatch `nudgeStart` with exact direction -1/+1.
The audio owner uses recorded duration and current BPM for a 1/64-note step.
It preserves single-wrap arithmetic/endpoints and repairs multi-cycle tiny clips
with bounded modulo wrapping. Successful nudges share the same future-source FIFO;
failed edits restore metadata. Message-thread validation permits negative values
only for the signed nudge action, and rejects zero/fractional directions.

Recorded-loop waveforms use the original 720-bin ceil-partition/stereo-maximum
algorithm. The finalization worker computes immutable peaks with each clip and
assigns an identity; Undo/Redo restores the identity with its PCM. Audio snapshots
carry only the identity. A separate eight-slot SPSC queue copies at most two
fixed 720-float events per block; backpressure retries later and never blocks.
The queue is allocated during Engine construction to avoid Windows stack growth.
No pointers, allocation or PCM scan cross the callback. Generation-tagged events
populate a message-thread cache. The editor acknowledges known identities so
unchanged snapshots omit peak arrays; generation/identity matching rejects stale
content. DEL clears the identity, history restores it and reset invalidates caches.
The original committed-waveform draw block retains state colors, dim/bright bars,
white playhead and HiDPI canvas scaling. The DYNAMIC trace and raw WAV waveform
click are described below; other waveform interactions remain separate work.

DYNAMIC initial recording now uses a native 512-sample time-domain input window,
matching the reference analyser size. LiveInput is constructed off callback and
owns a zero-prefixed chronological mono ring (stereo speaker downmix) and a fixed
four-slot SPSC queue. Audio writes samples before MASTER/monitor/click output and
publishes at most one fixed event per block. A full queue drops visual telemetry;
it never waits, allocates, locks or changes capture/output. Capture-start sample
and generation tags prevent old events entering a new take. The message thread
serializes samples only for the matching current DYNAMIC recorder; finalizing,
stop, clear and reprepare suppress stale content. The editor uses the unchanged
live drawing branch, including rolling four-bar lines/count labels and the original
recording getProgress behavior when sync changes. Active capture polls at a 16 ms
budget to support responsive visual updates; other states retain 66 ms polling.
No product AudioContext is created. Browser render-quantum latency, physical input
latency and additional live visualizers are separate acceptance work.


### User RTRG source scheduling

`LoopAction::retrigger` implements the original user-level `Loop.retrigger`,
including Start metadata and the healthy graph's 5ms source deadline. The existing
immediate graph primitive is named `sourceRestart` and is unavailable through
IPC. Existing source/kernel sound tests continue to use that primitive; the
expanded Start oracle separately executes unchanged user-level RTRG.

The fixed 127-event phase queue accepts interleaved 5ms RTRG and 50ms Start
sources in deadline order, retaining rapid retriggers. All scans/shifts are
bounded; no PCM scan, allocation, deletion or lock is added to the callback.
An accepted RTRG cancels that track's older slider/Q/nudge releases to prevent a
stale phase from returning after the tap; other tracks and rapid RTRGs remain.
This is an intentional native repair of mixed pending-source behavior, not a
claim of identical overlapping WebAudio source envelopes. Full-queue rejection
preserves old metadata/sources. Panic, DEL, capture and reset ownership epochs
continue to cancel pending sources.


### Original STUT momentary source region

The existing STUT button now invokes audio-owned `stutterStart`. It evaluates the
unchanged JS graph-clock/effective-rate phase, latches a current-BPM sixteenth
fragment (first clamped to half the clip, then to a 10ms minimum and the clip tail), and
wraps the retained immutable source inside those bounds. Release restores the
full-loop bounds while keeping the actual source cursor. The original waveform
playhead separately follows the graph/master clock during STUT and after release,
until source replacement; it must not follow the repeated audio cursor. No PCM edit, undo entry,
source allocation or callback lock is involved. Fragment interpolation uses the
region's wrapped neighbour, including fractional/tiny regions and reversed
sources, rather than reading a neighbour from the full file across the cut.

Per-track lock-free revision counters provide a queue-independent release path.
Release/blur/editor close invalidate already queued starts and release active
regions at the next audio block, including zero-size processing. Frontend gesture
ownership also invalidates unsent starts after release, cancellation or deletion.
Opening/reloading an editor releases temporary regions. Native `pageAboutToLoad`
and editor destruction perform the same cancellation even if JavaScript unload
cannot deliver a request or the destination has no looper bootstrap. The frontend
skips empty documents instead of assuming the original mixer DOM exists.
STOP ALL/DEL/reset/source replacement release the temporary region. Source-change
cleanup intentionally prevents a held old source from affecting a replacement;
it does not claim identical overlapping/future WebAudio graphs.

Reference state/conditioned-source PCM tests are separate from actual WebView2
OfflineAudioContext playback tests. The latter currently accept 1x, quantum-aligned
press/release at ordinary/tail fragments with zero/nonzero graph clock origins.
Full browser envelopes/resampling, other browser engines, live driver latency and
combined unported features remain separate acceptance work.

### Original waveform-click WAV export

The original canvas retains its `Click to Export WAV` action and existing style.
`AionExportName` preserves `ProjectManager.exportLoop`'s fallback, UTF-16 ASCII
sanitization and timestamp. Read the current name input at click time, rather than
waiting for metadata telemetry. The frontend gesture FIFO orders export after
earlier NORM/history actions and waits for finalization, then resolves the latest
clip identity. The click-time filename stays fixed. DEL supersedes an unsent
track-owned export. Export itself does not change audio/Undo/Redo state or consume
an audio performance-command acknowledgement.

A separate bounded request slot crosses from message to audio. At the next block
(including a zero-length block), the audio owner validates generation and immutable
waveform identity, adds one clip lease and publishes a three-state mailbox. The
existing worker encodes PCM16 RIFF/WAVE and releases the lease. Full PCM scanning,
allocation and destruction stay off the callback. One outstanding request bounds
memory. Deletion, edits and prepare cannot invalidate pinned samples; shutdown
joins/drains a pinned export before destroying clips. A changed identity reports
failure rather than exporting an unrelated take; a changed generation cancels an
unchosen result. Paused host callbacks delay the request until the next callback.
Failed encoding preserves the current clip and history.

The message thread takes the bytes and opens JUCE's asynchronous save chooser.
Only this picker supplies a destination; IPC accepts a sanitized basename, never
a path. A background writer writes a sibling temporary file, checks write/flush
status and replaces the selected target after success. Results appear in the
existing status line. Editor destruction and native `pageAboutToLoad` cancel an
unchosen destination; sequence/lifetime checks invalidate late callbacks. Unload/
bootstrap RPCs are additional cleanup, not the navigation safety boundary. A chosen
write finishes independently. The timer sleeps when no export is outstanding.

Exports contain the stored clip, matching original `bufferToWAV`: volume, pan,
mute, solo, reverse, speed, Start/Q/nudge and STUT do not process exported PCM.
This is not wet bounce, project persistence or import. Native captures store two
channels (mono input is duplicated); the standalone encoder also retains the
reference mono header/encoding behavior.

The hardware-free host additionally observes actual output-buffer peaks and
`inspectAudioThread`'s audio-owned track/frame/master/flash data. A bounded SPSC
queue publishes only diagnostic reset and first-cue events; filesystem reporting
runs on the test host's message thread. It neither changes audio nor advances the
sample clock. The inspection method must never be called by the GUI. This avoids
mistaking a missed lossy telemetry pulse for missing audio. Normal application
processing retains its existing per-block meters and sample output.

### Loop merge

The original MERGE selector lists committed source loops except the destination.
GO enters the existing track-owned gesture FIFO and waits for earlier worker
finalization. Audio validates IDs/states/capacity and pins one immutable source
plus the existing destination, if present. The single worker clones source PCM
or copies the destination and runs the original circular mixer with offset zero
and feedback one. It does not apply capture conditioning a second time or bake
in source/destination playback controls. The source lease is released on the
worker; only copied identity/metadata fields cross back to audio.

Audio commits only to the destination revision that requested the edit. Existing
destinations retain length, source phase and playing/stopped state; one previous
clip enters the original local/global history. A playing reversed source keeps
its independent old clip until replacement, as in the reference graph. A clone
keeps the destination's controls, copies source BPM/dynamic flags and stays
stopped without a new history entry. Failed allocation preserves PCM/history.

Successful commits publish a monotonic completion serial and source identity.
The frontend uses the original confirmation text after 50ms. Its optional clear
command is validated again by audio against the completion, source waveform,
clear epoch and a noncapturing source state. Stop/panic invalidates completion
notifications; generation/editor/clear guards prevent stale prompts. Undo/Redo
or another successful destination PCM edit also invalidates completion, so a
delayed confirmation cannot clear a source after the merge has been undone. These are
safety repairs to the original delayed clear, which could erase a later take.
No real-time scans, allocation, file IO or locks were added. The bounded snapshot
queue is allocated during Engine construction to keep growing telemetry off
Windows' limited stack.

### Native MIDI looper controller

Processor copies at most 256 short MidiBuffer events into fixed storage and
passes their sample offsets to Engine. The original incoming MidiBuffer remains
available to hosts. MidiController owns fixed press/deadline/task arrays and
bounded SPSC configuration/learn queues; audio dispatch shares the existing loop
action path and worker-finalization rules. Realtime cancellation uses atomics.
No editor is required for performance. Device routing/masks, XML, learn-result
validation and state persistence run off audio; a cached atomic input-ready flag
preserves the standalone input gate without querying device masks on processBlock.

The producer serializes immutable settings, validates all 33 slots and rejects
omni/channel overlaps before queueing. Learn consumes the triggering message and
publishes a token/generation-tagged result; only the message owner accepts the
new binding. APVTS XML includes enabled/bindings; legacy state receives defaults,
and malformed MIDI state is rejected without partially replacing APVTS. Native
standalone uses JUCE's existing device-manager/player MIDI route; plugins receive
host MIDI and never open physical ports themselves.

The preserved mapping-table renderer is extracted into a native view adapter;
original resources/ui assets remain byte-identical. The bridge supports MIDI
configuration, device routing and bounded status. An acknowledgement fence keeps
old native mode snapshots from undoing newer keyboard/mouse OD/SUB changes.
Notes support held actions, PC is a pulse and CC requires zero to rearm. Continuous
parameter/expression learn, synth MIDI, clock I/O and gamepad remain unported.

Identical mapped Program Changes on the same channel/target within 20ms are
merged into one pulse, anchored to the first packet. This repairs a physically
observed triple-PC foot-controller burst. Eight fixed raw events with sample
timestamps are retained in native diagnostics; JSON construction stays off audio.

### Continuous MIDI loop volume and pan

MIDI settings version 2 extends the fixed binding array to 73 slots: original
transport slots 0..32, loop volume 33..52 and pan 53..72. Continuous targets accept
only CC, with overlap checks shared with button mappings; one CC cannot silently
perform both a transport action and a continuous control. Version-1/legacy MIDI
state retains its 33 original assignments and initializes extra slots unassigned.
No original default effect CC mappings are activated for unported effects.

The audio owner maps CC volume to value/127*2 and pan to floor(value/127*10),
matching the original UI setter's parseInt. Zero and repeated positive values
are continuous controls, without press slots/hold timers. Values dispatch at the
MidiBuffer sample offset through existing LoopBank control/smoothing. Learn
accepts CC zero and consumes the learn event; the message owner validates and
acknowledges the mapping through the existing bounded configuration queue.
Subsequent movement uses a bounded audio-owned provisional target until the
message owner acknowledges the configuration, so events in the same audio block
are not discarded. One linear scan of the fixed binding array rejects conflicts
before provisional use; persisted settings remain owned by the message thread.
Mode-only updates preserve the provisional target. Token/target/generation or
binding changes, panic, disable, overflow and prepare invalidate it.

Original volume/pan slider right-clicks initiate CC learn, with the original
magenta outline. Escape or a native message-thread 10s deadline cancels it;
navigation/editor teardown retains native cancellation. Shift+right-click clears
only the selected binding. The existing MIDI table/layout stays unchanged, with
binding details in slider tooltips and the existing status/manual panels.

### Ordered MIDI enable/disable gestures

The existing native button sends a relative toggle request. Processor resolves
it from the latest accepted desired MIDI settings while holding the existing
non-audio configuration mutex, then queues an immutable configuration. Multiple
clicks before a new audio snapshot therefore retain their order. The existing
explicit enable(bool) operation remains idempotent and backward compatible.
Toggle and explicit enable both cancel pending learn and its deadline. The UI
continues to render acknowledged audio state, with no new optimistic state or
layout. This concerns the native enable/disable extension; the original browser
button requests Web MIDI access rather than implementing a disable toggle.

### MIDI learn cancellation while audio is paused

Learn cancellation has a dedicated atomic revision, independent of performance
panic. The audio owner consumes it after queued configurations so a full queue
cannot revive a cancelled learn or release an unrelated held SUS recording/mute.
Learn token/target/generation and mixer-binding changes clear provisional learn
ownership only. Enable changes and transport-binding replacement retain global
performance cancellation; panic, device removal and overflow are unchanged.
Held-note deadlines, pending tasks and PC burst suppression survive slider learn.

Escape is a cancellation intent, not an operation gated by the last audio view.
The capture-phase key listener sends cancelLearn before a loop-name field stops
key bubbling; unrelated keys keep existing field/shortcut isolation. The native
RPC uses the same cancelMidiLearn path as editor close and timeout. If its full
immutable configuration cannot be queued, that existing path advances the desired
learn token/clears the target and publishes the atomic cancellation revision.
On resumed processing, stale queued learn configurations cannot reactivate it;
ordinary new learning remains available afterwards.

The displayed learnTarget comes from accepted message-owner settings under the
non-audio settings mutex, so the indicator clears without another audio callback.
Enabled/mode/action/audio telemetry retain their existing audio-owned reporting.
No DSP algorithm, callback allocation/locking or UI layout was added.

### Owned CC release during learn

Slider learn consumes candidate packets, including zero, and validates duplicate
mappings off audio. Before that interception, a CC zero releases any already-held
performance action with the same kind/channel/key. This also applies while an
invalid provisional mapping awaits rejection. It neither starts a new action nor
bypasses duplicate validation. Ordinary continuous-parameter dispatch order stays
unchanged; storage and release scans remain fixed and bounded on the callback.

### Cancellation of captured MIDI learn results

Each internal learn result carries the audio owner's lock-free cancellation
serial. Clearing learn/provisional ownership advances that serial. The message
owner checks it when receiving a result and again before accepting a pending
result; a cancelled capture uses the existing learn-cancellation path instead of
updating saved mappings. This fence is independent of the bounded snapshot queue,
which can contain only pre-panic views. Token/generation/target validation remains
in place, and mappings already accepted before cancellation remain intact.
The serial is internal; saved-state version and frontend protocol are unchanged.

### Original lost-NoteOff recovery

A repeated loop NoteOn is suppressed until its existing press is strictly older
than ten seconds. A fresh press after that point discards the expired entry and
runs the current loop action, matching original App.handleInputPress. This is
sample-clocked and bounded; it does not synthesize NoteOff, automatically finish
long recordings, extend the threshold on repeats, or change CC edge/PC pulse or
global mode-note handling. Accepted deferred actions keep their existing FIFO
and source/clear-generation guards. No callback storage allocation is introduced.

### Global MIDI mode notes

The original handler dispatches OD/SUB/SUS directly, outside the loop press map.
Native positive NoteOns for these three targets now toggle immediately without
claiming a held-press slot or waiting for NoteOff. NoteOff and velocity-zero do
nothing to these modes. Loop note debounce, held-loop release and stale recovery
are unchanged. Learned global CC bindings keep positive-edge/zero rearm, and
Program Changes keep their first-packet-anchored burst window. No DSP, IPC schema,
APVTS state version or interface change is needed.

Global NoteOn routing resolves the current mapping before held-loop debounce.
Cancellation restores momentary actions and immediately retires Note entries,
matching original stopAll and freeing even a full 64-Note pool. A late old NoteOff
without a new press is ignored; a fresh NoteOn owns a new gesture immediately.
Suppressed CC entries retain their zero-before-positive rearm requirement. Global
OD/SUB/SUS routing still bypasses ordinary loop debounce. Active, uncancelled loop
notes retain normal debounce and strict >10s missed-release recovery. The original
press array remains bounded and no callback storage/locks are added.

### Browser document / native completion correlation

Each bridge document creates a private correlation token; its local numeric
request IDs may restart on reload. The message-thread processor echoes a valid
optional `_aionSession` (1..128 characters) on both successful and failed replies.
The bridge accepts only the current token and a pending ID, then removes that
private field before resolving the existing UI response object. Old-document,
missing-envelope and duplicate/unknown completions cannot resolve a current
request or clear its deadline. The 128-pending bound, five-second timeout and
pagehide rejection remain intact. UUID generation uses platform crypto with
getRandomValues and non-security fallback paths for older browser environments.

This token correlates responses; it is not authentication and does not cancel
already accepted audio/native commands. Generation/expiry checks, export picker
sequence guards and native navigation cleanup remain independently required.
Direct native clients may omit the token for legacy requests. Nothing is added
to APVTS state, audio queues or processBlock; JSON/string handling stays off audio.

A failed synchronous backend send never becomes an in-flight request. Serialization
(including circular payloads or throwing getters) and transport exceptions remove
that request's pending entry and timeout immediately, then reject with the same
error. Ordinary native responses still own their existing five-second deadline.
This preserves all 128 slots for valid recovery requests after failed sends.


## Validated host transport observations (22 October 2026)

`processBlock` reads `AudioPlayHead::getPosition()` once, exclusively on audio.
A fixed POD `Transport` captures callback-start local frame, host PPQ, signed
sample/seconds position, BPM, meter, last-bar and loop boundaries, and play/record/
loop flags. Core validation requires finite numbers, positive tempo and meter,
and a finite increasing loop interval. Negative timeline/preroll positions and
fractional tempos remain valid. Missing/invalid optional fields have presence
flags; they never masquerade as inferred host tempo/position. Host/position loss
and prepare clear old observations. Loop-active state remains independent of
whether the host supplied valid loop points.

The existing construction-time heap SPSC snapshot includes the entire observation
alongside its generation/audio frame. A slow editor may lose telemetry, as before,
but cannot pair a new host position with an old audio block. IPC `hostTransport`
uses null for unavailable optional fields. Its `callbackFrame` is local block
start, whereas snapshot `frame` is local block end; `samplePosition` is the host's
signed timeline, not the local processing clock. `available` means PositionInfo
was supplied, not that a DAW sync source exists: the pinned JUCE Standalone
AudioProcessorPlayer supplies sample/seconds counters without musical timing.
Future arbitration must examine actual timing availability, not this bit alone.
Existing snapshot generation/
audioReady fencing still applies. JSON/object creation remains on the message
thread; no new queue producer, audio allocation/free or lock is introduced.

Research: [JUCE PositionInfo](https://docs.juce.com/master/classjuce_1_1AudioPlayHead_1_1PositionInfo.html)
explicitly models optional host timing at callback start. [VST3 ProcessContext](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/structSteinberg_1_1Vst_1_1ProcessContext.html)
and [CLAP transport events](https://github.com/free-audio/clap/blob/main/include/clap/events.h)
provide validity/state flags; use JUCE's wrapper translation rather than reading
host APIs on UI or inventing timing for absent fields. The pinned local JUCE
VST3 wrapper already requests cycle and time-signature ProcessContext fields.
CLAP sample-offset tempo
updates/ramps and wrapper-specific behavior need separate sync/host acceptance.

This is an observation boundary for the future transport arbiter, not completed
DAW synchronization: internal BPM/grid/source scheduling remains user-controlled.
Host start/stop/seek does not yet schedule loop actions, MIDI clock is unported,
and fake-head tests do not certify REAPER/Ardour or all plugin wrappers/platforms.
The original UI and its controls are unchanged.


## Original keyboard missed-release recovery (22 October 2026)

The unchanged App.handleInputPress allows a fresh press to replace an entry only
strictly after ten seconds. The native performance adapter previously had two
unconditional duplicate guards and could strand a take after a missed key-up.
It now resolves duplicate loop presses at the performance owner: <=10000ms is
still held, >10000ms invalidates that key's old callbacks/queued cut-delete
ownership and performs the current main action with a new press. It neither
releases audio as a side effect nor expires a long intentional hold by timer.
Ignored repeats/modifiers/text focus never refresh the stored age. Normal physical
code identity, Shift+Digit release and the user-approved four-second STOP deletion
remain unchanged; unrelated held keys retain ownership.

Research: [KeyboardEvent.code](https://developer.mozilla.org/en-US/docs/Web/API/KeyboardEvent/code)
identifies the physical key independent of modifier-derived text; reuse that
existing identity. [Performance.now](https://developer.mozilla.org/en-US/docs/Web/API/Performance/now)
provides monotonic elapsed time; reuse the existing native hold clock rather
than adding a wall-clock timeout or a second time source. The behavioral oracle
is the unchanged original keyboard dispatcher/press method, including exact
10000/10001ms boundaries. This is recovery on a fresh event, not a ten-second
recording limit. Keyboard SUS/custom key mapping remain separate migration work.


## Framed MIDI panic validation (22 October 2026)

CC120/123 cancellation now follows the same seven-bit data validation as other
controller events. Previously that fast path ran before validation, so a framed
host CC packet with an invalid high-bit value could finish an active SUS capture
or cancel pending learn. Reordering the existing checks rejects it before any
performance/learn cancellation. Diagnostic observation may still record the raw
packet; it cannot execute an action. No storage, queue, callback allocation or
lock is added. Valid Note/CC/PC dispatch, pending/continuous learn and panic
ordering retain their previous behavior.

Research: the [MIDI Association message summary](https://midi.org/summary-of-midi-1-0-messages)
defines seven-bit CC data, including channel-mode messages. This validates
already-framed JUCE host messages; serial-wire parsing and interleaved realtime
bytes belong upstream. Existing native acceptance of any seven-bit value for
CC120/123 and global cancellation are preserved. This is not a claim of complete
channel-mode conformance or new MIDI clock functionality. The original UI,
controller assignments and valid MIDI behavior remain unchanged.


## Original numeric keypad dispatch (22 October 2026)

The original handleKeyboardPress looks up event.key in the default mappings;
its Shift bank fallback is explicitly restricted to main-row Digit codes. The
native adapter previously combined Digit and Numpad code matching, so NumLock-off
Insert/End/etc. could record a loop and Shift+keypad selected the upper bank.
Numpad dispatch now requires a numeric key value and uses that reported digit,
while main-row Shift handling remains unchanged. Release ownership still uses
physical code, so a changed NumLock/Shift state cannot strand a press timer.

This follows the [W3C keypad code table](https://www.w3.org/TR/uievents-code/),
where a keypad code identifies a physical key shared by numeric and navigation
functions, and the [UI Events key/location specification](https://www.w3.org/TR/uievents/).
No DSP, native routing, MIDI binding, keyboard mapping persistence or UI markup
changes are involved. Keyboard SUS/custom mappings remain separate migration work.
The original dispatcher oracle and actual native WebView2 record/playback tests
cover this fix; they do not prove physical keyboard behavior on every OS/layout.


## Zero-sample MIDI control callbacks (22 October 2026)

[JUCE processBlock documentation](https://docs.juce.com/master/classjuce_1_1AudioProcessor.html)
explicitly permits zero-sample buffers and describes MIDI timestamps relative to
the block. [Steinberg's processor contract](https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical%2BDocumentation/API%2BDocumentation/Index.html)
also describes zero-buffer parameter flushes. Neither is evidence that a specific
DAW delivers a particular MIDI flush sequence; actual wrapper/host tests remain.

Native policy accepts offset-zero MIDI in a zero-sample callback. Both the JUCE
adapter and core validate the same boundary. The audio owner dispatches those
events and bounded MIDI tasks at its unchanged frame, without rendering samples,
advancing gain/source/capture/clock positions or draining ordinary UI loop/gain
queues. Explicit MIDI Stop still purges pending performance commands through its
existing panic path. Empty zero callbacks retain their prior observation/config/
worker-poll behavior. Positive offsets in zero blocks, negative adapter offsets,
unsorted nonzero spans and the existing 256-event bound remain rejection paths.

Previously offset zero was classified as overflow in a zero block: a harmless
packet could cancel SUS capture/Learn, while an intended MIDI Stop was dropped
before dispatch. This fix adds no queue/storage, allocation, lock, UI or binding.
Existing event semantics are reused; the original browser has no processBlock
zero-buffer API, so this contract is native-host compatibility, not a new JS DSP
parity claim or MIDI clock/host transport scheduling implementation.

## Independent per-loop MIDI MUTE (24 October 2026)

Original main MUTE/UNM and LIVE M buttons share discrete targets 73..92. Existing
0..32 transport/mode, 33..52 volume and 53..72 pan targets retain their indices.
Version 3 saves 93 bindings; explicit legacy version 1/2 loads consume 33/73 and
initialize new slots to zero. Invalid/future states retain the previous state.
APVTS parameter identities and plugin audio/MIDI ports are unchanged.

The audio-owned controller reuses LoopAction::mute, fixed Press storage and the
bounded configuration queue. buttonOnly owners retain their actual loop index
for panic/deletion cancellation but bypass main-button hold actions and SUS
restoration. Changed MUTE bindings retire only their own owners and PC cache;
suppressed CC owners require zero before reuse. Learning/acknowledging a MUTE
binding must not finish a held main SUS recording. Only targets 33..72 accept
continuous CC zero as a Learn packet. Serialization remains outside the audio
callback: JUCE documents that copyState/replaceState use locks and are unsuitable
for real-time processing ([APVTS reference](https://docs.juce.com/master/classjuce_1_1AudioProcessorValueTreeState.html)).

Shared status helpers retain original buttons and expose bindings/learning via
tooltips and outlines. Initial muted snapshots must bind UNM as well as MUTE.
Per-property colour updates preserve the MIDI outline during snapshot refresh.
This extends controller access to the existing mute action; it does not replace
its DSP envelope or claim new browser-envelope equivalence.

## INPUT strip MIDI mapping (20 December 2026)

The native INPUT mixer strip reuses the existing mapping UI for its five
existing controls (trim, fader, pan, mute, solo); no visible control is added.
Targets 179..183 follow Griz. Trim/fader/pan are continuous CC controls; mute
and solo are discrete latched buttons. MidiSettings version 14 saves 184
bindings, while versions 1..13 load exactly their historical prefix and leave
the appended input slots unassigned.

Audio-thread MIDI never edits the message-owned mixer state directly. It pushes
a fixed-size MidiInputIntent into a construction-time SPSC queue; the existing
message MIDI service resolves mute/solo toggles against the authoritative
`mixerSettings` and applies continuous values through the existing
`configureMixer` path. This keeps saved state, snapshots and project autosave
coherent without allocating or locking on the callback. Input mute/solo owners
share the existing latched MUTE press pool, but they never enter loop
transport, SUS restoration, hold-cut or four-second delete ownership.
Rebinding retires only the affected owner; a suppressed CC owner still needs
zero before it rearms.

## REAPER Program Change compatibility gap (24 October 2026)

Actual 1x MIDI renders now test the production VST3/CLAP wrappers. Channel-16
Note/CC control reaches the looper, but VST3 PC0 MUTE does not toggle: the muted
window remains audible. The same PC/repeat/release workflow passes in CLAP.
Do not infer wrapper compatibility from an injected juce::MidiBuffer test.

Steinberg maps Program Change to a parameter flagged kIsProgramChange and a
ProgramListInfo, separately from Note events and CC mapping
([official MIDI concepts](https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical%2BDocumentation/About%2BMIDI/Index.html)).
The pinned JUCE wrapper creates its program parameter when getNumPrograms()>1;
Aion currently exposes one program, and its setCurrentProgram is a no-op. Inspect
[pinned wrapper source](https://github.com/juce-framework/JUCE/blob/3fb5cbc0340758596dac39f7c8de47d562b4896e/modules/juce_audio_plugin_client/juce_audio_plugin_client_VST3.cpp).
This identifies the missing compatibility path; it does not prove a proposed
repair works. LegacyMIDICCOutEvent conversion alone does not make REAPER send PCs.

The next repair must preserve all sixteen channels, every accepted sample offset,
repeated identical PC0 taps and anchored 20ms burst suppression. Existing APVTS
IDs and saved mappings must remain compatible. A preset-menu callback that loses
channel/offset, coalesces equal values, reacts to state recall or fabricates preset
switches is insufficient. Keep the real-host failure until a bounded wrapper
bridge passes it and the older MIDI/audio/validator gates. No such production
bridge is implemented by this diagnostic increment.

Recording finalization uses a worker. An unpaced offline render can consume many
virtual audio milliseconds before that worker commits a take. The new MIDI host
gate verifies project render speed 1x plus elapsed time; full-speed offline
recording/finalization remains a separate unresolved contract. It must not be
fixed by sleeping, allocating or waiting on the audio callback.

## Bounded per-channel VST3 Program Change repair (24 October 2026)

The preceding diagnostic gap is repaired by a generated wrapper copy; the pinned
JUCE checkout is unchanged. cmake/Vst3Programs.cmake replaces only this project's
VST3 client source with the generated translation unit. Generation checks the
normalized upstream SHA256 and every replacement anchor, including under Python
optimization, and retains JUCE's original license header. Dependency/version
updates require deliberate review and fresh acceptance rather than silent patching.

Sixteen hidden VST3 parameters use IDs 0x6a500000..0x6a50000f, with channel units
0x6a510000..0x6a51000f and program lists 0x6a520000..0x6a52000f. getUnitByBus maps
event input bus 0's sixteen channels to these units. Each list names the 128 MIDI
PC commands; it does not create 128 application presets. Aion's getNumPrograms
remains one and setCurrentProgram remains a no-op. Existing parameter IDs/order,
APVTS, state version 3, bindings and HTML/CSS remain unchanged.

The audio wrapper reads every program queue point, including equal values, and
converts its channel/normalized number/supplied sample offset into the existing
MidiBuffer path. The existing audio-owned MIDI engine retains Learn, matching,
20ms burst filtering and loop actions. Vst3ProgramRouting.h validates finite
0..1 normalized values, offsets and reserved IDs without allocation. A shared
256-point budget bounds all program queues; excess sets OverflowSink's lock-free
atomic flag. The processor rejects that callback's entire MIDI command set using
its existing overflow/cancellation policy while retaining raw MIDI pass-through;
prepare resets the flag. No fabricated MIDI events, preset calls, locks or UI RPC
are used. The wrapper reserves 8192 MIDI bytes during prepare for bounded routing;
this is not certification of arbitrary oversized framework MIDI allocation paths.

The real REAPER matrix now includes Note/CC and sixteen channel-specific PC0 MUTE
plus PC127 record/finish routes, duplicates, every other wrong-channel PC0,
unmapped PC64, recovery and saved-assignment/item reopen. Existing seven monitor
renders remain unchanged. PC-driven VST3 capture measured 7168 frames for the
nominal 7200-frame interval; this host-format path is not certified sample-accurate.
The bridge preserves supplied offsets in portable 64/128 tests. Phase acceptance
uses an exact uniquely identified pre-mute period and compares recovery four
cycles later; the original Note-timed fixed-period gate remains and raw-MIDI CLAP
must retain its 7200-frame period. Full-speed offline finalization remains pending.


## Offline worker completion (24 October 2026)

Live audio keeps the existing bounded queues and asynchronous immutable-clip
transfer. For host-declared offline rendering only, the processor passes JUCE's
isNonRealtime flag into Engine::process. The render owner waits for the existing
worker to publish its result, then consumes it without advancing audio time.
Clip allocation, editing DSP and destruction remain worker-owned. This exception
was explicitly approved by the user; it does not add waiting to live callbacks.

Commit boundaries include ordinary commands, each queued MIDI task, zero-sample
MIDI flushes, and scheduled/capacity-triggered finishes inside LoopBank::tick.
The bounded MIDI FIFO resumes at the same sample after a worker commit, retaining
its 128-task limit. No persistent render-mode field, new UI, APVTS parameter,
MIDI assignment or serialized state change is needed. An unknown mode remains
realtime; hosts must correctly declare offline processing for this behavior.

The worker wait is conditional on an actual pending job, rather than pacing the
whole render to 1x. Existing worker exception handling publishes failed results
through the same ownership/cancellation path. There is no artificial audio delay
or sample-clock advance while waiting. Host process supervision in the REAPER
harness retains its timeout; this is not a promise of a bounded offline wall time.

JUCE documents [isNonRealtime](https://docs.juce.com/master/classjuce_1_1AudioProcessor.html)
for offline rendering. Steinberg's [processing modes](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/namespaceSteinberg_1_1Vst.html)
permit offline processing to wait for background streaming while requiring live
processing to run promptly. Prefetch alone must not activate this exception.


## Keyboard retrigger repeat routing

The presentation adapter routes the original unmapped '/' and NumpadDivide
shortcuts before ordinary loop-key repeat suppression. Existing modifier and
text guards stay ahead of dispatch. It uses the same native RTRG command and
selected-loop route as before; no DSP, worker, APVTS, MIDI or bridge protocol
change. Repeated shortcuts never create held cut/delete timers. Original markup
and assets remain unchanged. Keyboard SUS, custom mappings and broader selection
parity remain independent migration work.


## Keyboard Multiply repeat routing

The native performance adapter now handles the original unmapped backslash
shortcut before generic loop-key repeat suppression. It invokes the existing
Multiply command: the production processor chooses interactive capture with live
input or the existing instant fallback; repeated input can finish capture. No
new C++ command, state schema, worker path, UI layout or DSP algorithm is added.
Existing command/FIFO/finalization, varispeed and ownership behavior stays intact.
The shortcut creates no held cut/delete timer. Custom mappings and keyboard SUS
remain separate from this default-key repeat repair.


WAV picker lifecycle: native WebEditor navigation and destruction own cancellation.
The existing navigation hook uses JUCE's
[pageAboutToLoad callback](https://docs.juce.com/master/classjuce_1_1WebBrowserComponent.html).
The frontend issues no bootstrap/pagehide cancelExport RPC, since an unscoped
late cleanup request could cancel a newer chooser. The public explicit Cancel
operation and existing native sequence/lifetime guards remain available. A
selected background write keeps its existing completion policy.


Meter calculation foundation: core/MeterFollower.h ports complete readMeter math
with a fixed 128-observation history, readonly Float32-equivalent input span and
caller-owned stable context/analyser/data identities. Its single owner supplies
capture and audible clocks; it queries no browser/device and allocates no storage
during construction/update/destruction. Work is capped at 32768 samples; an
oversized caller window preserves the previous state. The cap follows the
[Web Audio analyser bound](https://www.w3.org/TR/webaudio/#dom-analysernode-fftsize).
No production processor/IPC/UI currently calls this component. Actual native
window collection, downmix, source lifecycle and audible-latency scheduling are
separate integration work; existing meter placeholders remain unchanged.


Native raw meter tap (24 October 2026): core/MeterWindow.h collects rolling
2048-frame mono windows after each loop's gain/pan, before the loops enter the
MASTER/monitor/metronome mix. Stereo mixes as L/2 + R/2. The size and signed
downmix follow the original analyser and the
[Web Audio analyser contract](https://www.w3.org/TR/webaudio/#AnalyserNode).
Twenty fixed windows live in construction-time heap storage to avoid growing
the Windows callback stack. Clear and prepare reset them; zero-frame callbacks
preserve them. Engine's copyLoopMeterWindow is an audio-owner-only inspection
API, not a thread-safe UI read. Collection is passive and does not modify PCM.
No production MeterFollower call, EngineView/JSON field or renderer change is
introduced. Source identities (including retriggers and disconnected tails),
bounded timestamped transfer and audible-time selection remain integration
gates before the existing original meter renderer can consume these windows.


Raw meter ownership transfer (25 October 2026): core/MeterTransfer.h provides a
construction-time heap SPSC queue with seven usable complete PCM packets and
separate producer/consumer scratch. Engine's message owner requests tracks with
requestLoopMeterWindow; repeated requests coalesce into a lock-free 20-bit mask.
At callback end, at most two windows are copied with their local exclusive
endFrame, sampleRate, generation, clearEpoch and waveformId. These are local audio
timestamps, not host seek positions, source identities or measured audible time.
Round-robin pending requests survive queue-full; unread PCM is never overwritten.
Recovery copies the current tap instead of replaying the failed scratch packet.
No request means no PCM copying/publication.

popLoopMeterWindow is message-owner-only and filters reset generations with at
most seven pops, preserving the caller's output on failure. Prepare cancels
requests, not queue contents/indices, so it cannot steal consumer ownership.
Before any future renderer use, compare epoch and clear/clip stamps against a
coherent current view. A pop's generation sample cannot certify freshness after
a concurrent/later prepare; refresh requests after reset. Clip identities also
do not cover play/retrigger/analyser lifecycle, which remains separate work.
EngineView/JSON, original UI and production MeterFollower stay unchanged. The
[JUCE single-reader/single-writer FIFO model](https://docs.juce.com/master/classjuce_1_1AbstractFifo.html)
supports the ownership pattern; the existing portable SpscQueue supplies storage
and acquire/release publication without introducing JUCE into the core.


Native source revision (25 October 2026): each audio-owned Track now carries a
sourceRevision, copied coherently to LoopView and MeterWindowEvent. Unlike the
phaseEpoch cancellation fence, it changes when the native source actually starts,
is replaced at a phase-event deadline, stops, clears or resets. A queued restart
or stop does not change the token early; cancelled events cannot change it later.
Ordinary controls, STUT region changes, reverse latching and NORM retain it until
an actual source transition. This is runtime metadata, not saved project state.

sameLoopMeterSource compares generation, track bounds, clear epoch, stored clip
identity and source revision against an immutable EngineView. It detects an old
packet after stop/replay or same-clip retrigger even when its clip/clear/generation
are unchanged. It is an identity predicate, not a complete permission to render:
graph availability and desired audible frame must still be established. An empty
raw window can match an empty track. Stored clip identity is also distinct from
the buffer retained by a playing reversed source after NORM.

The unchanged original AudioGraph.retrigger creates a new buffer source while
preserving the analyser and Float32 data array. Consequently the native revision
must NOT be used as MeterFollower's analyser/data identity or reset the rolling
2048-frame window. Original Loop.play after teardown builds a fresh analyser;
Loop.stop retains it until teardown (25ms immediate, scheduled deadline +50ms),
and main.js gates reads on its five active states and a non-destroyed graph.
Disconnected inputs need explicit gating rather than assumptions about retained
samples; see the [Web Audio analyser contract](https://www.w3.org/TR/webaudio/#AnalyserNode).
The revision marks native applied audio transitions, not the earlier JS source
object allocation time. Full graph-lifetime/teardown mapping and audible-time
selection remain separate integration work; UI/JSON/MeterFollower are unchanged.

LoopMeterGraph (25 October 2026) composes explicit successful graph-lifetime
notifications with MeterFollower. It owns no device, clock, native Engine graph,
timer or heap storage. Healthy source retrigger needs no graph notification;
fresh graph construction assigns fresh analyser/data tokens. Teardown detaches
the analyser while retaining data and decay history. Original clear resets meter
history only with an attached analyser; clear after teardown retains the holds.
Stop returns a timer request (25ms immediate, future deadline +50ms); only the
event owner delivers teardown. Audio-clock progression must not invent timer
delivery. Playing while stopping cancels it, but playing after an intervening
queued state change retains the original pending timer, matching the reference.

Observation uses the original five-state/non-destroyed graph gate. When PCM is
required, callers must supply exactly 2048 samples bearing the current graph's
data token; stale/short windows fail without modifying history or cached values.
Context identity, running status, audio time and audible time remain supplied
inputs. sourceRevision is not this graph token. Production graph notifications,
graph-tagged PCM ownership, audible-time transfer and renderer wiring are still
pending: this tested composition is not called by Engine, IPC or the frontend.

PlaybackClock.h (25 October 2026) supplies the original audible-time selection
policy to a LoopMeterGraph observation overload. A coherent PlaybackClockInput
contains local audio seconds, an optional correlated output timestamp and
monotonic performance milliseconds, plus supplied base/output latency seconds.
The calculation never queries a device/host/OS clock. Valid initialized output
timestamps take precedence, extrapolate by elapsed milliseconds, then clamp to
[0,currentTime]; otherwise sanitized latencies are subtracted once. Missing
contexts yield zero. Invalid/nonfinite/overflow values follow the original
fallback; unavailable or throwing timestamp/performance IO is represented as
hasOutputTimestamp=false by the future adapter. Estimates may move backwards;
MeterFollower's existing hold-time handling remains responsible for jitter.

This is visual selection, never the audio scheduling clock or timer owner.
The [Web Audio output timestamp contract](https://www.w3.org/TR/webaudio-1.0/#dom-audiocontext-getoutputtimestamp)
defines the correlated audio/performance origins and warns against estimating
latency from their difference. Native acquisition, validated clock transport and
graph notification/PCM binding still require implementation and acceptance;
neither DAW seek positions nor guessed device latency are substituted here.
No production Engine, processor, IPC or renderer caller enables this policy yet.

Raw native callback clock (25 October 2026): processBlock now copies the optional
JUCE PositionInfo hostTimeNs getter from the existing single playhead observation.
The [JUCE API](https://docs.juce.com/master/classjuce_1_1AudioPlayHead_1_1PositionInfo.html)
describes callback timing; it does not promise this is an audible-output timestamp
in the same origin as a UI performance clock. The pinned AudioProcessorPlayer
also forwards an optional device callback hostTimeNs through its playhead in
Standalone mode. Missing timestamps stay explicit, and engaged zero remains
distinct from missing. Nanoseconds stay uint64, including values above 2^53;
there is no lossy JSON or double conversion.

CallbackClockStamp binds that optional raw value to the Engine's local callback
[beginFrame,endFrame), rate, generation, nonzero callback serial and offline flag.
The stamp is embedded in EngineView and each on-request MeterWindowEvent through
the existing bounded SPSC queues. It adds no clock query, lock, wait or allocation
to processing. Serial distinguishes consecutive zero-sample callbacks even when
frame, rate, source and generation are unchanged. A host observation with the
wrong callback-start frame is not attached; prepare resets the observation.
Offline timestamps are retained as raw metadata, not used for live interpolation.

sameLoopMeterCallback validates exact view/packet callback pairing and internal
frame/rate/generation consistency. It is not an active/audible permission; source
identity, actual graph ownership, current Engine generation and audible selection
remain separate responsibilities. Queue saturation preserves old complete tuples
and recaptures fresh data after recovery. Audio-owner inspection is diagnostic
only; UI code must consume snapshots. No callback clock is exposed in frontend
JSON or fed to PlaybackClockInput: native output latency/origin correlation and
graph/renderer integration still require acceptance.

Prepared Standalone output latency (25 October 2026): prepareToPlay reads the
owned AudioIODevice's current sample rate and getOutputLatencyInSamples through
a small native IO adapter. An ownership check prevents plugin instances from
borrowing another processor's Standalone device. Missing devices or thrown
queries remain unavailable; no input latency or plugin processing latency is
substituted. A controlled OutputLatencyReader is an optional native test seam;
it is never exposed through IPC or invoked by processBlock.

Engine::prepare validates the report against its normalized prepared sample
rate. Negative sample counts, nonfinite/mismatched rates and missing reports
become unavailable; an explicitly reported zero remains available. The report
is immutable during that generation, replaced on the next prepare, and copied
as hasOutputLatency/outputLatencySamples in each CallbackClockStamp. Existing
view/PCM snapshot queues carry both fields together without audio-time driver
queries or allocation; exact callback pairing also compares these fields.

The [JUCE output-latency contract](https://docs.juce.com/master/classjuce_1_1AudioIODevice.html)
describes delay from callback delivery to playback in samples. We preserve the
report instead of treating it as a physical measurement or immediately mapping
it to the render-end frame. Callback-edge origin, block lead, wall-clock/output
correlation and live device behavior still need validation before an audible-
time adapter is enabled. No PlaybackClockInput, renderer or JSON consumer uses
this metadata yet; no audio scheduling or saved parameter/MIDI state changes.

Callback-edge alignment model (25 October 2026): CallbackAudibleTime.h accepts
an explicit correlation between one complete callback stamp and its output-
delivery entry on an owner-assigned monotonic clock. Consumer observations must
use that same nonzero origin and current engine generation. Raw hostTimeNs is
never interpreted as this clock. Under the JUCE reported-latency contract, the
estimate in seconds is:

```text
clamp((beginFrame - outputLatencySamples) / sampleRate + elapsedSinceEntry,
      0, endFrame / sampleRate)
```

Starting from endFrame instead
would lead by one rendered block; clamping the signed startup offset before
adding elapsed time would advance during initial device latency.

This pure, allocation-free model rejects missing latency, offline/empty blocks,
mismatched stamps/origins/generations, backwards or nonfinite wall observations,
unrepresentable seconds and frame indices above 2^53. Failure preserves the
previous result. Delayed consumers saturate at the available rendered end; this
does not assert that a device is still running. It has no production caller and
does not supply a Web Audio output timestamp or alter PlaybackClock's original
getter policy. Real IO must establish a delivery-edge correlation first; device
drift/xruns, graph binding and visible meter integration remain unverified.

Processor-entry observation (25 October 2026): the first operation in
AionProcessor::processBlock samples JUCE's high-resolution millisecond counter
and converts to seconds. prepareToPlay warms the same reader before callbacks.
An immutable noexcept function pointer provides a controlled native test seam;
there is no IPC configuration, dynamic callable allocation or device query.
ProcessorClockObservation is carried inside the exact callback stamp, view and
requested PCM packet. Missing, negative or nonfinite readings normalize to an
unavailable zero; known zero is valid. Prepare clears the entire old stamp.

The [JUCE counter](https://docs.juce.com/master/classjuce_1_1Time.html) has its own
monotonic origin. Inspection of pinned JUCE 9.0.4 shows QueryPerformanceCounter
on Windows and CLOCK_MONOTONIC on Linux. Neither raw hostTimeNs nor DAW sample/
PPQ positions are used to manufacture this observation. The pinned Standalone
holder/player performs MIDI collection, buffer preparation and callback locking
before invoking processBlock: processor entry is therefore a separate edge
from device callback delivery. No automatic CallbackClockCorrelation is formed.
Output-delivery correlation, drift/xrun behavior, graph lifetime binding and
renderer/IPC integration still require validation before meters can be enabled.

Standalone IO-dispatch observation (26 October 2026): a generated copy of the
pinned JUCE holder adds one DeviceCallbackScope at callback entry, before the
original mute-input and AudioProcessorPlayer body, plus one internal lifecycle
binding member. The generated Standalone
wrapper and Processor.cpp both use plugin/StandaloneHolder.h, so every TU sees
the same holder definition. The SDK checkout remains untouched. Generation
checks exact replacement counts and preserves all other bytes, including the
original application/window, callback body, notices and LF/CRLF endings.

The scope captures JUCE counter seconds, nonempty frame count and a nonzero
thread-local IO serial. A noexcept, constant-initialized thread-local carrier
holds the current owner and one-use status; nested dispatches restore the prior
owner's consumption state. The prepared processor accepts only its own holder
and exactly matching block size, once. Wrong owners cannot steal the observation;
a matching owner with a mismatched size consumes and rejects it. No scope,
invalid time, zero blocks, mismatched processor sizes and repeated processing
remain unavailable. Adaptation before holder entry is not detected by this rule.
releaseResources clears the owned binding and prepare establishes it again.
A controlled owner identity, fixed at construction, is a native test seam,
never IPC. Owner pointers
never enter telemetry; deviceEntry is copied with the complete callback/view/PCM
tuple and retains the existing engine-generation and exact-pairing guards.
An available entry is a historical observation, not a device-running flag.

Each binding has a lock-free atomic lifecycle token. Braced initialization
snapshots that token before the counter read; take also checks the prepared
token against the binding's current token. Prepare invalidates the old binding
before rebuilding the engine and publishes a fresh token only on success;
release invalidates it again. A scope that began before reprepare cannot be
relabelled as a new-generation timestamp while waiting in the player. The
actual-processor regression reproduced this gap before the token fix; retain
its failure and subsequent passing checks. Tokens stay private and do not
replace the engine generation or source/analyser guards.

This captures the holder's dispatched callback edge, not the physical driver's
entry. AudioDeviceManager may perform locking, metering, dispatch or block-size
adaptation first; AudioProcessorPlayer retains its existing locks and work.
The hook introduces no lock, allocation, device query or altered audio/MIDI flow,
but does not establish that the complete JUCE wrapper is lock-free. No automatic
CallbackClockCorrelation, output timestamp or UI/JSON consumer is enabled.
Device-manager/driver correlation, xruns/drift and graph/renderer binding remain
necessary before visible meters can be accepted.

Split-buffer clock model (26 October 2026): CallbackClockCorrelation can now
describe an enclosing device buffer explicitly with deliveredFrames/frameOffset.
Zero/zero keeps the existing whole-callback contract. The clock entry must still
refer to delivery of the enclosing buffer. The model subtracts frameOffset from
the processor's beginFrame before subtracting reported latency and adding elapsed
time; clamping still happens only once, after elapsed time. Reject offsets before
the engine origin, offsets outside the enclosing range, insufficient remaining
frames and offset-without-total inputs, without changing the previous result.
Bounds use subtraction to avoid unsigned overflow. This fixes a reproduced
offset-sized lead in the previous model when given an enclosing-buffer timestamp.

The test-only extractor copies the pinned JUCE CallbackMaxSizeEnforcer verbatim
into a separate namespace, retaining its license. It does not patch or replace
the production audio_devices module. Native tests connect that exact splitter
to the production processor through the existing controlled holder-scope seam.
Each split gets its own holder dispatch observation; the original raw context
is forwarded unchanged, including its shared hostTimeNs pointer. Neither that
pointer nor successive holder times establish an enclosing delivery origin.
The tests supply a separate synthetic FIFO timeline to exercise the model.
Production acquisition of that enclosing origin/range remains pending, as do
drift/xrun handling and meter graph/renderer integration. No new production
clock caller, audible conversion, JSON, audio or UI behavior is enabled.

Enclosing IO capture (26 October 2026): the build-local audio_devices module
now adds an RAII scope at entry to CallbackMaxSizeEnforcer, before its existing
size guard, channel-pointer adaptation and AudioDeviceManager dispatch. Each
iteration adds a sub-block scope with the original total length and exact offset.
The manager instance is the owner key. The generated Standalone holder uses that
same manager key when taking its existing holder-entry observation. The two
timestamps remain distinct. DeviceDeliveryObservation carries only counter
seconds, a thread-local nonzero serial, total frames, offset and availability;
it is copied within the coherent callback/view/requested-PCM tuple. Pointers and
private lifecycle tokens never enter telemetry or JSON.

The enforcer warms the JUCE counter in aboutToStart and invalidates its binding
before start/stop work. Bound processor preparation/stop also advances a shared
lock-free configuration epoch, before rebuilding the engine. An enclosing scope
captures device/configuration epochs before sampling time; reads require both
still current. This conservatively drops enclosing metadata if another bound
device prepares while a callback waits. It does not change audio or mark a device
stopped. Holder consumption rechecks the enclosing scope, so changed lifecycle,
owner/range/thread mismatch, expired scope, invalid clock or missing split cannot
be relabelled as a new delivery. Existing processor-owner guards remain separate.

DeviceDelivery.cmake replaces only the module translation unit with a generated
copy, using source-local include paths. Reversing the scope/member/constructor
edits restores the exact original manager bytes; reversing the module include
restores the original cpp/mm wrappers. The SDK checkout, manager/player locking,
channel mapping, mixing, zero-maximum silence and audio flow remain intact.
This is the AudioIODevice callback edge received by JUCE's manager, not a measured
DAC timestamp or the operating system driver's interrupt. There is still no
production audible-time conversion, graph binding, IPC or visible-meter caller;
device drift/xruns and renderer/physical acceptance remain separate gates.

Captured-device conversion is available through capturedDeviceAudibleTime in
CallbackAudibleTime.h. An IO owner must explicitly establish a nonzero native
counter origin shared by the captured edge and its wall read. The adapter
requires a valid current-generation stamp, known output latency, nonempty live
callback, captured enclosing delivery and ordered delivery/holder/processor/wall
times. It supplies the captured total/offset to the existing FIFO model and
preserves the previous output on rejection. Host nanoseconds are never used as
the native origin. This adapter has controlled core and linked-manager callers
only: it does not itself establish ongoing device continuity, graph/PCM freshness
or a production renderer clock. No automatic meter/UI binding is enabled.

AionProcessor::readDevicePlayback supplies the native message-owner boundary
for that adapter. It consumes at most eight coherent views into this processor's
existing cache and accepts no caller-supplied callback stamp. A private atomic
session token becomes unavailable before release/prepare, including counter
warm-up, and becomes active only after successful owned preparation. The reader
matches the current Engine generation and rechecks both generation and session
after its native wall read before committing the result. It never reads an
audio-owned frame directly or queries a driver. Tokens/pointers stay private.
The configured immutable counter reader supplies processor and wall times;
default production acquisition uses JUCE's high-resolution counter throughout.
The API has controlled native callers; UI/IPC remain unbound. Its guarantee is
the processor's prepare/release lifecycle, not proof of a physically running
device, output FIFO continuity, xrun recovery or graph/PCM freshness.

Meter request provenance now has a generation-bound overload. The message owner
issues a nonzero 32-bit graph ticket, never reusing it for another graph within
one Engine generation. One lock-free 64-bit word carries generation/ticket
together; the existing bit mask is only a wake hint. Audio claims that word
before capture. A request arriving during fill cannot re-tag the current event;
an unpublished queue-full request can coalesce to a newer ticket and must
recapture current PCM. Empty late wake hints do not duplicate a consumed request.
Prepare cancels pending words without resetting SPSC queue ownership. Legacy
diagnostic requests remain unbound and their replies carry graphTicket zero.

LoopMeterObservation.h composes an explicit LoopMeterBinding receipt with the
existing source and exact callback guards. Only an attached, active graph with
matching generation/track/ticket/analyser/data accepts a committed window and
its paired supplied audible-time observation. Invalid packets leave follower
history untouched. A healthy source retrigger retains graph/analyser identity;
new graph receipts cannot reuse old queued PCM even when native source and
callback fields still match. Tickets certify request provenance only, not graph
creation or zero-prefix initialisation of its native analyser window. Explicit
native graph notifications/window resets, original cleanup timer delivery,
device continuity, current view/clock pairing and renderer integration remain
separate requirements before visible metering can be enabled.

### Explicit audio-owner meter-window reset (26 October 2026)

`meterGraphStart` is an internal command in the existing sample-ordered loop
queue. Its separate uint32 ticket never passes through the float action value.
The audio owner records the actual application frame, resets the 2048-sample
window and rejects zero/repeated/decreasing tickets or an absent committed clip.
Tickets increase per track until prepare; clear invalidates the active ticket
while retaining the high-water mark. There is no implicit ticket wrap. Prepare
resets both under the existing generation barrier. The float action handler and
frontend IPC allowlist cannot invoke this operation. Internal starts also bypass
UI request acknowledgement/rejection fields, including on duplicate rejection.

`MeterWindow::reset` now changes only cursor/valid length. Copies produce a zero
prefix followed by samples collected since reset, hiding old ring storage through
short fills and wraps. This keeps repeated sample-timed resets constant-time;
existing bounded on-request copies still supply exactly 2048 samples. Ordinary
source transitions and healthy retriggers never choose a reset automatically.

Packets carry request `graphTicket` independently of `windowGraphTicket` and
`graphStartFrame`. The graph observation guard requires both tickets to match the
explicit binding and rejects future reset frames. Legacy raw diagnostic requests
remain available; they are not proof that a graph was started. Clear still exposes
its existing real audio fade tail through that raw tap after invalidating graph
ownership. This is an audio-owner primitive; production notification/teardown timer
mapping, device continuity, coherent live pairing and renderer integration remain
unfinished. No original UI, DSP sound path or plugin format configuration changed.

MIDI Stop also drains pending and queued internal graph starts without changing
UI acknowledgement/rejection fields; the next ordinary UI command must apply
immediately. Retain the explicit zero-sample Stop regression at 64/128 and the
pre-fix failure in build/graph-reset-panic-before.txt.

### Meter lifecycle ownership and deferred notifications (26 October 2026)

LoopMeterLifecycle is a message-owned, noncopyable per-track coordinator bound to
one Engine lifetime. It accepts explicit successful lifecycle notifications, not
inferences from a sampled LoopView or sourceRevision. start copies the existing
LoopMeterGraph policy and commits the candidate binding/ticket only after the
existing command FIFO accepts the internal start. Enqueue success is not audio
acceptance: every observation still requires the returned actual window ticket,
source identity and coherent callback/clock. A saturated FIFO leaves graph,
follower, cleanup request, binding and ticket untouched. Same-generation reset
cannot recycle tickets; changed-generation reset follows the prepare barrier.
Do not recreate the coordinator when an editor closes/reopens.

Stop notifications return opaque generation/serial/delay cleanup receipts. No
clock is queried and no timer is started here. The event owner must deliver the
requested wall timer. Cancelled/replaced/malformed receipts cannot detach a new
graph. Preserve the original special case: queued->play retains its stop timer,
so delivery of that still-current receipt tears down the replacement graph.
Stopping->play cancels it. Teardown retains data/holds; attached versus detached
clear preserves the original difference. Healthy RTRG never creates a new receipt.
These notification methods do not replace DSP play/stop/clear actions.

A reproduced regression showed that putting a future meter start at the FIFO
head postponed a normal volume command. Engine now transfers future meter work
to MeterGraphStarts, a fixed 256-entry audio-owned min-heap allocated during Engine
construction. Frame/arrival ordering preserves sample and same-frame FIFO order.
Heap insert/remove use standard bounded heap algorithms ([C++ draft](https://eel.is/c++draft/alg.heap.operations)).
Transfers and due applications share the existing 128-command callback budget;
actual reset frame is always the applied frame, including budget-delayed work.
Full storage rejects telemetry without blocking normal controls or producing UI
acknowledgements. Missing audio receipts remain ineligible for graph observation.
Clear/merge-source clear prune invalid clear epochs; Stop All and prepare cancel
all deferred starts. The live callback adds no waits, locks or dynamic storage.

Production notification generation, actual timer scheduling, graph-specific PCM
ownership during transitions, coherent live clock pairing/device continuity and
renderer delivery remain separate unfinished work. No UI/IPC metering is enabled.

### Raw meter-window mutation receipts (26 October 2026)

`MeterGraphEvents` supplies the first runtime notification boundary for explicit
raw-window resets and clears. `LoopBank::startMeterGraph` publishes only after
accepting the increasing integer ticket and resetting the window. `clear` emits
at the actual clear mutation, including clears reached through native helpers.
The receipt carries generation, ordered serial, track, ticket, clear epoch and
actual local sample frame. Deferred starts therefore report their execution
sample rather than command enqueue time or callback start. Healthy source
retrigger and normalization do not imply a new analyser and emit no reset fact.

Storage is allocated with LoopBank construction. The audio producer performs one
bounded SPSC push without allocation, waiting or UI command acknowledgement edits.
There are 255 usable slots. On overflow, a lock-free generation latch invalidates
all stream receipts until the next prepare; consuming the remaining queue cannot
restore validity. The message owner must recheck `meterGraphEventsCurrent()` before
using any retained receipt, and require its generation to match Engine::generation().
Prepare changes generation without resetting queue
indices. Consumer pops discard at most 255 stale/lost entries; a full retained old
queue can conservatively invalidate a new generation if publication precedes its
drain. No event or snapshot is used to invent the lost transition history.

These facts do not determine when original JS graphs are constructed, which may
precede scheduled source playback, nor do they represent 25/50ms cleanup timer
delivery. The existing LoopMeterLifecycle remains unconnected to production
play/stop/buffer events. Graph-specific PCM during old/new overlap, coherent device
continuity/audible clock pairing and renderer acceptance are still required.
There is no frontend/IPC enablement or package in this increment.

Reference: the [Web Audio AnalyserNode specification](https://www.w3.org/TR/webaudio-1.1/#dom-analysernode-getfloattimedomaindata)
defines each node's most recent downmixed frames. Native source revisions and
aggregate output alone cannot establish that node-specific ownership.

### Unavailable analyser observations in the lifecycle owner (26 October 2026)

`LoopMeterLifecycle::observeUnavailable` supplies the missing owner entry point
for original main-loop observations that do not read an analyser. It advances the
existing MeterFollower with an empty window when the graph is inactive, detached
or destroyed, or when an explicitly supplied context is suspended/missing. This
retains audible-history selection, RMS release, held-peak decay and clipping
expiry after teardown. A running attached active graph still requires bound PCM;
`stopping` remains active and missing buffer alone does not prove unavailability.
Invalid clocks and stale Engine generations reject without follower mutation.

Context identity, running state and rendered/audible times remain explicit owner
inputs. The method queries no device and schedules no timer. It must not be called
as a fallback for a missing/stale PCM packet or a callback timeout. A frozen
suspended clock does not invent elapsed decay. This follows the preserved JS
main-loop/readMeter gate; the [Web Audio suspension specification](https://www.w3.org/TR/webaudio/#dom-audiocontext-suspend)
also distinguishes suspended context time from wall time and retained analyser
data. No automatic production caller or visible renderer is introduced.

### Meter owner rejects lost lifecycle streams (26 October 2026)

A reproduced counterexample retained an actual PCM packet with its old coherent
EngineView/callback clock, filled all 255 event slots, then executed DEL on that
loop. The DEL event was lost, yet the owner accepted the retained packet because
its local graph/source/callback checks still matched the old view. The stream's
loss latch was already invalid; the owner had not consulted it.

The owner now requires both current Engine generation and valid stream before
starting a graph, requesting PCM, consuming a bound window or observing explicit
unavailability. Generation is checked on both sides of the stream query. These
rejections leave graph candidate, ticket, cleanup request and follower untouched.
A lost event cannot be converted to a silent observation that decays away retained
clipping/peak evidence. Draining the queue or same-generation reset cannot recover
validity; the prepare barrier and explicit owner reset are required.

Explicit current-generation stop/teardown/clear and cleanup delivery remain usable
after loss. They do not claim fresh PCM evidence and must not become stranded by
a telemetry failure. Detached clear still retains the original follower-history
quirk. This adds no audio-thread work or production caller. Normal event delivery,
production graph ownership, cleanup scheduling, per-graph overlap PCM and backend
continuity/live renderer pairing remain separate unfinished gates.

### Current raw-window identity across message-thread delays (26 October 2026)

The loss latch alone does not reject old data after a normally delivered clear.
The new regression retains actual clipped PCM with its old coherent source view
and exact callback clock, executes DEL without overflowing the notification queue,
and tries to observe before consuming its event. The pre-fix owner accepted that
tuple. No queue failure or hardware timing assumption is needed for this case.

MeterGraphEvents now keeps twenty atomic uint64 words in its construction-time
heap storage. Each packs Engine generation and current accepted raw-window ticket.
An accepted reset publishes the ticket at the audio mutation; clear publishes zero
before event enqueue. Prepare clears the words. Full-width generation/ticket
values remain integers and are read together, with a compile-time always-lock-free
assertion. The message query checks stream validity on both sides of the word
load; Engine generation also brackets the query. No lock, wait or allocation is
introduced on audio. The [C++ atomic operations contract](https://eel.is/c++draft/atomics.types.operations)
is the basis for the lock-free assertion and acquire/release publication.

LoopMeterLifecycle bound observation requires this current identity in addition
to its existing graph, packet/view/source, exact callback and supplied audible-time
checks. Event consumption cannot revive an old ticket. Normal clear can recover
under the same generation with the next accepted ticket; an unrelated track clear
does not invalidate it. Requests remain allowed before the reset is acknowledged,
so the existing future-start zero-prefix/receipt protocol is retained. Global
stream loss still invalidates all observations until prepare.

This identity describes raw-window reset/clear only. It does not infer JS graph
creation from native source revisions, assert fresh device delivery or implement
the full playback/buffer/stop notification consumer. Cleanup timers, graph-specific
overlap PCM and live renderer/device-continuity acceptance remain unfinished.

### Transactional meter observation commit (26 October 2026)

The suspended-context no-window path also needs current-window validation while
an analyser receipt is attached. A new pre-fix counterexample executes normal
DEL, keeps its event unconsumed, then supplies suspension: the active PCM path
rejects but the old unavailable path resets/mutates the retained follower. It now
rejects until the owner handles the clear or otherwise receives valid lifecycle
notifications. Explicitly detached receipt-zero observations retain their original
silence behavior.

`commitLoopMeterObservation` first checks evidence, calculates into a fixed-size
local graph/follower candidate, checks evidence again and commits only on success.
Both bound PCM and unavailable observations use it. No graph/follower field is
committed after a failed calculation or detected invalidation. This optimistic
check has its acceptance point at the final query; it does not stop later audio
transitions or certify device continuity. No allocation, wait or audio-thread
copy is introduced. The helper and owner still have no production caller.

The regression places actual Engine DEL at the second guard query deterministically,
checks candidate rejection, then compares subsequent silence history/hold/clip/
decay with an untouched reference trajectory. Supplied candidate times are policy
inputs, not hardware timing evidence. Ordinary JUCE Timer callbacks run on the
[message thread and may be delayed](https://docs.juce.com/master/classjuce_1_1Timer.html),
so future event dispatch/cleanup must preserve these validity checks rather than
assuming timer delivery and audio mutation are simultaneous.

### Message-thread meter cleanup deadlines (26 October 2026)

`MeterCleanupDeadline` retains one full serial/generation receipt and an absolute
monotonic deadline captured by `LoopMeterCleanupTimer::stop` before the owner's
stop notification. `synchronise` only validates/cancels an already captured
request; it never discovers a stop later and restarts its delay. Immediate stops
retain 25ms; scheduled stops retain the supplied audio-time delta plus 50ms.
Repeated stops replace the deadline. Queued-to-play preserves the original
receipt/deadline and can detach the replacement graph, matching the original JS;
stopping-to-play cancels it. Cleanup retains the data identity and follower history.

The JUCE adapter is message-thread-only, owned per Engine/track and outlived by
its lifecycle owner. It stops its timer on destruction, validates current receipt
and generation at delivery, and rechecks the absolute deadline before teardown.
Early callbacks reschedule; late delivery is allowed, as with original browser
timers. It does not use audio sample progress to discover elapsed wall time.
Invalid/backwards/unrepresentable policy clocks reject without publishing output.
Long waits clamp before integer conversion and can be delivered in bounded chunks.
[JUCE's Timer contract](https://docs.juce.com/master/classjuce_1_1Timer.html)
requires message-thread callback ownership and permits delayed delivery.

The adapter currently has only a native acceptance-fixture caller. Production
buffer/play/stop notifications and complete lifecycle dispatch are still required.
Nothing enables a renderer, changes original assets or establishes physical audio
clock continuity. Timer scheduling is not audio-thread work.

### Clear-event ownership handoff (26 October 2026)

Raw clear events now retain `retiredTicket`: the actual window ticket removed at
publication. `ticket` remains zero for a cleared window. The single audio publisher
reads its preceding generation/ticket word before invalidating it, so the value
is independent of queue delivery time and preserves full uint32 identity. A second
clear without a new window retires zero. This adds fixed construction-time queue
storage and constant work at a mutation; no audio callback allocation or wait.

`LoopMeterLifecycle::consumeClear` accepts Engine-pop receipts only for its current
Engine generation, track and retained ticket, with a nonzero serial newer than its
last accepted clear and a healthy event stream. It uses the existing candidate /
recheck commit path. Attached clear resets original history/data; detached clear
retains the original data/holds. Pending and replacement tickets reject older
receipts. Timer metadata is cancelled only after accepted delivery. The JUCE
adapter's matching method immediately stops its pending native timer.

There must be one Engine stream consumer routing events to matching owners. These
methods do not themselves drain the shared stream or infer play/buffer/stop state.
A zero retired ticket cannot prove which pending/unaccepted graph to clear; such
cases need the eventual explicit playback lifecycle mapping. Production processor
and renderer wiring remain pending, as do overlap PCM ownership/device continuity.

Approach comparison: [Freewheeling](https://github.com/free-wheeling/freewheeling)
provides configurable live looping on JACK; its interface/backend is not the
reference for this migration. [SooperLooper's engine](https://github.com/essej/sooperlooper/blob/master/src/engine.hpp)
separates realtime event queues, main-thread updates and loop-management handoffs.
That separation supports retaining Aion's existing bounded value SPSC and explicit
ownership receipts. The unchanged Ascii-Looper remains the behavior/UI oracle;
these projects informed the handoff design, without importing a new dependency.

Final review added a conservative buffer-notification fence. A boolean setBuffer
notification after graph start cannot prove whether it describes that graph's old
buffer or a newly committed stopped buffer. Receipt delivery rejects after any
such notification until a new graph start establishes fresh ownership (or the
caller performs an explicitly ordered clear). This prevents delayed old DEL from
removing newly reported buffer metadata before playback starts. It leaves ordinary
window observations and explicit stop/clear APIs intact; repeated notifications
may conservatively require the eventual full buffer/lifecycle mapping.

### Bounded shared clear dispatcher (27 October 2026)

LoopMeterClearDispatcher uses a fixed non-owning table for all twenty cleanup
timers. Every route must match its Engine/track/current owner before any dequeue.
Owners/timers outlive it and belong to the Engine lifetime, not an editor.
Reset requires a changed generation, owners reset after prepare, and healthy
stream. Same-generation reset cannot repair event loss.

Drain clamps raw dequeues to 255, including stale/lost discards. Start facts are
counted without inferring graph births; clears pass the existing owner guards
and cancel only accepted timers. Rejections/partial delivery are explicit. Lost
queues can drain without becoming healthy. Result.current describes stream/route
readiness, not playback, device continuity or an atomic batch.

SpscQueue::popIf checks active generation after head acquisition and before
advancing ownership; ordinary pop remains unchanged. A stale requested generation
leaves newer receipts queued. Correct consumers discard old entries within their
raw budget. The old-header reproduction is build/dispatch-stale-before.txt.

Native acceptance records/observes all twenty tracks, compares exact paired Engine
stereo at 64/128 and exercises partial Clear All, pending timers, invalid routes,
prepare/reset and queue loss. The dispatcher currently has an acceptance caller
only. Production processor construction/service, full play/buffer/stop mapping,
zero-ticket pending graphs, overlap PCM, backend continuity and renderer remain
unfinished. No visible meter or package is enabled.

The inspected [SooperLooper engine queues](https://github.com/essej/sooperlooper/blob/master/src/engine.hpp)
also separate realtime and main-thread lifecycle handoffs. Aion retains its own
fixed value queues and unchanged Ascii-Looper behavior oracle.

### Processor prepare readiness (27 October 2026)

Processor readiness now has its own atomic prepared generation. It is zero
before the first prepare, throughout prepare-time IO and after releaseResources;
a completed prepare publishes the Engine generation. Snapshot audioReady also
requires a callback view from that generation. Retained Engine views cannot keep
a released processor ready or revive the preceding prepare. This works for plugin
hosts without a Standalone device-clock owner. The owned device playback reader
also brackets its result with this prepared generation.

This is a host lifecycle observation, not proof of device continuity or audible
delivery. It does not permit mutating message-owned meters from prepare/release.
The existing per-track owner/timer/dispatcher still lacks production lifecycle
notification wiring. JUCE timers execute on the message thread and stopping one
from another thread does not wait for an already executing callback; processor
ownership must account for that before enabling timers in production.
See [JUCE Timer contract](https://docs.juce.com/master/classjuce_1_1Timer.html).

### Processor-owned meter clear service (27 October 2026)

The processor now constructs twenty stable LoopMeterLifecycle owners in one heap
allocation after its Engine. They are not editor objects. The existing processor
message timer and bridge requests share one bounded consumer; the dispatcher is
emplaced on the message thread with all twenty owner routes. Its timer-backed
route alias remains available for the existing cleanup adapter tests.

Host prepare only publishes its completed generation and schedules the existing
Timer, which JUCE explicitly permits from any thread. No meter owner is reset or
otherwise mutated by prepare/release/processBlock. Message service checks the
prepared guard, pins that completed generation when resetting changed owners,
resets dispatcher routing and drains at most 32 raw receipts per call, including
stale/lost work. Start facts
are counted, not interpreted as analyser births. Unbound clears are rejected.

Once scheduled (by prepare, MIDI configuration or export), the shared service
remains scheduled across idle MIDI/export, editor close and release. Released
processors skip all owner mutation and dequeue work; a later prepare resumes
through the message callback without an editor request. Keeping
this existing timer scheduled avoids an idle-stop-versus-first-prepare wakeup
race without a second scheduling flag or lock. Existing JUCE processor/timer
destruction synchronization requirements still apply; this
change does not establish arbitrary concurrent off-thread destruction safety.

Pinned owner reset rejects stale, zero and future generations without graph,
follower, binding or cleanup changes; it cannot adopt a newer generation that
may still be in prepare. New-generation route capture accepts an already lossy
stream so first service can discard its backlog. Capture/drain never repairs loss or applies
retained lossy facts. Health still requires a fresh Engine prepare. Native-only
fixed diagnostics expose service counts/health, not meter levels or device status.

This is production ownership and raw-clear servicing, not full playback/buffer/
stop notification mapping. Per-track cleanup adapters are not constructed in the
processor yet. Pending zero-ticket graphs, overlap PCM, backend continuity,
renderer and visible-meter acceptance remain unfinished; no package is enabled.

### Processor shutdown message ownership (27 October 2026)

ProcessorMessageLifetime is the first private base and is destroyed last. Only
during processor destruction, a host worker without existing message ownership
acquires a JUCE MessageManagerLock before timers or members are torn down. The
lock survives native member, APVTS, AudioProcessor-owned parameter and Timer-base
destruction. A local destructor-body lock or an ordinary member guard would end
too soon to cover that complete sequence. Message-thread destruction and hosts
already holding ownership reuse their current ownership.

The running message loop must remain available while a host worker obtains this
ownership. The message thread must not wait for that worker while it is acquiring
the lock. Audio callbacks must already be stopped. After global message dispatch
has been stopped, no new lock is requested: callback quiescence is then the
caller's responsibility. This is not arbitrary concurrent audio/reentrant or
post-shutdown destruction support. Construction and processBlock do not acquire
this guard, so it introduces no lock or allocation on the audio callback.

The native fixture observes actual dependency-member and AudioProcessor-owned
parameter destructors at 64/128 after nonzero PCM and real service callbacks.
It covers prepared, released and unprepared worker destruction, pre-held nested
ownership and direct message-thread destruction. The old-code negative run gates
unowned dependency destruction so the test can report the failure without freeing
parameters against a running message callback.

This follows the documented [JUCE Timer stop contract](https://docs.juce.com/master/classjuce_1_1Timer.html)
and [MessageManagerLock ownership contract](https://docs.juce.com/master/classjuce_1_1MessageManagerLock.html).
No external looper implementation or SDK source was imported or modified.

### Processor cleanup adapter routes

The processor allocates storage for twenty optional cleanup adapters during
construction, alongside its stable lifecycle owners. Those slots contain no
JUCE Timer objects until the message service observes a completed prepare and
resets the owners to that generation. Host construction, prepare and release
do not construct, destroy or schedule these per-track adapters. Their timer
objects are emplaced once on the message thread and retained across reprepare.

The sole raw-clear consumer routes through these adapters, so an accepted clear
also synchronises/cancels any corresponding cleanup deadline. Service validates
existing receipts without restarting their absolute wall deadlines. Ownership
order is Engine, lifecycle owners, adapters, dispatcher; destruction reverses
that order. Adapter destruction permits message-manager ownership held by a host
worker under the processor's existing lifetime guard. Operational methods and
construction still require the actual message thread. This does not authorize
concurrent audio/reentrant/post-quit destruction.

The native-only inspection reports the number of constructed cleanup routes and
pending deadlines. These counts are not UI levels, device continuity or proof of
playback. Production play/buffer/stop notifications, pre-grid graph creation,
overlap PCM ownership and renderer acceptance remain separate unfinished work;
the new routes do not infer graph births from raw-window starts or state views.

Processor adapters bind the completed-prepare atomic, whose lifetime exceeds the
adapter bank. A timer callback must match its captured cleanup generation to
that completed generation as well as the owner's current receipt. Release (zero)
or a different completed generation cancels the adapter's wall deadline without
tearing down or editing the surviving lifecycle owner. Released stop calls are
rejected. Restoring readiness does not recreate a cancelled deadline; only a new
explicit stop arms another one. The unbound adapter remains available for the
existing explicit Engine-owner component fixtures. No readiness checks, deadline
calculation or timer creation are added to processBlock.

### Accepted committed-buffer notifications

The production processor constructs Engine with the fixed `committedBuffers`
subscription. Core raw-window component consumers retain their original default
stream. The new subscription adds `bufferInstalled` to that same SPSC queue;
there is still one audio publisher, one message consumer, a 255-receipt bound,
generation-wide loss invalidation and a 32-raw-work service budget. No runtime
subscription switch, secondary consumer or UI setting is involved.

The audio owner publishes only after accepting a worker result into the current
track or completing a successful Undo/Redo restore. Worker failure, cancelled
results and rejected commands do not publish installations. Completed prepare
explicitly republishes each retained nonempty clip in the new generation. The
receipt contains the immutable clip's full-width waveform ID, track, generation,
serial, clear epoch and actual acceptance frame. Buffer publication preserves
the current raw-window word and does not reset PCM history.

Clear captures the removed clip ID before retiring its audio lease and includes
that scalar in its existing receipt. A lifecycle owner can consequently accept
clear using the buffer it actually received, including when no graph ticket was
created. Newer buffer/clear serials reject stale receipts. Legacy boolean buffer
notices still discard exact identity and keep their conservative clear fence.
All candidate graph metadata changes retain the pre/post generation/health
checks. The cleanup adapter routes both buffer and clear receipts; a buffer
notice preserves graph identity, follower history and an existing stop deadline.

Native diagnostics count buffer receipts and successful handoffs. They add no
APVTS state or IPC meter levels. Graph creation (including the original pre-grid
lead), accepted stop notifications, overlapping graph PCM and renderer/device
continuity remain unfinished. A committed buffer is never used as evidence that
an analyser was created.

Adapters bound to processor readiness validate the completed generation against
their lifecycle owner's current generation at every stop, buffer/clear delivery
and dispatcher-route entry. Zero readiness and a different nonzero generation
both reject before touching owner state or an existing cleanup deadline. Invalid
routes leave the SPSC head untouched. Restoring readiness permits the retained
receipt to apply; it does not resurrect a deadline cancelled by an already
delivered timer callback. Unbound component adapters retain their existing policy.
This check does not turn prepare and message dispatch into a concurrent atomic
transaction; the existing host/prepare ownership barriers still apply.

The production Engine now fixes its subscription to acceptedPlayback, extending
the existing buffer handoff with distinct immediatePlay receipts. Component
rawWindows and committedBuffers contracts remain available and unchanged.
Only accepted unsynced PLAY and stopped RTRG call the producer, after successful
native playback/source setup. The audio owner allocates the next nonzero window
ticket and resets the analyser window at that sample boundary. It publishes the
actual immutable clip ID; no source-revision or state polling infers this origin.
The raw started fact remains a separate component primitive. Exhausted tickets
latch stream loss rather than wrapping or rejecting audible performance.

The sole message dispatcher routes immediatePlay through the same prepared
cleanup adapters. The owner validates generation, ordered receipt serial, clip
identity and increasing ticket, then replaces analyser/data identity, retaining
follower history and cancelling prior cleanup. It never enqueues another reset.
Historical receipts can be applied in order even if a newer raw window already
exists; bound PCM validation independently refuses an obsolete ticket. Buffer
and clear serial guards also include the latest accepted play serial. Native
service counters and attached-graph diagnostics are not IPC meter levels.

This completes only the immediate playback handoff. Accepted stop notifications,
capture/edit auto-play graph origins, the original queued 100ms graph lead,
overlapping graph PCM, device continuity and renderer acceptance remain pending.
Visible meters remain disabled. In particular, a grid transition must not reuse
the immediate-play producer or advance audible playback to simulate graph lead.

Explicit stopImmediate and STOP's immediate branch now publish immediateStop for the
current accepted immediate-play origin. This fact keeps the raw window alive
and carries the actual frame, generation, ticket and committed clip ID. A small
audio-owned per-track origin bank distinguishes accepted playback from a raw
component reset; clear, prepare and raw resets cancel it. Stop facts are emitted
from the explicit action branches, never inferred from the private generic stop
routine used by scheduled/panic operations. Native stopped/finalizing state is
not an analyser-lifetime authority: the message owner decides whether cleanup is
still pending, a graph remains attached, or the stop is an ordered detached no-op.

The owner validates ordered receipt identity and creates the existing 25ms
cleanup request while retaining analyser/data/history. Its prepared JUCE adapter
captures wall time at message receipt application and arms the timer. Repeated
new stop receipts replace the deadline; duplicates reject without postponing it.
Accepted PLAY and typed clear cancel old cleanup through the same ordered route.
Delivered teardown detaches the analyser but retains data/history, including the
original detached-clear quirk. No audio sample threshold delivers cleanup.

This is acceptance of the immediate-stop handoff and its message-owner timer
policy. Absolute deadline alignment across command/accepted-receipt latency is
not established here. Scheduled STOP and STOP ALL use different original delays
and remain separate pending work; queued/capture/edit graph origins, overlap,
envelope/continuity and renderer acceptance are also unfinished. No visible meter
or feature package is enabled by this handoff.
## Accepted scheduled STOP handoff

The fixed acceptedPlayback subscription publishes a distinct scheduledStop fact
only from STOP's successful synced-playing branch and only for a known accepted
immediate-play origin. The immutable event names that clip and raw window and
carries `nextGridSeconds(frame) - frame / sampleRate` before integer sample
deadline rounding. This metadata leaves the audible grid calculation unchanged.
The fact neither creates a graph nor resets its raw PCM window.

The sole bounded dispatcher routes it through the same completed-prepare adapter
bank. Lifecycle ownership checks generation, health, serial, clip and ticket;
invalid/nonpositive/nonfinite deltas reject before mutation. Accepted cleanup uses
the original scheduled delta plus 50ms. Duplicate facts cannot postpone timers;
an immediate second STOP replaces the pending request, and PLAY or attached clear
cancels it. Audible scheduled completion does not drive message-owned teardown.

This is a receipt-relative timer contract. Backdating across queued ordered
clear/play facts requires additional ordering work; wall command alignment is
unaccepted. STOP ALL, queued graph lead, capture/edit graph origins, envelopes,
continuity and visible renderer acceptance remain unfinished. No package yet.

## Accepted STOP ALL handoff for established graphs

The same acceptedPlayback stream has a distinct stopAll fact. Global STOP ALL
publishes one per known immediate-play graph before the existing generic audio
stop, preserving its immutable clip and raw window. Message state chooses cleanup:
stopping graphs replace their pending request even if native audio already stopped;
detached stopped owners accept an ordered no-op. Active graphs use the original
15ms scheduled stop plus 50ms cleanup, retaining analyser/data/history until the
message timer runs. Duplicate and malformed receipts reject before mutation.

The fixed origin bank separately records whether panic mapping remains known.
Accepted queued PLAY clears that knowledge; audible state transitions cannot
restore it. A new accepted immediate PLAY/stopped RTRG restores it, while clear,
raw resets and prepare remove it. This deliberately withholds queued panic facts
until the original message-time 100ms graph lead is mapped. It prevents a queued
cancel from wrongly replacing a retained old stop timer with 65ms. This is not
full queued panic acceptance or a new source/analyser inference.

The sole bounded dispatcher routes global batches through the existing twenty
prepared adapters and native-only stop counters. Existing PCM and audible stop
behavior are unchanged. Receipt-relative wall timing, queued/capture/edit graph
origins, envelopes/continuity and visible rendering still need acceptance.

## Accepted queued intent and cancellation

Successful synced PLAY now publishes queuedPlay without a raw reset or analyser
birth. It carries a distinct full-width queue ID, current committed clip and the
existing immediate-origin window ticket (zero for a first graphless queue). Queue
IDs advance independently of graph tickets and persist across clear until the
next prepared generation. The message owner sets queued state and retains any
old cleanup, analyser/data and meter holds. No wall timer is created by the intent.

While audio still has the accepted queued intent, STOP ALL publishes queuedCancel;
the owner changes queued to stopped and retains its old timer. Explicit STOP/
stopImmediate publishes queuedStop instead: an attached volume graph receives a
fresh 25ms cleanup, while a graphless queued loop tears down without a timer.
All facts require exact ordered generation, clip, raw identity and queue ID;
prepared adapters and the sole bounded dispatcher serve the existing twenty owners.
Native-only queued counters do not add UI/IPC meter levels or serialized state.

This stage does not implement the original max(0, grid delta minus 100ms) message
callback or its graph birth. Native audible grid transition remains insufficient
proof. An old stop teardown can change queued state while its original queue timer
remains: the owner retains the intent ID and refuses a later queuedCancel after
that state change until the remaining lifecycle is mapped. Full timing, late
source/graph alignment and visible-meter acceptance remain pending.

## Conditional queued raw-window handoff

The internal `meterQueuedWindowStart` command is the guarded raw-reset primitive
for a future message-thread queue callback. It carries integer graph ticket,
full-width queued-intent ID and immutable clip ID through the existing bounded
command FIFO. Only frame zero is accepted: the callback must already have fired;
this primitive does not estimate a message deadline from an audio-frame snapshot.

The audio owner revalidates the prepared generation, healthy receipt stream,
accepted-playback subscription, current queue, current clip, increasing window
ticket and queued/playing source state. It accepts each queue at most once, even
if a duplicate has a higher ticket. Rejected requests preserve raw history and
performance acknowledgements. Accepted requests reset the 2048-sample raw window
in constant time and publish an ordered `started` receipt containing the queue,
clip, ticket and actual acceptance frame. Queue identity remains pending; this
receipt is not an analyser birth or an accepted immediate-play origin.

There is deliberately no production message-timer call site yet. The existing
dispatcher counts this receipt as a raw start without creating a graph, cancelling
an old cleanup or binding PCM to an analyser. The 100ms callback, message graph
transaction/acceptance recovery, post-callback cancellation and late source phase
still need integration and acceptance before visible metering can be enabled.

## Unrounded queued callback delay

Accepted queuedPlay receipts additionally carry `queueDelaySeconds`, calculated
as max(0, unrounded grid time minus current audio time minus 100ms). The source
continues to use the same sample-rounded grid deadline. The two values are
deliberately distinct: reconstructing the message delay from the rounded deadline
adds up to a sample of error. Cancellation/STOP receipts carry zero delay.

The message lifecycle validates finite nonnegative queue delays before accepting
an intent, retains the exact value across an old cleanup teardown and exposes no
delay once the intent is cancelled/cleared/replaced. This is accepted timing
metadata, not a wall-clock origin, message delivery proof or analyser birth.
No timer is armed by this receipt; receipt-to-command wall alignment and the
actual graph callback transaction still require integration and acceptance.

STOP ALL's queued cancellation is selected by the explicit pending queue ID,
even after the source crosses its audible grid. The message queue callback and
audio grid are independent; `playing` cannot prove a message graph exists or
discard a pending intent. Publish queuedCancel once, retire that pending ID and
retain the existing panic-origin quarantine. Generic audible stop is unchanged.
The owner still validates exact queue/clip/window/serial/generation and queued
message state, retaining the old cleanup and analyser/data/history. A delivered
old teardown changing message state remains the existing fail-closed boundary.
This repair does not implement late source/graph alignment or enable a renderer.
