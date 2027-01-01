# Native drone instrument: sound-design proposal

Status: direction approved by the owner, 21 December 2026. The owner explicitly
approved the analog core first, preserving note generation, clear and copy and
using the existing controls, with checks and independent review before push.
Resume exact Go Savant HIGH automation for that first slice. Dedicated percussion
and evolving textures follow later. New visible controls or layout changes still
need separate owner approval; the UI freeze and protected-file rules remain.

## Character

Build an instrument for darkwave, gothic and experimental performance: substantial
fundamentals, moving harmonics, controlled analog irregularity, ritual-like tones,
industrial pulses and expressive percussion. It should have depth when heard dry,
before reverb or distortion. Clean, luminous sounds are as important as threatening
ones; presets should cover both and the transitions between them.

Use the existing drone tracks, note grid and controls. A track can sustain a drone,
play a melodic sequence or trigger a percussion patch. This is a proposed shared
instrument family, delivered in small slices, rather than a new interface.

## Proposed sound engines

1. **Analog foundation, first.** Two main oscillators plus sub and noise, using the
   existing waveform, detune, unison, sub/noise, ADSR, filter, drive, glide and
   modulation controls. Improve alias control, slow correlated drift, oscillator
   interaction, filter saturation and smooth changes. Preserve a clear low end;
   stereo movement should not destroy mono compatibility. The ARP 2600 is the
   architectural reference for oscillator/noise mixing, resonant filtering,
   envelopes, ring modulation, sample-and-hold and audio-rate modulation. Extra
   routing or controls require separate UI agreement.
2. **Percussion models.** Dedicated kick, snare/noise and metallic/modal models
   offer more range than shortening every synth patch's ADSR. Combine strike
   excitation, pitch/amp/filter envelopes, resonating bodies, velocity-dependent
   brightness and controlled variation. Aim for both electronic/industrial drums
   and plausible struck skins, wood and metal. Highly realistic acoustic kits
   can later use the native sampler's licensed velocity-layered recordings; that
   is separate work, not a promise that synthesis alone reproduces every drum.
3. **Evolving textures, later.** Malström's documented graintable approach is a
   useful conceptual reference for evolving texture independent of pitch. Study
   wavetable and granular engines for this layer. Clouds is a granular audio
   processor, not an implementation of Malström. This layer is optional in the
   first native slice and does not authorize new visible controls or sample use.

## Workflow contracts from the existing reference

Observed in resources/ui/Modules/droneSynth.js and effects.js:

- Preserve the 64-step storage, editable step pitches, gates and velocities;
  actual supported step-count options and timing must be checked before porting.
- Preserve Harmonic, Dissonant, Random, Euclidean 4, Techno, Chaos and Fill, plus
  mutation, scale selection, microtonal offsets and MIDI behaviour. Treat the
  existing Euclidean 4 label as its actual every-fourth-step behaviour, not proof
  of a general Euclidean algorithm. Generalisation is a later design choice.
- CLR currently switches the active step gates off; it retains pitches and
  velocities. Preserve that useful non-destructive behaviour and avoid stuck
  or newly dispatched stale notes during live editing.
- Existing copySynth copies notes/steps and other synth parameters together with
  FX settings/chain. Preserve this complete-copy operation. A notes-only copy
  operation would be useful, but its gesture/control requires owner agreement.
- Generated notes must remain editable and persist as actual note/gate/velocity
  data. Seeded generation is a useful proposed improvement for reproducibility;
  no new seed widget is authorised here.
- Keep existing presets, identifiers and frequency meanings when loading older
  projects. Review the reference's assumptions rather than copying known defects.

## Tuning and the spiritual character

Preserve the Holy, Devilish, Dissonant and Microtonal collections. Offer luminous
fifths, octaves and just intervals; tense semitones, tritones, beating and unstable
textures; bells, gongs and overtone-like resonances. These are artistic palettes.

