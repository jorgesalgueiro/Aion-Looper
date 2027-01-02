# Input mixer/router - owner decision brief

Status: prepared 14 December 2026 UTC by the implementation session for owner
review. This document answers D1-D8 in
`docs/INPUT_MIXER_ROUTER_PROPOSAL.md` with concrete recommended decisions, the
resulting control-to-destination contract and the consequences. It is not an
owner approval and authorizes no router, capture, mixer, exporter or recorder
implementation.

Source checkpoint: `db83d4db1286c0b8ccae05462d1273b8c5d19323` (proposal) on the
accepted RECORD MASTER tree. No product source, test, build output or saved
format is changed by this brief.

Legend:

- **[SIGN-OFF]**: the recommendation changes observable behavior or saved
  semantics. NEXT-2 stays blocked until the owner confirms or amends it.
- **[RULE]**: a future-slice contract. It does not expand the first router
  slice, but it must be settled before the dependent FX/export work starts.
- NEXT-1 (RECORD MASTER release-abort and rate-aware WAV cap) is policy-free and
  can be dispatched independently of these decisions.

## 1. Decision summary

| ID | Recommended decision | Status |
| --- | --- | --- |
| D1 | Armed-loop capture is `WET`, mute and solo ignored; the tap policy is stored per strip and defaults to wet. | SIGN-OFF |
| D2 | One global monitor level after the performed mix; retain `inputMonitor` as a monitor-only enable; per-input sends later. | SIGN-OFF |
| D3 | Input solo is monitor-only and true (other inputs and loops muted in MON). Input mute is a performed-mix control. DRY/WET stems ignore mute/solo and always write the exact take duration. | SIGN-OFF |
| D4 | Capture is independent of monitoring: REC MASTER would include every non-muted input even when unmonitored. Current delivery gates live input on native monitor (R1); adopting independence is an owner policy change, not a defect fix. | SIGN-OFF |
| D5 | First mixer has one logical stereo strip (`InputId` 0) with stereo, mono-left and mono-right modes on the current device's main pair. No multi-strip, arbitrary channel pair or hosting in the first slice. | SIGN-OFF |
| D6 | Compensate reported chain latency with a bounded shared alignment delay, store the offsets, and treat unknown latency as unaligned. Cut all files at the exact take frame; no tail extension. | RULE |
| D7 | No master FX chain in the first router slice. If one is added later, RECORD MASTER captures after it, before the output limiter. | RULE |
| D8 | Input meters post-FX/fader/pan and pre-mute/solo; loop meters unchanged; output meter post-limiter plus a separate REC meter from the pre-limiter master tap. | SIGN-OFF (UI) |

## 2. Normative control-to-destination matrix

`M` is the exact RECORD MASTER tap. `DRY`/`WET` are the EXP INPUT taps. The
armed-loop capture uses the same `WET` point (D1). `MON` is the listening path.

| Control | REC `M` | `DRY` | `WET` | Armed-loop `WET` | `MON` |
| --- | --- | --- | --- | --- | --- |
| Source/channel select | yes | yes | yes | yes | yes |
| Input trim | yes | no | yes | yes | yes |
| Input FX | yes | no | yes | yes | yes |
| Input fader | yes | no | no | no | yes |
| Input pan | yes | no | no | no | yes |
| Input mute | silent | no | no | no | silent |
| Input solo (monitor-only) | no | no | no | no | mutes other inputs and loops |
| `inputMonitor` | no | no | no | no | gates live input |
| Monitor level | no | no | no | no | yes |
| MASTER fader | yes | no | no | no | yes |
| Loop fader/pan/mute | yes | no | no | n/a | yes |
| Loop solo (existing) | yes | no | no | n/a | yes |
| Click/count-in | no | no | no | no | yes |
| Output limiter | no | no | no | no | yes |
| Master FX (later, D7) | yes, after FX | no | no | no | yes |

Read "no" as "the control is not applied at that tap", not "the signal is
discarded". A tap placed before a control still carries the signal while that
control is moved. The input mute/solo distinction is deliberate and is explained
in D3.

