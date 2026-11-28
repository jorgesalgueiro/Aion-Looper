# K / Dusk implementation contract

Baseline: `f07cfd0` (28 November 2026), before this assignment. K is the
unchanged reference `DuskProcessor` worklet plus `_createDusk`'s serial
autopanner, not a renamed plate/octave shifter.

## Controls and presets

| Key | Default | Range | Step |
| --- | ---: | --- | ---: |
| time | 1500 | 10–5000 | 10 |
| grainMix | 0.2 | 0–1 | 0.01 |
| grainSize | 0.5 | 0.01–1 | 0.01 |
| haunt | 0 | 0–880 | 1 |
| shimmer | 0 | 0–1 | 0.01 |
| verbMix | 0.4 | 0–1 | 0.01 |
| panSpeed | 0 | 0–5 | 0.1 |
| panDepth | 0.8 | 0–1 | 0.1 |

Presets store exact values, including fractional pan speeds:
`default` 1500/.2/.5/0/0/.4/0/.8; `shimmer-pad` 1400/0/.5/0/.7/.7/0/.8;
`ghost-choir` 980/.3/.8/413/0/.5/0/.8; `horror-drone` 2500/0/.9/200/0/.5/.1/.8;
`glitch-verb` 537/.8/.1/60/.3/.4/0/.8; `deep-space` 4000/.1/.9/50/.1/.6/0/.8;
`eerie-whisper` 700/.15/.6/300/.4/.55/.05/.8;
`frozen-texture` 3500/.05/.95/80/.2/.65/.02/.6.

## Routing and semantics

- Active processing sums the stereo input to mono. The fully dry worklet fast
  path passes input channels through, then the panner runs on the whole output.
- Grain Mix injects grains into the tank input, not a separate final wet output;
  with Verb Mix zero grains are not directly audible.
- Four feedback lines use fixed short taps (1109/1453/1777/2213 samples at
  48 kHz), time controls decay feedback, Shimmer is cross-feedback (not octave
  pitch), and Haunt is frequency shifting in Hz.
- Panner is serial after the effect. Speed zero is centered/neutral and must be
  arming-safe during playback. Depth is independent.

## Native quality targets (declared before DSP; measured K2 results)

- Up to eight grains; fixed per-instance seeded PRNG; a virtual 128-sample
  scheduler independent of host block partition. Same seed/timeline gives PCM
  within 1e-6 across 1/64/128/irregular partitions.
- Haunt: at least 30 dB rejection of the unwanted image in 200 Hz–8 kHz interior
  bands at 44.1/48/96 kHz, with DC/Nyquist-adjacent bins excluded and documented.
  Measured at 1 kHz input / 300 Hz shift: **39.16 dB @44.1k, 39.23 dB @48k,
  39.69 dB @96k**.
- Tank feedback strictly bounded; finite output for extreme/non-finite input;
  no hidden NaN/denormal propagation. Reset is fixed-work.
- Compact per-line tank storage (max tap + guard), 3 s mono grain history,
  1024-entry prepared Hann window; no callback allocation/free/lock/I/O.
- All live controls smooth over 20 ms; repeated targets do not restart; grain
  size changes clamp active lives/indices; bypass is crossfaded and state rules
  are explicit.

## Intentional native differences

- The frequency shifter uses an original windowed Hilbert FIR (63 taps below
  64 kHz, 127 taps above), delaying the real path by 31/63 samples rather than
  copying the reference allpass coefficients. Exact phase rotation and periodic
  normalization replace the small-angle oscillator; bounded rational saturation
  replaces the unbounded reference nonlinearity.
- Grain lifetimes are scaled from the 48 kHz reference to the actual rate; a
  fixed virtual 128-sample spawn schedule replaces host-block randomness.
- Compact fixed tank rings and scalar smoothing are native implementation
  choices; no browser topology or allocation shape is copied.
- Panner is implemented as a serial stereo equal-power stage; centered mono
  duplication preserves level, and speed zero forces center.
- Block-partition PCM is independent of 1/64/128/irregular host partitions for a
  fixed seed/timeline; measured within the declared 1e-6 tolerance.

## Source / credit inventory

- Reference behavior: project-owned Ascii-Looper `effects.js` / `loopTracks.js`
  (AGPL-3.0-only), read-only.
- The native phase splitter is an original windowed Hilbert FIR design; no
  third-party source, coefficients or assets are reused. The reference's
  comments naming Saike/Niemitalo/Hutchins are not relied on for permission.
- New files remain AGPL-3.0-only; no CLAP/VST3/LV2 work is included.

## K0 baseline

- HEAD `f07cfd0`, clean except untracked assignment/output notes.
- Reference files unchanged. No native K code existed before this assignment.
- K1: `dusk_settings_contract` and `js_dusk_reference` pass (exact eight
  controls/presets, fractional pan speeds and reference hashes recorded).
- K2: `dusk_dsp_contract` passes at 8/48/384 kHz, 64/128: finite extremes,
  zero callback heap, deterministic block partitions, Haunt ratios above,
  neutral/live pan, bypass and reset; preparation reservation covers the
  allocations. Grain scheduling is bounded to eight voices and a 128-sample
  virtual quantum.
- K3 core chain stage: `dusk_engine_contract` passes; a real Engine loop
  captured/played through a `K` SignalChain stage produces finite stereo PCM
  (peak 0.0549) and differs from the same loop with K disabled (max diff 0.1238).
  `LoopBank` owns live per-track `Dusk`, validates epoch/request, applies full
  settings and ticks the user-ordered chain; clear/reset are connected. Linux
  passes the four K core cases 4/4 (0.92 s).
- K4/K5 are **not connected**: no native K state bank/coordinated restore, no
  Processor/CLI `dusk` command or snapshot, no K panel, and no MIDI IDs
  159–166/schema migration. There is no user-visible K yet.
