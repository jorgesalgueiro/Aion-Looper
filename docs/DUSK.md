# K / Dusk implementation contract

Baseline: `f07cfd0` (28 November 2026), before this assignment. K retains the
reference `DuskProcessor` controls, tank/grain character and serial autopanner;
it is not a renamed plate/octave shifter. Native quality repairs below intentionally
change DSP arithmetic; unchanged-JS control/preset coverage is not browser PCM parity.

## Input FX backend `native:dusk` — 17 December 2026

The same prepared native Dusk component is also exposed as the InputId 0 input
FX backend `native:dusk` (four stable slots). It keeps the eight controls,
ranges and eight frozen presets above, with no new DSP, preset set or
engine/kind UI. Each input slot owns a fixed seed `0x2001 + slot` and fixed
off-callback prepared storage from a bounded three-per-slot pool. Live
enable/bypass, parameter and preset edits reuse the prepared Dusk instance and
its existing transition smoothing; replacements are handed off/retired
lock-free and collected off audio. DRY remains pre-trim/FX; WET includes trim
and input FX before fader/pan/mute. Loop track Dusk ownership and state remain
separate. Project save/open uses strict MixerState v3 `FxSlot` XML with exact
double parameters and preset index; v1/v2/v3 compatibility is retained.

## Connected audit — 28 November 2026

Incoming `cddd643` contained K0–K3 only. Seven added audit cases all failed before
repair: centered dry stereo lost level; reset scanned history; decay feedback
ignored scaled tap duration; DEL left DSP enabled; extreme inputs overflowed;
200 Hz Haunt image rejection was only 4.13 dB; STOP leaked K tails.
The repaired component uses lazy valid-history bounds, sample-rate-aware decay,
stable cached feedback coefficients, bounded input/output, correct stereo pan,
source gating and crossfaded dry/mono, pan-zero and Haunt transitions.

K4/K5 are now connected: `dusk` commands/snapshots, exact `LoopDusks` v1 state,
coordinated atomic effects restore, external CLI, main/LIVE toggles, eight sliders,
eight presets/Reset, tagged exact bridge JSON and MIDI targets 159–166. MIDI v11
retains v1–v10 counts; missing K state defaults disabled. Partial control masks
preserve unrelated concurrent MIDI edits. Failed restore keeps prior native
audio/retained intent and fences K MIDI until explicit recovery.

Windows executed: core/reference/audit cases; production commands and external
Python CLI at 64/128; all eight mapped and provisional-Learn controls against
scheduled stereo PCM (<=1e-6) at 8/48 kHz and 64/128, zero tracked callback heap;
joint all-effects OOM/clear/supersession/prepare/closed-editor Timer tests extended
with K; actual WebView2 trusted eight sliders, presets/reset, exact bridge, all
eight MIDI learns, reload and LIVE toggles at 64/128. Existing B MIDI and frontend/
bridge cases retained. Windows focused core/frontend 16/16 pass (8.22s).
Linux Standalone links; affected core/frontend/production/CLI 18/18 pass (14.34s),
plus joint all-effects production 64/128 passes. Core-only Debug ASan/UBSan/leak
14/14 pass (25.74s), without errors or added suppressions. Linux initially caught
one misleading-indentation error in the new helper; it was repaired with explicit
statements, retaining -Werror. Existing unrelated plugin/test warnings remain.
No Linux WebKit editor interaction was executed; its separate K UI gate remains
pending rather than inferred from Linux core/frontend tests or Windows WebView2.
Retained Windows general-MIDI/Delay 3/3 pass (34.77s), plus B MIDI 64/128;
Linux general-MIDI/Delay/B 5/5 pass (37.79s). Historical input coverage now
explicitly exercises every v1–v10 schema while current saves use v11. STOP
silence is exercised at both 64/128 with callback heap tracking.

The direct Haunt audit measured 84.77–112.99 dB image rejection for the nine
declared rate/carrier combinations (44.1/48/96 kHz × 200/1000/8000 Hz). These
discrete measurements establish the declared regression points, not every
frequency, DC/Nyquist behavior or a subjective listening verdict.

Test fixture corrections: the raw Engine Learn test now consumes its seven-entry
result queue as the actual message owner does; otherwise an eighth unattended
learn correctly overflows. The first UI injection used objects instead of the
existing host's five-number MIDI tuples; it failed, was corrected, then both UI
runs passed. A JUCE numeric-var-to-string precision loss was reproduced and
fixed by reading numeric variants directly; stored strings still use charconv.
The exact bridge-list assertion was extended for K while retaining B coverage;
older MIDI fixtures now expect v11 output and preserve/expand v1–v10 input tests.
No old cases were deleted or PCM tolerances loosened.