## 3. Decisions

### D1. Armed-loop capture tap - `WET`, mute and solo ignored

Recommendation: an armed loop captures the input strip's `WET` signal, the same
point as the EXP INPUT wet stem: after source/channel select, trim and input FX,
before input fader, pan, mute and solo. The capture is independent of
`inputMonitor` and of monitoring level. The loop track's own FX, fader, pan,
mute and solo apply later at playback, as they do today.

Why not the other taps:

- `DRY` preserves an unprinted source, but it discards input trim and the input
  FX chain. A guitar amp/EQ chain or a hosted-instrument chain would not be in
  the loop. That conflicts with the owner requirement that a hosted instrument's
  resulting audio is what a loop records.
- `S` is post fader/pan/mute. It makes the loop clip depend on a transient
  performance level, bakes pan into a stereo clip, and can capture silence.
  Moving the input fader later would then change nothing, while a loop recorded
  at a low fader is permanently quiet. The input fader/pan/mute are mix controls,
  not source controls.

Consequence that must be stated honestly: the proposal's note that a `WET`
capture "can be remixed later" is only partly true. Loop-track processing and
mixing remain available, but the input trim and input FX are printed into the
clip and cannot be undone. The `DRY` stem is the unprinted source, and only while
a master take is active. If the owner values re-processable loop sources more
than printing the input sound, `DRY` is the alternative; the rest of this brief
assumes `WET`.

Implementation contract:

- Persist a per-strip `loopCaptureTap` enum (`dry`, `wet`) with default `wet` in
  the versioned `mixer` state; the performed/post-fader tap is rejected by D1 and
  is not a stored option. The first slice may not expose a UI selector, but the
  value is explicit routing, not a hidden constant.
- A loop capture writes exactly its armed capture length. When a master take is
  also active, its content uses the same latency-compensated `WET` timeline as
  the wet stem (D6).
- Mute, solo and `inputMonitor` never change whether a loop captures or what it
  captures. The capture continues while the input is unmonitored.

Sign-off required because this changes today's raw-source capture.

### D2. Monitoring topology - one global monitor level, `inputMonitor` retained

Recommendation for the first slice:

- Keep one global monitor path. Per-input monitor sends and per-input listening
  levels are deferred; the input's own fader/pan/mute already shape its monitor
  contribution.
- The monitor path is a parallel branch of the performed mix:
  `MON = (BUS_LOOP_MON + (inputMonitor ? BUS_IN_MON : 0)) * MASTER * MONITOR_LEVEL`,
  with the monitor-only click added after that. `M = (BUS_IN + BUS_LOOP) * MASTER`.
  `BUS_IN_MON` includes input mute and monitor-only solo (D3); `BUS_LOOP_MON`
  includes existing loop mute/solo and is muted when an input solo is active.
- `inputMonitor` is retained with its existing APVTS ID and default, but becomes
  a monitor-only enable for the live input bus. It has no effect on `M`, stems,
  or armed-loop capture. Turning it off gives the existing silent-input
  monitoring workflow without muting the take.
- Muting an input silences it in `MON` as well as `M`, because mute is applied on
  the strip before the monitor branch. Input solo also affects `MON` only.
  `inputMonitor` off disables input solo (solo must not leave the monitor silent
  by muting loops when no input is monitored).
- `MONITOR_LEVEL` is saved with the mixer/user preferences and is never part of
  `M`, stems, or loop capture. The click/count-in stays monitor-only and keeps
  its existing independent volume.
- The output limiter stays on the monitor/output side only. It is not a
  mastering stage and is never in the take.

Why: this preserves saved compatibility (`inputMonitor` keeps its identity),
keeps a simple one-strip first slice, and satisfies the owner requirement that
headphone/monitor level changes never affect recordings. Per-input sends can be
added later without changing `M` or any tap.

Consequence: monitor and take can legitimately differ (D4). The UI must show
that a take is active and whether the live input is monitored. The existing
monitor checkbox plus the RECORD MASTER state is the minimum; a short "take
includes unmonitored input" status is required when applicable.

