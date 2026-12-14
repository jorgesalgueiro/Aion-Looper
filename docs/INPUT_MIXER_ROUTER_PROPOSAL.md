# Input mixer / router - signal-flow proposal

Status: design proposal for owner review, 14 December 2026 UTC.
Source checkpoint: `a9513478dc66892e4038ac50d1d2f5737784aa30` plus the accepted
RECORD MASTER working tree. This document implements no mixer, routing, stem,
mastering or tracker behavior and authorizes no dependent code.

## 1. Current path (verified)

The production processor has one main input bus: stereo, mono, or disabled
(`source/plugin/Processor.cpp:5435-5438`). A mono input is copied to both
channels (`:5445-5446`). There are no per-input strips, source/channel selectors,
input trim, input pans, input FX chains, input chain presets or routing IDs.
`masterGain` (default 0.0) and `inputMonitor` (default false) are the only
related APVTS parameters (`:785-787`). The native page exposes a monitor
checkbox and the RECORD MASTER button (`resources/native/looper.js:711-724`).

Per rendered sample (`source/core/Engine.cpp:365-398`):

```
in           = input bus (mono already duplicated)
inputPeak    = max(abs(in))                         // raw, pre-monitor
liveInput    = in                                   // armed-loop capture source
loops        = LoopBank.tick(in)                    // per-loop FX/fader/pan/mute
main         = ((inputMonitor ? in : 0) + loops) * masterGain
click        = metronome + count-in                 // monitor only
recordMaster = main                                 // pre-limiter, pre-click
output       = softLimit(main + click)
```

Consequences:

- `inputMonitor` off removes live input from both the master output and
  RECORD MASTER. Armed-loop capture (`liveInput->push`, `:368`) and the loop bus
  are independent of it. This is risk R1 below.
- The master tap is after the MASTER fader and after each loop's
  fader/pan/mute (`source/core/LoopBank.cpp:2603-2611`), but before the output
  limiter and the monitor-only click/count-in (`Engine.cpp:391-398`). The take
  is unmastered 32-bit float.
- There is no master-bus FX chain, input FX chain, input trim, input fader/pan/
  mute, headphone level, stem recorder or persisted mixer state.
- Existing meters: raw input peak (`Engine.cpp:367`), loop meters after loop
  gain/pan and before the master mix (`LoopBank.cpp:2624-2627`), master peak
  after the limiter and `preClampPeak` before it (`Engine.cpp:381-390`).

## 2. Proposed shared signal flow

Per input strip `i` (one strip in the first slice, `N` later):

```
source/channel -->[DRY_i]--> trim --> input FX chain -->[WET_i]--> fader
   -> pan -> mute -----------------------------------------------------.
                                                                       |
loop track j: clip -> loop FX -> fader/pan/mute ---------------------->|
                                                                       v
                                                          BUS_IN = sum(S_i)
                                                          BUS_LOOP = sum(L_j)
                                                                       |
                                    PERF = (BUS_IN + BUS_LOOP) * MASTER_FADER
                                                                       |
                     +-------------------------------------------------+------+
                     |                                                        |
          REC_MASTER (pre-limiter, pre-click)                    MONITOR path
          EXP MASTER source                                       (separate level,
                     |                                            not recorded)
                     |                                                        |
                     |                                       OUT = softLimit(
                     |                                         MON + click)
```

Armed-loop capture currently takes the raw source. The future capture point is
still open (decision D1); it is deliberately not fixed in this diagram.

Tap contract:

| Tap | Exact position | Consumer | Fader/pan/mute |
| --- | --- | --- | --- |
| `DRY_i` | after source/channel select, before trim, FX, fader, pan, mute | EXP INPUT dry | ignored |
| `WET_i` | after trim and input FX, before fader, pan, mute | EXP INPUT wet | ignored |
| `S_i` | after fader/pan/mute | input bus -> master/monitor | applied |
| `M` | after input and loop strips and MASTER fader, before limiter/click | RECORD MASTER, EXP MASTER source | applied |
| `MON` | monitor path after `M`, with an independent listening level | device output only | applied, level excluded |
| `A_i` | armed-loop capture | pending D1 | pending D1 |

- Dry and wet stems are recorded continuously while a master take is active and
  start on the same take frame as `M`, so all files share one timeline and one
  frame count. Mute is applied after `DRY_i`/`WET_i`; only `M` follows it, so a
  muted input's dry and wet stems still carry its signal for the full take, while
  `M` writes that input as silence for the exact take duration.
- EXP ALL uses the same contract for tracks: loop dry is before the loop FX
  chain and wet is after it (before loop fader/pan/mute). Drone, sampler and
  hosted-instrument tracks are not ported and cannot be claimed; their strips
  must join the same bus/tap model when implemented.
