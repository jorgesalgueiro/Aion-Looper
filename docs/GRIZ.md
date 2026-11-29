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

## Incoming implementation evidence

The following records describe the incoming implementation. The independent
audit below supersedes its incomplete safety and GUI MIDI Learn coverage.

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

No physical/listening/DAW/wrapper/Linux WebKit acceptance. The independent audit
below closes real-WebView2 MIDI Learn for all nine G controls at 64/128; it does
not establish hardware behavior. WebKitWebDriver and Xvfb are absent in this
Linux environment, so Linux UI validation remains unavailable.

## Independent audit repairs — 29 November 2026

Incoming baseline `ebbbe7c`; repair checkpoints `7e0870a` and `ef0bc15`. Four new audit cases
failed before repair: enable-only/full patch masks, LP DC response at 8 kHz,
finite overload/recovery, and rapid wave retarget continuity. The last case now
also covers mode retargeting. The original tests and tolerances remain intact.

- `patchGrizSettings` accepts the enable bit as well as the nine control bits;
  unknown bits still reject atomically.
- The reference Chamberlin coefficient is retained at ordinary rates. At rates
  below 40 kHz, cutoff is capped at 0.2 times the sample rate to avoid foldback
  and unstable coefficients. This is an intentional native low-rate safety
  difference, not a claim of identical original VCF PCM. DC checks cover LP/BP,
  drive 1/50 and 8/12/16/22.05/32/48/96/384 kHz with bounded output and expected
  LP unity / BP zero response.
- Prepared processing maps nonfinite input to silence and clamps finite input
  and final output to +/-1e6. Filter state is bounded/reset on numerical faults.
  All three modes match explicitly sanitized input through overload and recovery.
  A fifth failing-then-fixed check covers swapped stereo pointers in the
  unprepared identity path; both inputs are captured before either output write.
- Wave/mode fades retain their current mixture when interrupted, rather than
  jumping to the prior target. Coefficients are cached when cutoff is unchanged;
  all work and storage remain bounded with zero tracked callback heap operations.
- Both Z and G were missing from `AionMidiSliderTarget`. Their exact existing
  targets, context-menu Learn/clear, indicators and channel-aware tooltips are now
  connected. No MIDI schema or target number changes were needed. Frontend tests
  cover all twelve targets and disabled guards. The existing bridge test's literal
  decoder list now includes Z/G while retaining every earlier decoded effect.

The strengthened Engine test runs both G/Z chain orders at 64 and 128. The
production MidiBuffer test compares all nine learned controls and preassigned
zero/repeated/nonmonotonic replay against public GUI requests placed at the same
audio sample by splitting only the reference callback. Both runs report maximum
stereo PCM error 0 (limit 1e-6), with nonzero stereo output and zero callback
new/delete. The twenty-track joint restore test now also checks G values and
identities, scoped DEL, DEL ALL, STOP ALL and pending-default same-rate prepare.

Windows affected set: 25/25 pass (54.09 s), including frontend/bridge, original
G DSP/Engine/reference, new audits, G/Z/K processors, general MIDI and adjacent
Delay/Reverb/joint restore. Windows Standalone links. Logs:
`build/griz-audit-windows-tests.log`, `build/griz-connected-audit-build.log`,
`build/griz-neighbor-audit-build.log`; the CTest LastTest log records PCM metrics.

Linux affected set: 25/25 pass (34.39 s) at `7e0870a`, including identical
zero-error G MidiBuffer/UI PCM comparisons. After the final unprepared alias
repair at `ef0bc15`, G-specific regressions pass 10/10 again on Windows (12.76 s)
and Linux (5.73 s), and both Standalones link. Final core-only Debug
ASan/UBSan/leak checks pass 6/6 (10.94 s), including original G DSP/Engine,
mask, filter, numerical/alias and interrupted-fade cases. No added suppressions.
Linux logs: `build/griz-audit-tests.log`, `build/griz-final-tests.log`,
`build/griz-final-build.log`, `build/griz-final-asan-tests.log`; Windows final
G log: `build/griz-final-windows-tests.log`.

The unchanged original AudioWorklet now has an actual browser clamp oracle,
`tests/GrizWorkletOracle.cjs`: isolated headless Chrome 158, loopback-only HTTP
and a separate profile, OfflineAudioContext at 48 kHz, both stereo channels.
Stored Slew 5 versus effective Slew 1 gives max PCM error 0, nonzero peak
0.56136149 (limit 1e-7). It is separate from the product and from WebView2 UI
acceptance. The first harness attempts correctly failed under product CSP and
on insecure `about:blank`; neither policy was weakened. No product AudioContext
or worklet was introduced. This check establishes clamping, not full G PCM parity.