Sign-off required for the retained monitor-only `inputMonitor` semantics and the
new monitor level.

### D3. Solo, mute and stem mute

Recommendation:

- **Input solo is monitor-only and true solo.** While at least one input is
  soloed and `inputMonitor` is on, `MON` carries only the soloed input(s) plus
  no loop bus. Other inputs and loops are muted in `MON`. Input solo is not a
  mix control: it does not affect `M`, `DRY`, `WET`, armed-loop capture, or any
  future stem. Multiple input solos are additive; mute wins over solo for the
  same strip. `inputMonitor` off makes input solo a no-op.
- **Input mute is a performed-mix control.** It silences the strip in `M` and
  `MON`. It does not silence `DRY`, `WET`, or armed-loop capture, because those
  taps are before the fader/mute point (owner-approved wet tap).
- **Stems ignore mute and solo.** A muted input's `DRY` and `WET` stems still
  carry its signal for the whole take. Every stem always writes exactly the take
  frame count; a source that is silent writes zeros. A stem is never shorter or
  longer because of mute/solo.
- **Existing loop solo is unchanged.** It remains a mix control that affects `M`
  and `MON`. This creates a deliberate asymmetry: input solo is an audition
  control; loop solo is an existing performance control. Do not silently change
  loop-solo behavior in the router slice. If the owner wants one rule for both,
  that is a separate compatibility decision; the recommended rule for new input
  solo is monitor-only because a transient solo must not edit a long take.

Why: mute is the explicit way to remove a strip from the performed take, and the
owner default already includes mutes in the performed mix. Solo is normally an
audition tool; making a new input solo alter a recording would be surprising and
would undo take material on a single click. Keeping stems pre-mute is what makes
them useful for remix and matches the approved wet tap.

Consequences:

- A solo take is produced with mutes (or a future explicit "record solo" option),
  not with the input solo button. Document this in the UI/manual.
- A muted input is still recorded to its stems while a master take is active.
  This is a privacy/disk consequence the owner must accept explicitly. If the
  owner instead wants mute to silence stems, the files must still be exactly the
  take duration (silence), but the unprinted source is then unavailable. That is
  the alternative, not the recommendation.
- The existing loop-solo asymmetry is called out above so it is not mistaken for
  an implementation error.

Sign-off required for monitor-only input solo and pre-mute stems.

### D4. Unmonitored input in the master take - capture is independent

Recommendation: confirm independence. `M` includes every non-muted input strip,
whether or not it is monitored, whether `inputMonitor` is off, and regardless of
input solo or monitor level. `inputMonitor` and `MONITOR_LEVEL` shape only
`MON`. Armed-loop capture is independent too (D1).

Current delivery is narrower: `docs/CLI.md:494` states "Live input is part of
the performed mix only while native monitor is enabled", and
`docs/PERFORMANCE_RECORDING_EXPORT.md:62-64` records that only the existing
monitor toggle/MASTER routing is isolated from capture. R1 is therefore current,
documented delivery behavior, not a code defect. The owner-approved default
"master recording is the performed mix including faders, pans and mutes"
arguably implies independence, and "audible performance" cannot mean the literal
monitor output because the same approval says headphone level changes must not
affect recordings. D4 asks the owner to confirm that policy change: if adopted,
NEXT-2 separates the REC mix from the monitor branch, replacing R1 rather than
repairing a defect. This read-only gate changes no behavior.

Consequence: with `inputMonitor` off, the performer hears loops but the take
also contains the live input. That is a real change from today. The UI must not
hide it: while recording, show a capture indicator and an explicit
"input unmonitored but recorded" warning (or equivalent persistent status). Do
not silently mute an unmonitored input into the take to make the display
comfortable. If the owner cannot accept recording unheard input, the alternative
is to declare R1 intended and monitoring not independent; that would contradict
the approved default and is not recommended.

Sign-off required because this changes today's recorded content.

### D5. Input inventory and channel mapping - one stereo strip first