- Recording storage is prepared and fixed on the audio owner; the message or
  worker thread drains it to disk. No callback file I/O, allocation or lock.
- The output limiter stays monitor/output-only. It is not a mastering stage and
  is never part of the take.

Stable identity and saved compatibility (proposal, not implemented):

- Allocate a persisted `InputId` (monotonic, never reused; `0` is the default
  main input). Do not use an array index, device index or channel number as the
  identity. Display names are metadata and may be renamed freely.
- A source reference stores the saved device/channel pair and mono mode, not a
  transient device name. Missing hardware at load keeps the strip present but
  silent with an explicit status; it must never remap silently to another
  channel.
- A new versioned `mixer` section holds strips and routing. Existing loop track
  IDs, effect IDs, APVTS IDs and saved projects remain unchanged. Unknown
  future fields survive read/save. Defaults must reproduce the single-input
  behavior except where a decision below changes it.
- Commands carry `InputId` plus the audio generation, like loop commands. No new
  command may depend on an unversioned index.

## 3. Owner-approved defaults (not re-opened here)

- Dry: after source/channel selection, before trim, FX, fader, pan.
- Wet: after trim and FX, before fader, pan and mute.
- Master recording: performed mix including faders, pans and mutes; excludes
  metronome/count-in. Mastering happens on export, never by changing live sound.
- Monitoring is separate listening; headphone level changes must not affect
  recordings.
- Input FX-chain presets first; whole-mixer scenes later.
- First delivery is already the explicit RECORD MASTER take; stems, EXP ALL,
  maximization and `.trk` replay follow.

## 4. Decisions still required (blocking for the router)

D1. **Armed-loop capture tap.** Today an armed loop records the raw source
(`Engine.cpp:368`). Should it record `DRY` (raw), `WET` (post trim and input FX,
pre fader), or `S` (performed input, post fader/pan/mute)? Should loop capture
honor input mute? Recommendation: `WET`, mute ignored, so a loop captures the
same signal as the wet stem and can be remixed later; this changes what armed
loops record, so it needs explicit agreement.

D2. **Monitoring topology.** Is monitoring one global level after `M`, or a
per-input send with its own levels? Is it post input FX/fader, and does muting an
input silence it in the monitor path? Does the existing `inputMonitor` toggle
become the monitor path's enable, or is it retired? The owner requires monitor
independence but not a specific topology.

D3. **Solo.** Does an input solo mute other inputs only, or the whole performed
mix (including loops)? Does solo affect recordings, and are master, stems and
loop capture affected equally? Only loop solo exists today. Related open
question: should an input's mute also silence its `DRY`/`WET` stems? The tap
table places both before mute, so a muted input's stems keep signal; stem mute
is not an approved default and needs an explicit owner decision here, including
whether a silent stem would still write the exact take duration.

D4. **Unmonitored input in the master take.** If monitoring is independent of
capture, an input that is not monitored will still appear in RECORD MASTER. That
is a change from today's audible-follows-capture behavior. Confirm that
consequence; if the take must instead follow what is heard, state that R1 is
intended behavior and monitoring is not fully independent of capture.

D5. **Input inventory and channel mapping.** How many simultaneous input strips
are in scope for the first mixer (one stereo pair, or several)? May each strip
choose an arbitrary physical channel, or only the current device's pair? Is
mono-left/mono-right selection per strip? Hosted instrument sources are a later
slice.

D6. **Latency and tails.** Does the wet path compensate reported FX latency so
stems align sample-exactly, or are raw taps plus an explicit offset stored?
What happens to FX tails when the take stops: cut at the take boundary, or
extend all stems to a common tail? This also affects armed-loop boundaries.

D7. **Master-bus FX.** Is a master FX chain required, and if so does RECORD
MASTER capture before or after it? No master FX exists today; the current tap is
before the limiter.

D8. **Meter position.** Proposed: input meters after FX/fader and before mute,
loop meters as today, master meter post-limiter. Confirm or change.

Already deferred by the owner, not prerequisites for the first router slice:
loudness/true-peak targets, maximization and limiting policy, stem bit depth,
`.trk` schema/replay scope, and stop/tail length.

## 5. Tracker assessment

The original `.trk` is not an audio take. It is JSON `ascii_tracker_song` with
`patterns` (rows 1-512, cells keyed `row_column` holding `---`, `ON`, `OFF`,
`MUT`, `UNM` or `LOP`), a `playlist`, BPM, time signature and column counts
(`.reference/Ascii-Looper/Modules/tracker.js:135-173`). Playback only toggles
loops, drones and samplers (`:391-482`). It carries no parameter automation,
mixer state, plugin state or audio media. `logLiveEvent` writes live toggles
into the current pattern only while tracker playback and master recording are
both active (`:415-423`).