Reproduce using the existing configured caches:
```
cmake --build build/windows-core --config Release --target aion_dusk_audit_tests aion_dusk_tests aion_dusk_engine_tests aion_dusk_midi_audio_tests aion_dusk_settings_tests
ctest --test-dir build/windows-core -C Release -R "^(dusk_.*|js_dusk_reference|native_frontend_commands|native_bridge_lifecycle)$" --output-on-failure
cmake --build build/windows --config Release --target AionLooper_Standalone aion_dusk_processor_tests aion_joint_effects_processor_tests aion_mouse_host
build/windows/Release/aion_dusk_processor_tests.exe 64
build/windows/Release/aion_dusk_processor_tests.exe 128
build/windows/Release/aion_joint_effects_processor_tests.exe 64
build/windows/Release/aion_joint_effects_processor_tests.exe 128
pwsh -File tools/TestDuskUi.ps1
python tools/aion.py instances
python tools/aion.py --instance INSTANCE dusk 1 preset --preset ghost-choir
python tools/aion.py --instance INSTANCE dusk 1 on
python tools/aion.py --instance INSTANCE dusk 1 set --parameter haunt --value 250
```
Linux validation, after committing Windows changes and using SetupWslWorkspace.sh:
```
cd /home/jorge/projects/Aion-Looper
cmake --build build/linux --parallel 2 --target AionLooper_Standalone aion_dusk_processor_tests aion_joint_effects_processor_tests aion_dusk_audit_tests aion_dusk_tests aion_dusk_settings_tests aion_dusk_engine_tests aion_dusk_midi_audio_tests
ctest --test-dir build/linux -R '^(dusk_.*|js_dusk_reference|native_frontend_commands|native_bridge_lifecycle)$' --output-on-failure
build/linux/aion_joint_effects_processor_tests 64
build/linux/aion_joint_effects_processor_tests 128
cmake --build build/drive-sanitized --parallel 2 --target aion_dusk_audit_tests aion_dusk_tests aion_dusk_settings_tests aion_dusk_engine_tests aion_dusk_midi_audio_tests
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ctest --test-dir build/drive-sanitized -R '^(dusk_.*|js_dusk_reference)$' --output-on-failure
```
The existing drive-sanitized cache is Debug/core-only with
`-fsanitize=address,undefined -fno-omit-frame-pointer` and matching linker flags;
see DEVELOPMENT_WORKFLOW.md for preparing separate platform/configuration caches.
CLI track arguments are 1-based; bridge/native IDs remain 0-based. No wrapper,
physical MIDI device, driver latency, listening audition or release acceptance
is implied. Reference and preserved UI resources are unchanged; no package/push.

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
  The initial FIR measurements at 1 kHz (39 dB) failed to establish this band:
  the audit found 4.13 dB at 200 Hz. The replacement IIR passes the expanded
  direct image test at 200/1000/8000 Hz for all three declared rates.
- Tank feedback strictly bounded; finite output for extreme/non-finite input;
  no hidden NaN/denormal propagation. Reset is fixed-work.
- Compact per-line tank storage (max tap + guard), 3 s mono grain history,
  1024-entry prepared Hann window; no callback allocation/free/lock/I/O.
- All live controls smooth over 20 ms; repeated targets do not restart. Grain
  size edits affect newly spawned voices; existing voices finish their bounded
  lives with clamped window indices. Bypass is crossfaded and state rules are explicit.

## Intentional native differences

- The frequency shifter uses the credited pinned Signalsmith Hilbert IIR,
  prepared outside processing, rather than the reference allpass coefficients.
  Exact phase rotation and periodic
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

- Reference behavior: preserved Ascii-Looper `effects.js` / `loopTracks.js`,
  read-only, with their GPL-2.0 notices and unresolved combined-distribution
  permission checks retained (see LICENSING.md). Aion does not relicense them.
- Native phase splitter: Signalsmith Audio / Geraint Luff, unmodified 0BSD
  `hilbert-iir` revision `9e42e09714c8215d51eaa1b52a3d54ae8dd2a3a3`.
  Source, hashes, LICENSE/README/SUPPORT are in third_party/signalsmith-hilbert;
  full distribution notice is in third_party/notices. See CREDITS.md.
- New files remain AGPL-3.0-only; no CLAP/VST3/LV2 work is included.

## Historical DeepSeek K0–K3 evidence (before this audit)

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
- At that checkpoint K4/K5 were **not connected**: no native K state bank/coordinated restore, no
  Processor/CLI `dusk` command or snapshot, no K panel, and no MIDI IDs
  159–166/schema migration. The connected work above supersedes that limitation.