Recommendation for the first router slice:

- One logical input strip, `InputId` 0, the default main input. Persist the ID as
  monotonic and never reuse it. Do not use an array index, device index, or
  channel number as identity.
- Source modes: `stereo` (device pair), `mono-left`, `mono-right`. Mono is
  duplicated to both internal channels, matching the existing production path.
  The source reference stores the device/channel pair plus the mono mode, not a
  transient device name.
- Only the active device's main stereo pair is addressable. No arbitrary
  physical channel selection, no cross-device aggregation, no second strip, and
  no hosted-instrument source in this slice. A missing device at load keeps the
  strip present, silent, with explicit status; it must never remap silently.
- `InputId` 0 remains the compatibility anchor when N strips arrive later. New
  strips get new monotonic IDs and their own saved device/channel pair. The
  multi-strip UI and device-channel picker are a later slice.
- The first slice may show one strip only. Do not claim a multi-input mixer or
  per-input device routing from it.

Why: the processor currently exposes a single JUCE main input bus (mono or
stereo) and no per-channel input selection or multi-strip mixer state. One strip
proves the persisted identity, tap, monitor and recording contracts without a
device-layout rewrite. Multi-strip support needs a deliberate bus/device
configuration and device-change policy; it should not be smuggled into the first
slice.

Sign-off required for the one-strip scope and channel modes.

### D6. Latency and tails - bounded compensation, explicit offsets, hard cut

Recommendation:

- Every input chain reports its latency in samples. The engine computes the
  maximum reported input latency `Lmax`, bounded by a declared limit (the exact
  limit is a later acceptance detail). It applies a bounded alignment delay so
  `DRY`, `WET`, `M` and `MON` share one sample timeline (for example, delay
  `DRY` by `Lmax` and each `WET` tap by `Lmax - L_i`). The delay line must be
  primed from the already-running input/chain history; if that pre-roll is not
  available, the first `Lmax` samples are zero and the take metadata says so.
  This is an alignment delay, not a change to the FX sound or the master
  limiter.
- Store the per-strip reported latency and the applied `Lmax` in the take
  metadata. A reported 0-sample latency is a known value and keeps alignment;
  store it as reported. Only an unknown/unreported latency is stored as unknown
  and marks the take or stem unaligned; do not claim sample-exact alignment in
  that case. A chain above the bound is rejected/quarantined rather than adding
  unbounded monitoring latency.
- The first router slice has an empty FX slot, so `L_i = Lmax = 0` (reported,
  therefore aligned); the alignment stage must be a validated pass-through with
  the metadata present.
  This keeps the contract ready without adding FX scope.
- Tails: stop cuts every file at the exact common take frame. No post-stop write
  and no per-stem extension. FX tails are truncated at the take boundary; the
  same rule applies to armed-loop capture at its loop boundary. A future common
  tail mode (same extra length for all stems, bounded) is a separate owner
  decision; the owner has already deferred stop/tail length.

Why: the owner requires a common performance timeline. Raw taps plus an offset
would require every consumer to apply that offset and would still leave the live
performed mix late; automatic compensation keeps the audible mix coherent and
the files on one timeline. The bounded delay and stored offsets keep the behavior
honest when a plugin cannot report latency. Hard-cut tails keep all files
frame-identical, which is the only defensible first rule while tail policy is
deferred.

Rule for future FX work; zero-cost in the first slice.

### D7. Master-bus FX - not in the first slice; later capture after it

Recommendation: no master FX chain in the first router slice. The existing tap
remains after input/loop strips and the MASTER fader, before the output limiter
and click, exactly as the accepted RECORD MASTER delivery. If a master FX chain
is added later:

- It is a real insert in the performed master, before the MASTER fader, so the
  fader remains the final performance level.
- RECORD MASTER captures after the master FX and after the MASTER fader, before
  the output limiter. The take is the performed master, not an unprocessed tap.
- Its reported latency and tails follow D6. The limiter is still monitor/output
  only and is never recorded. Mastering remains an offline export pass over the
  unmastered float take.

