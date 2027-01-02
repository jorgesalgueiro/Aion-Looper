# Owner requirements: performance recording and export

Confirmed 13 December 2026. Planned behavior; not an implementation claim.
Priority after the active REAPER GUI task: RECORD MASTER and performance exports.

- RECORD MASTER: explicit start/stop recording of the complete live master performance, including routed inputs/instruments and audible performance. No unlimited background recording.
- EXP INPUT: two WAVs per input, dry and wet (before/after its FX chain), captured while master recording is active.
- EXP MASTER: mastered, volume-maximized performance WAV plus a `.trk` file for Aion's tracker to repeat the performance in the future.
- EXP ALL: dry/wet WAVs before/after each FX chain for all tracks: loops, drones, samplers and hosted instrument tracks.
- Recordings must align on a common performance timeline. Existing loop WAV and REAPER exports remain distinct.

Unresolved: loudness/true-peak targets, limiting/normalization, stop/tail behavior, monitoring/click inclusion, bit depth, `.trk` schema and replay scope. Do not silently maximize by clipping or alter live gain to master a saved file. Investigate existing tracker support and the media/plugin-state/event dependencies required for future replay; an audio-only file is not tracker replay. Unimplemented drones/samplers/hosting must be reported honestly.

Next handoff: independently accept the active task, then use fresh LOW read-only assessment of the master path, recorder primitives and tracker capability to assign the smallest HIGH RECORD MASTER slice. Avoid repeating passing REAPER checks. Require native GUI/CLI/audio ownership, explicit start/stop, bounded real-time work, off-audio disk writing, disk-error/cancellation handling and independent audio/concurrency/state review. A user-facing RECORD MASTER control is required; CLI-only is not final delivery. Carry all remaining owner requirements forward and label partial delivery honestly. Propose mastering policy before implementing it.

## Input mixer/router foundation — owner priority, 13 December 2026

The owner stresses that the input mixer must be thought through because it feeds all recording/export paths. Define the shared signal-flow contract before implementing the master recorder; avoid an isolated recorder that later needs a routing rewrite. This is a focused architecture/design prerequisite, not authorization for a speculative Plugins tab or a broad backend rewrite.

Each physical or hosted-instrument input has its own FX chain and access to global presets. Specify source/channel mapping, gain/pan and meter positions, dry/wet recording taps, monitoring, destinations for armed-loop capture, input-track recording and master recording. Distinguish mute/solo/monitor behavior at each destination, avoid accidental double summing/feedback, and account for plugin latency and bypass/tails. Preserve one native audio ownership path and a shared recording timeline; hardware latency/listening remain separate validation.

Present a small signal-flow proposal and explicitly identify decisions requiring owner agreement: whether dry is before/after input trim, whether wet includes channel fader/pan, whether mute affects recording or monitoring, supported capture routing, and whether global presets recall one chain or a whole mixer scene. Do not silently decide these policies. Explain what future input/instrument/loop/drone/sampler paths require without claiming they already exist. Establish stable routing identities and saved compatibility before building dependent recording/export features.

Next planning order: inspect existing routing, propose this mixer/tap contract for owner review, then assign the smallest agreed implementation slice feeding RECORD MASTER and exports. Continue unrelated accepted work normally, but do not implement unresolved routing semantics merely to keep automation busy.

## Owner-approved defaults — 13 December 2026

These decisions supersede the earlier unresolved tap/preset list and design-only gate:
- Dry: after source/channel selection, before input trim, FX, fader and pan.
- Wet: after trim and FX, before fader, pan and mute, so stems remain remixable.
- Master recording: performed mix including faders, pans and mutes; exclude metronome/count-in. Mastering occurs on export without changing live sound.
- Monitoring: separate listening controls; headphone level changes must not affect recordings.
- Presets: input FX-chain presets first; whole-mixer scenes later.
- First delivery: explicit start/stop RECORD MASTER and reliable WAV capture. Maximization, input/track dry/wet stems and `.trk` replay follow. Mastering targets and tracker details are deferred to their slices, not blockers to this recorder.

The owner approved these defaults and continuation. Other future routing/plugin/device decisions should be addressed when affected; do not require all fourteen earlier design questions to be answered before the first recorder slice. Preserve the shared timeline, native ownership, existing IDs and saved compatibility.

## RECORD MASTER first delivery — candidate 13 December 2026

Implemented on the shared production processor/editor/CLI path:

- Explicit `RECORD MASTER` / `STOP MASTER` through a native GUI control and the
  `master record|stop|status` CLI. Audio applies start/stop at exact rendered
  sample boundaries and publishes the frame receipts.
- The tap is the performed input+loop mix after per-loop fader/pan/mute and the
  MASTER fader, before the output limiter and before monitor-only metronome/
  count-in. A mute still records its exact frame count as silence.
- Audio writes only into prepared bounded storage; the message timer drains it
  to a temporary sibling of the chosen destination. Header finalize + atomic
  publish happen after stop. Disk/write/header failure, storage overflow, an
  explicit cancel, a stale chooser completion or a closed processor delete the
  temporary file and never publish a partial destination. One take is capped at
  the shorter of 30 minutes or the canonical float32 WAV frame capacity (about
  23 minutes 18 seconds at 384 kHz); reaching either cap finalizes the complete
  captured range instead of overflowing the writer.
- A device release aborts an active take or unchosen dialog to a terminal
  cancelled state on the message owner: late chooser completions are rejected,
  the temporary file is removed and the recorder does not remain busy.
- The first WAV is canonical format-3 32-bit IEEE float with no normalization,
  limiting or clipping, and the UI/status labels it unmastered. It is not the
  future maximized EXP MASTER.
- Native chooser/status and direct CLI destination paths share one admission.
  Existing destinations require explicit overwrite authorization. Editor
  navigation only cancels an unchosen dialog; closing the processor during an
  active take discards its temporary file rather than publishing a partial WAV.

Honest limits of this delivery: there is no separate headphone/monitor volume
control, so only the existing monitor toggle/MASTER routing is isolated from
capture; physical device, driver-latency, listening and other-platform checks
remain separate. EXP INPUT dry/wet stems, EXP ALL, mastering/normalization,
loudness targets, tails, `.trk` replay, hosting/instrument tracks and the input
mixer/router are not implemented by this slice. No claim is made that a saved
RECORD MASTER take is tracked, aligned to the future common performance timeline,
or included in project-save state.

## Owner sign-off and existing master mixer — 14 December 2026

The owner approved the additional defaults and explicitly noted that Aion already has a master mixer. Reuse and integrate with that existing mixer, its controls, identities and audio ownership. Do not build a parallel/replacement master mixer or redesign its UI unnecessarily.

Approved: armed loops capture WET, ignoring input mute/solo; input mute affects the performed master while input solo is monitor-only; dry/wet stems ignore both. Monitoring independence remains approved from 13 December: unmonitored, non-muted inputs are still captured. Start with one stereo InputId 0 strip and mono-left/right selection; additional strips later. Input meter is post-FX/fader/pan, before mute/solo; add a separate pre-output-limiter REC meter and preserve existing loop/output meters. This input meter is not the pre-fader dry/wet stem level. Reuse existing master fader/pan/mute/FX paths where present; preserve existing musical behavior except these explicit routing changes.

D1-D5 and D8 are approved; the earlier SIGN-OFF/blocked wording is historical and superseded. Plugin latency compensation D6 is deferred until hosting: do not implement its incomplete delay diagram or require a decision now. First slice has Lmax=0. Any future compensation must align input, loops and monitor-only click/clock behavior coherently. Mastering/tracker details remain deferred to their slices.

Proceed automatically: fix confirmed recorder safety defects (release-abort and rate-aware WAV duration cap), then implement the agreed one-strip routing/meter additions in focused independently audited slices. Do not repeat this owner gate. Preserve the existing master mixer; this approval does not authorize hosting, speculative plugin UI, full mastering, native CLI migration or sweeping rewrites.

## One-strip input router/meter slice — candidate 14 December 2026

