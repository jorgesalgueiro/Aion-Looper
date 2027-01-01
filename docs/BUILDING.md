# Build and package

Current active targets: Windows Standalone and Linux Standalone. VST3, LV2 and
CLAP are deferred/opt-in (`-DAION_BUILD_VST3=ON`, `-DAION_BUILD_LV2=ON`,
`-DAION_BUILD_CLAP=ON` on their supported platforms). Use `windows-dev` / `linux-dev` build
presets for Standalone-only iteration. Linux builds belong in native WSL storage,
not `/mnt/d`; see [DEVELOPMENT_WORKFLOW.md](DEVELOPMENT_WORKFLOW.md) for safe
setup/sync, test tiers and exact commands. Historical CLAP instructions below
apply only when explicitly enabling that format. Package commands are release/
requested-package steps, not routine development commands.

Development CLI: start the current Standalone, then run
`python tools/aion.py instances` / `python tools/aion.py status` from the repository.
See [CLI.md](CLI.md) for commands, per-instance selection, limits and current
coverage. Current Standalone preview packages include this optional Python client;
historical packages without `tools/aion.py` are not CLI-enabled. No preview is
release-ready on that basis.

This is a foundation/preview. Only tests actually recorded in VALIDATION.md are
verified; commands for other systems are setup instructions, not validation claims.
CMake >=3.22, C++20 and Python >=3.8 are required. Dependencies are fetched at pinned
revisions. Offline overrides: `-DFETCHCONTENT_SOURCE_DIR_JUCE=/path/to/JUCE` and
`-DFETCHCONTENT_SOURCE_DIR_CLAP_JUCE_EXTENSIONS=/path/to/clap-juce-extensions`.
JUCE overrides must be the pinned commit, not an arbitrary installed version.

## Portable core

```sh
cmake --preset core
cmake --build --preset core
ctest --preset core
```

Tests cover bounded/concurrent SPSC, sample-deadline gain, smoothing, 64/128 block
invariance, nonfinite input and no C++ new/delete in core processing. They do not
certify all host/JUCE paths, hardware latency or full feature parity.

## Optimized CI and GitHub Actions

The `ci` preset is the Release variant used by both GitHub workflows:

```sh
cmake --preset ci -DAION_NODE_EXECUTABLE="$(command -v node)"
cmake --build --preset ci --parallel 2
ctest --preset ci --parallel 2
```

The explicit Node cache value matters because several committed JS-oracle tests
are registered before the in-file `find_program` call. The `core` workflow also
checks out the pinned independent Ascii-Looper reference and verifies its
manifest hashes; the `capture-audio` workflow builds only the capture probe and
does not repeat the full suite. Failure logs are uploaded as artifacts. See
[CI_AND_AUTOMATION.md](CI_AND_AUTOMATION.md) for the delegated audit workflow
and known retained failures. These commands do not certify a green CI run,
listening, device or release acceptance.

## Ubuntu/Linux

```sh
sudo apt-get update
sudo apt-get install -y build-essential cmake ninja-build git python3 pkg-config   libasound2-dev libjack-jackd2-dev libfreetype6-dev libfontconfig1-dev   libx11-dev libxcomposite-dev libxcursor-dev libxext-dev libxinerama-dev   libxrandr-dev libxrender-dev libgl1-mesa-dev libegl1-mesa-dev   libwebkit2gtk-4.1-dev libgtk-3-dev
cmake --preset linux
cmake --build --preset linux --parallel 2
ctest --preset linux
cmake --install build/linux --prefix dist/linux
cpack --config build/linux/CPackConfig.cmake -B dist -G ZIP
```

Default targets include `AionLooper_Standalone` and `aion_core_tests`.
For an explicitly relevant LV2 task, configure with
`cmake --preset linux -DAION_BUILD_LV2=ON`, then build `AionLooper_LV2`.
JUCE natively supplies LV2; do not use an old
fork of JUCE_LV2. The browser subprocess is embedded for plugin hosts. Default
JUCE Linux backends include ALSA/JACK when their development libraries are present;
this is not evidence of real JACK hardware validation.

## Windows x64

Install Visual Studio 2022 with Desktop development with C++, Windows SDK, CMake,
Python 3 and NuGet. In a developer PowerShell:

```powershell
# Locate the installed Build Tools and portable NuGet on this PC:
$vsRoot = & 'C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe' -latest -products '*' -property installationPath
$env:Path = "$PWD/.toolchain/bin;$vsRoot/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin;$env:Path"
nuget install Microsoft.Web.WebView2 -Version 1.0.3485.44 -OutputDirectory .deps/nuget
cmake --preset windows -DJUCE_WEBVIEW2_PACKAGE_LOCATION="$PWD/.deps/nuget"
cmake --build --preset windows --parallel 2
ctest --test-dir build/windows -C Release --output-on-failure
cmake --install build/windows --config Release --prefix dist/windows
cpack --config build/windows/CPackConfig.cmake -C Release -B dist -G ZIP
```

After a version bump, verify Windows file metadata matches CMake's project version:

```powershell
(Get-Item 'build/windows/AionLooper_artefacts/Release/Standalone/Aion-Looper.exe').VersionInfo | Select-Object FileVersion,ProductVersion
```

The WebView2 SDK version above is the version recommended by pinned JUCE's
FindWebView2.cmake. Users also require the Evergreen WebView2 Runtime. The CMake
option selects WebView2 explicitly, preventing legacy Internet Explorer fallback.
Windows ASIO is enabled by the `windows` CMake preset and can also be requested
explicitly with `-DAION_ENABLE_ASIO=ON`; the CMake option itself defaults to OFF.
JUCE 9 bundles the default ASIO headers; their licence still applies and the notice
is installed with packaged builds. For a repeatable Release package/verification
build, use an explicit clean configure and build (never reuse a cache from an older
ASIO=OFF tree):

```powershell
# Remove the old build tree first if it predates ASIO=ON (never edit CMakeCache by hand).
cmake --preset windows -DJUCE_WEBVIEW2_PACKAGE_LOCATION="$PWD/.deps/nuget" `
  -DAION_ENABLE_ASIO=ON