Save exact frequency definitions. In the current reference, 432/528/666 entries
retune the **A4 reference**, while 111/121 rootHz entries pin **C2/root** to that
frequency. Those are different operations. Preserve old meanings; any future
literal-Hz presets should name the root/reference explicitly. Scala SCL/KBM
support is a useful later extension, with correct period/keyboard mapping rather
than assuming all microtonal scales repeat at an octave.

## Open-source study and reuse candidates

| Source | Concrete code inspected / design lesson | Licence observed |
| --- | --- | --- |
| [Odin 2](https://github.com/TheWaveWarden/odin2) | AnalogOscillator.cpp explicitly adds drift; Korg35Filter.cpp has stateful filter stages and coefficient updates. Useful analog-voice study. | Inspected source headers: GPL-3.0-or-later |
| [SST Filters](https://github.com/surge-synthesizer/sst-filters) | K35Filter.h; a focused reusable filter library with several analog-inspired models. Candidate for nonlinear filter colour. | GPLv3; retain exact file/dependency notices |
| [ChowKick](https://github.com/Chowdhury-DSP/ChowKick) | PulseShaper.cpp and ResonantFilterProcs.h: strike excitation and nonlinear resonant behaviour. Strong kick/percussion candidate. | BSD-3-Clause |
| [Plaits DSP](https://github.com/pichenettes/eurorack/tree/master/plaits/dsp) | analog_bass_drum.h, analog_snare_drum.h and physical_modelling/resonator.h: specialized drums and modal body resonances. The resonator has a bounded bank of up to 24 modes. | MIT headers in inspected files |
| [Surge tuning-library](https://github.com/surge-synthesizer/tuning-library) | Tunings.h and documented SCL/KBM parsing/frequency lookup. Useful for preserving and extending tuning. | MIT |

[Geonkick's manual](https://github.com/quamplex/geonkick/blob/main/doc/Geonkick_User_Guide.md)
also informs percussion architecture: synthesis combined with samples. Only its
documentation was reviewed here; its generated-buffer playback approach is not a
drop-in live-modulation engine for Aion.

Sources and exact repository revisions/hashes are retained under
build/agent-automation/research/drone-20261221/source-manifest.json. Selected code
and licences were downloaded there for reading, not compiled or incorporated.
No listening comparison, dependency-closure audit or performance claim is made.
Before reuse, inspect dependencies, pin revisions and retain attribution; root
repository licences alone do not license every asset. Keep protected files intact.
Firmware-derived DSP needs explicit sample-rate/block-size adaptation; hardware
constants must not silently become desktop frequency/timing errors.

Commercial architecture references:
[Malström manual](https://docs.reasonstudios.com/reason12/malstrom-synthesizer) and
[ARP 2600 M manual](https://cdn.korg.com/jp/support/download/files/166d3cdeddaf8fc954d6bce36b0456b8.pdf).
They inform design, not rights to commercial code, waveforms or presets.

## Spectral drone roadmap — 28 December 2026

A player should be able to hold the sound of a recorded loop or sampler note,
then play over it while the original recording remains available and unchanged.

1. **Stereo freeze foundation.** Analyse one 8,192-frame window on a worker.
   Select up to 24 strong spectral peaks and sustain them with a bank of
   oscillators. Preserve channel balance and relative phase. Reject invalid or
   silent captures and cap the peak level. This first candidate sustains a
   static tone. It does not yet follow a moving texture or run in the app.
2. **Capture and playback.** Pin an immutable loop or sampler region. Prepare
   a replacement away from the audio thread, then hand it to the audio owner
   at a sample boundary. Reject stale results after clear, source replacement,
   rate change or project reload. Crossfade between captures and retire old
   storage off the audio thread. Leave the playing sound intact on failure.
3. **Musical control.** Support original pitch, the selected tuning and scale,
   and gradual movement between adjacent analysis windows. Preserve note
   generation, clear and copy. Compare sustained bass, chords, noise and
   percussion by ear before choosing defaults.
4. **Integration.** Route through the drone's regular FX chain, mute, solo,
   master and dry/wet export paths. Use shared native commands and versioned
   project state. Older projects retain their analog sound. Agree visible
   controls with the owner before changing the interface.

Require bounded audio-thread work, stable timing at 64/128 samples, stereo
and mono tests, Windows and Linux integration, and independent audio, state
and concurrency review. Measure CPU cost with multiple tracks before
expanding the number of simultaneous spectral voices.

## Proposed implementation order after agreement

First deliver the native analog voice bank, existing sequence/control path and
state with audible playback in the production Engine, starting validation with
DroneId 0. Preserve expanded track IDs and capacity; don't invent extra strips.
Note generation, clear and copy are part of this first accepted slice, not optional
follow-ups. Keep the existing complete-copy semantics and non-destructive clear.
Scope any remaining unsupported controls explicitly instead of claiming they work.

Then extend shared FX integration, add dedicated percussion, and assess the texture
layer. Preserve existing tuning/preset meanings in the first core. Establish real pre/post-FX output stages
before adding EXP ALL stems; do not introduce unlimited always-on recording.

Use native GUI/CLI commands and sample-clock scheduling, bounded voice/storage
ownership, preparation outside the audio callback, smooth live edits and zero
callback allocation/locks. Run affected 64/128 Windows/Linux audio/state/control
checks, reuse valid evidence, retain failures, and require a fresh independent
audio/state/concurrency review before guarded push. Listening on the owner's
system must guide sound choices; software checks protect correctness but do not
decide whether the instrument has the desired character.

## First native slice: implementation status (candidate, 22 December 2026)

- Implemented in `source/core/DroneBank.h` and the production Engine: bounded
  analog voice bank (two oscillators, sub, unison, noise, 24 dB filter, ADSR,
  drive, glide, FM, LFO/vibrato, slow drift, stereo pan), the preserved sequencer
  and the reference scale/tuning table, plus Harmonic/Dissonant/Random/
  Euclidean 4/Techno/Chaos/Fill generation and mutation.
- Implemented in the shared Processor request/state owner: drone inventory and
  stable IDs, parameter/step/play/stop/mute/name edits, non-destructive clear,
  complete copy, seeded generation, project save/load with older-state defaults
  and malformed-state rejection.
- The legacy FX chain metadata (`signalChain`, `fxStateMask`, `fxParams`,
  `activePresets`), MIDI enable flag and drone names are retained verbatim for
  complete copy and exact state. `signalChain`/`fxStateMask` now mirror the
  accepted native chain; the untyped `fxParams`/`activePresets` payloads stay
  as stored metadata.
- DroneId 0's chain is prepared into bounded per-drone FX storage in
  `DroneBank` (off audio) and processed on its own bus with the shared loop
  effect kernels for Q/C/T/O/F/K/Z/G/D/B. D reuses the loop Delay kernel; its
  ring is prepared from the saved settings at prepare time, and a live
  mode/capacity change uses bounded two-phase replacement storage.
  B reuses the shared convolution Reverb kernel with prepare-time IR/FFT
  storage, live controls on the prepared shape, a bounded two-phase replacement
  graph for shape changes, exact bypass/reset and aligned pre/post-FX dry/wet
  stems. Native Arp A was later integrated through the shared CLI/state path
  (below); V AFX and the unported visible A controls keep their legacy
  unavailable/metadata status in the embedded drone panel.
  Chain get/edit/reset and the shared factory/user chain preset library use the
  existing `drone` request; `DroneState` v2 adds the exact chain with older-v1
  bypass defaults and strict malformed rejection. DroneId 1-19 share the same
  path but remain unverified until the rollout slice.
- The reference drone cards/note grid are browser modules that the native shell
  does not execute, and the protected build file currently has no native drone
  adapter. This slice therefore exposes the native drone through the shared
  request/CLI/state path only; the existing drone GUI controls remain unported.
  No new visible controls or layout were added.
- Dedicated percussion models and grain/wavetable textures are later slices.
- The existing drone card WAV control now uses the shared native dry/wet export:
  the worker renders only that drone's current notes/sequence/synth/FX through
  the native `DroneBank` for the session grid plus a three-second tail, writes
  the wet stereo PCM16 WAV to the chosen destination and its dry pre-FX sibling
  as `<stem>.dry.wav`, and publishes the pair atomically with cancel/error/
  overwrite and generation/expiry fencing. The CLI exposes the same `drone
  export` request; live synth/notes/chain/transport state and saved compatibility
  are unchanged, and no audio-callback allocation or I/O is added.
- Candidate 25 December 2026: the same native per-drone pre-FX/post-FX pass now
  also feeds active committed drone stems in the shared RECORD MASTER / EXP ALL
  transaction (`<master-base>.drone<id>-dry.wav` / `-wet.wav`). Existing drone
  volume/pan/mute remain pre-FX on that native bus, so stems inherit them and
  muted active drones write silence; this documented difference preserves live
  playback and the isolated drone dry/wet export behavior. Active committed
  sampler tracks join the same transaction with `<master-base>.sampler<id>-dry.wav`
  / `-wet.wav` source-bus pairs (see `docs/PERFORMANCE_RECORDING_EXPORT.md`);
  hosted/external instruments and other tracks remain outside EXP ALL. Full
  details are in `docs/PERFORMANCE_RECORDING_EXPORT.md`.
- Candidate 27 December 2026: native DroneBank chain letter B now renders through
  the shared convolution Reverb kernel. `DroneFxSettings.reverb` is serialized
  with the existing chain/values/enabled/preset/room contract, edits reuse the
  shared `drone`/`chainSet` command and regular Reverb panel, named presets use
  `ReverbSettings`, and unsafe/unsupported Machine engine or malformed presets
  reject atomically. Shape changes prepare a bounded candidate off audio and are
  adopted by the audio owner before the chain publishes them; failed restore
  staging keeps chain order but reports refusal and honestly disables the
  unrenderable effect. Existing drone solo/mute/loop-solo, chain letters and
  dry/wet export/stem paths are preserved. No visible controls or layout changed.
- Candidate 26 December 2026: native exclusive drone solo reuses the existing
  drone rack SOLO and LIVE mixer `live_mm_solo_d_<id>` controls plus shared
  `drone`/`solo` command, `droneSoloId`/per-drone `solo` snapshot state and
  native `DroneBank` gain gating. Repeating the same solo toggles off; mute
  precedence, drone-vs-loop solo interaction and transient unsaved ownership
  follow the preserved `DroneSynth.toggleSolo`/`SoloManager` behavior. No new
  visible controls, IDs, parameters or audio-callback allocation/locking were
  added.
- Candidate 29 December 2026: standalone `source/core/SpectralDrone.h` provides
  the spectral freeze foundation: 8,192-frame mono/stereo worker analysis,
  up to 24 interpolated spectral peaks, a phase-preserving oscillator bank and
  a 10 ms gate ramp capped at 0.8 per channel. It is not wired into drones,
  Engine, CLI, UI or saved state, adds no visible controls and keeps analysis
  off the audio path. Focused tests cover 44.1/48/96 kHz, 64/128 blocks,
  off-bin pitch, opposite stereo phase, separate pitches, mono, headroom,
  silence/gate and invalid-input reset. Independent platform gates and review
  plus device listening remain separate; no hardware acceptance is claimed.
- Candidate 29 December 2026 (step 2): header-only
  `source/core/DroneSpectralFreeze.h` adds the bounded capture/playback handoff
  for the spectral freeze foundation: a control owner pins an immutable loop or
  sampler region with source/revision/clear/project/rate identity, the sole
  worker prepares `SpectralDrone` away from audio, and the audio owner adopts at
  a block boundary, crossfades via the existing 10 ms gate ramps and retires
  superseded slots off audio. Stale clear/source/rate/project completions and
  failed or out-of-memory preparation leave the active capture intact; explicit
  user clear stops it. It is not wired into Engine, UI, CLI or saved state and
  adds no visible controls. Focused tests cover stereo/mono playback, exact
  crossfades, deferred adoption, stale/failed/OOM preservation, in-flight
  cancellation, concurrent handoff and zero callback allocation/free at 64/128;
  independent platform gates and review remain separate.
- Candidate 29 December 2026 (step 3): `source/core/DroneTuning.h` factors the
  preserved 38-entry drone scale/tuning table unchanged so both the analog voice
  bank and spectral freeze share stable scale IDs. `SpectralDrone` and
  `DroneSpectralFreeze` add original-pitch preservation or explicit pitch
  mapping through `droneFrequency(scale, midiNote)`, plus optional 1..4000 ms
  morphs between adjacent worker-prepared captures using smooth quintic
  sum-to-one gains that keep headroom bounded. Invalid mappings/durations,
  failed/OOM preparation and stale completions preserve the active capture;
  morphs defer later captures and clear retires both sides. Still isolated from
  Engine, UI, CLI and saved state with no visible controls. Focused tests cover
  pitch/scale accuracy, invalid inputs, 64/128 block invariance, morph bounds,
  failed/stale preservation and zero audio allocation; listening/device checks
  remain separate.
- Candidate 29 December 2026 (step 4): DroneId 0 now routes spectral freeze
  through the production `DroneBank`/Engine drone bus into the existing FX chain,
  mute, solo, master and DRY/WET export/stem taps while preserving analog output
  when inactive. The shared `drone` Processor request and CLI (`drone freeze
  start/stop/clear/status`) capture immutable loop regions through a bounded
  audio-pinned worker copy or immutable sampler regions directly, with original
  pitch or `droneFrequency(scale, midiNote)` tuning, bounded morph and atomic
  rejection that keeps active sound. Source/generation/clear/rate/project fences
  invalidate stale pending captures; worker preparation stays off audio with zero
  callback allocation/locks. `DroneState` v4 adds an optional DroneId 0 `Freeze`
  child with versioned captured PCM plus older v1-v3 compatibility; no visible
  controls or layout changed.
- Candidate 30 December 2026 (percussion): added bounded dedicated percussion
  voice synthesis to `DroneBank` for DroneId 0 through the existing shared
  `drone` request/CLI/state path (and the same renderable model parameters for
  the other stable drone IDs). `model` selects the unchanged analog voice (`0`
  / `analog`, default) or kick (`1`), snare/noise (`2`) and metallic/modal (`3`)
  struck-body models. Bounded model controls are `strike`, `pitchAmount`
  (semitones), `pitchDecay`, `ampDecay`, `tone`, `brightness` (velocity-aware
  brightness sensitivity), `variation` (deterministic bounded per-hit variation)
  and `modal` (modal body / inharmonic spread). Kick uses strike excitation,
  pitch/amp/filter envelopes and body saturation; snare combines pitched shell
  body modes with filtered noise and strike; metallic uses an eight-mode
  inharmonic resonator bank excited by the strike with velocity-tilted modes.
  All models keep the shared drone pitch/tuning table, notes, gates, velocities,
  non-destructive CLR, complete copy, seeded generation, solo/mute, FX chain,
  dry/wet export and stem routing, and add no visible controls or layout changes.
  `DroneState` v5 persists the appended parameters while v1-v4 states and older
  projects load the neutral analog defaults; malformed values reject atomically.
  The CLI adds `drone param ID KEY VALUE` over the same request action. Focused
  64/128 native tests cover spectra/tuning, envelopes, velocity brightness,
  controlled variation, mono/level safety, copy/clear/state/CLI and zero callback
  allocation at 44.1/48/96 kHz; listening and physical-device validation remain
  separate owner checks.
- Candidate 30 December 2026: repaired fresh-default drone FX order loss.
  `DroneFxSettings` now defaults to the displayed canonical neutral order
  `QCATFODBVKZG` (all effects disabled), matching the shared UI on first paint;
  explicit `order:""`/`chainReset` remain exact empty bypass and are not
  repopulated by later effect-only commands. Custom and legacy orders roundtrip;
  explicit-empty and legacy v1 states are covered. Shared checkbox/panel edits
  carry their revision-fenced target order. Legacy v4 states saved before this
  repair (`signalChain` canonical with empty Chain order) reconcile to the
  canonical native order on load, and the production frontend only heals that
  mismatched revision-matched display without touching explicit empty, custom,
  optimistic or stale views. Neutral/default chains now take the direct
  voice-sum fast path (bit-identical to explicit empty) and retire pending stage
  tails before rendering; disabled B storage is not prebuilt at prepare. Native
  64/128 tests, production frontend tests, WSLg/Linux packaged smoke tooling
  (`tools/PackagedSmoke/`) and Windows WebView2 first-click coverage were added
  without visible UI changes.
- Candidate 30 December 2026 (evolving texture): `model` adds bounded texture
  synthesis (`4` / `texture`, aliases `graintable`/`grain`/`wavetable`) beside
  analog/kick/snare/metallic for DroneId 0 through the shared `drone` request,
  CLI and `DroneState` v6. Four construction-time wavetables and three fixed
  overlapping Hann grains evolve with a slow morph sweep and grain windows
  independent of pitch while following the shared tuning table; appended
  bounded `textureMorph`, `textureMotion` and `textureGrain` controls are inert
  outside the texture model. Notes, gates, CLR, complete copy, tuning, FX,
  mute/solo, dry/wet export and stems are shared; v1-v5 states and presets keep
  their analog/percussion defaults. No visible controls or layout changed;
  focused 44.1/48/96 kHz 64/128 PCM checks and v6/v5 production tests cover the
  slice, while listening and physical-device validation remain separate.
- Candidate 1 January 2027 (natural percussion): `model` appends natural
  struck-skin/wood percussion (`5` / `natural`, aliases `skin`/`wood`) beside
  analog/kick/snare/metallic/texture using the existing percussion controls,
  shared drone request/CLI, model-aware factory presets grouped `Natural`,
  compact LIVE controls and `DroneState` v7. A short strike excitation and
  two-band noise transient, tension-swept skin fundamental, upper membrane
  modes and short wood-bar modes follow the shared tuning table with
  velocity-aware brightness/tone and deterministic bounded variation. Older
  v1-v6 states/projects keep neutral defaults and reject malformed or
  out-of-range values atomically; notes, gates, CLR, copy, mute/solo, FX,
  dry/wet export and stems stay shared. No visible control redesign; listening
  and physical-device validation remain separate.
- Candidate 30 December 2026 (Arp delay): native drone chain letter `A` now
  renders through the shared `ArpDelayGraph`/`ArpSettings` kernel and controls
  with prepare-time 4 s ring storage per stable drone ID. Live presets,
  parameter/voicing edits and tempo updates are allocation-free; disable, clear
  and mute reset tails and return exact dry output. The shared `drone`
  `chainSet` effect `arp`/`arpDelay`, factory/user chain presets, `fxMask`,
  dry/wet export/stems and optional `DroneState` v6 Chain fields persist and
  validate the settings atomically; older states load neutral disabled Arp while
  unsupported `V` metadata and existing Q/C/T/O/F/K/Z/G/D/B audio stay intact.
  Prepare-time Arp storage failure is fail-closed: chainSet/copy reject enabling
  an unrenderable A atomically, restore (including host-state/project restore
  after prepare) keeps honest disabled metadata with `arpRestoreRefused` and a
  synchronized `fxMask` (cleared by accepted edit/copy/prepare/reload recovery),
  and an enabled unprepared A never passes dry audio. Drone A intentionally uses
  changed-lane snapshot updates instead of the loop path's per-gesture equal-value
  BPM retarget. No visible controls or UI layout changed (the embedded panel
  still marks A/V unavailable, while the shared native CLI/state path renders
  A); focused Windows/Linux 64/128 checks cover timing, bypass/clear, solo/mute,
  stems, presets/state, post-prepare restore refusal, prepare-failure
  refusal/recovery and callback allocation, while listening/device validation
  remain separate.