- Implemented the smallest agreed slice for stable logical `InputId` 0. Source modes are `stereo`, `mono-left` and `mono-right` (mono duplicated to both channels), with trim, empty input FX slot (`Lmax=0`), fader, stereo balance pan (0..10, 5 unity), input mute, monitor-only solo and persisted `loopCaptureTap` (`dry`/`wet`, default `wet`). Global `monitorLevel` (0..2, default 1) scales the monitor branch only. No additional strips, hosting, FX UI, master FX or mastering were added.
- Signal taps: `DRY` after source/channel select; `WET` after trim/empty FX and before fader/pan/mute/solo; armed loops capture the selected tap (default `WET`, ignoring input mute/solo and monitor state); `M` is the performed master `(input post-fader/pan/mute + loop bus) * masterGain`, before click and limiter; `MON` is `(inputMonitor ? input post-fader/pan/mute : 0 + loop bus, muted by active input solo while monitoring) * masterGain * monitorLevel` plus monitor-only click, then the output limiter. Unmonitored non-muted input is captured in `M`. Input mute silences both `M` and `MON`; input solo is monitor-only; `DRY`/`WET` ignore both. Existing loop meters and post-limiter output meters are unchanged.
- New transient meters: input meter post-trim/FX/fader/pan before mute/solo and a separate pre-limiter REC meter from the exact `M` tap (excluding click), both with the existing fixed-window RMS/held-peak/clip latch. They are never saved.
- Saved state: no APVTS parameters were added; existing `masterGain` and `inputMonitor` IDs/defaults are unchanged. A new versioned `MixerState` v1 child in `AionState` (also carried in project `state.bin`) stores `nextInputId=1`, `monitorLevel`, and one `InputStrip` (`inputId=0`, source mode, trim, fader, pan, mute, solo, loopCaptureTap) with an empty `FxSlots` container. Legacy states without `MixerState` load the previous single-input defaults; unsupported versions or invalid values reject the whole restore without mutating existing state. Project open adopts the validated mixer state in the same audio install boundary.
- Protocol: new `mixer` operation with `action:"set"` (requires `inputId:0`, current `generation`, optional strip fields) or `action:"monitor"` (`generation`, `monitorLevel`). Snapshot adds `mixer`, `inputMeter` and `recordMeter` while retaining existing fields. The native GUI exposes the input strip controls, input meter and a separate pre-limiter REC meter; the deferred native CLI and physical device/listening validation remain separate.

## EXP INPUT dry/wet stems — candidate 14 December 2026

- Every explicit RECORD MASTER take now writes the performed master plus the
  approved one-strip dry/wet stems for stable `InputId` 0 in the same audio
  callback frames and the same prepared bounded ring. Stem destinations are
  derived beside the master destination as `<master-base>.input0-dry.wav` and
  `<master-base>.input0-wet.wav`; no second recorder, mixer or DSP graph exists.
- `DRY` is the same approved tap used for armed-loop dry capture: after
  source/channel selection, before trim, FX, fader, pan, trim/mute/solo and
  monitor. `WET` is after trim and the empty input FX slot, before fader, pan,
  mute, solo and monitor. Input mute, monitor-only solo, `inputMonitor` and
  `monitorLevel` never gate either stem; all three files always have the exact
  master take frame count and hard cut at the same stop/limit boundary.
- Admission rejects an existing stem destination unless overwrite is explicitly
  authorized (`--overwrite`/request flag); the GUI chooser's overwrite
  confirmation covers only the selected master path and rejects a name whose
  derived stem already exists instead of replacing it silently. All three
  temporary files are
  written off-audio, finalized, then published as one set; write/header/finalize/
  publish failure, overflow, cancel, device release or processor close removes
  temporaries and publishes no partial set (an authorized overwrite rolls back
  to the previous set if publishing fails).
- Snapshot adds `masterRecordStems` with `{inputId:0, tap:"dry"|"wet", path}`;
  `masterRecord` start/status replies include the same `stems` array and the CLI
  prints it on stop. The native RECORD MASTER control remains the shared
  GUI/CLI entry and its status identifies the input 0 stems.
- Honest limits: only InputId 0 exists and its input FX slot is still empty, so
  `WET = trim * DRY` with zero reported latency (`Lmax=0`). EXP ALL, hosted/FX
  chains, mastering/normalization, `.trk` replay, the common performance timeline
  across separate exports and physical device/listening checks remain separate.
  Hardware-free processor tests cover 64/128 exact stem/rollback behavior; no
  listening, device or OS-dialog claim follows from them.

## EXP ALL loop track dry/wet stems — candidate 14 December 2026

- The same explicit RECORD MASTER take now also writes sample-aligned DRY/WET
  stems for each committed loop track that is audible at admission, using the
  existing LoopBank playback path and its complete loop FX chain and the same
  prepared bounded recorder/ring ownership (one audio callback producer, one
  message-owner writer set, no second DSP graph or background recorder).
