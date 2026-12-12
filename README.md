# Aion-Looper

**Build a performance, one loop at a time.**

Aion-Looper is becoming a live looping instrument for Windows and Linux, with a
default workspace of **10 loop tracks, 10 drone tracks and 10 sampler tracks**,
hands-on controls, and a distinctive ASCII interface.
Record a phrase, layer another, reshape the arrangement, and turn a small idea
into a whole piece — from a guitar or voice to a keyboard or an ambient texture.

It brings the character of Jorge Salgueiro's **Ascii-Looper** into a native
C++ audio engine and a **Standalone app**. The direction is a self-contained
musical workspace: play and capture instruments, mix inputs, shape loops with
effects, and take separate tracks or a complete performance into **REAPER**.
Mouse, keyboard, MIDI controller and command-line workflows share the native
engine. Hosting third-party plugins inside Aion is planned; delivering Aion
itself as a DAW plugin is no longer the product goal.

> **Current status: native development preview, version 0.4.3 plus ongoing source
> updates.** The core looper is playable; the complete workstation is still being
> ported. Older downloadable builds may lack features described here. For the
> current implementation, build from source. Native **`.aionp` projects save
> recorded loop audio, names and supported settings**. Save important sessions;
> third-party plugin hosting, the input mixer/router and REAPER project export
> described below are **planned features**, not claims about the current preview.

## The direction: inputs, plugins and REAPER

- **An input mixer and router.** Each input will have its own FX chain and access
  to global presets. Route input audio to the master and to loop capture, with
  clear monitoring and recording controls. Preset recall scope and the final
  mixer/router layout are still being designed.
- **Instruments as inputs.** Hosted VST instruments will produce audio on
  INPUT-VST tracks. An armed loop captures the resulting sound. Without an
  armed loop, instrument audio still belongs to the INPUT-VST and master
  performance recordings. The exact recording start/stop workflow remains a
  design decision; this does not imply unlimited always-on disk recording.
- **VST and LV2 hosting.** A Plugins tab will provide access to instruments and
  effects inside Aion. CLAP hosting is out of scope. The tab layout, plugin
  editor presentation and legacy VST2 compatibility are not yet settled.
- **User-named plugin references.** Preserve the familiar native effect-chain
  approach and add library references chosen by the user, such as **`C1`** for
  a compressor. A chain could combine native effects and hosted references:
  **`Q → C1 → D`**. Existing built-in IDs and project compatibility remain intact;
  instance sharing and detailed library behavior still need design.
- **Two REAPER export modes.** Export individual loops/tracks or a complete
  performance as a **REAPER project (`.rpp`) with its audio media**. Track names
  and timing must survive the handoff. Dry/wet rendering, effect tails and
  master-reference handling are still being designed. Exporting aligned WAVs
  alone is not the complete project-export goal.

The ASCII interface and useful looping workflows remain central. Ascii-Looper
is a reference and starting sketch, not a ceiling: musical sound quality,
accurate timing, responsiveness and reliable sessions take priority over matching
its internal implementation or reproducing its limitations. The hosting backend
and export contract can be designed before the Plugins tab layout is finalized.

## What you can play today

- **Stereo live looping.** Record, play, stop, overdub, replace with SUB, mute,
  solo and shape each loop with volume, pan and feedback.
- **Play freely or follow a grid.** OFF, STATIC and DYNAMIC recording modes,
  internal master BPM, bars and meter, a metronome, and independent visual and
  audible count-in.
- **Reshape a phrase while performing.** Reverse on the next play/retrigger,
  change speed, shift or quantize the start, retrigger, and hold STUT to repeat
  a fragment before returning to the full loop.
- **Build and recover arrangements.** MULT extends or doubles loops; MERGE
  combines them. Normalize a quiet take, or use per-loop and global Undo/Redo
  for supported audio edits.
- **See and keep your takes.** Recorded-loop waveforms, a DYNAMIC recording
  trace, editable loop names, and WAV export of each loop's stored audio.
