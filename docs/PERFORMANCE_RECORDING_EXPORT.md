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
