# Development workflow

Owner direction, 24 November 2026: one future B / Reverb panel combines
convolution and Machine/plate-facing modes. Presets select the engine; a manual
toggle retains each engine's settings. Preserve legacy B/V IDs, state and chain
order until a tested lossless migration exists, including chains using both.
Keep current convolution DSP; do not expose an unimplemented second mode. See
REVERB.md for the unified design and added acceptance criteria.

Owner emphasis, 24 November 2026: give clear credit to every reused code source.
Maintain `CREDITS.md`, original copyright headers, pinned source/provenance and
full license notices with each imported/adapted component, coefficient table,
preset, IR asset or Faust implementation. Record modifications and distinguish
copied code from research/inspiration. Carry credits/notices into distributions;
do not replace upstream attribution with Aion's SPDX license.

Owner clarification, 23 November 2026: D / Delay should prioritize better native
sound quality over reproducing Ascii-Looper. Exact browser PCM, rounding and
internal filter/transition behavior are not Delay completion gates. Preserve its
interface, useful controls, IDs, saved settings and Feedback/exact repeat modes.
Use native timing, stereo, feedback stability, smooth-edit, real-time ownership
and shared GUI/CLI/MIDI acceptance. Historical browser diagnostics remain
recorded but are optional; do not chase their numerical differences routinely.
Report listening/device/release limits separately. Other feature contracts are
unchanged by this Delay-specific clarification.

Owner requirement, 23 November 2026: multiple MIDI hardware controllers must work
simultaneously, including FCB1010 + M-Audio Oxygen 49. Preserve independent input
enabling and plan device-aware routing/Learn or explicit channel filtering so
overlapping messages can be assigned predictably. Include simultaneous streams,
saved assignments and disconnect/reconnect in acceptance. Current merged-stream
mapping and physical-device validation limits are recorded in MIGRATION_CURRENT.md.

Owner priority, 21 November 2026: implement remaining loop features before broad
CPU tuning. Keep processing bounded and allocation-free, prepare storage off
audio and cache derived coefficients when building each feature. Run focused
safety/performance checks; defer full-chain profiling until feature completion.
Historical CPU investigations do not block the next loop-feature slice.

Owner-approved policy, updated 30 October 2026 (current aion_prompt.txt). Preserve the working implementation and
acceptance evidence; reduce redundant build/validation work rather than weaken
sound, timing, state compatibility or real-time safety.

Owner approval, 16 November: remaining loop effects use persistent per-track
processors and live controls, including OD/SUB/MULT/scheduled STOP. Ordinary
PLAY/RTRG/history restarts retain effect memory; destructive/reset actions clear
it. Chain order remains editable. This intentionally changes restart transitions
from JS, not steady-state sound, preset values or session identifiers.

Later owner update, 16 November: for the remaining unported effects, organic/
natural sound and researched DSP quality take precedence over original JS sound
identity. Keep controls/UI/compatibility and retained legacy comparisons; never
claim an old failing comparison passed. Define measurable quality acceptance
before implementing/promoting each new model. This does not authorize unrelated
rewrites of already accepted Q/C/A processing.

## Active format matrix

Optional Faust effect-backend development is isolated from normal builds. See
[FAUST.md](FAUST.md) for the pinned archive/hash, off-audio preparation contract,
Windows/Linux commands and licensing limitations. Do not enable it routinely or
claim the internal backend constitutes a connected product effect.

| Platform | Active | Deferred |
| --- | --- | --- |
| Windows | Standalone | VST3 (REAPER), CLAP (opt-in) |
| Linux | Standalone | LV2 (Ardour), CLAP (opt-in); Linux VST3 removed |
| macOS | Future Standalone + AU | Other desktop formats and current acceptance |
| iOS | Future Standalone + AUv3 | Current implementation/device acceptance |

`windows` and `linux` configure presets explicitly disable VST3, LV2 and CLAP,
including older caches. New non-preset builds default these desktop wrappers off.
Use `-DAION_BUILD_VST3=ON` or `-DAION_BUILD_LV2=ON` only for an explicitly relevant
wrapper task; code, IDs and historical evidence stay intact. Add
`-DAION_BUILD_CLAP=ON` only for intentional CLAP work; existing extension code,
IDs, mapping behavior and historical evidence remain. A cached
CLAP validator path does not enable/register its gate when CLAP is off. Future macOS defaults omit VST3/AUv3;
iOS retains its AUv3 target. No format needs a separate DSP engine.

## Daily build and test loop

1. Read the current handoff and relevant code/tests once; define a small complete
   slice with observable acceptance and a focused test list.