- **Save and reopen native projects.** `.aionp` archives retain recorded audio,
  names and supported session settings. Open into an empty session or explicitly
  confirm replacement of an idle stopped session. Shared GUI/CLI commands also
  support project names and reopening the last project. Native autosave recovery
  is available in current source with explicit recovery rather than startup
  auto-loading; see [the CLI guide](docs/CLI.md) for scope and commands.
- **Perform with MIDI.** Note, CC and Program Change looper actions, MIDI Learn
  on supported loop controls, CC volume/pan control, and saved MIDI mappings.
- **Shape each loop with eQ.** Ten native EQ bands, the original presets and
  sliders, plus draggable curve points and bandwidth handles. Settings are shared
  with the CLI and saved in native state. Right-click an EQ slider to learn a MIDI
  CC; the controller follows the selected loop's EQ tab.
- **Control each loop's dynamics with C.** The native compressor keeps the original
  seven controls, eleven presets and curve display. Adjust it from the UI, CLI or
  learned MIDI CCs, with settings saved in native state.
- **Add warmth, crunch or fuzz.** T / Distortion, O / Overdrive and F / Fuzz have
  separate native models, antialiasing, smoothed controls and the original presets.
  Arrange them in your own FX order, blend dry/wet, and control them from the
  original panels, MIDI Learn or CLI. See [the drive guide](docs/DRIVE.md).
- **Create space with Delay.** D has its original controls and presets, plus
  Feedback or exact 1–10 repeats. Use the panel or CLI, arrange D anywhere in
  the FX chain, and retain its settings in native state. This is a development
  preview. Right-click its six sliders to learn MIDI CCs for the selected loop;
  physical-controller and listening acceptance remain pending.
- **Choose your reverb space.** B / Reverb combines Convolution and Machine plate
  modes in one panel. Keep separate settings and presets for each, switch engines,
  shape the plate with dry-aware Unmask, and learn MIDI CCs on its six controls.
  The UI and CLI share the same engine; native sessions retain both banks.
  See [the reverb guide](docs/REVERB.md) for tested scope and remaining limits.
- **Control the running app from a terminal.** The development CLI shares the
  Standalone's session, devices and native command layer.

The ASCII character, loop cards and useful controls remain the foundation.
Controls whose engines have not been ported stay disabled. Drone voices,
sampler/tracker/sequencing engines, remaining effects and import/export paths,
third-party plugin hosting, the input mixer/router and REAPER project export
are still ahead. Live DAW integration is not a current product goal.
See the [feature-by-feature parity checklist](docs/PARITY.md) for exact coverage.

## Choose how to run it

| Platform | Delivery | Validation / availability |
| --- | --- | --- |
| Windows x64 | Standalone | Development preview builds; scoped native GUI/CLI tests |
| Linux x64 | Standalone | Development preview builds; native regressions and source-build instructions |
| macOS | Future Standalone | Platform acceptance pending |
| iOS | Future | Device acceptance and final delivery scope pending |

[Validation notes](docs/VALIDATION.md) describe the checks actually run. Current
delivery targets Windows and Linux Standalone. Hosting VST/LV2 plugins inside
Aion is a future capability, separate from the retained legacy DAW wrappers.
Historical wrapper code, IDs and validation evidence remain available for
explicit developer tasks; they are not the current delivery roadmap.

### Your first loop: Windows or Linux

1. Launch **Aion-Looper Standalone**. For Linux, source-build instructions are below.
   Windows currently needs the **WebView2 Evergreen Runtime** (a separate embedded
   runtime, not the Edge browser);
   Linux needs the GTK/WebKit runtime libraries installed with the build dependencies.
2. Open the window's **Options** and select your audio input/output device and
   buffer size. Enable **Unmute Input** in the Standalone. Start with a buffer
   your device handles reliably; 64/128 samples are development targets, not a
   guarantee of total latency.
3. Raise **MASTER VOLUME** gradually: output starts muted and input monitoring
   starts off. Choose **OFF** sync for a simple free-length first recording.
4. Press a loop's main button to record, then **FINISH** to end the take. Use
   **PLAY** if Auto-play after Rec is off. Layer with OD/SUB or record another slot.