cmake --build --preset windows --config Release --parallel 2
# Verify the cache and generated Release project really compile ASIO under JUCE_ASIO=1.
Select-String build/windows/CMakeCache.txt -Pattern '^AION_ENABLE_ASIO:BOOL=ON$'
(Select-String build/windows/AionLooper.vcxproj -Pattern 'JUCE_ASIO=1').Count -gt 0
ctest --test-dir build/windows -C Release --output-on-failure
cmake --install build/windows --config Release --prefix dist/windows
cpack --config build/windows/CPackConfig.cmake -C Release -B dist -G ZIP
```

The Standalone CONFIG tab exposes audio driver/device, sample-rate and buffer
selection with native JUCE persistence; `AionNative.request({operation:"audioConfig",
action:"get"})` reports the compiled `asioEnabled` flag and the types/devices found on
the running machine. Physical ASIO hardware and unavailable-driver behavior must be
reported from that machine separately from compile/type enumeration tests.

To use separately obtained headers, add `-DAION_ASIO_SDK="D:/SDKs/ASIOSDK"`.
That root must contain `common/iasiodrv.h`; the build enables JUCE_ASIO_USE_EXTERNAL_SDK.
No external ASIO SDK is required for the default headers. The local toolchain setup
and installation results are recorded in SDKS.md and VALIDATION.md. Native Windows
build/hardware verification remains separate from SDK installation.

## macOS universal, AU and AUv3

Install Xcode/command-line tools, CMake and Python. Xcode is required for AUv3.

```sh
cmake --preset macos
cmake --build --preset macos --parallel 2
ctest --test-dir build/macos -C Release --output-on-failure
cmake --install build/macos --config Release --prefix dist/macos
cpack --config build/macos/CPackConfig.cmake -C Release -B dist -G ZIP
```

The future macOS preset selects Standalone + AU. VST3, CLAP and AUv3 are explicit
opt-ins, not current acceptance targets. Add
`-DAION_BUILD_LV2=ON` if a macOS LV2 target is wanted. Product signing, hardened
runtime settings and notarization must be configured with the owner's identities;
this source does not embed certificates or disable release security to fake signing.

## iOS device and simulator

Run on macOS with Xcode. iOS builds Standalone and AUv3, not desktop formats.

```sh
cmake --preset ios -DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM=YOUR_TEAM_ID
cmake --build --preset ios -- -allowProvisioningUpdates
# Separate simulator tree; never mix device and simulator caches:
cmake -S . -B build/ios-simulator -G Xcode -DCMAKE_SYSTEM_NAME=iOS   -DCMAKE_OSX_SYSROOT=iphonesimulator -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0   -DAION_BUILD_AUV3=ON -DCMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED=NO
cmake --build build/ios-simulator --config Debug --target AionLooper_Standalone AionLooper_AUv3
```

For signed distribution, archive the generated Xcode app scheme and export with
the owner's provisioning/export options, e.g. `xcodebuild -project
build/ios/AionLooper.xcodeproj -scheme AionLooper_Standalone -configuration Release
-destination 'generic/platform=iOS' -archivePath dist/Aion-Looper.xcarchive archive`.
The exact signing/export plist depends on the Apple account and distribution type.
AUv3 containing-app, microphone permission, interruption/background behavior and
mobile WebKit lifecycle require real device tests before distribution.

## Validation before a release

Load each artifact in REAPER/Ardour and representative AU/AUv3 hosts. Run pluginval,
CLAP validator and `auval`; add their pinned versions/results to CI before claiming
compliance. Verify clock seeks/wraps, state restore, MIDI disconnect/panic, editor
reopen, webview isolation, sanitizers and 64/128 maximum-load callback allocation/
CPU tests. Packaging is not signing, notarization, installation or feature parity.

## Native loop preview quick test (0.4.2)

Build Windows Standalone/VST3/CLAP with `-DAION_ENABLE_ASIO=ON`, then open the
Standalone executable. In Options select the interface/ASIO driver and buffer size.
Enable input with JUCE's Unmute Input control. The native input meter should respond.
Raise VOLUME in the original MASTER OUTPUT panel; MONITOR in INPUT MIXER is
optional and defaults off. The original loop cards use native DSP: RECORD,
FINISH, STOP and PLAY. Press `+` to toggle global overdub or `-` to toggle
substitute, then press a playing loop's main button; FINISH exits that capture
mode. Feedback defaults to 80% and double-click resets it. The original STOP ALL
and DEL ALL buttons act on the bank. `X` invokes DEL ALL with the same original
confirmation; cancelling preserves every loop. SOLO is exclusive and preserves
explicit mutes. RTRG (or `/`) resets Start to zero with sync OFF, or snaps it to
the current master sixteenth with STATIC/DYNAMIC sync. Playing replacements start
5ms after the tap; stopped loops start immediately without waiting for the grid.

Keys 1-0 address loops 1-10; Shift+1-0 address 11-20. A press starting on STOP/
STOP NOW cuts playback at 600ms and deletes audio only after four uninterrupted
seconds. Early release, blur, cancellation and STOP ALL cancel deletion; holding
RECORD/FINISH/CANCEL never deletes a take. Space stops all and `/` retriggers the
selected loop. Text editing and Ctrl/Alt/Meta protect ordinary shortcuts;
Ctrl/Cmd+Z and Ctrl/Cmd+Shift+Z provide Undo/Redo. The original `X` fallback also
requests confirmation on key repeat. Confirmed DEL ALL cancels held gestures and
older queued actions; cancelled confirmation sends no clear command. Auto-play
after Rec controls whether FINISH starts playback or leaves the take stopped.
If a loop key-up is missed, release the physical key and press it again after
more than ten seconds from its original press. The fresh press performs the
current loop action; OS repeat does not recover it or reset the recovery age.
Holding RECORD longer than ten seconds never automatically finishes/deletes it.
Internal Master BPM STATIC/DYNAMIC sync is implemented; host/MIDI clock is pending.

Use headphones/direct monitoring as appropriate for the physical setup. Session
recordings are temporary: DAW/project state currently stores parameters, not PCM.
Loop WAV export and loop/global Undo/Redo are implemented. Changing sample rate
clears session audio; changing buffer size at the same rate retains PCM but stops playback. These are preview
limits, not completed reference parity.

### Native WebView2 UI smoke test

With Node.js 22+ installed, start a dedicated test instance and use its temporary
loopback debugger port. This test keeps output muted, never records microphone
input, checks visible loop controls and exercises parameter validation/Stop All.
Close other preview test instances first.

```powershell
$env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS = '--remote-debugging-address=127.0.0.1 --remote-debugging-port=9234'
$preview = Start-Process 'build/windows/AionLooper_artefacts/Release/Standalone/Aion-Looper.exe' -WindowStyle Hidden -PassThru
Remove-Item Env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS
node tests/NativeUiSmoke.cjs
$preview.CloseMainWindow()
```

Screenshots are written under `build/`. Ordinary launches do not enable the debugger.

The Windows preview ZIP contains an EXE and plugin bundles, not an installer. It
requires the Microsoft Visual C++ 2015-2022 x64 Redistributable and Evergreen
WebView2 Runtime. The local MSVC build imports MSVCP140/VCRUNTIME140/140_1. SDKs,
development libraries and browser profiles are not included in the runtime ZIP.

### Native pan and speed (0.4.0)

Use the existing Pan and Speed sliders. Speed ranges from 0.25x to 2x in manual
mode. The 1/2 button (or H on the selected loop) toggles 1x to 0.5x and any other
rate back to 1x. The 1x button and double-clicking Speed reset to unity. Select a
loop by pressing its key or clicking inside its card. Rate changes preserve the
playback phase and ramp for 20 ms. Pan uses the reference equal-power 0-10 law.
The reference graph folds stereo to mono before its left/right pan gains; the
native output now does the same, including the center attenuation. This changes
the previous preview's stereo passthrough playback; captured PCM is still stereo.

Overdub/substitute require speed 1x after the ramp settles; speed changes during
recording or an active edit are rejected. The current fractional reader uses
linear interpolation and is not a high-quality antialiasing resampler. Browser
DSP waveform equivalence and listening/hardware validation remain pending.

### Capture finalization preview (0.4.2)

FINISH displays the existing SAVING label while a worker processes the take. New
capture/edit entry waits for that job. Existing audio continues unchanged during an
edit; its completed result replaces it at a callback block boundary. Stop prevents
late autoplay; clear discards the result. A failed take reports its failure and
keeps prior audio. This is asynchronous processing, not immediate sample-zero
FINISH playback. Session recordings remain temporary and are not project storage.

`ctest --test-dir build/windows -C Release --output-on-failure` runs the four
component suites. Run `node tests/AudioParityAudit.cjs
build/windows/Release/aion_reference_probe.exe` for the connected PCM gate; on Linux
use `build/core/aion_reference_probe`. Do not skip this gate because components pass.


The core CTest suite also runs frontend command-ordering tests and the connected
NORM comparison when Node is available. For detailed normalization PCM results:

```sh
node tests/NormalizationParity.cjs build/core/aion_reference_probe
```

On Windows use `build/windows/Release/aion_reference_probe.exe`. These tests
execute the unchanged reference DSP, not a reimplementation of the JS oracle.


The incremental core suite includes `js_native_reverse`, comparing original JS
source selection/PCM with native reverse playback. To inspect its scoped report:

```sh
node tests/ReverseParity.cjs build/core/aion_reference_probe
```

Use the existing standalone build for interactive checks during migration.
Routine feature changes do not require a version bump or new ZIP/plugin package.


The core CTest suite now includes `js_native_history`. To inspect its unchanged-JS
history and restored-PCM comparison directly:

```sh
node tests/HistoryParity.cjs build/core/aion_reference_probe
```

On Windows use `build/windows/Release/aion_reference_probe.exe`. Undo/Redo testing
uses the same existing standalone build; no new package/version is needed.

The core CTest suite includes `js_native_multiply`. Run its unchanged-JS
capture/append/doubling/history and committed PCM report directly with:

```sh
node tests/MultiplyParity.cjs build/core/aion_reference_probe
```

On Windows use `build/windows/Release/aion_reference_probe.exe`. Only the existing
Standalone target needs rebuilding for this migration increment; no ZIP, installer
or plugin-format package is required.

The main workflow gate is `js_native_sync`. It runs the unchanged JS recorder,
SyncManager helpers, extraction/DC/fade functions and effective-rate getter against
the native clock/capture path:

```sh
node tests/SyncParity.cjs build/core/aion_reference_probe
```

Use `build/windows/Release/aion_reference_probe.exe` on Windows. Rebuild only
`AionLooper_Standalone`, `aion_core_tests`, `aion_reference_probe`, and (when core
changes require relinking) `aion_dsp_probe`, then run CTest and AudioParityAudit.
The WebView2 smoke test uses the existing localhost port 9234 test setup. For
repeatable native input tests, an isolated `WEBVIEW2_USER_DATA_FOLDER` under
`build/` avoids sharing a test browser session; test-only
`--disable-background-timer-throttling --disable-renderer-backgrounding` flags and
CDP focus emulation model foreground input. The app stays muted and fixtures do
not capture a microphone. Close and wait for the test instance to exit. No SDK,
plugin-format build, installer, ZIP or version bump is needed for this increment.


### Hardware-free mouse acceptance (Windows)

Build the optional test host and the existing preview app, without packaging:

```powershell
& .toolchain/vs2022/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe --build build/windows --config Release --target aion_mouse_host AionLooper_Standalone --parallel 4
& tools/TestMouseWorkflow.ps1
```

The runner exercises both 64- and 128-sample blocks on localhost CDP port 9235.
It links the production processor/editor/IPC, supplies generated stereo PCM on a
separate processing thread, and checks actual committed-loop playback. It never
opens an audio device or uses snapshot fixtures. Its private WebView profiles
live under `build/`; existing WebView environment settings are restored and each
owned host is closed. A port already in use is an error. The optional target is
excluded from default builds and is never installed or packaged. This supplements
`NativeUiSmoke.cjs` (port 9234); it does not validate physical device routing,
OS audio scheduling, monitoring latency, or the Standalone wrapper's input gate.

Run `TestMouseWorkflow.ps1` and `NativeUiSmoke.cjs` serially. Concurrent native
GUI windows can lose OS pointer capture/focus even with CDP focus emulation;
a cancelled hold must not be mistaken for an uninterrupted hold. Headless CTest
and audio comparisons can run independently alongside either GUI suite.

The existing `tools/TestMouseWorkflow.ps1` gate now also clicks both original
Start nudge buttons against real captured PCM at 64/128 samples. The existing
`tools/TestCountInUi.ps1` runner additionally runs `tests/NudgeWebAudio.cjs` to
reproduce the tiny-clip negative-offset browser failure and verify playable
wrapped offsets, before the native bridge/empty-loop/invalid-direction smoke.
These use the incremental build and require no additional package or install.

`js_native_waveform` uses the existing `aion_start_probe` to compare immutable
worker peaks against unchanged JS generation. `native_frontend_commands` also
compares original canvas operations across window widths, states and DPR values.
`tools/TestMouseWorkflow.ps1` now checks actual captured-waveform pixels and cache
payload omission at 64/128 samples, saving `build/native-mouse-waveform.png`.
Continue using incremental targets; no extra package/install is required.

For live DYNAMIC input acceptance, incrementally build `aion_live_input_probe`
alongside Standalone and `aion_mouse_host`. The existing `tools/TestCountInUi.ps1`
runner also runs `tests/LiveInputWebAudio.cjs` (hardware-free OfflineAudioContext
mono/stereo downmix comparison). `tools/TestMouseWorkflow.ps1` checks native red
trace/yellow markers, next-take ownership and mid-take sync-off playhead at 64/128,
saving `build/native-live-input.png`. No additional package/install is needed.


Hold the existing **STUT** button on a playing loop to repeat its current short
fragment. Release anywhere to resume the full loop at the fragment's current
cursor. The fragment follows the current BPM when pressed; it is bounded by half
the clip and its end, with a 10ms requested minimum. Blur, pointer cancellation,
editor reload/close, STOP ALL and deletion release STUT. Starting a replacement
source also clears its temporary region. This does not edit the recording.

The focused source gate is `js_native_stutter`. `tools/TestCountInUi.ps1` also runs
`tests/StutterWebAudio.cjs` against the unchanged JS methods in actual WebAudio.
`tools/TestMouseWorkflow.ps1` checks real production PCM and pointer ownership at
64/128 samples; run GUI/CDP scripts with local-process/localhost access and one
GUI suite at a time. Rebuild existing targets; no package/version bump is needed.

### Export a recorded loop

Click the existing loop waveform, then choose the WAV destination. This exports
stored stereo PCM16 at the capture sample rate, like the original web interface;
playback volume/pan/reverse/speed/Start/STUT are not baked in. Empty waveforms do
nothing. Canceling preserves audio/history. Closing or reloading the editor cancels
an unchosen destination. A selected background write completes.

No new installer is needed: incrementally rebuild the existing Standalone. The
focused gate is `ctest --test-dir build/windows-core -C Release --output-on-failure
-R "core_realtime_contract|js_native_wav_export"`; Ubuntu uses `build/core`.
`tools/TestMouseWorkflow.ps1` runs retained main workflows and export mouse/file
checks at 64/128; `-ExportOnly` runs just export checks. The fixture substitutes a
deterministic picker and writes test WAVs under `build/windows/Release/wav-export-64`
and `wav-export-128`; it opens no audio device. `aion_mouse_host --native-picker`
instead exercises the real JUCE picker with synthetic audio. Do not package the
test host. Run `AudioParityAudit.cjs` and `TestCountInUi.ps1` as usual.

The test picker completes only after a `<filename>.choose` marker in its export
directory. The supplied scripts manage this; no timed picker assumptions are
needed. Count-in diagnostics use `pcm-evidence.json`, `pcm-reset` and `pcm-stop`
in the same directory, recording actual callback PCM/state without a device.
Launching `aion_mouse_host` without arguments also selects the real picker and
localhost CDP port 9235. `node tests/NativePickerProbe.cjs prepare` records synthetic
PCM and opens it; `export`, `status` and `cancel` support subsequent checks. This
debug port/configuration belongs only to the excluded test host, not release apps.

### Merge loops

Use the existing MERGE dropdown on the destination loop, select a source and
press GO. An empty destination receives an independent, stopped copy. An existing
destination keeps its length and mixes the source circularly into stored audio;
Undo/Redo restores the previous/merged take. Accept the original confirmation to
clear the source, or decline to keep it. Stale confirmations cannot delete a new
source recording; STOP ALL cancels pending source-clear notices.
Merge is available when capture/finalization is idle, using the same single-worker
ownership restriction as native normalization. Wait for a take to finish before
merging it.

Incrementally build the existing Standalone and `aion_mouse_host` targets. Run
`ctest --test-dir build/windows-core -C Release --output-on-failure -R
"core_realtime_contract|js_native_merge|native_frontend_commands"` (Ubuntu uses
`build/core`). `tools/TestMouseWorkflow.ps1 -MergeOnly` runs focused native mouse,
confirmation and saved-PCM checks at 64/128; the default runner retains main
performance and WAV export gates as well. Test WAVs remain under the existing
build directories. No installer, ZIP or test-host installation is needed.

### MIDI looper testing

Enable MIDI in the original mapping panel. In Standalone select the desired
native input port; in a plugin route MIDI from the host. Click a loop's MIDI
field and send a Note, CC or Program Change to learn it. Right-click clears it;
Escape cancels learning; SAVE MAPPINGS persists native settings (a DAW saves
plugin state). Learning consumes the message without performing its action.
Defaults are notes 36-45 for loops 1-10, 46 OD, 47 SUB and 48 SUS. Loops 11-20
can be learned. PC 0 is valid. Program Changes act once per message; CC acts on
a positive edge and must return to zero before another action. Neither is a
held-delete gesture. Notes retain 600ms cut and four-second uninterrupted
STOP-origin deletion. The existing EN/ES/PT manual panels include these rules.

Incrementally build AionLooper_Standalone, aion_mouse_host and the excluded
`aion_midi_processor_tests` in the existing Windows tree. Run:

```powershell
ctest --test-dir build/windows-core -C Release --output-on-failure
build/windows/Release/aion_midi_processor_tests.exe
powershell -NoProfile -ExecutionPolicy Bypass -File tools/TestMouseWorkflow.ps1 -MidiOnly
```

The default mouse runner also retains main/export/merge checks at both 64/128.
Ubuntu core uses `ctest --test-dir build/core --output-on-failure` under WSL;
ASan/UBSan uses build/core-asan with ASAN_OPTIONS=detect_leaks=1. GUI suites run
sequentially. Synthetic MIDI file injection exists only in the excluded test
host; release builds have no MIDI injection RPC. The optional real-device helper
`node tests/MidiHardwareProbe.cjs status` observes an explicitly debug-launched
Standalone on localhost 9236 and never synthesizes physical MIDI. No package or
version bump is needed. Continuous expression/parameter learn, synth MIDI,
clock I/O and gamepad remain separate increments.

Foot-controller burst handling: repeated identical PC messages within 20ms count
as one tap. Separate taps at/after 20ms remain valid. This prevents the tested
controller's three packets per pedal press from stopping and restarting a loop.
With sync enabled, STOPPING waits for the grid boundary, then stays STOPPED.

### MIDI expression: loop volume and pan

Right-click an existing loop volume or pan slider, then move an expression pedal,
knob or fader that sends MIDI CC. Only the learn event is consumed, including CC zero. Following movement controls
the slider immediately, even before its mapping acknowledgement reaches the UI.
Volume follows the original 0..2 range. Pan follows the original integer 0..10
steps. Repeated positive CC values are continuous, unlike button CC mappings.
Shift+right-click clears that slider's binding; Escape or 10 seconds cancels learn.
SAVE MAPPINGS stores these with the original Note/CC/PC assignments. Older saved
pedal mappings load unchanged. MIDI clock, synth and other continuous targets
remain separate work.

Use the same existing Standalone, aion_mouse_host and aion_midi_processor_tests
build targets. js_native_midi now also compares the unchanged CC handler and
original volume/pan setters. core_realtime_contract compares exact stereo PCM
against scheduled native slider controls at 64/128. TestMouseWorkflow.ps1 -MidiOnly
covers real slider right-click/clear, CC zero/repeats/pan steps, duplicate mapping
rejection, ten-second timeout, Escape and reload. The default runner retains all
main/export/merge tests. No new package or version bump is needed.

### Minimal Windows test distribution

After the existing Release Standalone passes its gates, run
`powershell -NoProfile -ExecutionPolicy Bypass -File tools/PackageStandalone.ps1`.
For an explicitly labelled development alpha, append `-Alpha`; the archive name
and TEST-BUILD manifest then identify the alpha channel. This does not enable
unfinished effects or imply release acceptance.
It packages the already-built Standalone, optional Python CLI, test instructions,
current scope, project/dependency notices and an exact Git source snapshot into
one commit-labelled ZIP under `dist/`. Commit tracked changes first. No installer,
plugin-format rebuild, SDK cache or version bump is required. Extract it and run
`Standalone/Aion-Looper.exe`; Evergreen WebView2 Runtime is required. The manifest
records the executable SHA256 and source commit. The helper does not build or
prove binary freshness: build the committed Standalone before packaging and
verify its packaged hash. Original-asset permissions and physical audio/driver
validation remain separate release gates.

### IPC reload regression

`native_bridge_lifecycle` exercises old-document completions with reused numeric
IDs, current-token success/error, queue/deadline recovery and pagehide cleanup.
`tools/TestMouseWorkflow.ps1 -MidiOnly` also tests actual WebView2 reload delivery
against the production native processor at 64/128. After that focused run, use
`tools/TestMouseWorkflow.ps1 -SkipMidi` for main/WAV/merge acceptance without
repeating MIDI; the default runner still runs every workflow. These are existing
local test targets and do not require a new package.


### Numeric keypad regression

`tools/TestMouseWorkflow.ps1` includes actual CDP keypad record/finish/play/stop
checks at both 64 and 128 samples. Numeric keypad 1..0 selects loops 1..10 even
with Shift. Main-row Shift+digits retains the existing upper-bank behavior.
NumLock-off navigation (Insert, End, arrows, Home, PageUp/PageDown and Clear)
issues no loop commands. Releasing a numeric press after NumLock/Shift changes
must cancel its old cut/delete timers and preserve playback after four seconds.
These synthetic browser events exercise the production processor/editor with
real captured PCM; physical keyboard/OS/layout checks remain separate acceptance.


### Windows VST3 host-interface validation (opt-in)

The built VST3 can be loaded and tested by pinned Tracktion pluginval 1.0.4.
This uses the public VST3 interface, including editor opening/automation,
parameter/state/thread tests and audio processing. It supplements direct native
processor tests; it does not replace the original-JS/PCM or physical/DAW gates.
Run from the repository root after the Windows setup above:

```powershell
cmake --build --preset windows --target AionLooper_VST3 --parallel 2
powershell -NoLogo -NoProfile -ExecutionPolicy Bypass -File tools/TestVst3Pluginval.ps1 -DownloadTool
```

DownloadTool is explicit and optional. It downloads the official fixed release
only when its local archive is missing, verifies pinned archive/executable
SHA256 values and unpacks into ignored .toolchain/pluginval/1.0.4. It does not
install plugins or tools globally, package the app, or change audio/MIDI settings.
Omit DownloadTool for subsequent offline runs. Alternate copies of the same
pinned executable can be passed with ValidatorPath. Default strictness is 9,
seed 1337, rates 44100/48000/96000 and blocks 64/128/256/512/1024, with GUI tests
retained. Every run saves vendor logs plus result.json under build/pluginval;
the report fingerprints the executable, VST3 binary, harness and source checkout,
checks exact test completion and matrix coverage, and rejects a changed binary.
Inherited validator options are sanitized for the child and restored afterwards.
The wrapper waits for pluginval's exit; a bare GUI executable invocation in
PowerShell must not be mistaken for completed validation.

To register the same check in this native CMake build:

```powershell
$pluginvalPath = (Resolve-Path '.toolchain/pluginval/1.0.4/pluginval.exe').Path
cmake -S . -B build/windows "-DAION_PLUGINVAL_EXECUTABLE:FILEPATH=$pluginvalPath"
ctest --test-dir build/windows -C Release -R '^vst3_pluginval$' --no-tests=error --output-on-failure
```

The serial test has a 300-second CTest timeout and keeps pluginval's 30-second
no-progress watchdog. Default/portable builds never require the tool or download
it. Clear AION_PLUGINVAL_EXECUTABLE to disable this optional CTest entry.

Scope limits: the official release's CMake source omits ExtremeTests.cpp, so its
allocation test is not executed even at level 9. result.json reports this as
allocationTestExecuted=false. The external Steinberg validator is also absent
and explicitly reported as unexecuted. Preserve the separate instrumented native
allocation tests; this is not full RT allocation certification, recorded-loop
project validation, physical controller/driver testing, a REAPER/Ardour session,
or validation of CLAP/LV2/AU/AUv3 or another operating system.


## Optional Windows CLAP validation

Use the existing build; no package, plugin installation or physical device is
needed. From the repository root in PowerShell, after building the CLAP target:

```powershell
# One-time project-local download: official 0.4.1 Windows asset and SHA256 checks.
./tools/TestClapValidator.ps1 -DownloadTool
# Subsequent direct runs are offline:
./tools/TestClapValidator.ps1