The native program has no tracker or `EventScheduler` port; it is listed as a
target boundary only (`docs/ARCHITECTURE.md:38`), and `docs/PARITY.md:53` records
it as not ported. Therefore an audio-only RECORD MASTER WAV cannot produce a
truthful EXP MASTER `.trk`, and replay requires: a native event scheduler, a
versioned performance-event record with frame timestamps relative to the take
origin, stable target IDs, and saved media/plugin state. Do not emit a
placeholder `.trk` and do not silently reuse the song-pattern schema for a
recorded performance; define the event schema in the EXP MASTER slice.

## 6. Mastering assessment

There is no mastering policy in code. The first delivery is deliberately
unmastered 32-bit IEEE float, and the live `softLimit` knee (0.95 to 0.98,
`Engine.cpp:5-21`) is a memoryless output safety shaper, not lookahead
limiting, loudness normalization or true-peak control. The master tap bypasses
it, so takes can exceed 0 dBFS.

EXP MASTER must therefore be an offline pass over the unmastered float take:
measure integrated loudness and true peak, apply explicit gain/limiting to
owner-approved targets, dither only if converting to integer PCM, and keep the
unmastered take unchanged. Live gain and the monitor path must not change. The
targets, acceptance tolerance and whether both files are retained are owner
decisions already deferred in `docs/PERFORMANCE_RECORDING_EXPORT.md:12`.

## 7. Current-delivery risks (reported, not fixed here)

Status 14 December 2026: R2 and R3 are fixed by the NEXT-1 safety slice described
below. R1 remains open for the approved input-router work.

R1. **Capture is gated by monitoring.** `Engine.cpp:379` includes live input
only when `inputMonitor` is on; the master tap at `:398` therefore records loop
audio only while the input is unmonitored. This contradicts the stated
independence of monitoring and capture and must be resolved with D4.

R2. **`releaseResources` can strand a take.** `Processor.cpp:5218` clears the
prepared generation, cancels a delay edit and invalidates the device clock, but
unlike `prepareToPlay` (`:5221-5226`) it does not abort an active master take or
its chooser. A device release can leave the state starting/recording/stopping
with no further audio, so no stopped event finalizes the temp file and the
status may remain busy until reconfigure/close. File cleanup must stay off the
audio/device thread; a lock-free terminal request consumed by the message timer
is the likely shape. **Fixed:** `releaseResources` publishes that request and
retires the chooser token; the message service cancels the take/chooser and
deletes the temporary file.

R3. **30-minute cap exceeds the 32-bit WAV limit at 384 kHz.**
`Engine.cpp:58` prepares `rate * 1800` frames; `Wav.cpp:403` rejects beyond
`(2^32 - 1 - 48) / 8 = 536,870,905` frames. At 44.1/48/96/192 kHz the 30-minute cap
binds first. At 384 kHz the writer fails at about 23 min 18 s, and the present
write-error path aborts the take and discards the temporary file. Options:
cap at `min(30 min, WAV capacity)` per rate and report `limitReached`
(recommended, no format change), or move to RF64/BW64 (new compatibility work).
Do not claim 30 minutes at 384 kHz. **Fixed:** the prepared cap is
`min(30 minutes, canonical float32 WAV frame capacity)` per rate, so 352.8/384
kHz reach the format limit cleanly and finalize only complete captured frames.

## 8. Smallest next implementation slice (recommended)

1. **NEXT-1, policy-free: RECORD MASTER safety hardening.** Fix R2 and R3 only.
   Abort an active take/chooser on device release with a message-side terminal
   cleanup, and make the per-take cap rate-aware so the limit is reached cleanly
   before the WAV writer fails. No routing or tap semantics change. This is the
   smallest independently testable change that protects the accepted recorder
   and the source for EXP MASTER.
2. **NEXT-2, after D1-D5: router foundation for one input strip.** Persisted
   `InputId` and versioned mixer state, source/channel mode, trim, empty FX slot,
   fader/pan/mute, `DRY`/`WET`/`M` taps and the monitor path. Then add the input
   FX chain and chain presets. EXP INPUT dry/wet uses the same taps; EXP ALL
   extends them to the loop bus. Do not build a recorder or exporter against
   provisional routing before D1-D5 are settled.

## 9. Future path requirements (not implemented)

- Hosted instrument: its output replaces the strip source; its reported latency
  and tail feed D6; plugin state must be saved with the performance take for
  replay, not just the rendered WAV.
- Drones and samplers: no native implementation (`docs/PARITY.md:53`). They must
  join `BUS_LOOP` or a declared bus, with their own FX/stem taps and stable IDs,
  before EXP ALL can claim them.
- Loop and master FX: loop FX chains exist; master FX does not (D7). EXP ALL
  dry/wet before/after a loop chain follows the same tap rules as inputs.
- `.trk` replay depends on the tracker/event work in section 5 and cannot be
  promised by the mixer slice.