5. Click the recorded waveform to export the stored loop to WAV. This exports
   the recorded audio, rather than a rendered mix of playback controls/effects.

The default number keys **1–0** address the ten default loop tracks.
**Space / STOP ALL** stops performance and cancels queued starts. On a
playing loop's main STOP button or assigned number key, a **600 ms hold cuts
playback while keeping audio**; a continuous **4-second hold deletes the loop
and its history**. **DEL** deletes directly.

Same-rate audio-device reinitialization retains recorded audio but stops loops;
changing the sample rate clears recorded audio. Export important takes first.
The in-app manuals explain the original controls and workflows.

### Take your session to REAPER (planned)

The planned DAW workflow is **perform in Aion, then export into REAPER**.
Individual-loop/track export and complete-performance export will create a
REAPER project and its separate audio files, with coherent timing and names.
Live DAW hosting, transport integration and transferring editable third-party
plugin instances into REAPER are not promised by this audio-project export.

Today, use native `.aionp` projects to retain sessions and individual WAV export
for stored loop audio. The `.rpp` export and multitrack performance-recording
workflow are not implemented yet. Legacy wrapper build instructions and
historical host evidence remain in the [build guide](docs/BUILDING.md) and
[validation notes](docs/VALIDATION.md).

### Use it from the command line

Start a freshly built Standalone, then run these commands from the repository
with Python 3.8+ (`python3` on Linux):

```sh
python tools/aion.py instances
python tools/aion.py status
python tools/aion.py parameter masterGain 0.5
python tools/aion.py loop record 1
python tools/aion.py loop finish 1
python tools/aion.py loop stopImmediate 1
python tools/aion.py rename 1 "First idea"
```

The default loop tracks are numbered **1–10**. The development engine also retains
additional internal slots for compatibility; see the CLI guide for command limits.
With several Standalone instances open,
select one with `--instance INSTANCE_ID`. This client controls the already
running app on the same computer and OS user; it does not control DAW plugin
instances. It is a development tool, currently distributed as source.

The goal is CLI access alongside every newly ported feature. Current commands,
MIDI Learn examples, JSON requests and result/timeout behavior are documented in
the [CLI guide](docs/CLI.md).

## Build from source on Linux

You need **Git, CMake 3.22+, a C++20 compiler and Python 3.8+**. Dependencies are
downloaded at pinned revisions on the first configure. Node.js is optional for
additional frontend/reference tests. Run the following commands from a terminal:

```sh
git clone https://github.com/jorgesalgueiro/Aion-Looper.git
cd Aion-Looper
```

### Ubuntu / Debian-based Linux

These package names match the Ubuntu build setup; other distributions may use
different names. Ninja is the generator used by the Linux preset.

```sh
sudo apt-get update
sudo apt-get install -y build-essential cmake ninja-build git python3 pkg-config \
  libasound2-dev libjack-jackd2-dev libfreetype6-dev libfontconfig1-dev \
  libx11-dev libxcomposite-dev libxcursor-dev libxext-dev libxinerama-dev \
  libxrandr-dev libxrender-dev libgl1-mesa-dev libegl1-mesa-dev \
  libwebkit2gtk-4.1-dev libgtk-3-dev
cmake --preset linux
cmake --build --preset linux --parallel 2
ctest --preset linux
./build/linux/AionLooper_artefacts/Release/Standalone/Aion-Looper
```

This builds Standalone. Legacy wrapper targets remain optional developer code,
not the active delivery goal. ALSA/JACK
development libraries enable the corresponding JUCE backends; physical device
and low-latency performance still need testing with your own setup.

Additional development commands, core tests and dependency overrides are in the
[build guide](docs/BUILDING.md). Packages follow feature acceptance; development
builds are not release-ready products.

## Under the hood

