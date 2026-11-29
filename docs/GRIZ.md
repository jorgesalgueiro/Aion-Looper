# G / Gristleizer contract and acceptance

Baseline: `27f7e9c`. G is the next connected loop effect after Z. Reference
behavior comes from unchanged `.reference/Ascii-Looper/Modules/effects.js`
(`GristleizerProcessor`, `effects.griz`, `GRIZ_PRESETS`, `EFFECT_DEFS.G`) and
`loopTracks.js` (`_createGriz`, chain build). Reference SHA256 effects.js:
`45f136f3…`.

## Controls and presets

| Control | Range | Default |
| --- | --- | --- |
| rate (Hz) | 0.1–20 step 0.1 | 4 |
| wave | 0–3 integer: tri/saw/ramp/square | 1 |
| depth | 0–1 step .01 | .8 |
| bias | 0–1 step .01 | .5 |
| drive | 1–50 step .1 | 10 |
| vcfMode | 0–2 integer: VCA/LP/BP | 0 |
| makeup | 0–4 step .1 | 1 |
| slewLimit | panel 0–1 step .01; stored domain 0–5 | 0 |
| mix | 0–1 step .01 | 1 |

Six presets: default, slow-grind, fast-chop, bandpass-sweep, stutter,
vinyl-crackle, with the exact reference values. `vinyl-crackle` stores
`slewLimit=5` while the panel declares max 1. The native contract preserves
that stored value and clamps only the effective slew coefficient to 1; Reset and
ordinary panel edits use the panel domain. This is a documented separate stored
and effective domain, not a silent preset repair.

The worklet descriptors are wider than the panel: lfoFreq up to 100 Hz and
makeupGain up to 24. Those are reference worklet bounds; the product panel keeps
the original 20 Hz / 4× panel ranges.

## Signal path

Input feeds the wet worklet and an external dry gain; dry/wet are summed by
`mix`. The worklet runs a per-sample LFO (triangle/saw/ramp/square), clamps
`bias + lfo*depth*0.5`, applies `alpha=1-min(1,slew)*0.999`, then a
nonlinear Padé tanh into either VCA gain, a low-pass state-variable filter, or
its band-pass output, with makeup. Both stereo channels own independent filter
state. G is inserted at the user-orderable `G` chain position; Z before/after G
retains its stereo/manual-pan route.

## Implemented/verified

- Prepared per-track native G, real `G` SignalChain stage, STOP/clear/prepare
  lifecycle, persistent effect memory across ordinary playback. Continuous
  controls and bypass use 20 ms ramps; discrete wave/mode changes crossfade over
  the same interval instead of switching hard.
- Processor `griz` commands/snapshot (busy/pending/ready/request), exact
  presets/doubles, `LoopGriz` v1, coordinated restore/fencing, old-session
  disabled defaults, malformed rejection.
- Lowercase `griz` CLI, original-style nine-slider panel, six presets, Reset,
  main/LIVE toggles, exact double bridge.
- MIDI: v13 saves 179 bindings; v12 frozen at 170. G targets 170–178 in control
  order; Z [167,170), K [159,167); v1–v12 counts retained. Integer wave/mode
  MIDI values round, channel/selected-track routing retained.

Windows evidence: `griz_dsp_contract` (analytic saw VCA, dry/wet, bypass,
VCA/LP/BP, anti-phase stereo, 8/48/96/384 kHz, 64/128, 1/7/127 partitions,
finite extremes, zero heap); `griz_engine_contract` (real chain + G/Z order,
peak 0.601977, bypass difference 0.514561, G+Z stereo 1.86713);
`griz_processor_64/128` (presets incl stored slew 5, state v1/v12 defaults,
same-block nine-target Learn and preassigned replay, changed-rate and same-rate
prepare retention, CLI); real WebView2
64/128 panel/range/preset/reset/reload/LIVE. G+Z is tested in both chain orders
(GZ and ZG), with stereo and order-dependent PCM. Z/K/Delay/Reverb/MIDI/joint
restore regressions pass (Windows 13-test focused set).

Linux WSL native checkout: 15/15 affected tests pass (41.42 s), including both G
processor block sizes and the external CLI; the Linux Standalone links. Fresh
ASan/UBSan/leak build: G DSP and Engine tests pass with no reported errors.
The final G processor 64/128 runs and real WebView2 64/128 also pass after the
wave/mode crossfade.

## Limits

No physical/listening/DAW/wrapper/Linux WebKit acceptance. Real-WebView2 MIDI
Learn for G was not run; processor/MidiBuffer Learn is the native evidence.