Why: a master FX chain does not exist today and is not required for the one-strip
router. Deciding the tap now prevents a later silent change to what RECORD
MASTER means, while keeping this slice small.

### D8. Meter position

Recommendation:

- Input meter: after trim and input FX, after fader and pan, before mute and
  solo. It shows what the strip contributes when unmuted; mute/solo do not hide
  the level. Include a peak/clip latch. This matches the proposal's "after
  FX/fader, before mute" and is consistent with stems.
- Loop meters: unchanged. Each loop meter stays after loop gain/pan and before
  the master mix.
- Master output meter: post-limiter, unchanged. It is an output/listening meter.
- Add a separate REC meter from the exact pre-limiter `M` tap, excluding click
  and count-in, with its own clip latch and a clear "REC" label. The output meter
  can read below 0 dBFS while the unmastered take clips; the existing
  `preClampPeak` is not suitable because it includes click. The REC meter is the
  take's true level and must be visible while recording.
- All meters are presentation/telemetry only. No meter work may scan PCM,
  allocate, lock, or block on the audio callback.

Why: the accepted recorder writes pre-limiter float and can exceed 0 dBFS. A
post-limiter meter alone hides take clipping. A dedicated take meter is a
correctness/UI requirement, not cosmetic.

Sign-off required for the REC meter UI addition.

## 4. Section 3 owner-approved defaults

The section 3 defaults are retained unchanged:

- Dry after source/channel selection, before trim, FX, fader, pan: confirmed.
- Wet after trim and FX, before fader, pan and mute: confirmed.
- Master recording is the performed mix including faders, pans and mutes;
  excludes metronome/count-in; mastering is offline: confirmed.
- Monitoring is separate listening; monitor level never affects recordings:
  confirmed.
- Input FX-chain presets first; whole-mixer scenes later: confirmed.
- First delivery is the explicit RECORD MASTER take; stems, EXP ALL,
  maximization and `.trk` replay follow: confirmed.

Proposed clarifications/amendments, all requiring owner sign-off:

1. `WET` armed-loop capture prints input trim/FX; the loop clip is not fully
   re-processable (D1).
2. Input mute affects `M`/`MON`; input solo affects `MON` only; stems ignore
   both and always write the exact take duration (D3).
3. `M` includes unmonitored non-muted inputs; R1 is replaced by independent
   capture, not preserved (D4).
4. `inputMonitor` is retained as a monitor-only enable and a global monitor
   level is added; per-input sends are later (D2).
5. A separate pre-limiter REC meter is added; the output meter is not the take
   meter (D8).
6. Latency compensation/offsets and hard-cut tails are future-slice rules
   (D6); there is no master FX in the first slice (D7).

## 5. What this unblocks

- NEXT-1 (policy-free RECORD MASTER safety hardening: release-abort R2 and
  rate-aware WAV cap R3) is independent of D1-D8 and can be dispatched now.
  R3 also fails at supported 352.8 kHz, not only 384 kHz: 352800 * 1800 =
  635,040,000 frames exceeds the 536,870,905-frame limit (the cap is about 25:22
  at that rate). NEXT-1's rate-aware cap must cover 352.8 kHz as well as 384 kHz.
- NEXT-2 (one-strip router: `InputId` 0, versioned mixer state, source mode,
  trim, empty FX slot, fader/pan/mute, DRY/WET/M taps, monitor path) remains
  blocked until the owner confirms D1-D5. It should treat D6-D7 as the future
  rules; D8 remains subject to owner sign-off and its meter changes, including
  the REC meter, are out of NEXT-2 until confirmed. It does not include hosting,
  multi-strip, stems recording, EXP ALL, master FX or mastering.
- No router/capture/mixer/exporter/recorder implementation is authorized by
  this brief.

## 6. Verification for this gate

- Reviewed `docs/INPUT_MIXER_ROUTER_PROPOSAL.md` in full, including the tap
  table, section 3 defaults, R1-R3 and the tracker/mastering assessments.