- Verified tap positions in `LoopBank::tick`: `DRY` is the loop source bus
  (`out`) before the loop FX chain; `WET` is the post-chain output (`equalized`)
  before queued gain gating, fader, pan, mute and solo. This follows the approved
  input contract (proposal §2 "EXP ALL uses the same contract for tracks: loop
  dry is before the loop FX chain and wet is after it (before loop fader/pan/
  mute)"). The performed master keeps its existing post-fader/pan/mute/solo tap.
  Muted/solo-excluded/fader-changed loops still write full-length stems; stopped,
  empty, armed and uncommitted tracks are excluded at admission.
- Stable zero-based loop identities derive sibling destinations
  `<master-base>.loop<trackId>-dry.wav` and `<master-base>.loop<trackId>-wet.wav`
  beside the master. Snapshot `masterRecordStems` and CLI `stems` append
  `{trackId, tap, path}` entries after the InputId 0 entries; saved/recording
  status identifies the loop track stem pairs and the native GUI text reflects
  them. No APVTS parameter, schema or saved compatibility change was added.
- Loop outputs join the complete transactional set: admission rejects an
  existing derived loop stem without overwrite authorization; authorized
  overwrite backs up and rolls back master, input stems and loop stems together;
  write/header/finalize/publish failure, overflow, cancel, device release or
  processor close removes all temporaries and publishes no partial set.
  Loop-stem storage is allocated off-audio at admission only for the selected
  tracks, bounded by the existing take/ring limits and at most two retained
  rings; callback allocation/free stays zero.
- Focused production-processor tests cover 64/128 exact source-aligned dry and
  post-FX wet stems, post-pan master alignment, loop mute/solo/fader-controlled
  master with unaffected stems, non-playing track exclusion, overwrite conflict,
  mid-publish rollback of the full previous set, loop-header finalize cleanup and
  zero audio-thread allocation/free.
- Honest limits: loops only; drones, samplers and hosted instrument tracks have
  no native path, so EXP ALL is not complete. Mastering/normalization, `.trk`
  replay, a shared timeline across separate exports, native CLI migration and
  physical device/listening/OS-dialog validation remain separate. This candidate
  awaits deterministic validation and independent audit.

## LIVE master mixer input-routing integration — candidate 14 December 2026

- Reused the unchanged original `MasterMixManager.renderLive` markup for the
  LIVE master and stable `InputId` 0 strips instead of adding a parallel mixer.
  The master strip routes its existing volume wheel/slider to the existing
  `masterGain` APVTS parameter; the input strip routes its existing volume
  slider/wheel to the existing native `InputMixer` fader command and its
  original `M` button to the approved performed-mix input mute. Its LIVE meter
  displays the native audio-owner input RMS/held-peak/clip reading (post-FX/
  fader/pan, before mute/solo). Input monitor/solo, source mode, trim, pan,
  capture tap and monitor level remain in the existing INPUT MIXER strip.
- The LIVE master RMS/held-peak meter remains an explicit unavailable
  placeholder because the native snapshot still publishes only post-limiter
  block peaks; the existing MASTER output readout is unchanged. Drone and
  sampler LIVE strips remain excluded. No DSP, tap positions, saved state,
  APVTS IDs, MIDI targets, stem recorder or `AionLiveMixerMarkup` projection
  of snapshots without mixer/master fields changed; the existing input0 and
  loop DRY/WET stems and EXP ALL transaction behavior are preserved.
- Focused frontend markup/controller checks and NativeUiSmoke LIVE strip
  interaction checks were added. This is a candidate awaiting deterministic
  validation and independent audit; physical device/listening and OS-dialog
  claims remain separate.

## LIVE master meter completion — candidate 15 December 2026

- Replaced the explicit unavailable placeholder on the existing LIVE master
  strip meter (`live_mm_vu_master`) with the approved native audio-owner
  pre-limiter performed-mix (`M`-tap) RMS/held-peak/clip `recordMeter` snapshot
  reading, projected through the existing `AionLoopMeter` /
  `AionRenderLoopMeter` path. The meter keeps its pre-limiter performed-mix
  description and aria-label after refresh; the existing MASTER post-limiter
  output readout is unchanged. No DSP, tap positions, saved state or schema
  changed, and the approved input0/loop DRY/WET and EXP ALL behavior was
  preserved.
- Focused frontend projection/title/aria-label assertions and the actual
  desktop NativeUiSmoke LIVE strip block now require the active master meter
  with a live native `aria-valuetext`, removing the aria-disabled placeholder
  expectation. This candidate awaits deterministic validation and independent
  audit; physical device/listening claims remain separate.

## Native input EQ — candidate 15 December 2026

InputId 0 now has bounded native FX placements, initially supporting the existing
`native:eq` kernel. EQ 1 controls are in the original INPUT strip and the shared
`mixer/fx` request reaches the same audio owner through GUI/development CLI.
Default empty/bypassed processing preserves current audio. Enabled EQ changes
post-trim WET only; DRY remains exact, with fader/pan/mute and monitor routing
after the approved tap. The existing master mixer and loop FX remain separate.
Mixer v2 stores independent slot parameters and loads legacy v1 empty chains.

This is a candidate pending deterministic validation and independent audio/state/
concurrency audit. It does not implement hosting, global input-chain presets,
mastering, tracker replay, drones/samplers or a native executable CLI. Listening
and physical-device checks are not established by software regressions.

## Input FX-only preset library — candidate 15 December 2026

- Added a bounded, message-owned library of named InputId 0 FX-only presets to
  the existing native:eq slot/backend architecture. A preset captures only the
  complete four-slot FX chain (backend/enabled/parameters); trim, source, fader,
  pan, mute, solo, loop capture tap and monitor level are neither stored nor
  changed by preset apply. Preset IDs are stable monotonic anchors (never reused)
  separate from unique UTF-8 names (1..64 bytes, no control characters).
- Shared protocol: `mixer` actions `savePreset`, `deletePreset`, `applyPreset`
  (generation/InputId-fenced) and read-only `presets`; snapshots expose metadata
  only via `mixer.presets` while `presets` returns full `{id,name,fxSlots}`
  entries. Apply replaces the whole chain through the existing mixer queue and
  preserves strip/monitor fields; delete leaves the current chain untouched.
  The native INPUT strip has matching PRESET selector, NAME field, SAVE PRESET
  and DELETE PRESET controls; save/apply/delete are generation-fenced and
  refresh the metadata list.
- Mixer state v3 adds a strict `InputFxLibrary` child (version, monotonic ID
  anchor, bounded entries with full FX slot validation). v1/v2 states and legacy
  states without MixerState still load with an empty library; malformed,
  duplicate, future-version or unknown library/FX state rejects the whole restore
  atomically without changing the accepted session. Library ownership and string
  storage stay on the message owner; the audio callback still receives only the
  fixed-size resolved chain with zero allocation/locks.
- Focused core/processor/frontend tests and docs cover versioned state loading,
  malformed rejection, FX-only capture/apply, stable IDs, capacity and GUI
  request shapes. This candidate awaits deterministic Windows/Linux validation
  and independent audit; no hosting, factory catalog/import-export, whole-mixer
  scenes, physical device/listening, wrapper or native executable CLI claim is
  made here.

## Input FX preset rename — candidate 16 December 2026

- Added generation/InputId-fenced `mixer` action `renamePreset` (`presetId` +
  UTF-8 `name`) beside save/delete/apply. Validation rejects unknown IDs,
  malformed/blank/overlong names and duplicate names (excluding the target
  itself) before mutating anything; accepted renames update only the label,
  keep the stable ID, FX chain and `nextPresetId` anchor unchanged, and return
  the updated `preset` plus metadata `mixer`.
- Native INPUT strip adds a focused RENAME PRESET button beside the existing
  preset controls. It reuses the NAME field, stays disabled without a selected
  visible preset, preserves the active selected ID/focus across library
  rebuilds, keeps delete/rename state coherent and clears stale rejection status
  on retry. Project v3 save/open preserves renamed UTF-8 names, stable IDs and
  the monotonic ID anchor; project inspect rejects duplicate or malformed preset
  names. Existing v1/v2/v3 compatibility and saved preset IDs are unchanged.
- Tests extend FrontendTests, MasterRecordTests, ProjectSaveTests and actual
  WebView2 NativeUiSmoke (rename, duplicate/invalid rejection, save/open reopen
  and 64/128). This candidate awaits deterministic Windows/Linux validation and
  independent audit; no hosting, factory catalog/import-export, whole-mixer
  scenes, physical device/listening, wrapper or native executable CLI claim is
  made here.

## Input FX preset duplicate — candidate 16 December 2026

- Added generation/InputId-fenced `mixer` action `duplicatePreset` (`presetId` +
  UTF-8 `name`) beside save/delete/apply/rename. It validates the source ID,
  name bounds, uniqueness, capacity and ID anchor before mutating, copies the
  source FX chain to a fresh `nextPresetId` ID and returns the new `preset` plus
  metadata `mixer`. Rejections are atomic and leave source, other presets, the
  current chain and the monotonic ID anchor untouched.
- Native INPUT strip adds a focused DUPLICATE PRESET button using the NAME field
  and stable selected preset ID. It stays disabled without a selected visible
  preset, preserves selection/focus/disabled state across library rebuilds,
  clears stale rejection status on retry and selects the copied preset under its
  new ID once the library refresh arrives.
- Tests extend FrontendTests (request shape, focus/disabled/retry ownership),
  MasterRecordTests (success, unknown/malformed/duplicate/full rejection
  atomicity, stable ID/chain/anchor), ProjectSaveTests (save/open UTF-8/ID/anchor
  roundtrip plus malformed/duplicate inspect rejection) and actual WebView2
  NativeUiSmoke (duplicate and save/open reopen). This candidate awaits
  deterministic Windows/Linux validation and independent audit; no hosting,
  factory catalog/import-export, whole-mixer scenes, physical
  device/listening, wrapper or native executable CLI claim is made here.

## Input FX preset reorder — candidate 16 December 2026

- Added generation/InputId-fenced `mixer` action `movePreset` (`presetId` +
  direction `"up"` or `"down"`) beside save/delete/apply/rename/duplicate. It
  validates the source ID, exact direction and target bounds before mutation,
  swaps only adjacent stored library entry order, returns the moved `preset`
  plus metadata `mixer`, and preserves stable IDs, names, FX chains,
  `nextPresetId` anchor and the current accepted FX chain without queuing an
  audio callback mixer update. Rejections (unknown/malformed ID, missing or
  unsupported direction, first-up/last-down bounds, stale generation, wrong
  InputId) are atomic.
- Native INPUT strip adds focused MOVE UP / MOVE DOWN buttons using the selected
  visible preset. They stay disabled without a selected visible preset or at the
  corresponding order boundary, preserve selection/focus/disabled ownership
  across library rebuilds, send exact direction requests, apply local guards
  before sending and clear stale rejection status on retry.
- Project v3 save/open preserves stored library entry order with stable IDs,
  UTF-8 names and chains; project inspect accepts valid reordered libraries.
  Tests extend FrontendTests (request shape/local guards/focus/disabled),
  MasterRecordTests (atomic success/bounds/malformed/stale/wrong-InputId and
  preserved chains/anchor), ProjectSaveTests (save/open/state/inspect order
  persistence) and actual WebView2 NativeUiSmoke (move up/down, rejection retry,
  focused reorder and save/open order). This candidate awaits deterministic
  Windows/Linux validation and independent audit; no hosting, factory catalog
  import-export, whole-mixer scenes, physical device/listening, wrapper or
  native executable CLI claim is made here.

## Input FX placement selector — candidate 17 December 2026

- Exposed the existing four InputId 0 FX placement slots in the native INPUT
  strip through one SLOT selector (stable indices 0..3, options FX 1..FX 4).
  The existing EQ enable/low/high cut/first-band frequency/gain controls keep
  their IDs and now target and display the selected slot's own native enabled
  state and parameters; an empty slot shows native defaults and bypass while a
  bypassed occupied slot shows its own stored parameters unchecked.
- Selecting a placement is presentation-only: it sends no request, does not
  edit audio or snapshot state, does not copy another slot's settings, and
  keeps the selected input FX preset. Real EQ edits still clear preset
  selection and send the existing generation-bound `mixer` `fx` action with
  `slot` set to the edited placement, `backend: "native:eq"` and only the
  changed `enabled` or `parameters` field. Current layout/IDs, preset/routing
  controls, DSP, backend registry, plugin tab, state schema and development CLI
  are unchanged.
- Tests extend FrontendTests (production renderer/listener VM coverage for
  empty/bypassed/occupied slots, exact per-slot request shapes, generation
  freshness, focus/snapshot ownership and preset-selection preservation) and
  actual WebView2 NativeUiSmoke (selector focus, no-request slot switches,
  three slot-state cases, exact intercepted requests, other-slot/preset
  preservation, and reload resetting the local edited slot to slot 0 while
  displaying native slot 0 state). This candidate awaits deterministic
  Windows/Linux validation and independent audit; physical device/listening,
  hosting, factory catalog import-export and native executable CLI claims are
  unchanged.

## Input EQ remaining parameters — candidate 17 December 2026

- Exposed the remaining 20 native:eq parameters for the selected InputId 0 FX
  placement in the existing native INPUT strip: low/high shelf
  frequency/gain, bands 2..6 frequency/gain/Q and first-band Q. Each new
  control keeps the `native-input-eq-<param>` and `-value` ID pattern, mirrors
  the native parameter defaults/ranges, displays the selected slot's own value
  (or native default for an empty slot) and sends the existing generation-bound
  `mixer` `fx` request with `slot`, `backend: "native:eq"` and only the changed
  `parameters` field.
- The existing SLOT selector and low/high cut/first-band controls keep their
  IDs, markup and behavior. Slot selection remains presentation-only with
  focus ownership and preserved preset selection; real edits of any remaining
  control clear preset selection. No DSP, backend registry, preset/state
  schema, routing or development CLI changes are made.
- Tests extend FrontendTests (all 24 markup/control bindings, defaults,
  formatting, focused-control refresh, exact changed-field requests and
  preset-selection clearing) and actual WebView2 NativeUiSmoke (defaults,
  per-slot display, exact intercepted requests for Q/band/shelf edits with
  focus ownership, preset clearing and post-reload display of native slot 0
  values). This candidate awaits deterministic Windows/Linux validation and
  independent audit; listening, hosting, wrapper and native executable CLI
  claims are unchanged.

## Input FX Effects Controls tab — candidate 17 December 2026

- Moved the existing InputId 0 slot selector, native:eq parameter controls,
  RESET FLAT, CLEAR SLOT and FX-only preset library controls out of the native
  INPUT mixer/router strip into a dedicated INPUT 0 tab in the existing Effects
  Controls area. The INPUT strip keeps source, loop capture, trim, fader, pan,
  mute, solo, monitor, levels and meters.
- Effects Controls creates input tabs only from actual snapshot
  `mixer.inputs[]` entries, appended after the 20 loop tabs. Selecting an input
  tab shows only the input-scope FX panel and hides loop track effect modules;
  selecting a loop tab restores track scope. Input tab selection is
  presentation-only (no midiConfig/mixer request and no change to the selected
  loop track). All existing control IDs, generation-bound `mixer` `fx`/preset
  request shapes, per-slot state, focus ownership, disabled lifecycle and
  preset selection behavior are preserved.
- The input panel labels its scope as INPUT 0 (InputId 0) and states that
  native EQ is the only implemented input effect and that Loop track effects
  and Reverse remain in the Loop tabs. No DSP, backend, saved-state schema, CLI
  protocol, fake additional inputs or additional input effects are added.
- Focused FrontendTests cover markup relocation, actual-input tab creation,
  scope visibility and selection request ownership. Actual WebView2
  NativeUiSmoke covers absence from INPUT, visible-only selected input tab,
  track/input tab switching, preserved state and reload scope. This candidate
  awaits deterministic validation and independent audit; listening/physical
  device claims remain separate.

## Input FX Compressor backend — candidate 17 December 2026

- Extended the InputId 0 input FX slice with the next owner-approved track
  effect backend, `native:compressor`, reusing the existing native `Compressor`
  DSP kernel, fixed 7-parameter values/ranges, frozen preset list and manual
  transition/ownership approach. Four placement slots keep independent state;
  existing `native:eq`, empty, slot indices and generation-bound `mixer` `fx`
  request shapes remain unchanged.
- `mixer` `fx` now accepts `backend: "native:compressor"` with `enabled`,
  Compressor `parameters` (changed fields only, decimal bounds before Float32
  storage) and/or a validated frozen `preset` name; preset plus parameters is
  rejected atomically. Snapshots expose Compressor `preset` names and the 7
  `parameters`; input FX presets capture the full chain including Compressor
  slots. No new saved schema version is added: MixerState v3 stores Compressor
  slots as strict `FxSlot` nodes with backend, enabled, preset index and 7
  parameters, and existing v1/v2/v3 state compatibility is preserved.
- The Effects Controls INPUT 0 tab now exposes `native-input-compressor-enabled`,
  `native-input-compressor-preset`, and `native-input-compressor-<param>` with
  `-value` readouts alongside the existing slot selector/native EQ controls.
  Controls exist only in the input tab, display the selected slot's native
  state/defaults with focus ownership and audio-ready disabled lifecycle, target
  the selected slot with generation-bound `mixer` `fx` requests and clear the FX
  library preset selection on real edits. Loop track Compressor controls, other
  track effects, existing `native-input-*` IDs, router fields and preset library
  semantics are unchanged; no CLEAR ALL, Reverse, fake inputs or new panels.
- Focused core/processor tests cover native Compressor parity, smoothing,
  bypass identity, zero callback allocation, request validation, preset/library
  roundtrip, v3 state restore/rejection and Loop track Compressor isolation.
  FrontendTests and actual WebView2 NativeUiSmoke cover input-tab-only control
  placement, per-slot state/focus/requests, preserved other slots/inputs/track
  Compressor settings and project save/open reload state. This candidate awaits
  deterministic Windows/Linux 64/128 validation and independent audit; no
  physical device/listening or native executable CLI claim is made.

## Input FX Delay backend — candidate 17 December 2026

- Extended the InputId 0 input FX slice with the next owner-approved track
  effect backend, `native:delay`, reusing the existing native `Delay` DSP
  kernel, fixed original 7 parameter names/ranges, frozen 9 preset names and
  manual enable/bypass/time-transition behavior. Four placement slots keep
  independent state; existing `native:eq`, `native:compressor`, empty, slot
  indices and generation-bound `mixer` `fx` request shapes remain unchanged.
- Delay ring storage for all four slots is prepared only on the stopped prepare
  boundary and reused afterward, so live enable/bypass, parameter edits, preset
  changes, tempo updates and clear transitions perform no audio-callback
  allocation/free or locking. `mixer` `fx` accepts `backend: "native:delay"` with
  `enabled`, Delay `parameters` (changed fields only, decimal bounds and exact
  0/1 `sync`, double-precision values) and/or a validated frozen `preset` name;
  preset plus parameters is rejected atomically. Snapshots expose Delay `preset`
  names and all 7 `parameters`; input FX presets capture the full chain including
  Delay slots. MixerState remains v3 with strict `FxSlot` XML storing Delay
  backend, enabled, preset index and exact 7 parameters; existing v1/v2/v3 state
  compatibility is preserved.
- The Effects Controls INPUT 0 tab now exposes `native-input-delay-enabled`,
  `native-input-delay-preset`, the six `native-input-delay-<param>` slider
  controls with `-value` readouts (`time`, `repetitions`, `damp`, `mix`,
  `panSpeed`, `panDepth`) and `native-input-delay-sync` as a checkbox alongside
  the existing slot selector/native EQ/Compressor controls. Controls exist only
  in the input tab, display the selected slot's native state/defaults with focus
  ownership and audio-ready disabled lifecycle, target the selected slot with
  generation-bound `mixer` `fx` requests and clear the FX library preset
  selection on real edits. Loop track Delay controls, other track effects,
  existing `native-input-*` IDs, router fields and preset library semantics are
  unchanged; no CLEAR ALL, Reverse, fake inputs or new panels.
- Focused core/processor tests cover native Delay parity, live edits/time
  transitions, settled bypass identity, zero callback allocation, request/state
  validation, preset/library roundtrip, v3 strict restore/rejection and v1/v2
  compatibility. FrontendTests and actual WebView2 NativeUiSmoke cover
  input-tab-only control placement, per-slot state/focus/requests, preserved
  other slots/inputs/Loop track Delay settings and project save/open reload
  state. This candidate awaits deterministic Windows/Linux 64/128 validation and
  independent audit; no physical device/listening or native executable CLI claim
  is made.

## Input FX Drive backend — candidate 17 December 2026

- Extended the InputId 0 input FX slice with the next owner-approved track
  effect backend, `native:drive`, reusing the existing native Drive DSP/state
  without new DSP or invented presets. Exact kind contract recorded here: the
  backend is fixed to the owner-approved `DriveKind::distortion` (existing
  Distortion controls `amount`/`shape`/`tone`/`volume`/`mix` with their existing
  ranges, frozen 6 `distortionPresets` names and values, existing 10 ms
  parameter/bypass smoothing). There is no per-slot kind field, kind request
  value or kind UI; adding a kind selector is separate owner-approved work.
- Four independent stable placement slots are preserved. Generation-bound
  `mixer` `fx` requests accept `backend: "native:drive"` with `enabled`,
  exclusive `preset` or `parameters` (finite numeric bounds, exact double
  values) and reject unknown slots/backends/presets/parameters atomically.
  Snapshots expose `mixer.inputs[0].fxSlots` with `backend`, `enabled`, frozen
  preset name or empty, and exact double `parameters`. MixerState remains v3
  with strict `FxSlot` XML storing the Drive preset index and exact double
  parameters; v1/v2/v3 compatibility and malformed/future-state rejection are
  retained. FX-only preset library capture/apply includes Drive slots while
  strip/routing/monitor fields remain excluded.
- Effects Controls INPUT 0 tab exposes stable `native-input-drive-enabled`,
  `native-input-drive-preset`, and `native-input-drive-amount`/`-shape`/`-tone`/
  `-volume`/`-mix` plus `-value` controls only in the input FX panel, with
  per-slot state/focus/disabled lifecycle, preset clearing and preserved Loop
  track Drive/other-slot state. Drive objects are fixed-storage and prepared
  only on the stopped `InputMixer::prepare`/open boundary; live backend/bypass/
  parameter transitions allocate/free/lock nothing on the audio callback.
- Added focused core/processor 64/128 tests (exact DRY, native Drive kernel/
  edit/bypass parity, zero callback allocation, generation/validation, exact
  double v3 XML roundtrip/rejection, FX library capture/apply, Loop track Drive
  isolation), FrontendTests, project save/open assertions and actual WebView2
  NativeUiSmoke coverage. This candidate awaits deterministic Windows/Linux
  validation and independent audit; no hosting, listening/device, DAW or native
  executable CLI claim is made here.

## Input FX Reverb backend — candidate 17 December 2026

- Extended the InputId 0 input FX slice with the next backend, `native:reverb`,
  reusing the existing native Reverb convolution DSP without new DSP, presets or
  engine selector. The backend is fixed to the convolution engine with the
  existing six Reverb controls `volume`/`mix`/`duration`/`decay`/`damp`/
  `predelay` and their ranges, the frozen 17 convolution preset names/values, and
  existing control/predelay smoothing plus 20 ms prepared-graph crossfade
  behavior. There is no machine-engine field, kind field or engine UI.
- Four independent stable placement slots are preserved. Generation-bound
  `mixer` `fx` requests accept `backend: "native:reverb"` with `enabled`,
  exclusive `preset` or `parameters` (finite bounds before exact double storage)
  and reject unknown slots/backends/presets/parameters atomically. Snapshots
  expose `mixer.inputs[0].fxSlots` with `backend`, `enabled`, frozen convolution
  preset name or empty, and exact double `parameters`. MixerState remains v3
  with strict `FxSlot` XML storing the Reverb preset index and exact double
  parameters; v1/v2/v3 compatibility and malformed/future-state rejection are
  retained. FX-only preset library capture/apply includes Reverb slots while
  strip/routing/monitor fields remain excluded.
- Reverb storage is fixed-size: direct per-slot graphs are prepared on the
  stopped `InputMixer::prepare`/project-open boundary, and live shape/preset
  replacements are prepared off the audio callback on the message owner into a
  bounded fixed pool and handed to audio lock-free with retirement returned for
  off-callback collection. Live enable/bypass, parameter and preset changes
  therefore allocate, free and lock nothing on the audio callback; live controls
  and bypass reuse existing Reverb smoothing and preset/shape changes crossfade
  from the previous prepared graph.
- Effects Controls INPUT 0 tab exposes stable `native-input-reverb-enabled`,
  `native-input-reverb-preset`, and `native-input-reverb-volume`/`-mix`/
  `-duration`/`-decay`/`-damp`/`-predelay` plus `-value` controls only in the
  input FX panel, with per-slot state/focus/disabled lifecycle, preset clearing
  and preserved Loop track Reverb/other-slot state.
- Added focused core/processor 64/128 tests (exact DRY, native convolution
  kernel/live control/shape preset crossfade/bypass parity, zero callback
  allocation/free, generation/validation, exact double v3 XML roundtrip/
  rejection, FX library capture/apply, Loop track Reverb isolation),
  FrontendTests, project save/open assertions and actual WebView2 NativeUiSmoke
  coverage. This candidate awaits deterministic Windows/Linux validation and
  independent audit; no hosting, listening/device, DAW or native executable CLI
  claim is made here.

## Input FX loop-track UI alignment — candidate 18 December 2026

- Aligned the InputId 0 FX strip with the regular loop-track FX workflow: the
  same toolbar/group structure and control order (FX button, FULL PRESET,
  CHAIN PRESET, editable effect-letter CHAIN field) plus per-placement bypass
  checkboxes and effect-label hyperlinks using the regular loop-track labels,
  colours and tab/reveal behaviour. The chain field is bounded to 256 characters
  like loop tracks instead of silently truncating at four; no Reverse or
  loop-only effect is added. Chain membership/order edits remain separate from
  effect bypass, duplicate placements keep independent toggles/panels, and input
  and loop track targets remain isolated.
- FULL PRESET now uses the loop-track `FULL PRESET`/`[FULL] name` presentation
  for complete input FX settings; CHAIN PRESET uses `CHAIN PRESET`/`[CHAIN] name`
  order-only semantics. All factory chain presets are listed in full rather than
  filtered out; unsupported letters or over-capacity orders are rejected through
  the existing native validation with an honest input-capacity/backend message
  and no truncation. Saved input preset order-only recall via `applyChainPreset`
  is retained, and the input library controls remain below the shared panels.
- The regular EQ panel now enables its preset selector for input placements by
  mapping the shared native EQ_PRESETS values through the existing generation-
  /expectedBackend-bound `mixer` `fx` `parameters` command; the regular graph,
  band handles, controls and reset keep the same shared panel. The new behavior
  is covered by FrontendTests and the real WebView2 InputFxLayoutUi/NativeUiSmoke
  checks (not rerun here); no DSP, state schema, CLI protocol or capacity
  expansion is added by this UI slice.

## Input FX Griz backend — candidate 21 December 2026

- Extended the InputId 0 input FX slice with the next backend, `native:griz`,
  reusing the existing native Griz DSP without new DSP, presets or widget. The
  backend keeps the nine original controls `rate`/`wave`/`depth`/`bias`/`drive`/
  `vcfMode`/`makeup`/`slewLimit`/`mix` and ranges, the six frozen preset
  names/values and the existing internal 20 ms control/enable ramps. There is
  no input-only DSP, kind request field or second widget catalog.
- `aion::InputFxBackend` appends `griz=9` after every existing value, so prior
  backend IDs are unchanged. Four stable placement slots remain.
  Generation-bound `mixer` `fx` requests accept `backend: "native:griz"` with
  `enabled`, exclusive `preset` or `parameters` (finite numeric bounds, integral
  wave/mode, before exact double storage) and reject unknown slots/backends/
  presets/parameters atomically. Snapshots expose `backend`, `enabled`, frozen
  preset name or empty, and exact double `parameters`.
- MixerState remains v3 with strict `FxSlot` XML storing the Griz preset index
  and exact double parameters; v1/v2/v3 compatibility, malformed/future-state
  rejection and preservation of the accepted chain are retained. The FX-only
  preset library capture/apply includes Griz slots while strip/routing/monitor
  fields remain excluded.
- Griz storage is fixed-size and prepared only on the stopped prepare boundary
  (including a rate change); live edits reuse the prepared instance and the
  audio callback allocates, frees and locks nothing. Loop track Griz owners are
  separate and remain unchanged. The shared regular Griz panel is provisioned
  through the explicit input placement adapter; the visible row gains only the
  supported G entry.

## Input FX Fuzz backend — candidate 20 December 2026

- Extended the InputId 0 input FX slice with the next backend, `native:fuzz`,
  reusing the existing native Drive kernel with `DriveKind::fuzz`: frozen Fuzz
  controls `gain`/`bias`/`tone`/`volume`/`mix` and ranges, five fuzz preset
  names/values, and the existing 10 ms parameter/bypass smoothing. There is no
  input-only DSP, kind request field or second widget catalog.
- `aion::InputFxBackend` appends `fuzz=8` after every existing value, so prior
  backend IDs are unchanged. Four stable placement slots remain.
  Generation-bound `mixer` `fx` requests accept `backend: "native:fuzz"` with
  `enabled`, exclusive `preset` or `parameters` (finite numeric bounds before
  exact double storage) and reject unknown slots/backends/presets/parameters
  atomically. Snapshots expose `backend`, `enabled`, frozen preset name or
  empty, and exact double `parameters`.
- MixerState remains v3 with strict `FxSlot` XML storing the Fuzz preset index
  and exact double parameters; v1/v2/v3 compatibility, malformed/future-state
  rejection and preservation of the accepted chain are retained. The FX-only
  preset library capture/apply includes Fuzz slots while strip/routing/monitor
  fields remain excluded.
- Distortion (T) and Fuzz (F) keep independent fixed-storage Drive instances
  prepared off callback, so a slot can cross between those backends without
  re-preparing on the audio callback. Live edits reuse the prepared instances,
  and the audio callback allocates, frees and locks nothing. The shared regular
  drive panel is provisioned through the explicit input placement adapter with
  the Fuzz variant; the visible row gains only the supported F entry.

## Input FX ZigZ backend — candidate 19 December 2026

- Extended the InputId 0 input FX slice with the next backend, `native:zigZ`,
  reusing the existing native ZigZ pan DSP without new DSP, presets or widget.
  The backend keeps the three controls `rate`/`depth`/`phase` and ranges, the
  frozen seven preset names/values, 20 ms control/enable ramps and the
  replace-at-now Phase behavior; tempo follows the shared input-mixer BPM.
- Four independent stable placement slots remain. Generation-bound `mixer`
  `fx` requests accept `backend: "native:zigZ"` with `enabled`, exclusive
  `preset` or `parameters` (finite numeric bounds before exact double storage)
  and reject unknown slots/backends/presets/parameters atomically. Snapshots
  expose `backend`, `enabled`, frozen preset name or empty, and exact double
  `parameters`. MixerState remains v3 with strict `FxSlot` XML storing the ZigZ
  preset index and exact double parameters; v1/v2/v3 compatibility and
  malformed/future-state rejection are retained. FX-only preset library
  capture/apply includes ZigZ slots while strip/routing/monitor fields remain
  excluded.
- ZigZ storage is fixed-size and prepared off callback; live edits reuse the
  prepared instance, so the audio callback allocates, frees and locks nothing.
  Project-open adoption stages settings off audio before the lock-free install
  boundary and does not allocate on the audio callback.
- This first slice is native DSP plus command/state/library integration: the
  visible input FX catalog/layout is unchanged and becomes a later focused UI
  slice.

## Input FX Dusk backend — candidate 17 December 2026

- Extended the InputId 0 input FX slice with the next backend, `native:dusk`,
  reusing the existing native Dusk DSP without new DSP, presets or engine/kind
  UI. The backend keeps the existing eight Dusk controls `time`/`grainMix`/
  `grainSize`/`haunt`/`shimmer`/`verbMix`/`panSpeed`/`panDepth` and ranges, the
  frozen eight preset names/values, and existing control/preset transition
  behavior. The fixed per-slot seed contract is `0x2001 + slot`.
- Four independent stable placement slots are preserved. Generation-bound
  `mixer` `fx` requests accept `backend: "native:dusk"` with `enabled`,
  exclusive `preset` or `parameters` (finite numeric bounds before exact double
  storage) and reject unknown slots/backends/presets/parameters atomically.
  Snapshots expose `mixer.inputs[0].fxSlots` with `backend`, `enabled`, frozen
  preset name or empty, and exact double `parameters`. MixerState remains v3
  with strict `FxSlot` XML storing the Dusk preset index and exact double
  parameters; v1/v2/v3 compatibility and malformed/future-state rejection are
  retained. FX-only preset library capture/apply includes Dusk slots while
  strip/routing/monitor fields remain excluded.
- Dusk storage is fixed-size and off-callback: every Dusk object is prepared off
  the audio callback into a bounded three-per-slot pool, replacements are handed
  across lock-free, and retired objects are collected off audio. Live
  enable/bypass, parameter and preset transitions reuse the prepared Dusk object
  and its existing smoothing, so the audio callback allocates, frees and locks
  nothing. Pool saturation rejects atomically and recovers after audio consumes
  and retires queued handles; project-open adoption stages prepared Dusk objects
  off audio before the lock-free install boundary.
- Effects Controls INPUT 0 tab exposes stable `native-input-dusk-enabled`,
  `native-input-dusk-preset`, and `native-input-dusk-time`/`-grainMix`/
  `-grainSize`/`-haunt`/`-shimmer`/`-verbMix`/`-panSpeed`/`-panDepth` plus
  `-value` controls only in the input FX panel, with per-slot state/focus/
  disabled lifecycle, fenced preset-rejection restore, preset clearing and
  preserved Loop track Dusk/other-slot state.
- Added focused core/processor 64/128 tests (exact DRY, native Dusk kernel/live
  control/preset transition/bypass parity, bounded pool saturation/recovery,
  project-open lock-free adoption, zero callback allocation/free, generation/
  validation, exact double v3 XML roundtrip/rejection, FX library capture/apply,
  Loop track Dusk isolation), FrontendTests, project save/open assertions and
  actual WebView2 NativeUiSmoke coverage. This candidate awaits deterministic
  Windows/Linux validation and independent audit; no hosting, listening/device,
  DAW or native executable CLI claim is made here.

## EXP ALL drone track dry/wet stems — candidate 25 December 2026

- The existing explicit RECORD MASTER / EXP ALL transaction now also writes
  sample-aligned DRY/WET stems for each active committed native drone track
  (`playing` transport intent at admission: armed starts retain it, while
  stopped/stopping drones whose stop request cleared it are excluded; ids
  outside the current inventory are excluded). Stable
  zero-based `droneId` identities derive sibling paths
  `<master-base>.drone<droneId>-dry.wav` and `<master-base>.drone<droneId>-wet.wav`
  beside the master, and snapshot `masterRecordStems`/CLI `stems` append
  `{droneId, tap, path}` after input 0 and loop entries. Saved/recording status
  text reports the drone stem count.
- Drone stems derive from the existing audio-owned `DroneBank` pass in the same
  callback frames as the performed master, input and loop stems; no second DSP
  graph or background recorder is created. DRY is the native per-drone bus
  before its FX chain and WET is the post-chain per-drone output. The existing
  upstream per-drone volume/pan/mute controls are part of that native bus before
  FX and the synth has no separate post-FX fader/pan/mute/solo: therefore both
  stems include the existing pre-FX volume/pan, and a muted active drone writes
  aligned silence, preserving live drone playback, mute behavior and the
  accepted isolated drone dry/wet export byte path. This is the documented
  drone-specific tap-policy difference from the loop post-FX-fader/pan/mute
  contract; no live sound, saved schema/IDs or drone export behavior changed.
- Drone stems join the complete temporary write, header finalize, overwrite
  backup, atomic publish, rollback and failure/cancel/device-release cleanup set
  with master, input and loop stems. Existing derived drone stem destinations
  require explicit overwrite authorization; frame counts must match exactly.
  `DroneBank` stem taps, `MasterRecorder` drone rings and processor scratch are
  bounded/prepared off audio; callback allocation/free and file I/O remain zero.
- Focused production-processor tests at 64/128 cover exact pre-FX/post-FX
  isolated drone oracle floats, FX dry/wet separation, two-drone isolation and
  summed wet/master alignment, existing mute behavior, stopped-drone exclusion,
  snapshot naming, overwrite conflict, drone header finalize failure, cancel,
  release, full mixed master/input/loop/drone rollback and direct ring wrap.
  Honest limits: sampler and hosted-instrument tracks still have no native stem
  path, so EXP ALL is not complete; mastering/normalization, `.trk` replay,
  common multi-export timeline and physical device/listening/OS-dialog checks
  remain separate. Stems use the existing master-take float32 WAV writer, not a
  separate PCM16 stem format.

## EXP ALL sampler track dry/wet stems — candidate 25 December 2026

- The existing explicit RECORD MASTER / EXP ALL transaction now also writes
  sample-aligned DRY/WET stems for each active committed native sampler track at
  admission (`playing` transport intent and an available committed clip; stopped,
  empty and out-of-inventory samplers excluded). Stable zero-based `samplerId`
  identities derive sibling paths
  `<master-base>.sampler<samplerId>-dry.wav` and
  `<master-base>.sampler<samplerId>-wet.wav` beside the master, and snapshot
  `masterRecordStems`/CLI `stems` append `{samplerId, tap, path}` after drone
  entries. Saved/recording status text reports the sampler stem count.
- Sampler stems derive from the existing audio-owned `SamplerBank` voice pass in
  the same callback frames as the performed master, input, loop and drone stems;
  no second DSP graph, render pass or background recorder is added. DRY is the
  pre-FX per-track source bus after clip interpolation/rate/loop/start and the
  non-destructive chain Reverse flag; WET is the actual post-FX output of the
  sampler's isolated regular effect chain (shared Q/C/T/F/O/D/B/K/Z/G kernels).
  Both taps remain before the existing 20 ms gain ramp, volume, pan, mute and solo
  stage. With an empty chain DRY and WET are exact source-identical; with FX
  present WET carries the processed chain output while DRY preserves the source.
  Live sampler volume/pan/mute/solo remain audible on the performed master only,
  and a muted or solo-excluded active sampler still writes full-length raw stems,
  preserving live playback and the approved remixable-stem contract.
- Sampler stems join the complete temporary write, header finalize, overwrite
  backup, atomic publish, rollback and failure/cancel/device-release cleanup set
  with master, input, loop and drone stems. Existing derived sampler stem
  destinations require explicit overwrite authorization; frame counts must match
  exactly. `SamplerBank` source taps, `MasterRecorder` sampler rings and processor
  scratch are bounded/prepared off audio; callback allocation/free and file I/O
  remain zero.
- Focused production-processor tests at 64/128 cover exact isolated and paired
  sampler source-oracle floats, dry/wet identity, live hard-left/volume master
  alignment, mute/solo ignored by stems, stopped/empty exclusion, stable snapshot
  naming/order beside drone stems, overwrite conflict, sampler publish rollback,
  sampler header finalize failure, cancel, device release and zero callback
  allocation/free, plus direct ring wrap and Engine mask validation. Honest
  limits: hosted/external instrument tracks still have no independent track
  identity or separate stem path, so EXP ALL is not complete; mastering/
  normalization, `.trk` replay, common multi-export timeline and physical
  device/listening/OS-dialog checks remain separate. Stems use the existing
  master-take float32 WAV writer.

## InputId 0 hosted VST3/LV2 source foundation — candidate 27 December 2026

- The single approved InputId 0 strip can select a native hosted instrument
  source (`hosted-instrument`) instead of hardware stereo/mono pair. JUCE VST3
  and LV2 format implementations perform off-audio discovery and stable identity
  lookup (format + file/URI + uniqueId) on the message owner; instance
  creation, state capture/restore, reprepare at the stopped prepare boundary,
  and destruction happen outside the audio callback. The audio callback consumes
  one lock-free pending handoff, renders stereo into the existing input path
  and retires replaced runtimes for message-owner deletion; missing, failed or
  exception-throwing plugins produce silence and never substitute hardware.
- Hosted output enters the same approved routing: DRY is pre-trim source; WET is
  post-trim and existing input FX; fader/pan/mute feed the performed master;
  armed-loop capture and aligned `input0-dry/wet` RECORD MASTER/EXP INPUT/EXP ALL
  stems consume the same taps. Raw incoming MIDI channel events are forwarded
  to the active plugin on the callback. Tests use an in-process JUCE
  `AudioPluginInstance` test seam through the production host/state/audio path,
  not external plugin binaries; real plugin editors, parameter automation,
  per-input hosted MIDI learn, latency compensation, out-of-process crash
  isolation and physical device/listening acceptance remain separate/unported.
- `HostedInstrumentState` version 1 stores identity and bounded base64 opaque
  state separately from MixerState v3. Malformed/future XML, malformed state,
  unavailable plugin identity and project opens lacking the persisted identity
  reject atomically without replacing the live session; legacy state without the
  section restores hardware input unchanged. Shared `hostedInstrument` CLI
  requests and snapshots expose the same owner with generation and five-second
  expiry fences; no speculative Plugins tab or visible control is added.
- Live plugin state capture boundary: initial state is captured at runtime
  creation (`load`, `setState`, host state restore and project open), and host/
  project saves recapture the live instrument state through a bounded 250 ms
  off-audio worker after a lock-free audio activity gate detaches the active
  runtime. `getStateInformation` never runs on the audio callback or concurrently
  with `processBlock`; a failed, busy, superseded or timed-out capture preserves
  the last committed `HostedInstrumentState` and reports status through the
  existing snapshot error plus `recaptureStatus`/`recaptureError`. Serial,
  generation and publication-epoch guards reject stale results across rapid
  save/setState/load/unload, and legacy states without the section are
  unchanged. The pending runtime handoff is still an unconditional audio-owner
  exchange (no stale revision gate), so an interleaved publish cannot retire the
  newest runtime or silence hosted input.

## Hosted InputId 0 D6 latency compensation - candidate 1 January 2027

- The InputId 0 hosted instrument and ordered hosted-effect chain use their
  adopted prepared runtime reported latency for bounded D6 alignment. The total
  hosted input latency is the active hosted instrument latency (when source mode
  is `hosted-instrument`) plus the sum of active ready hosted effects in the
  current chain order; native effects remain zero latency. DRY gets the
  hosted-effect-chain delay, WET keeps the plugins' own delay, and every native
  bus, EXP ALL stem and the monitor-only click/count-in gets the total hosted
  input latency. This keeps DRY/WET, performed master, monitor and aligned
  input/loop/drone/sampler stems on one sample timeline; native-only paths with
  zero reported latency are bit-identical. Armed-loop capture uses the same
  aligned taps, then removes the observed total hosted latency once during
  off-audio finalization: the captured take is shifted left by that latency so
  its stored PCM sits on the transport/grid timeline (dropped pre-roll and the
  hard-cut end are zero, no tail extension). Playback then applies the current
  hosted latency once, so a recorded loop aligns exactly with the monitor-only
  click/count-in and pre-existing native loops without double delay. Native
  zero-latency capture/overdub timing is unchanged.
- Delay storage is fixed bounded preparation/construction-time heap memory
  (4096 samples maximum total hosted input latency). Over-bound plugin latency
  is rejected at load/commit (or quarantined fail-closed if a runtime later
  exceeds the bound); preparation-time delay storage is reused on latency
  changes and callbacks perform zero allocation/free/I/O/locks. Bypass
  preserves the reported latency on its dry path so bypass/unbypass stays
  aligned; missing, failed or unavailable placements contribute zero and report
  `latencyCompensated:false` instead of claiming stale latency. Save recapture
  holds the prior alignment while the instrument is detached and inputs fail
  closed to silence rather than leaking delayed history.
- Snapshot/CLI exposes per-placement and total `latencySamples` with honest
  `latencyCompensated`; HostedInstrumentState v1, MixerState v3, effect/preset
  schemas and WAV/stem encodings are unchanged. The current no-metadata take/
  stem decision is reconciled in `docs/INPUT_MIXER_ROUTER_DECISIONS.md` under
  the planner-assigned hosted D6 slice scope: runtime alignment plus snapshot/
  CLI latency fields carry alignment; no per-file offset fields are added and
  a future take-metadata schema change remains separate. Fresh 64/128
  deterministic fixtures cover exact stereo impulse PCM for DRY/WET/master/
  monitor/EXP INPUT and loop EXP ALL stems, unchanged native zero-latency paths,
  bypass latency preservation, rapid setState/unload/prepare-rate changes,
  over-bound rejection, save recapture, host state restore, and recording an
  impulse loop through the hosted instrument/effect chain then playing the
  finalized loop with the monitor click and a pre-existing native loop at exact
  single-latency alignment. Listening, physical devices, real external plugin
  binaries/editors and OS dialogs remain separate validation work; deterministic
  tests use in-process JUCE instances.

## Immediate master recording and deferred local-take save/export - candidate 27 December 2026

- The existing `[M]ASTER REC` control and `M` key now start capture immediately
  on the first press with no destination dialog: the shared controller sends
  `masterRecord action=start local:true generation=...`. The next press sends
  `action=stop`, stops at an exact rendered sample boundary and finalizes the
  complete master plus aligned EXP INPUT / EXP ALL stems into a safe unique
  per-take local directory under `Aion-Looper/MasterTakes` (overridable only by
  the native test seam). Repeated takes never overwrite earlier local takes.
- The existing native recorder, tap positions, frame-aligned stem rings and
  off-audio message-timer WAV writer are unchanged; the audio callback still
  performs zero allocation/free/I/O and no second recorder or DSP graph exists.
  The idle/recording title and elapsed `MM:SS` timer continue to reflect the
  native `masterRecordFrames`/`masterRecordSeconds` state; completed local takes
  keep their exact duration and path.
- Destination choice is deferred to explicit save/export: the existing
  `EXP MASTER` / `EXP INPUT` / `EXP ALL` project controls open the native save
  destination for the completed local take when it is available. Direct export
  also remains available through `masterRecord action=save` (direct `output` +
  `overwrite`, or `choose:true` for the native save dialog) and CLI
  `master save --output ... [--overwrite]`. The save copies the latest completed
  local take set to the chosen base with transactional temporaries,
  backup/rollback on authorized overwrite, conflict refusal, and clear disk/
  publish failures. The save-chooser selection authorizes replacing the chosen
  master and all derived stems consistently. Cancel/failure removes only
  destination temporaries, clears stale save outcome/export fields and keeps the
  completed local take recoverable for retry. The explicit CLI
  `master record --output` direct-destination path remains unchanged.
- The last completed local take is tracked separately from an in-progress
  candidate: failed or cancelled new takes, local-storage failures, release and
  cancellation restore its metadata/state so it remains saveable. Duplicate or
  stale starts while a take or save is active preserve the active state and
  status. Preparation/device-release cleanup is requested atomically and serviced
  on the message thread, so prepare/reconfigure cannot race message-owned save
  storage. Unfinished takes are cleaned on explicit cancel, preparation/device
  release and failure, with clear status and cleared invalid paths.
- Focused production-processor tests cover immediate local start with no
  chooser, signal beyond a compact loop boundary without playing loops,
  non-silent PCM, exact duration/timer, unique repeated takes, aligned stems,
  explicit save/export/overwrite/conflict/rollback/cancel/failure recovery,
  duplicate/stale start preservation, completed-take recovery across cancelled
  and failed starts, chooser full-set overwrite, prepare-during-save
  cancellation, unfinished-take cleanup, device release and bad local storage;
  UI regressions cover the no-picker request shape, save-busy/export control
  state and bounded detail. Heavy Windows/Linux 64/128 builds, real desktop UI
  smoke and independent review are pending main coordinator integration.

## REAPER completed master-take and stem export — candidate 2 January 2027

- Added the shared native/CLI `reaperExportMaster` / `reaper export-master`
  operation for the latest completed saved RECORD MASTER take (direct completed
  output or the recoverable local take) and its saved EXP INPUT / EXP ALL stem
  set. It reuses the exact finalized stereo float32 WAV PCM bit-for-bit from the
  saved take/stem files and validates each canonical RIFF/WAVE header, stereo
  layout, sample rate, fact/data frame count and exact file size before writing.
  It does not re-render session audio, resample, normalize/master, synthesize
  missing stems or alter existing DSP/state/schema/UI paths.
- Writes a deterministic `.rpp` plus relative media beside it. The directory form
  uses `master-performance.rpp`; explicit `.rpp` paths use their base for
  `<base>.wav` (performed master) and the existing saved-stem names
  `<base>.input0-dry/wet.wav`, `<base>.loop<id>-dry/wet.wav`,
  `<base>.drone<id>-dry/wet.wav` and `<base>.sampler<id>-dry/wet.wav` in stable
  snapshot order. Each track/item references its relative media file with
  `POSITION 0`, `SOFFS 0`, `LOOP 0` and the take's exact `LENGTH`; project
  `SAMPLERATE` is the saved take capture rate and `TEMPO` is the current session
  tempo. Tests at 64/128 verify exact RPP structure/text, relative paths, exact
  decoded frame counts, sample rate, stereo channel layout, exact byte identity
  with saved take/stem PCM and sample-0 alignment for master, input, loop, drone
  and sampler stems.
- Transactional off-audio message-worker export: destination admittances refuse
  missing/active/invalid takes, overlapping source/destination paths, project or
  media conflicts without `--overwrite`, and other in-flight master/export/load/
  project transactions. Bounded 64 KiB chunk copies write temp siblings with
  flush/size checks, then publish media before the project; explicit overwrite
  stages backups and rolls the complete set back on failure. Injected media/
  project write, destination race and project publish failures roll back
  publication and remove temporaries (restoring previous overwritten files).
  After complete publication of an overwrite, staged backup cleanup clears any
  inherited read-only attribute before deleting so replaced read-only destinations
  leave no temporary or `.aion-backup-*` files on Windows (and remain clean with
  exact project/media bytes on POSIX). If a staged backup still cannot be removed
  after publication, the published project and media remain complete and exact
  while the saved outcome explicitly reports `backup cleanup recovery required`
  with the surviving backup name(s) instead of an unqualified saved status.
  Cleanup after a published failure is best-effort: it reports an explicit
  recovery error and may leave surviving published media files where removal is
  blocked (for example read-only media on Windows), while the project file is
  not published and later media are still removed. Cancellation, stale/replaced
  chooser callbacks, stale generation and editor close retire the chooser or
  cancel the writing master copy, rolling back staged destinations and removing
  temporaries (including an overwrite cancelled after backups were staged,
  which restores the previous set); the existing loop REAPER paths are unchanged.
  The audio callback is untouched: zero allocation/free, locks or disk work.
- Honest limits: the saved "master" is the performed unmastered mix (no
  normalization, limiting, loudness target or `.trk` replay); hosted instrument
  tracks still have no separate stem identity; live REAPER host integration,
  MIDI clock, DAW project loading/playback and external validation are not
  implied. This candidate awaits deterministic Windows/Linux 64/128 validation
  and independent audio/state/concurrency audit.