| Layer | Technology and purpose |
| --- | --- |
| Audio and plugin framework | **C++20 + JUCE 9.0.4**, with CMake presets and pinned dependency revisions |
| Interface | Original **HTML/CSS/JavaScript ASCII presentation**, embedded as offline assets in `juce::WebBrowserComponent`; WebView2 on Windows and WebKit on Linux |
| Native integration | Validated JS/C++ commands and state synchronization; `AudioProcessorValueTreeState` for host parameters and state |
| Audio engine | Preallocated capture storage, bounded queues, sample-based scheduling, smoothing, and worker-side audio edits/finalization |
| Plugins | Built-in native effects and file-defined native AFX; third-party VST/LV2 hosting is planned. Legacy wrapper code is retained separately |
| Verification | Native tests, unchanged-JavaScript comparisons, allocation checks, UI/PCM workflows and scoped plugin-validator/DAW checks |

Audio processing belongs in C++; JavaScript handles presentation and interaction.
The engine is being tested at 64/128-sample blocks with variable timing and
lifecycle cases. Passing these tests does not establish full sound parity,
physical round-trip latency or production readiness.

## Roadmap

Milestones describe scope, not release dates or a fixed UI design. Finish each
assigned slice and its meaningful audio/state/interaction checks before advancing.
Reuse valid evidence, keep failures visible, and extend the shared GUI/CLI path.

| Milestone | Scope | Status |
| --- | --- | --- |
| Native performance foundation | Looping, native effects, MIDI workflows, metering, WAV workflows, `.aionp` projects and explicit recovery | Implemented for documented preview/source scopes; hardening continues |
| Input mixer and router | Separate inputs, per-input FX chains, global presets, monitoring and loop-capture destinations | Planned; workflow/layout being designed |
| Native plugin hosting | VST/LV2 instruments and effects, safe scanning, state restoration, latency and missing-plugin handling | Planned; no CLAP hosting |
| Plugin library and references | User-named references such as `C1`, native/hosted effect chains and plugin-editor access | Planned; Plugins tab layout undecided |
| REAPER project export | Individual tracks/loops and complete performances, with separate media and preserved timing/names | Planned |
| Expanded musical workspace | Drone/sampler banks, sequencing and additional controller workflows where useful | Future work |
| Windows/Linux release hardening | Real-device stress, long sessions, recovery, reproducible packages, installers and licensing checks | Ongoing alongside feature work |
| Other platforms | macOS/iOS delivery, lifecycle, permissions and signing | Future work; final scope undecided |

## Follow the project

- [Migration status](docs/PARITY.md): what's implemented and what's missing.
- [Current engineering handoff](docs/MIGRATION_CURRENT.md): the active slice and next steps.
- [Validation](docs/VALIDATION.md) and [reference audit](docs/REFERENCE_AUDIT.md): evidence and limits.
- [Architecture](docs/ARCHITECTURE.md) and [migration blueprint](docs/MIGRATION_BLUEPRINT.md): how the port fits together.
- [Development workflow](docs/DEVELOPMENT_WORKFLOW.md) and [reusable task prompt](docs/DEVELOPMENT_PROMPT.md).
- [Build guide](docs/BUILDING.md) and [CLI guide](docs/CLI.md): reproducible commands and usage.

When reporting a problem, include your OS, build/commit, audio device, sample
rate, buffer size, and any relevant plugin/export details once those features exist, plus
the shortest steps that reproduce it.

## Credits and licensing

See [Credits](CREDITS.md) for the people and projects whose code powers
Aion-Looper, with source revisions, adaptations and license notices.

Aion-Looper continues Jorge Salgueiro's Ascii-Looper, preserving its visual identity
and using its original behavior as the reference for the native migration.

**Aion-Looper is free and open-source software.** Project-owned code is licensed
under **AGPL-3.0-only**; see [LICENSE](LICENSE). This choice matches JUCE 9's
open-source licensing route. You can study, modify and share the software under
those terms; distributing it includes obligations to provide corresponding source.

Original Ascii-Looper UI files retain their GPL-2.0 notices. Third-party libraries
and SDKs retain their own licenses. Rights/permissions for combining the original
GPL-2.0-only assets with the AGPL application and the remaining dependency inventory
must be checked before release; the new license does not relicense third-party
work. See [LICENSING.md](docs/LICENSING.md).