$cmake = './.toolchain/vs2022/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
$ctest = './.toolchain/vs2022/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/ctest.exe'
$validator = (Resolve-Path '.toolchain/clap-validator/0.4.1/clap-validator.exe').Path
& $cmake -S . -B build/windows "-DAION_CLAP_VALIDATOR_EXECUTABLE:FILEPATH=$validator"
& $cmake --build build/windows --config Release --target AionLooper_CLAP --parallel 2
& $ctest --test-dir build/windows -C Release -R '^clap_validator$' --no-tests=error --output-on-failure
```

The gate is opt-in and serial. Ordinary portable/default builds do not require or
download a validator. Run it after any processor/state/CLAP-wrapper changes. All
44 pinned tests must appear exactly once for this module/ID; unapproved failures,
warnings or skipped supported tests fail the gate. TOML configuration in the run
directory or ancestors is refused to prevent silent filtering. Logs and
result.json under build/clap-validator retain source/tool/harness/binary hashes,
arguments, statuses, skips and warnings; the binary must stay unchanged.

Current Windows result: 33 pass, 10 skips (Unix dynamic linking, float64 audio,
CLAP-native wildcard notes, preset discovery and optional port-layout extensions),
and one retained state-invalid-random warning. JUCE's setStateInformation returns
void, so the wrapper cannot report rejected random bytes; direct processor tests
verify rejection without state mutation/host notification. This gate does not
test the GUI or prove zero allocation, actual DAW/device operation, other OSes,
complete project persistence or full Ascii-Looper parity.


## Original input-wheel behavior

Scrolling over a slider or number field without Shift leaves its value unchanged
and removes focus, matching Ascii-Looper. Holding Shift lets the browser handle
that wheel gesture normally; it does not add a custom adjustment mode. Text
fields and other targets retain ordinary scrolling/focus behavior. Native audio
parameters are still changed through the existing IPC controls.

The portable native_frontend_commands test compares the unchanged original
listener across 630 cases, including capture/passive flags and blur receiver.
TestMouseWorkflow.ps1 additionally sends trusted browser wheel events to MASTER,
loop Volume, BPM and a loop name, at 64 and 128 samples, then runs the existing
mouse/audio/export/merge/MIDI workflows. The host uses synthetic PCM and opens no
physical audio device. Browser cancellation uses explicit passive:false as in
[the wheel-event documentation](https://developer.mozilla.org/en-US/docs/Web/API/Element/wheel_event).


## Optional Linux production-processor and CLAP gates

These supplement the portable core suite with the actual JUCE processor and ELF
CLAP wrapper. No plugin installation/package or physical audio device is needed.
The processor executable uses JUCE GUI initialization; the recorded run uses the
existing WSLg DISPLAY. It does not open an editor/browser window.
The recorded native Linux checks use the existing Debug tree, not a Release
latency benchmark. From the repository root in Ubuntu:

```sh
cmake -S . -B build/linux -DCMAKE_BUILD_TYPE=Debug \
  -DFETCHCONTENT_SOURCE_DIR_JUCE="$PWD/.deps/JUCE" \
  -DFETCHCONTENT_SOURCE_DIR_CLAP_JUCE_EXTENSIONS="$PWD/.deps/clap-juce-extensions" \
  -DAION_TEST_NATIVE_PROCESSOR=ON