2. For DSP, build the affected core/probe targets and run selected reference/audio
   tests. For UI/IPC, incrementally build the Standalone and affected test host or
   processor, and run the relevant actual pointer/keyboard/PCM checks. Fix new
   failures before increasing scope.
3. At feature completion, run the relevant Windows/Linux regression set and
   unchanged-JS, connected-audio and interaction acceptance, including 64/128.
   Explicit wrapper routing/state/transport tasks require the relevant deferred
   VST3/LV2 host checks. Report device/DAW/platform checks that remain unavailable separately.
4. At integration/release gates, run the applicable selected-format validators,
   sanitizer/stress/long-session tests and platform checks. Build a package only
   after its acceptance passes and a package is needed.

Do not run the whole audio suite for a documentation edit, repeatedly configure
unchanged dependencies, or rebuild all wrappers after every small fix. Do not
remove failing cases, loosen tolerances or hide unavailable validation. Keep
regressions that guard observable sound/control/state behavior and ownership.
Internal browser graph topology need not be identical if a simpler native path
has demonstrated the same required behavior. Explain implementation-coupled test
changes and retain equivalent or stronger observable regression evidence.

The production MIDI executable's former combined CTest is now three independent
gates: `native_midi_processor`, `native_meter_source_processor` (source/grid/
history ownership), and `native_meter_cleanup_processor` (real message-loop CLI
and timers). Run all three when the former broad matrix is relevant:

```sh
ctest --test-dir build/linux -R '^native_(midi|meter_source|meter_cleanup)_processor$' --output-on-failure
```

For Windows use `build/windows -C Release`. All original cases remain; default
direct executable invocation still runs the combined matrix. Each CTest retains
the 180s limit; real cleanup retains its own 60s CLI / 30s timer watchdogs.

Once configured, Standalone-only incremental builds are:

```powershell
cmake --build --preset windows-dev --parallel 2
```

```sh
cmake --build --preset linux-dev --parallel 2
```

Use explicit `--target aion_core_tests`, `aion_reference_probe`,
`aion_midi_processor_tests` or the affected targets as needed, then run a focused
CTest selection with `--no-tests=error --output-on-failure`. List tests with
`ctest --test-dir BUILD_DIR -N`; do not assume an empty selection passed.
The normal `windows`/`linux` build presets still build their selected delivery
formats and default build targets when that coverage is needed.

### Opt-in incremental development build

For faster local Windows iteration without changing `CMakeLists.txt`, normal
Release objects or target/test identities, configure a separate development build
that includes the project-local overlay:

```powershell
cmake -S . -B build/windows-dev-fast -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_PROJECT_INCLUDE="$PWD/cmake/DevBuildOverlay.cmake" `
  -DAION_DEV_FAST_BUILD=ON -DCMAKE_CONFIGURATION_TYPES=Release -DBUILD_TESTING=ON
cmake --build build/windows-dev-fast --config Release --target aion_dusk_processor_tests `
  --parallel 1 -- /p:TrackFileAccess=true /p:CL_MPCount=1 /m:1
```

The overlay is inert unless `-DAION_DEV_FAST_BUILD=ON` is passed. It optionally
compiles the embedded processor suites as separate translation units sharing
`tests/ProcessorTestSupport.h` (`AION_DEV_SPLIT_TESTS`), extracts the ordered
hosted-effect/plugin-library implementation into its separately compiled
`source/plugin/ProcessorHostedEffects.cpp` unit
(`AION_DEV_SEPARATE_HOSTED_EFFECTS`), and enables the isolated JUCE development
precompiled header `cmake/DevPrecompiledHeader.h` (`AION_DEV_PCH`). PCH skips
JUCE module/generated sources and excludes `juce_audio_processors` so
per-translation-unit `JUCE_PLUGINHOST_VST3`/`LV2` definitions stay isolated.
Each option can be turned off with `-DAION_DEV_*=<ON|OFF>` in a disposable build
tree. Development objects and timing evidence must stay in this separate tree;
never use them for Release validation or authoritative test evidence.

## Native WSL workspace

Windows editing/publishing checkout:
`D:\Jorge\Documents\Codex\Aion-Looper`.
Linux source, dependencies and generated files:
`/home/jorge/projects/Aion-Looper`.

Keep Linux builds off `/mnt/d`. Microsoft recommends keeping files in the same
filesystem as the tools for performance:
https://learn.microsoft.com/en-us/windows/wsl/filesystems.
Use a separate Git checkout, not a symlink, shared build directory or copied
Windows CMake cache. No Windows checkout or existing build output is deleted.

Commit a coherent snapshot locally in Windows first (a push is not needed), then:

