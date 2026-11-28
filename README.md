# Aion-Looper

**Build a performance, one loop at a time.**

Aion-Looper is becoming a live looping instrument for Windows and Linux, with a
default workspace of **10 loop tracks, 10 drone tracks and 10 sampler tracks**,
hands-on controls, and a distinctive ASCII interface.
Record a phrase, layer another, reshape the arrangement, and turn a small idea
into a whole piece — from a guitar or voice to a keyboard or an ambient texture.

It brings the character of Jorge Salgueiro's **Ascii-Looper** into a native
C++ audio engine, with a Standalone app and plugins for your DAW. The long-term
vision combines looping, drones, sampling, sequencing and effects in one musical
workspace, playable with a mouse, keyboard, MIDI controller or command line.

> **Current status: native development preview, version 0.4.3 plus ongoing source
> updates.** The core looper is playable; the complete workstation is still being
> ported. Older downloadable builds may lack features described here. For the
> current implementation, build from source. **Recorded audio is temporary and
> is not yet saved inside projects or DAW sessions. Export loops before closing.**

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

The original ASCII layout, loop cards and familiar controls remain the design
contract. Controls whose engines have not been ported stay disabled. Drone voices,
sampler/tracker/sequencing engines, the remaining effects, full project persistence, remaining
import/export workflows and full DAW/MIDI-clock following are still ahead.
See the [feature-by-feature parity checklist](docs/PARITY.md) for exact coverage.

## Choose how to run it

| Platform | Standalone | Plugin formats in scope | Validation / availability |
| --- | --- | --- | --- |
| Windows x64 | Yes | VST3 (deferred/opt-in) | Development builds; scoped REAPER checks recorded |
| Linux | Yes | LV2 (deferred/opt-in) | Development builds; scoped Ardour LV2 checks recorded |
| macOS | Future | AU | Build configuration prepared; platform acceptance pending |
| iOS | Future | AUv3 | Build configuration prepared; device acceptance pending |

Format availability does not mean every workflow has passed in every host: [validation notes](docs/VALIDATION.md) describe
the checks actually run. Current development targets Windows and Linux Standalone.
VST3, LV2 and CLAP are deferred/opt-in; Apple delivery is future work.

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

### Use it in a DAW

For an explicitly relevant plugin task, configure Windows with
`cmake --preset windows -DAION_BUILD_VST3=ON` or Linux with
`cmake --preset linux -DAION_BUILD_LV2=ON`, then build that preset. Add the relevant output folder to your
host's plugin search paths and rescan:

| System | Build output folders | Suggested workflow |
| --- | --- | --- |
| Windows | `build/windows/AionLooper_artefacts/Release/VST3` | Load VST3 in REAPER |
| Linux | `build/linux/AionLooper_artefacts/Release/LV2` | Load LV2 in Ardour |

Route the track's audio and MIDI into the plugin, open its editor, and raise
MASTER VOLUME. The plugin uses the **DAW's routing and devices**; configure
physical inputs in the DAW. Host transport information can be observed, but full
musical host synchronization and MIDI Clock are not implemented yet: use the
internal master grid for the currently supported timing workflow.

DAW session recall does **not** currently restore recorded loop audio. Export
your takes separately. Plugin installation and host-specific validation details
are in the [build guide](docs/BUILDING.md) and [validation notes](docs/VALIDATION.md).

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

This builds Standalone. LV2 and CLAP are opt-in/deferred. ALSA/JACK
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
| Plugin formats | JUCE wrappers, **clap-juce-extensions** for CLAP, and JUCE's native LV2 support |
| Verification | Native tests, unchanged-JavaScript comparisons, allocation checks, UI/PCM workflows and scoped plugin-validator/DAW checks |

Audio processing belongs in C++; JavaScript handles presentation and interaction.
The engine is being tested at 64/128-sample blocks with variable timing and
lifecycle cases. Passing these tests does not establish full sound parity,
physical round-trip latency or production readiness.

## Roadmap

✅ implemented for the stated scope · 🔜 next / in progress · ⬜ planned.
Future version numbers are provisional milestones, not release dates or promises.
Each feature must pass its reference, audio and interaction checks before the
next slice advances. Every newly ported feature also gets CLI access.

| Version | Theme | Contents | Status |
| --- | --- | --- | --- |
| **0.4.3 + development** | Native looper preview | Capture/playback, OD/SUB, mixer, Undo/Redo, MULT/MERGE, WAV export, original gestures, waveforms, live recording trace, internal timing, selected MIDI Learn and running-Standalone development CLI | ✅ Preview scope; full application parity remains pending |
| **0.4.4** | Faithful performance and feedback | Finish queued source transitions, overlap/late-phase comparisons and remaining visual metering; retain original controls, sound comparisons and 64/128-sample acceptance | 🔜 |
| **0.5.0** | Projects, editing and routing | Save/reload recorded audio with sessions, remaining import/export paths and original routing workflows; shared GUI/CLI commands | ⬜ |
| **0.6.0** | The full instrument workspace | Native ports for the default ten-drone and ten-sampler banks, tracker/sequencing and effects, preserving the original musical behavior | ⬜ |
| **0.7.0** | Connected performance | Full host/MIDI-clock synchronization, remaining MIDI Learn targets, controller workflows and HID/gamepad mapping; wider physical-device coverage | ⬜ |
| **0.8.0** | Windows and Linux hardening | Standalone, Windows VST3 and Linux LV2; CLAP deferred; real-device stress, long sessions, REAPER/Ardour workflows, bundled CLI, installers and licensing checks | ⬜ |
| **1.0.0** | Stable Windows and Linux release | Complete reference parity for the agreed scope, documented workflows, passing release gates and reproducible packages | ⬜ |
| **Later — version TBD** | macOS and iOS | macOS Standalone/AU, iOS Standalone/AUv3, device/host lifecycle, permissions and signing; prepared configuration still needs platform acceptance | ⬜ |

## Follow the project

- [Migration status](docs/PARITY.md): what's implemented and what's missing.
- [Current engineering handoff](docs/MIGRATION_CURRENT.md): the active slice and next steps.
- [Validation](docs/VALIDATION.md) and [reference audit](docs/REFERENCE_AUDIT.md): evidence and limits.
- [Architecture](docs/ARCHITECTURE.md) and [migration blueprint](docs/MIGRATION_BLUEPRINT.md): how the port fits together.
- [Development workflow](docs/DEVELOPMENT_WORKFLOW.md) and [reusable task prompt](docs/DEVELOPMENT_PROMPT.md).
- [Build guide](docs/BUILDING.md) and [CLI guide](docs/CLI.md): reproducible commands and usage.

When reporting a problem, include your OS, build/commit, Standalone or plugin
format, DAW version if applicable, audio device, sample rate, buffer size, and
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