cmake --build build/linux --parallel 2 --target \
  AionLooper_Standalone AionLooper_CLAP AionLooper_LV2 \
  aion_midi_processor_tests
# Explicit one-time local validator setup + complete validation:
python3 tools/TestLinuxClap.py --download-tool
# Register the optional format gate now that the executable exists:
cmake -S . -B build/linux \
  -DAION_LINUX_CLAP_VALIDATOR_EXECUTABLE="$PWD/.toolchain/clap-validator/0.4.1-linux/clap-validator"
ctest --test-dir build/linux -R '^(native_midi_processor|linux_clap_validator)$' \
  --no-tests=error --output-on-failure
# Subsequent direct validator runs need no network:
python3 tools/TestLinuxClap.py
```

AION_TEST_NATIVE_PROCESSOR also exposes the same optional CTest on Windows;
explicitly build aion_midi_processor_tests first. Both native tests are serial,
opt-in and excluded from default builds. Portable/core tests still need no JUCE
validator. The Linux CLAP gate pins the official Ubuntu x86_64 tool/archive,
requires all 44 tests exactly once, requires Unix RTLD_NOW to execute, rejects
ancestor TOML filters and records hashes/statuses/limits under build/linux-clap-validator.
Its timeout terminates only its own validator process group. Unsupported optional
extensions and the existing JUCE void state-load warning remain explicit; GUI,
arbitrary malloc/allocation, real DAW/device operation and full project recall
are outside this vendor test's coverage.


Host-routed/synthetic processors do not subscribe to OS MIDI device changes.
Only an actual Standalone holder requests that watcher. This allows native
processor/host tests without an ALSA sequencer device while retaining Standalone
hotplug cancellation. midiDevices.deviceWatchRequested is routing diagnostics,
not proof that a physical controller or OS notification was tested.

## Optional Linux LV2 host and stereo audio validation

The existing JUCE LV2 bundle has two complementary acceptance checks: official
pluginval 1.0.4 editor/host tests and a public LV2 ABI nonzero stereo probe. They
use the built Debug bundle without installing a plugin or creating a package.
From Ubuntu at the repository root, after building AionLooper_LV2:

```sh
# Download the pinned official Linux pluginval tool:
python3 tools/TestLinuxLv2.py --download-tool
cmake -S . -B build/linux \
  -DAION_LINUX_LV2_PLUGINVAL_EXECUTABLE="$PWD/.toolchain/pluginval/1.0.4-linux/pluginval"
ctest --test-dir build/linux -R '^linux_lv2_(pluginval|audio)$' \
  --no-tests=error --output-on-failure
# Direct runs; --plugin can select another build tree:
python3 tools/TestLinuxLv2.py
python3 tests/Lv2AudioProbe.py \
  --plugin build/linux/AionLooper_artefacts/Debug/LV2/Aion-Looper.lv2
