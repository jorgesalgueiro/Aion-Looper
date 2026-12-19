# Z / zigZ PAN

Baseline: `c1e5057`. Z is a triangle-LFO stereo panner inserted at the user's
chosen SignalChain position. It is now connected end to end.

## Contract

Controls: `rate` (beats per cycle, 0.05–32, default 4), `depth` (0–1, default
0.7), `phase` (0–1, default 0). Seven exact presets: default (4,.7,0),
slow-pan (.5,.8,0), fast-chop (.25,1,0), offset-mid (2,1,.5), subtle-sway
(8,.3,0), tremolo-pulse (6,.9,0), wide-drift (.2,.6,.25).

Frequency is `bpm / (60 * rate)`; non-positive BPM uses the original 0.5 s beat
fallback. Initial Phase positions the LFO. A **live Phase edit restarts the LFO
at now**, preserving the documented reference replace-at-now behavior rather
than applying the new numeric offset until a later graph.

The reference bypasses the loop's final manual pan while the Z **enabled** flag
is true, including omitted-Z chains; the stored manual pan resumes when Z is
disabled. The native final route crossfades (20 ms) from the mono manual-pan path
to per-channel stereo, so no panner output is lost and the disabled path retains
the old behavior exactly.

Native DSP uses equal-power gains normalized to unity at center; this is a
declared native choice, not a claim of bit-identical WebAudio StereoPanner. The
triangle is a naive native LFO (not band-limited and not a browser oracle).
Rate/depth/enable use 20 ms ramps; reset is fixed work; non-finite input is
sanitized; no callback heap, locks, I/O or unbounded work.

## Input FX backend `native:zigZ` — 19 December 2026

The same prepared ZigZ component is exposed as the InputId 0 input FX backend
`native:zigZ` in the existing four stable slots. It keeps the three controls,
ranges and seven frozen presets above, with no new DSP, preset set or widget.
Each slot owns one ZigZ instance prepared off the audio callback on the stopped
prepare boundary; live enable/bypass, parameter and preset edits reuse it
through `ZigZ::set` (20 ms smoothing, replace-at-now Phase) with no callback
allocation, free or lock. Tempo follows the shared input-mixer BPM. DRY stays
pre-trim/FX; WET includes trim and input FX before fader/pan/mute. Loop track
ZigZ ownership/state remains separate. Project save/open uses strict MixerState
v3 `FxSlot` XML with exact double parameters and preset index; v1/v2/v3
compatibility is retained. The command/state/preset library path supports
`Z`/`native:zigZ`; the visible input FX catalog is intentionally unchanged in
this slice.

## Connected surface

- `LoopBank`/Engine: prepared per-track `ZigZ`, real user-ordered `Z` stage,
  epoch/request/mask validation, smooth final route, STOP/clear/prepare lifecycle.
- Processor: `zigZ` commands (`get`, `enable`/`toggle`, `set`, `preset`,
  `reset`) with `zigZBusy`, `zigZPending`, `zigZReady`, `zigZRequestId`,
  `zigZFailed`.
- State: `LoopZigZs` v1 (20 rows, exact controls/enable/preset), coordinated
  effects restore and failure fencing; absent old sessions load disabled defaults.
- CLI: lowercase `zigz` maps to the camel-case `zigZ` operation/snapshot.
- GUI: original-style panel, main/LIVE row toggles, three sliders, seven presets,
  Reset and exact double bridge. MIDI Learn is verified through the production
  processor/MidiBuffer path, not through a final real-WebView2 learn gesture.
- MIDI: targets 167 rate, 168 depth, 169 phase; v12 saves 170 bindings. V11 is
  frozen at 167; Dusk dispatch is bounded to [159,167); v1–v10 counts retained.

## Evidence

Windows:

- `zigz_dsp_contract`: analytic pan, 2 s period at 120 BPM/4 beats, phase
  restart, depth-zero unity, bypass, 8/48/96/384 kHz, 64/128 and 1/7/127
  partitions, finite extremes, zero callback heap.
- `zigz_engine_contract`: real Engine final route max |L-R| **0.2713** with Z
  enabled and **0** disabled.
- `zigz_processor_64/128`: commands, seven exact presets, exact doubles, state
  v1, v11 defaults, same-block MIDI Learn on 167–169, reset/clear and external
  `zigz` CLI; both block sizes pass.
- `js_zigz_reference`: unchanged `effects.js` controls/defaults/presets and
  SHA256 `45f136f3…`.
- Real WebView2 64/128 via `tools/TestZigZUi.ps1`: trusted three sliders,
  seven presets, Reset, exact bridge, reload persistence, main/LIVE toggles,
  nonzero audio and no PCM edits.
- `native_midi_processor` passes with v1–v11 historical counts and v12 output;
  Delay/Reverb/Dusk/general MIDI suites pass.

Linux (WSL native checkout, commit `11911dc`): the Z/Dusk/MIDI set passes 11/11
(44.27 s), including both production processor block sizes and the external
`zigz` CLI; the Linux Standalone target links. Fresh ASan/UBSan/leak build:
`aion_zigz_tests` and `aion_zigz_engine_tests` pass with no reported errors.

## Known boundaries

The original delivery recorded a stage-6 STOP-ALL failure in
`native_effects_restore_processor_*`, also reproduced at baseline `4f80c0c`.
The 29 November repair preserves the joint bank until the audio
owner orders STOP ALL/DEL/DEL ALL, matching Delay's existing guard. Individual
Reverb edits still cancel on STOP ALL. The extended regression checks exact B/Z
controls across all twenty tracks, scoped clears and shared restore identities;
STOP ALL explicitly retires Z's request identity while retaining its controls.
It also exposed and repairs lost Z intent on sample-rate prepare: Z now rejoins
the coordinated restore after the render bank resets. A pending default load
also survives same-rate prepare, which can retain the previous render graph.
The original immediate
Q/C/chain/A prepare assertions remain, followed by coordinated B/Z assertions.

Windows and Linux affected state/processor regressions pass **10/10** each,
including the restore and Z processor tests at both 64/128. Both Standalones link.
The selected tests cover `native_effects_restore_processor`,
`native_reverb_state_processor`, `native_delay_state_processor`,
`native_joint_effects_processor` and `zigz_processor`, each at both block sizes.
The restore test retains its zero callback new/delete check. This repair changes
state/admission ownership, without changing DSP or frontend controls.

Linux WebKit/UI, physical devices/listening and MIDI-clock sync remain unexecuted.
The 29 November G audit also repaired missing Z slider Learn routing and the
idle K/Z/G gate race. Actual WebView2 Z Depth right-click Learn and same-block
CC application pass at 64/128; see `GRIZ.md`. Processor/MidiBuffer tests retain
all three Z Learn targets. Actual GUI Learn of Z Rate/Phase is not inferred from
the Depth gesture.