Reproduction commands (configured Windows toolchain on PATH):

```powershell
ctest --test-dir build/windows -C Release --no-tests=error --output-on-failure -R '^(griz_.*|js_griz_reference|zigz_processor_(64|128)|dusk_processor_(64|128)|native_(effects_restore|delay_state|reverb_state|joint_effects)_processor_(64|128)|native_midi_processor|native_frontend_commands|native_bridge_lifecycle)$'
ctest --test-dir build/windows -C Release --no-tests=error --output-on-failure -R '^(griz_.*|js_griz_reference)$'
./tools/TestGrizUi.ps1
```

Inside the synced native Linux checkout:

```sh
ctest --test-dir build/linux --no-tests=error --output-on-failure -R '^(griz_.*|js_griz_reference|zigz_processor_(64|128)|dusk_processor_(64|128)|native_(effects_restore|delay_state|reverb_state|joint_effects)_processor_(64|128)|native_midi_processor|native_frontend_commands|native_bridge_lifecycle)$'
ctest --test-dir build/linux --no-tests=error --output-on-failure -R '^(griz_.*|js_griz_reference)$'
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 ctest --test-dir build/zigz-asan --no-tests=error --output-on-failure -R '^griz_(dsp_contract|engine_contract|audit_.*)$'
```

The sanitizer build retains its existing ASan/UBSan configuration; executable
targets are `aion_griz_tests`, `aion_griz_audit_tests`, `aion_griz_engine_tests`.
Processor target: `aion_griz_processor_tests`; UI host: `aion_mouse_host`.
The full original effects.js SHA256 remains
`45f136f3006b75d54771bf5e59704bfa1e1cbc423b163b0894ff89765a1239cf`.

### Concurrent MIDI gate repair

The expanded real UI run passed at 64, then caught a lost Z value at 128:
binding 168 was accepted, but Depth stayed 0.7 after the following same-block
CC 64; native diagnostics reported 20 messages, 9 actions and 1 rejection.
`serviceEffectsRestore` unconditionally disabled K/Z/G MIDI on every ordinary
snapshot/Timer service, then re-enabled it later. An audio callback could land
in that gap even when no restore was pending. The old test host was closed
after capturing this native evidence; its final RPC timeout is not the cause.

The new real concurrent production regression failed with 36 rejected events
in 1,906 callbacks. `87cf1c6` suspends gates only for real pending ownership,
generation/prepare changes or that effect's retained failure. State setters
still suspend before publishing intent, and the existing successful terminal
service re-enables them. No audio mutex, dynamic storage or cancellation change.
The final Windows 25/25 set passes (56.68 s). Actual K/Z/G events now have zero
rejections during 1,000 simultaneous snapshot requests: 3,737 callbacks at 64
and 1,947 at 128. All nine G learned/preassigned PCM comparisons still have
maximum error 0. Log: `build/griz-gate-windows-tests.log`.

`TestGrizUi.ps1 -LearnOnly` is the targeted follow-up for this message/audio
race: it retains actual capture/playback, all nine G plus Z pointer Learn,
native values and DOM positions, Escape, Shift-clear, reload/mapping replay,
LIVE toggles and unchanged PCM identity. The default invocation still runs the
entire slider/preset/precision workflow and isolated worklet oracle. Original
endpoint/preset tests and their assertions were not removed or weakened.

Final real WebView2 targeted Learn workflow passes at both 64/128 after the gate
repair (`build/griz-midi-gate-ui-final.log`). All nine G sliders and Z Depth
learn with actual CDP right-clicks and injected JUCE MidiBuffer packets, update
their displayed positions, retain mappings across reload and replay, and preserve
the clip identity/nonzero native playback. Escape and Shift-right-click clear
also pass. The full 64-sample endpoint/preset/reset/precision workflow passed
before the gate repair; the 128 run reached Learn and exposed the race above.
Its unchanged range/precision coverage is retained, with incoming 64/128 evidence
recorded separately above. No retry of the lost value was used to obtain a pass.

The final Linux affected set also passes 25/25 (42.44 s), including concurrent
snapshot/MIDI and exact stereo PCM tests. Linux Standalone links. Logs:
`build/griz-gate-tests.log` and `build/griz-gate-build.log`. The 6/6 sanitizer
evidence above covers core DSP/Engine/aliasing; it is not a sanitizer run of the
new Processor concurrency test. That test runs in both production-platform sets.

```powershell
./tools/TestGrizUi.ps1 -LearnOnly
```

No new dependencies, parameter/action/MIDI IDs, state versions, reference/UI
assets, user output assets, package or push. No physical or release claim.