```

TestLinuxLv2.py reuses the pinned runner in TestLinuxVst3.py, retaining level 9,
seed 1337, all required completion markers, editor tests and the 15 rate/buffer
combinations. The existing VST3 entry point and defaults remain compatible.
LV2 reports are separate under build/linux-lv2-pluginval. They record the format,
entry-point/shared-harness hashes and before/after hashes of libAion-Looper.so,
manifest.ttl, dsp.ttl and ui.ttl. Missing metadata or a wrong-format bundle fails
before host execution. No DISPLAY fails instead of silently skipping GUI tests.
Both formats sanitize only the child pluginval environment and retain the same
owned-process timeout, assertion/leak checks and coverage limits.

Lv2AudioProbe.py loads the actual LV2 descriptor with ctypes and public LV2
core/URID/options/atom/patch structures. It checks descriptor URI and port metadata,
provides required host features and connects distinct stereo input/output buffers.
It sends patch:Set masterGain/inputMonitor values through the LV2 sequence port,
checks default mute, unity/half gain, monitor off, master zero and unmute recovery.
At 44100/48000/96000 Hz and 64/128 samples it compares settled stereo PCM after the
existing 20ms gain ramp, requires finite overwritten output and nonzero samples,
and verifies zero reported latency. It hashes the module/metadata before and
after the run and emits JSON evidence. The 90-second serial CTest rejects JUCE
assertion/leak output. Python host buffers/URI mapping are not allocation profiling.

These are public-wrapper checks, not physical audio/MIDI, full HTML interaction,
recorded-loop/project DAW workflows or Release CPU/latency certification. The
vendor binary still omits allocation tests. Expected blocked-legacy-script CSP
and WSLg libEGL warnings remain documented above; no browser policy was loosened.
The official LV2 [Atom layouts](https://github.com/lv2/lv2/blob/main/include/lv2/atom/atom.h)
and the pinned JUCE LV2 wrapper/SDK are the ABI references used by the probe.


## Original double-click loop slider resets

Double-click Speed to return to 1.0x or Feedback to return to 80%, including while
the range has keyboard focus. Focus stays on the control, as in the original JS.
The native input adapter now explicitly moves the focused thumb; the existing
handler still sends the normal native parameter command. No extra synthetic
input/change event, blur, style change or audio-thread work is introduced.

native_frontend_commands compares the unchanged original reset/setter methods
across 560 cases covering all 20 tracks, both reset types, initial values and
sync on/off. tools/TestMouseWorkflow.ps1 uses trusted double clicks on the actual
focused controls at 64/128 samples, verifies DOM/native reset values and retains
playing state, committed clip identity/length/history and nonzero audio. The
remaining mouse/export/merge/MIDI workflows run afterward. No package is needed.
Event ordering was checked against the [browser dblclick documentation](https://developer.mozilla.org/en-US/docs/Web/API/Element/dblclick_event).

## Real Windows REAPER and Ubuntu Ardour sessions

Run these checks against existing binaries; no install, ZIP or version bump is
needed. REAPER uses a new resource directory and process for each format, removes
the test master hardware outputs, and closes only that process. It never copies
your configuration/license or modifies your existing project. From the repo:

```powershell
python tools/TestReaper.py
# Optional installed host location / one-format diagnostic:
python tools/TestReaper.py --reaper 'C:/Program Files/REAPER (x64)/reaper.exe' --format CLAP
```

The Windows probe requires the existing Release VST3 and CLAP in build/windows.
It observes the exact module path in the owned REAPER process and hashes it before
and after. At 48kHz it renders default mute, unity, half gain, monitor off, master
zero, recovery and project reopen. Every target render is compared sample by
sample after the first 100ms, with finite/nonzero checks and a tolerance derived
from the WAV format. Track-state restore is checked after deliberately mutating
both parameters. With the audio device closed while stopped, the script processes
queued changes through renders before state reads, mutation checks and restore
checks. RPP files and all intermediate renders are retained for diagnosis. This
is offline processing, not 64/128 hardware callback or real-time latency evidence.
See the official [REAPER API](https://www.reaper.fm/sdk/reascript/reascripthelp.html).

From Ubuntu, with the existing Debug LV2 bundle and a working WSLg/display:

```sh
# One-time test-host dependency, if not already installed:
sudo apt-get install --no-install-recommends ardour
python3 tools/TestArdour.py
```

This runs Ardour's own ardour8-lua session engine, documented in its
[Lua scripting manual](https://manual.ardour.org/lua-scripting/). Each 64/128 run
uses an isolated HOME/XDG profile, a stereo bus and the Dummy sine backend at
48kHz. It loads the actual local LV2, discovers all twelve APVTS controls through
Ardour's property-automation API, tests native mute/unity/half gain/off/recovery
and saves/reopens the session. MIDI meter channels precede audio channels; the
probe derives the offset from the actual meter configuration. Stereo peak gain
ratios are checked independently of host control state. This is not a PCM or GTK
editor-interaction oracle. Lua errors can return exit code zero, so explicit PASS
and error/assertion/leak rejection remain mandatory. Metadata/module hashes must
stay unchanged. Ardour 8.4 does not load CLAP; its Linux acceptance path is LV2,
with CLAP validator coverage kept separately.

Evidence is retained under build/reaper-daw and build/ardour-daw in unique run
folders (JSON, logs, synthetic audio and disposable sessions). Neither test proves
recorded-loop project storage, MIDI clock, host-follow scheduling, arbitrary
callback malloc freedom, physical ASIO/JACK/CoreAudio or Apple acceptance.

## Requested deployment format selection

The existing CMake options already support the requested matrix. Explicitly select
these options when configuring deployment trees; optional extra wrappers in older
cache/default configurations do not establish additional release support:

```sh
cmake --preset windows -DAION_BUILD_STANDALONE=ON -DAION_BUILD_VST3=ON -DAION_BUILD_CLAP=ON
cmake --preset linux -DAION_BUILD_STANDALONE=ON -DAION_BUILD_VST3=OFF -DAION_BUILD_CLAP=ON -DAION_BUILD_LV2=ON
cmake --preset macos -DAION_BUILD_STANDALONE=ON -DAION_BUILD_AU=ON -DAION_BUILD_VST3=OFF -DAION_BUILD_CLAP=OFF -DAION_BUILD_AUV3=OFF
cmake --preset ios -DAION_BUILD_STANDALONE=ON -DAION_BUILD_AUV3=ON
```

Use each platform's own toolchain and the build commands above. The Apple commands
are instructions for a Mac, not validation performed on this Windows/Ubuntu PC.
Only package after the selected feature's acceptance passes and a test package is
needed; the current increment adds validation tools and creates no package.

## Original synchronized Speed control

In STATIC/DYNAMIC sync, native Speed edits now use the original UIManager setter:
values below 0.38 select 0.25x, below 0.75 select 0.5x, below 1.5 select 1x,
and the rest select 2x. The focused thumb snaps as it does in the original JS.
OFF keeps free speed and the original focused-thumb behavior. The existing half/
reset actions share this routing; setting a range value creates no extra native
command. No original asset, DSP algorithm or host-sync authority changes.

native_frontend_commands executes the unchanged original setLoopSpeed across
1,560 mode/focus/track/boundary cases. tools/TestMouseWorkflow.ps1 uses trusted
ArrowRight input on focused original ranges at both 64/128, checking both native
rate and visible position while preserving clip state, identity, history and
nonzero recorded audio. This supplements the existing DSP/effective-rate and
connected PCM gates; it does not certify browser resampling or driver latency.
The browser [range value semantics](https://developer.mozilla.org/en-US/docs/Web/HTML/Reference/Elements/input/range)
were checked while keeping the original snap thresholds unchanged.

The retained SyncParity.cjs native/reference matrix now includes 0.25x as well as
0.5x/1x/2x: 144 effective-rate comparisons across manual, STATIC and DYNAMIC
settings, alongside its unchanged capture/extraction PCM cases. Run it directly
with the existing aion_reference_probe or through js_native_sync.


The loop status display regression is part of `native_frontend_commands` and
`tools/TestMouseWorkflow.ps1`. The source oracle executes unchanged
`UIManager.updateLoopDisplays` with canvas drawing absent, comparing state
symbols/text and mute/duration formatting across 20 loops. The production-editor
mouse workflow checks pending STOP `[.]` while recorded audio continues, then
stopped `[S]` after a second STOP, preserving PCM length and undo history at
64/128. Rebuild the existing app/mouse host after changing embedded adapters;
no installer, ZIP or version bump is needed for this display repair.


Global performance-status parity is also included in `native_frontend_commands`
and `tests/MidiWorkflow.cjs` through `tools/TestMouseWorkflow.ps1` at 64/128.
The reference updater checks header precedence and independent capture colours;
the actual native test toggles global OD off during an ongoing overdub and checks
original computed background, recording label and preserved audio/history.
Native WebView2 tests need Windows desktop access. A CDP/browser startup timeout
is a test failure; preserve its log and close only the owned test host before a
retry. Do not interpret it as hardware or feature acceptance.


The LIVE PERFORMANCE loop section is covered by `native_frontend_commands` and
`tools/TestMouseWorkflow.ps1` at 64/128. The gate uses trusted pointer/keyboard
input against the production processor/editor: LIVE header record/finish/play/
stop, shared reverse/name state, unported-effect isolation, tab changes without
audio commands, and nonzero committed audio/clip/history preservation. Reference
oracles compare original card markup and updater/panel states independently.
Screenshots are retained as `build/native-live-loops-64.png` and `-128.png`.
The live master mixer, drone/sampler engines and other effects are still pending.
Use the existing app/test targets; this restoration needs no installer or ZIP.


LIVE loop mixer control checks use the same incremental build and
`tools/TestMouseWorkflow.ps1` at 64/128. They cover the original twenty volume/M/S
strips, focused gain zero/max, exact silent mute/solo exclusion and nonzero
recovery, shared main-view values, clip/history preservation and stable fader
identity across tab entry. `native_frontend_commands` retains 1,200 complete
original-renderer comparisons and 48 production strip-wheel cases checked against
the original inline handler. Existing non-Shift input wheel protection remains.
Screenshots: `build/native-live-mixer-64.png` and `-128.png`. This controls increment
does not complete RMS/held-peak meters or master/input/drone/sampler mixing.
Rebuild existing targets; no package or version bump is needed.


LIVE loop volume MIDI Learn is included in `tools/TestMouseWorkflow.ps1 -MidiOnly`
at 64/128. The normal full run includes the same MIDI gate. Right-click either
the main loop volume or its original LIVE fader to learn; Shift+right-click clears
the shared binding, Escape or ten seconds cancels. Save Mappings and editor reload
retain the same binding, without adding a native target or changing state schema.
The targeted test injects raw MidiBuffer packets through the synthetic host, never
the user's hardware MIDI input. Existing packages remain their named source
snapshot; rebuild the normal app/test targets to check this increment. No package
or version bump is required for this adapter fix.


Direct loop-action MIDI Learn uses the existing `tools/TestMouseWorkflow.ps1
-MidiOnly` gate at 64/128. Right-click a loop's main RECORD/PLAY/STOP/etc. button
to learn its existing Note/CC/Program Change mapping; Shift+right-click clears it.
The original MIDI mapping field is the same binding and still supports its usual
focus/blur and right-click-clear gestures. Escape or editor reload cancels direct
learning. Only the twenty primary loop action buttons are enabled in this step;
other action/effect buttons remain separate migration work. The new test covers
actual stop/play audio, same-target field handoff, consume-on-learn, CC rearming,
PC burst debounce, held-right-click isolation, save/reload/clear and clip/history
preservation. Rebuild existing targets; no new package/version bump is needed.


### LIVE loop-header MIDI Learn

In LIVE, right-click a loop header (including its name/number area) and send a
Note, CC or Program Change. It shares the primary loop button's existing MIDI
mapping. Shift+right-click clears that same binding; Escape cancels learning.
Save Mappings retains it across editor reloads. The yellow learning outline is
shared by the header, main button and original mapping field. FX controls and
card backgrounds are excluded, and disabled primary actions cannot start learning
from LIVE. This extends the requested native MIDI configuration without changing
the original visual layout. Run `tools/TestMouseWorkflow.ps1 -MidiOnly` for the
64/128 synthetic pointer/MIDI/audio gate; it does not verify physical hardware.


### Main header/state MIDI Learn

Right-click the main loop header, its number or state text to learn Note/CC/
Program Change. It uses the same binding as the primary button and LIVE header;
Shift+right-click clears, Escape cancels and Save Mappings retains accepted
assignments. All four aliases share the yellow learning outline. Names, waveforms
and other nested controls retain their own behavior and cannot start this header
learn action. Disabled primary actions also disable header learning. The actual
64/128 pointer/MIDI/audio gate remains `tools/TestMouseWorkflow.ps1 -MidiOnly`.


### MIDI panic and fresh-note recovery

STOP ALL / MIDI Stop cancels old Note gestures; the next NoteOn works immediately
without waiting for an old NoteOff. This also reclaims a full 64-Note press pool.
Active uncancelled repeats still debounce and CC buttons still need zero before
their next positive edge. The fix adds no controls, mapping changes or packages.
Run the portable `core_realtime_contract` / `js_native_midi` tests, the production
`native_midi_processor` gate and `tools/TestMouseWorkflow.ps1 -MidiOnly` at 64/128.
The core gate compares exact stored stereo WAV and covers seven cancellation
sources; only Stop/stopAll have an unchanged-JS transport oracle. ASan/UBSan core
and MIDI checks use the existing build/core-asan with leak detection enabled.

### Independent MUTE MIDI Learn

Right-click a loop's original MUTE/UNM button or its LIVE M button, then send a
Note, positive CC, or Program Change. The first packet learns without toggling;
the next press toggles latched mute. Release does not restore mute, and holding
this independent control does not cut/delete the loop. Both button locations
show the same binding. Escape cancels learning; Shift+right-click clears it.
Use Save Mappings to persist the assignment. Avoid duplicate input assignments.

Version 3 mapping state reads older version 1/2 mappings with new MUTE slots
unassigned. Mapping persistence does not implement recorded-loop/project saving.
The core CTest suites, native processor gate and TestMouseWorkflow.ps1 -MidiOnly
cover synthetic input at 64/128; -SkipMidi retains mouse/keyboard/export checks.
Physical MUTE pedal and recorded-loop DAW MIDI workflows need separate checks.
This increment rebuilds existing development binaries without a package or
version bump.

### Actual REAPER MIDI recording and MUTE gate

Use the existing development binaries; no installer or ZIP is needed:

```powershell
python tools/TestReaper.py --format CLAP --midi
python tools/TestReaper.py --format VST3 --midi
```

Both commands pass the current scoped gate after the per-channel VST3 bridge
repair. The original failing VST3 PC0 result remains in VALIDATION.md as regression
evidence. Each gate remains strict: Lua's terminal PASS only confirms renders;
Python independently validates PCM, phase and saved assignments. The default command without --midi retains
the older monitor-only scope. The both-format --midi command still stops at its first
failure; use separate commands to inspect format-specific evidence.

The MIDI gate records fresh loops from synthetic stereo via Note36 or channel-specific PC127, finishes them,
then tests assigned Note/CC/PC MUTE, duplicate pulses, releases and recovery. It
compares returned phase samples and center pan and reopens a project to exercise
the saved assignment/item by recording fresh audio. This is assignment persistence,
not saved-loop persistence or editor Learn/hardware testing. Only the disposable
instance's state is configured, using documented vst_chunk/clap_chunk APIs.
MIDI renders require verified 1x offline speed to allow worker finalization;
full-speed offline and real driver 64/128 acceptance are not certified.

Portable fixture positive/rejection checks run on Windows or Ubuntu:

```powershell
ctest --test-dir build/windows-core -C Release -R reaper_midi_fixture --output-on-failure
```

```sh
ctest --test-dir build/core -R reaper_midi_fixture --output-on-failure
```

The fixture rejects malformed/ambiguous state, silent failed playback, monitor
leakage, changed loop phase/pan and lost recalled assignments. REAPER's public
[ReaScript API](https://www.reaper.fm/sdk/reascript/reascripthelp.html) documents
the chunk, MIDI_Get/SetAllEvts and configuration APIs used. The config change uses
persist=0 within the owned isolated profile, never the user's project/preferences.

### Building and checking the VST3 program bridge

The Windows native CMake build generates the patched wrapper from the pinned JUCE
source. No additional SDK or modified dependency checkout is required. The app's
UI and preset/mapping schema are unchanged; VST3 gains sixteen hidden routing
parameters and per-channel command lists required by the host protocol.

```powershell
cmake --build build/windows --config Release --target AionLooper_VST3 aion_midi_processor_tests aion_vst3_program_tests --parallel 2
ctest --test-dir build/windows -C Release -R "vst3_program_routing|vst3_wrapper_generation|native_midi_processor" --output-on-failure
python tools/TestReaper.py --midi
```

```sh
cmake --build build/linux --target aion_midi_processor_tests aion_vst3_program_tests -j2
ctest --test-dir build/linux -R 'vst3_program_routing|vst3_wrapper_generation|native_midi_processor' --output-on-failure
```

Core-only builds also include vst3_program_routing without JUCE/SDK dependencies.
Linux retains the portable protocol/processor regressions above, without a VST3
plugin target. The real Windows host gate adds all sixteen channel-specific PC0/PC127 routes and rejects
wrong-channel and unmapped-program actions. It now checks 20 MIDI renders per
format plus the original seven monitor renders. REAPER VST3's observed PC capture
period is 7168 frames versus nominal 7200; its PC event timing remains a host
acceptance limitation, distinct from preserving supplied sample offsets. The
phase oracle measures one exact period before mute and compares recovery at the
same phase; it rejects ambiguity and keeps the original fixed Note timing and
CLAP 7200-frame checks. Use the existing rebuilt binaries; no package is required.


## Offline recording finalization regression

Keep the default paced test and run the distinct full-speed test after building
the existing Windows VST3/CLAP targets:

```powershell
python tools/TestReaper.py --midi --format both
python tools/TestReaper.py --midi --full-speed --format both
```

The latter requires --midi, explicitly sets project projrenderlimit=0 and keeps
all seven monitor/recall renders and twenty MIDI PCM/phase cases per format.
The default still verifies 1x pacing and at least 0.9 seconds per one-second
MIDI render. Full-speed is a host mode/configuration contract; system load and
render-dialog overhead need not make total test wall time shorter than audio.
Both commands use their own disposable REAPER profile, hardware outputs removed,
module identity/hashes and owned-process timeout. They do not test an existing
user session or physical MIDI device.

```sh
cmake --build build/core --target aion_offline_tests -j2
ctest --test-dir build/core --output-on-failure -R '^offline_finalization$'
```

For the Windows Visual Studio core tree use build/windows-core, --config Release
and ctest -C Release. The test checks exact entire-render PCM across 1/64/128
samples, mono/stereo, simultaneous handoffs, edits/history and worker ownership.
It does not replace the retained live/reference, sanitizer and production
processor gates. No installer or package is required for this repair.


Keyboard RTRG repeat acceptance uses `node tests/FrontendTests.cjs` (the complete
unchanged keyboard dispatcher is the oracle) and `tools/TestMouseWorkflow.ps1`
against the rebuilt synthetic processor/editor host at 64/128. Require trusted
browser repeat flags, one native command per repeat, nonzero Start reset, actual
playing/stopped PCM and immutable clip/history. Keep old wheel, gesture, MIDI,
export and merge gates. The test injects trusted CDP input, not a physical OS
keyboard; other browser engines/layouts and DAW shortcut focus remain separate.
No package is needed for this frontend-only parity repair.


Keyboard Multiply repeat acceptance uses `node tests/FrontendTests.cjs`, the
retained `js_native_multiply` CTest oracle, and the complete production editor
workflow through `tools/TestMouseWorkflow.ps1 -Blocks 64` then `-Blocks 128`.
Do not run two input workflows concurrently. The added test uses trusted CDP
Backslash repeat flags, real interactive capture/worker completion and public WAV
export. It verifies unchanged prefix PCM, nonzero appended input, exact stopped
doubling and Undo/Redo bytes. Its `.choose` marker belongs only to the isolated
test-host destination picker; physical OS-dialog/keyboard/DAW-focus acceptance is
separate. Rebuild the existing Windows host/app/plugin targets; no package is
needed for this JS-only routing repair.


Export lifecycle regression (existing synthetic Windows host, no hardware):
`tools/TestMouseWorkflow.ps1 -Blocks 64,128 -ExportOnly`.
The fixture pauses the actual production controller with CDP before its startup
callback, holds cleanup IPC and releases it after a new NORM picker is ready.
It requires zero startup cleanup packets, preserved picker identity and a saved
normalized WAV, plus all existing cancel/reload/overwrite/DEL cases. Native
audio/worker processing continues; the picker substitute selects destinations
only. Use the full command without -ExportOnly for retained transport/MIDI gates.


Portable meter-component gates (no SDK/plugin rebuild required):
Windows: cmake --build build/windows-core --config Release --target aion_meter_probe aion_core_tests
then ctest --test-dir build/windows-core -C Release --output-on-failure -R "^(core_realtime_contract|js_native_meter)$".
Ubuntu: cmake --build build/core --target aion_meter_probe aion_core_tests
then ctest --test-dir build/core --output-on-failure -R "^(core_realtime_contract|js_native_meter)$".
The JS gate executes unchanged AudioEngine.readMeter over supplied Float32
windows; this is not native analyser/device/HTML integration acceptance.


Raw meter-window gates (24 October 2026): build aion_meter_window_probe and
aion_core_tests in build/windows-core (Release) or build/core (Ubuntu), then run
ctest --test-dir <build-directory> --output-on-failure -R
"^(core_realtime_contract|js_native_meter_window|js_native_meter)$"
(add -C Release for Windows). Rebuild aion_mouse_host in build/windows before
running `tools/TestMeterWindowUi.ps1`. It uses an owned synthetic host and a
dedicated WebView2 profile/CDP port 9235; it rejects an occupied port/test host,
restores environment variables and closes only its owned process. No physical
audio device is opened. The actual browser OfflineAudioContext compares raw
2048-sample analyser windows; it does not certify audible timing or UI metering.
Retain full `tools/TestMouseWorkflow.ps1 -Blocks 64,128`, native_midi_processor,
the REAPER full-speed MIDI/render harness and `python3 tools/TestArdour.py` on
Linux with an available display (the current machine uses WSLg DISPLAY=:0).
No Xvfb wrapper is needed on this machine. No package/version bump for this
incomplete visible-meter integration.


Raw meter transfer regression (25 October 2026): MeterTransferTests.cpp is part
of aion_core_tests. Build that target and the retained aion_meter_window_probe /
aion_meter_probe in build/windows-core (Release) or build/core, then run CTest
with -R "^(core_realtime_contract|js_native_meter_window|js_native_meter)$".
Use -C Release for Windows. For the full portable suite, rebuild all core-build
targets and run CTest without -R. No SDK download, GUI launch or package is
required to test this on-request Engine telemetry API. Ubuntu core-asan runs
the same three gates with ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 and
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1. Rebuild the SDK target
aion_midi_processor_tests and run CTest -R "^native_midi_processor$" for native
processor integration. Runnable apps/plugins were not rebuilt for this API-only
increment; no visible meters have been enabled.


Source-stamp checks (25 October 2026): MeterSourceTests.cpp joins aion_core_tests;
original_meter_source_lifecycle executes unchanged Loop/AudioGraph methods and
the exact main.js loop-meter input block with audio-node/timer IO stubs. Run
`node tests/MeterSourceReference.cjs` directly, or rebuild all portable targets
and run the full CTest suite (now 25 gates). Focused core checks use
-R "^(core_realtime_contract|original_meter_source_lifecycle|js_native_meter_window|js_native_meter)$"
with -C Release on Windows. Run the same four gates under core-asan, and rebuild
aion_midi_processor_tests in each SDK tree for native processor integration.
No app/plugin package or GUI launch is needed for this internal metadata step.

Meter graph composition checks (25 October 2026) add aion_meter_graph_probe and
the js_native_meter_graph CTest gate. Minimal Windows commands from the repo:

```powershell
& .toolchain/vs2022/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe --build build/windows-core --config Release --target aion_core_tests aion_meter_graph_probe aion_meter_probe aion_meter_window_probe
& .toolchain/vs2022/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/ctest.exe --test-dir build/windows-core -C Release --output-on-failure -R '^(core_realtime_contract|original_meter_source_lifecycle|js_native_meter_graph|js_native_meter_window|js_native_meter)$'
```

Ubuntu uses the same targets in build/core (omit --config Release and -C
Release). Rebuild all portable targets before the complete CTest suite, now 26
gates. For sanitizer coverage build those targets in build/core-asan and run the
same five gates with ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 and
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1. Strict header/probe compilation:

```sh
g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -Isource -fsyntax-only tests/MeterGraphProbe.cpp tests/MeterGraphTests.cpp
node tests/MeterGraphParity.cjs build/core/aion_meter_graph_probe
```

This header is isolated from production Engine/processor/UI callers. Existing
SDK binaries are hash-checked rather than rebuilt; no package is needed.

Audible-clock checks (25 October 2026) add aion_playback_clock_probe and the
js_native_playback_clock CTest gate. Rebuild the portable core targets, then run
CTest normally for all 27 gates. Minimal focused commands on Ubuntu:

```sh
cmake --build build/core --parallel 2 --target aion_core_tests aion_playback_clock_probe aion_meter_graph_probe aion_meter_window_probe aion_meter_probe
ctest --test-dir build/core --output-on-failure -R '^(core_realtime_contract|js_native_playback_clock|js_native_meter_graph|original_meter_source_lifecycle|js_native_meter_window|js_native_meter)$'
g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -Isource -fsyntax-only tests/PlaybackClockProbe.cpp tests/PlaybackClockTests.cpp
node tests/PlaybackClockParity.cjs build/core/aion_playback_clock_probe
```

Windows uses the bundled cmake.exe/ctest.exe shown above, build/windows-core,
--config Release for builds and -C Release for CTest. The same six focused gates
run in build/core-asan with the existing ASAN_OPTIONS/UBSAN_OPTIONS. No SDK,
app/plugin rebuild or package is needed: production callers remain unchanged.

Raw callback-clock checks (25 October 2026): CallbackClockTests.cpp is included
in aion_core_tests; the portable suite still has 27 CTest gates. Rebuild the
portable targets and run CTest normally. The existing six focused meter/clock
gates above also run under core-asan. After strengthening the concurrent tuple
checks, the final aion_core_tests executables were rebuilt/rerun directly on
Windows, Ubuntu and ASan/UBSan; no reference fixture or tolerance was relaxed.

The production processor now captures the optional JUCE callback time, so also
build only aion_midi_processor_tests in each SDK tree and run its native gate:

```powershell
& .toolchain/vs2022/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe --build build/windows --config Release --target aion_midi_processor_tests
& .toolchain/vs2022/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/ctest.exe --test-dir build/windows -C Release --output-on-failure -R '^native_midi_processor$'
```

```sh
cmake --build build/linux --parallel 2 --target aion_midi_processor_tests
ctest --test-dir build/linux --output-on-failure -R '^native_midi_processor$'
```

Use the existing configured SDK trees, with AION_TEST_NATIVE_PROCESSOR=ON.
WSLg supplies DISPLAY=:0 in this environment; no additional Xvfb package is
required. Standalone/plugin/test-host runnable targets are not rebuilt for this
internal clock step; no package, SDK download or new GUI/DAW run is required.

Prepared output-latency checks (25 October 2026) add OutputLatencyTests.cpp to
aion_core_tests; portable CTest remains 27 gates. Rebuild all portable targets
and run CTest normally. The same six focused clock/meter gates run under
core-asan. Strict standalone syntax checks require no JUCE SDK:

```sh
g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -Isource -fsyntax-only tests/OutputLatencyTests.cpp tests/MeterTransferTests.cpp
```

Rebuild only aion_midi_processor_tests in build/windows (Release) and build/linux,
then run the native_midi_processor gate using the commands above. Its controlled
device/prepare-time reader tests missing/error/zero/rate-change reports, cached
processing and exact saved-state preservation. No physical device, new runnable
Standalone/plugin build or package is required for these regression checks.

Callback-edge alignment checks (25 October 2026): CallbackAudibleTimeTests.cpp
joins the existing core_realtime_contract executable, keeping 27 portable gates.
Run the normal Windows/Ubuntu portable build and CTest commands and the same six
focused ASan/UBSan gates above. Strict compilation of the new model requires
only the portable compiler:

```sh
g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -Isource -fsyntax-only tests/CallbackAudibleTimeTests.cpp
```

The pure model has no Engine/processor/GUI caller. Existing runnable SDK and
processor-test binaries are hash-checked, rather than rebuilt for this step.
Do not package or interpret controlled timing acceptance as live device/DAW
acceptance; native output-delivery correlation and visible meter wiring remain.

Processor-entry clock checks (25 October 2026): rebuild the existing portable
targets and run all 27 gates on Windows/Ubuntu, plus the same six focused
ASan/UBSan clock/meter gates. Rebuild only aion_midi_processor_tests in the
Windows Release and Linux SDK build trees, then run native_midi_processor as
above. Its controlled noexcept clock reader checks warm-up/read counts and
invalid/reset behavior; its default reader is bracketed by the real JUCE
counter. No device controller or package is required for these checks.

```sh
g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -Isource -fsyntax-only tests/CallbackClockTests.cpp tests/MeterTransferTests.cpp
```

Runnable Standalone/plugin/test-host targets remain unchanged for this raw
observation increment; do not claim live output timing from processor-entry
capture alone. Output-delivery correlation and graph/renderer binding remain.

Standalone dispatch checks (26 October 2026): portable CTest now has 28 gates,
including standalone_clock_generation, which uses LF/CRLF fixtures and requires
no JUCE checkout. DeviceCallbackScopeTests.cpp joins core_realtime_contract.
Run the normal portable Windows/Ubuntu commands and add
standalone_clock_generation to the six focused ASan/UBSan gates above (seven).
Strict scope/packet compilation:

```sh
g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -Isource -fsyntax-only tests/DeviceCallbackScopeTests.cpp tests/MeterTransferTests.cpp
```

Compile the generated real wrapper and processor without packaging:

```sh
cmake --build build/windows --config Release --target aion_midi_processor_tests AionLooper_Standalone
ctest --test-dir build/windows -C Release --output-on-failure -R "^(native_midi_processor|standalone_clock_sdk_generation)$"
cmake --build build/linux --target aion_midi_processor_tests AionLooper_Standalone -j2
ctest --test-dir build/linux --output-on-failure -R "^(native_midi_processor|standalone_clock_sdk_generation)$"
```

The SDK-generation gate compares the generated files against the actual pinned
JUCE sources. StandaloneClock.cmake generates build-local files, leaving .deps
unchanged. All project holder includes must use plugin/StandaloneHolder.h;
including the original holder directly would create inconsistent definitions.
No package or new plugin-format build is needed. Compiling these targets and
controlled scopes does not establish physical driver/GUI/DAW timing acceptance.

After a scope/lifecycle-only correction, rebuild aion_core_tests in the three
portable build trees and rerun core_realtime_contract and
standalone_clock_generation. Keep the initial full-run logs and the native
failure-before-fix log, then rebuild/retest both native targets using the commands
above. Do not repeat unaffected JS/PCM gates unless their source or behavior
changes. The final manifest distinguishes initial full acceptance from these
changed-gate rechecks.

Split-buffer model and native splitter checks (26 October 2026): use the existing
portable core_realtime_contract and standalone_clock_generation gates, and the
same native_midi_processor/standalone_clock_sdk_generation commands above.
Rebuilding aion_midi_processor_tests now compiles DeviceSplitTests.cpp and a
build-local test header extracted from the pinned JUCE device manager. No extra
package, dependency, device, Standalone/plugin rebuild or installation is needed.
The generated test header retains the exact splitter body and license, uses a
separate namespace and never replaces SDK code. Existing generator gates check
LF/CRLF, missing/duplicate anchors and byte-for-byte source correspondence.
Run the portable core gate under the existing ASan/UBSan configuration too.
These controlled tests cannot establish physical output or host timing parity.

Enclosing IO capture (26 October 2026) uses the same core/native/Standalone
commands above. DeviceDelivery.cmake generates aion_audio_devices.cpp/mm and
aion_AudioDeviceManager.cpp beside the holder hook. Only that module source gets
the SDK-relative include path. The native test also compiles the instrumented
splitter in a separate namespace and retains the original splitter control.
standalone_clock_generation checks portable LF/CRLF/drift fixtures;
standalone_clock_sdk_generation checks the actual pinned SDK, exact reversibility
and generated module/test copies. Keep the SDK checkout unchanged and compile
both the processor test and Standalone so the real module and holder are checked.
No plugin-format package, installation, version bump or SDK update is required.
The mm forwarding source is generated/reversed by tests; Apple compilation still
requires an Apple toolchain and has not been established on this Windows host.

The native suite also connects the linked production AudioDeviceManager to a
registered synthetic device type, retaining the original/instrumented splitter
controls. Its steady allocation check follows JUCE's existing scratch-buffer
warm-up. The stock manager always constructs a MIDI observer; on Linux this
additional fixture requires /dev/snd/seq. Without it, the fixture explicitly
reports unavailable and the other processor/splitter gates still run. Do not
silence assertions or treat that capability skip as Linux manager acceptance.
Run the same native command on a Linux host with the sequencer to close that gap.

The current Ubuntu/WSL host now provides a real ALSA sequencer; the same native
gate runs all 18 linked-manager blocks. A stock kernel with SND_SEQUENCER disabled
cannot gain this device from alsa-utils alone. See docs/VALIDATION.md for the
matching Microsoft kernel setup and runtime evidence; do not force-load modules
built against another kernel. ALSA virtual ports do not establish USB/controller
access.

The captured-device audible adapter adds cases to the existing aion_core_tests
and aion_midi_processor_tests targets, so use the same core, native SDK and
ASan/UBSan commands above. No new target, application package or Standalone
rebuild is needed for this header/test-only adapter increment. Keep unchanged-JS
clock/meter comparisons and the PCM audit. Device continuity, xrun recovery and
graph/renderer integration remain pending.

The owned message playback reader changes Processor.h/cpp: build the existing
aion_midi_processor_tests and AionLooper_Standalone targets on each host and run
the same native SDK/processor gates. The fixture checks native-counter brackets,
unavailable/stop/reprepare, old cached views, release during a wall read and fresh
recovery, at 64/128, without opening physical audio. Recheck the existing meter,
clock, frontend/bridge reference gates and PCM audit; no package or dependency
installation is needed. This is not a new xrun detector or visible-meter gate.

Generation-bound graph requests use the same existing portable/native targets.
Rebuild all portable probes/tests after Engine.h/MeterTransfer.h changes; run
the full core CTest suites on Windows and Ubuntu, the six focused core/meter/
clock gates under ASan/UBSan, and the existing PCM audit. Rebuild the native
processor test and Standalone wrappers, then rerun their two SDK/processor gates.
No new CMake target, runtime dependency, plugin-format package or installation
is required. The new atomic request word requires always-lock-free uint64_t
atomics and deliberately has no locking fallback. Graph ticket/receipt tests
use controlled explicit graph notifications and supplied clock results; they do
not establish real native graph-start window initialisation or physical timing.

### Graph-window reset verification (26 October 2026)

This internal meter increment adds no package or dependency. Use the existing
`build/windows-core` and `build/core` configurations for the full CTest suites;
`core_realtime_contract` includes the sample-17 reset/zero-prefix/wrap/paired-PCM
cases. Keep `js_native_meter_graph`, `original_meter_source_lifecycle`,
`js_native_meter_window` and `js_native_meter` unchanged. ASan/UBSan uses the
existing `build/core-asan` configuration and those gates plus
`js_native_playback_clock`. Rebuild only `aion_midi_processor_tests` and
`AionLooper_Standalone` in the existing native build trees; run
`native_midi_processor` and `standalone_clock_sdk_generation`. Other-format
binaries are deliberately unchanged and are not validated as this revision.

Evidence is collected as `build/graph-reset-{ctest-windows,ctest-linux,ctest-asan,
native-ctest-windows,native-ctest-linux}.txt`, `build/graph-reset-audio.json` and
`build/graph-reset-evidence.json`. The manifest writer
`build/WriteGraphResetEvidence.py` rejects missing/failed gates and verifies
source/binary/log hashes and preservation of the separate logo edit. Visible
meters, physical-device/DAW acceptance and platform packaging remain deferred.

After the narrow panic-cancellation correction, final focused logs are
build/graph-reset-final-ctest-{windows,linux}.txt; full-run provenance is in
build/graph-reset-full-source-sha256.json. Keep each build tree's CTest calls
sequential. The final focused expression is:
`^(core_realtime_contract|js_native_playback_clock|js_native_meter_graph|original_meter_source_lifecycle|js_native_meter_window|js_native_meter)$`.

### Lifecycle owner regression gates (26 October 2026)

The existing aion_core_tests and aion_meter_graph_probe targets contain the new
owner/scheduler fixtures; no additional executable/package or dependency is
needed. js_native_meter_graph runs its existing 14-field comparison and a second
377-row seven-field lifecycle-owner comparison against unchanged JS. Keep the
same six core/meter/clock focused gates and the full portable CTest suite.
Engine scheduling changed, so rebuild the existing native processor/Standalone
targets and run their two gates; retain ASan/UBSan and AudioParityAudit.cjs.
Never overlap CTest calls in one build tree or edit compiling sources mid-build.

Evidence uses build/lifecycle-owner-{ctest-windows,ctest-linux,ctest-asan}.txt,
build/lifecycle-owner-full-ctest-{windows,linux}.txt,
build/lifecycle-owner-native-ctest-{windows,linux}.txt,
build/lifecycle-owner-audio.json, build/lifecycle-owner-assets.txt and
build/lifecycle-owner-evidence.json. The retained pre-fix failure is
build/lifecycle-owner-future-before.txt. These are validation artifacts, not new
release packages. Other-format binaries are deliberately not rebuilt or validated
as this revision. No version bump, package, UI activation or push is included.

### Raw-window receipt regression increment (26 October 2026)

Use the existing portable and native build trees and test commands above; no new
package or dependency is needed. The core realtime test now covers the actual
LoopBank reset/clear publisher and bounded generation-loss stream. It is included
in `core_realtime_contract`; the existing meter graph/window/clock JS tests remain
required. Rebuild `aion_midi_processor_tests` and `AionLooper_Standalone` after this
LoopBank layout change, then run `native_midi_processor` and
`standalone_clock_sdk_generation`. This does not enable the visible meter or
constitute REAPER, Ardour, physical hardware or Apple acceptance.

### Current window identity checks (26 October 2026)

The normal-DEL freshness fix changes inline core headers and construction-time
MeterGraphEvents storage. Rebuild the portable targets and the existing native
`aion_midi_processor_tests` / `AionLooper_Standalone` targets on each test host.
Use the full portable CTest suite, the six realtime/clock/meter sanitizer gates,
and native processor/Standalone SDK-generation checks. Keep the existing PCM and
asset audits. This requires no new dependency, package or version bump.