```powershell
wsl -d Ubuntu --exec bash /mnt/d/Jorge/Documents/Codex/Aion-Looper/tools/SetupWslWorkspace.sh /mnt/d/Jorge/Documents/Codex/Aion-Looper
```

The helper clones/fast-forwards committed `main`, configures a local `windows`
remote and a GitHub `origin`, and reuses pristine pinned JUCE/reference Git caches
as independent native checkouts. Cache checks account for Windows Git CRLF
normalization and reproduce the reference checkout bytes without changing the
source. Transfers use Git protocol instead of direct NTFS object-directory copies.
It refuses dirty, divergent or unrelated existing destinations; it never resets, force-updates or deletes them. It warns
about uncommitted Windows work, which is not copied. Source/dependency/reference
files are read only. CLAP is deferred, so its cache is fetched normally only if
explicitly enabled later. Do not edit and publish competing histories from both
checkouts: Windows is the source/publishing owner and WSL is the Linux build mirror.
If Linux has valuable local work, preserve it and reconcile explicitly before sync.

Inside Ubuntu:

```sh
cd /home/jorge/projects/Aion-Looper
cmake --preset linux \
  -DFETCHCONTENT_SOURCE_DIR_JUCE="$PWD/.deps/JUCE" \
  -DFETCHCONTENT_UPDATES_DISCONNECTED=ON
cmake --build --preset linux-dev --parallel 2
# Only for an explicitly relevant deferred LV2 task:
cmake --preset linux -DAION_BUILD_LV2=ON
cmake --build build/linux --target AionLooper_LV2 --parallel 2
# Restore routine Standalone-only defaults afterward with cmake --preset linux.
```

Use that JUCE override only after the helper has copied the cache; for a fresh
online checkout omit it and let pinned FetchContent acquire dependencies. Do not
configure on every build. Native CLI commands run under the same Linux user/OS
as the Linux app; they cannot control the Windows app through WSL mailboxes.

For a JUCE-free baseline:

```sh
cmake --preset core
cmake --build --preset core --parallel 2
ctest --preset core -R 'original_ui_bytes|standalone_clock_generation|vst3_program_routing' --no-tests=error
```

These focused checks are infrastructure smoke tests, not completed DSP parity.
For timing comparisons, keep source revision, CMake flags and build type equal;
separate first dependency/helper setup from warmed configure/build times.
Record paths, commands and elapsed times in the handoff; do not claim a build-time
speedup from configure-only measurements.

## Stable scope

Keep JUCE + offline embedded ASCII UI. No Qt/Tauri/CEF switch now. Default product
workspace: 10 loops, 10 drones, 10 samplers; preserve expanded native capacity and
stable IDs. All new feature ports need shared GUI/CLI access. AGPL-3.0-only covers
project-owned code; third-party licenses and asset-permission checks remain.

## Measured storage comparison — 28 October 2026

One matched CMake comparison at source `f0c1264`, pinned JUCE 9.0.4, Release,
Standalone/LV2 enabled, CLAP/VST3 disabled and BUILD_TESTING=OFF:

| Configure phase | Windows-mounted `/mnt/d` | Native WSL `/home/jorge/projects` |
| --- | --- | --- |
| Fresh build-tree setup, including JUCE helper compilation | 288.21 s | 46.22 s |
| Subsequent warmed configure | 176.15 s | 1.87 s |

This run's warmed configure was about 94x faster. This is configure-only evidence,
not a repeated statistical study, full application build benchmark or runtime
performance claim. Keep configure calls out of unchanged incremental loops.
Commands and source/JUCE revisions are in the local ignored evidence file
`build/wsl-configure-benchmark.json`; both trees use `build/workflow-benchmark`.
The initial storage transfer also exposed a missing historical CMakeLists.txt Git
blob; `git fetch --refetch origin main` restored it and connectivity fsck passed.
That repair changed no working files or branch history. Reference caches required
explicit CRLF normalization detection; native exact-asset checks passed afterward.

The new native Linux Standalone-only build preset and LV2 target both built
successfully after setup (first app build 280.47s, LV2 12.39s). Windows
Standalone/VST3 builds passed too. Focused infrastructure checks passed 4/4 on
Windows and 3/3 in native WSL, including original asset identity. These are
workflow checks, not a new full DSP/DAW/device acceptance run. Dirty-mirror and
unrelated-destination probes both refused changes while preserving files/HEAD.

A subsequent native Standalone incremental no-op build took 0.75s (/usr/bin/time);
the Windows incremental build took 5.05s including its command startup. These
single runs are separate observations, not matched full-build benchmarks.