- Re-checked the reported source behavior:
  `source/core/Engine.cpp:40-89` (per-take 30-minute storage),
  `Engine.cpp:350-404` (raw input push at 368, monitor-gated REC mix at 379,
  pre-limiter master write at 398),
  `source/plugin/Processor.cpp:775-796` (masterGain/inputMonitor defaults),
  `Processor.cpp:5208-5235` (releaseResources lacks the take abort),
  `Processor.cpp:5435-5452` (mono/stereo main input and mono duplication),
  `source/core/LoopBank.cpp:2598-2633` (loop fader/pan/mute/solo and meters),
  and `source/core/Wav.cpp:392-411` (32-bit WAV frame cap).
- R1 is confirmed as current documented delivery behavior, not a code defect
  (D4 is an owner policy choice). R2 is confirmed as reported, and R3 is
  confirmed at both 384 kHz and 352.8 kHz. No build or test was run; none is
  required for this read-only gate. No product source, test, build output or
  saved format changed. No listening, device or OS-dialog claim is made.

## Owner sign-off and existing master mixer — 14 December 2026

The owner approved the additional defaults and explicitly noted that Aion already has a master mixer. Reuse and integrate with that existing mixer, its controls, identities and audio ownership. Do not build a parallel/replacement master mixer or redesign its UI unnecessarily.

Approved: armed loops capture WET, ignoring input mute/solo; input mute affects the performed master while input solo is monitor-only; dry/wet stems ignore both. Monitoring independence remains approved from 13 December: unmonitored, non-muted inputs are still captured. Start with one stereo InputId 0 strip and mono-left/right selection; additional strips later. Input meter is post-FX/fader/pan, before mute/solo; add a separate pre-output-limiter REC meter and preserve existing loop/output meters. This input meter is not the pre-fader dry/wet stem level. Reuse existing master fader/pan/mute/FX paths where present; preserve existing musical behavior except these explicit routing changes.

D1-D5 and D8 are approved; the earlier SIGN-OFF/blocked wording is historical and superseded. Plugin latency compensation D6 is deferred until hosting: do not implement its incomplete delay diagram or require a decision now. First slice has Lmax=0. Any future compensation must align input, loops and monitor-only click/clock behavior coherently. Mastering/tracker details remain deferred to their slices.

Proceed automatically: fix confirmed recorder safety defects (release-abort and rate-aware WAV duration cap), then implement the agreed one-strip routing/meter additions in focused independently audited slices. Do not repeat this owner gate. Preserve the existing master mixer; this approval does not authorize hosting, speculative plugin UI, full mastering, native CLI migration or sweeping rewrites.

## D6 hosted InputId 0 slice reconciliation - 1 January 2027

The D6 recommendation above remains the general contract for a future
take-metadata schema. For the current hosted InputId 0 D6 slice, the active
independent-planner task handoff (`9cd3f705edd04ae687110a2925a82531`, 1 January
2027) reconciles it with the current no-metadata decision: WAV/stem encodings,
HostedInstrumentState v1 and MixerState v3 are unchanged and no per-file offset
fields are added. The recorded planner-approved scope for this slice is runtime
alignment carried by the rendered PCM plus honest snapshot/CLI alignment
metadata: per-placement and total `latencySamples` and `latencyCompensated`.
Reported 0 is a known aligned value; missing, failed, unavailable or over-bound
latency contributes no stale compensation and reports not compensated or is
rejected/quarantined. Any explicit take/stem metadata schema extension remains
a separate future decision.

Armed-loop capture uses the same aligned WET/DRY taps, then removes the
observed total hosted latency once during off-audio finalization so stored loop
PCM sits on the transport/grid timeline. Playback applies the current hosted
latency once, aligning with the monitor-only click/count-in and pre-existing
native loops without double delay. Samples before the capture origin and beyond
the hard take cut are zero (no tail extension). Native zero-latency capture and
overdub timing semantics are unchanged. This reconciliation records the decided
scope and supersedes the D6 per-take offset-field requirement for this slice.
