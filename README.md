# Aion-Looper

Aion-Looper is a free, open-source instrument for **live looping, synthesis and sampling** on Windows and Linux. It runs on its own. You can play a whole set without opening a DAW.

Start with a sound you have at hand. Tap a rhythm on the body of a guitar and loop it. Sing a bass line over the rhythm. Bring in a low drone, let its tone shift slowly, then cut the guitar out. The original rhythm is still there, ready to bring back with one key.

That’s the idea behind Aion. You can build a piece while you play it and change your mind halfway through.

**[Download the Windows or Linux preview](https://github.com/jorgesalgueiro/Aion-Looper/releases/tag/v0.4.3-preview.20270101.2)** · [Record your first loop](#record-your-first-loop) · [Roadmap](#roadmap) · [Build from source](docs/BUILDING.md)

Aion is still in development. Try the preview with your own audio device and plugins before taking it on stage. Keep backups of important sessions.

## How it works

The default workspace gives you **10 loop tracks, 10 drone tracks and 10 sampler tracks**. Each plays a different part in a performance.

| If you want to… | Start here |
| --- | --- |
| Play a microphone, guitar or software instrument | **Inputs & Plugins** connects your sound source to the mixer. Arm a loop to capture what you play. |
| Build layers from a live take | **Loops** let you overdub, replace a passage, reverse a phrase, stretch it across more bars or repeat a small fragment. |
| Create a sound that changes over time | **Drones** can sustain a note, play a generated pattern or make percussion. Copy a pattern to another track and change the sound while keeping the notes. |
| Bring recorded sounds into a set | **Samplers** let you load and trigger audio, adjust its speed and shape it with effects. |
| Decide when parts come in and out | Use **LIVE** for hands-on control or the **Tracker** to sequence loop actions in patterns. |

You can play freely or follow a tempo, use the number keys **1–0** for the ten loop tracks, and map controls to a MIDI controller.

### The letters are the effects chain

Each effect has a letter. On a loop, `QCD` puts EQ first, compression second and delay last. Change it to `QDC` and the compressor also acts on the echoes.

The letters decide which effects appear and in what order. Click a coloured name to open its controls. Use the checkbox to bypass an effect without losing its place. A **Chain Preset** recalls the order. A **Full Preset** also recalls the settings and which effects are on.

Aion hosts **VST3 and LV2** instruments and effects. Add folders in **Config → Plugin Scan Folders**, then choose **Scan Folders**. On Windows, try `C:\Program Files\Common Files\VST3`. Legacy VST2 `.dll` plugins aren’t supported in this preview.

## Record your first loop

1. Extract the preview and open **Aion-Looper**. Windows needs the [WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/). Linux uses GTK and WebKitGTK.
2. Select your audio input and output in **Config**. Start with the volume low. If you’re using a microphone, put on headphones before enabling input monitoring.
3. Set sync to **OFF** so you can choose the length of the loop by ear.
4. Press the first loop’s main button, play a phrase, then press **FINISH**. Press **PLAY** if automatic playback is off.
5. Record a second part on another track, or use **OD** to add a layer to the first loop. Press **Space** to stop all playback.

**Keep your take.** A short press on STOP leaves the recording intact. Holding a loop’s STOP button or its assigned number key for four seconds deletes the loop and its history. Save your project before changing the audio sample rate, which clears recorded audio.

### Save a session or take it to REAPER

- **Continue working in Aion.** Save an `.aionp` project to keep recorded audio and supported session settings.
- **Keep one loop.** Click its waveform to export the stored recording as a WAV file.
- **Record the performance.** Press **MASTER REC** to start and press it again to stop. Use the export controls to save the take and available separate tracks.
- **Mix in REAPER.** The [command-line tools](docs/CLI.md#reaper-single-loop-export) can export one loop or a set of stopped loops as a REAPER project with separate WAV files. Each loop starts at the project origin. This gives you material to arrange and mix. It doesn’t recreate every live gesture or transfer editable plugin instances.

## Where the sound and interface come from

Jorge Salgueiro started with [Ascii-Looper](https://github.com/jorgesalgueiro/Ascii-Looper), a browser instrument for live experimental music. Aion keeps its compact track cards, coloured text and keyboard shortcuts. The audio now runs in a native C++ engine built with JUCE.

The sound draws on darkwave, gothic and industrial music. A sustained note can feel almost choral, then turn into a rough pulse as noise and resonance rise. The **ARP 2600** inspired the way oscillators, noise, filters and modulation interact. **Malström** in Reason inspired the idea of letting a texture evolve while the pitch stays still. The [drone design notes](docs/DRONE_SYNTH_PROPOSAL.md) go deeper into those choices.

## Roadmap

The table distinguishes the [downloadable preview](https://github.com/jorgesalgueiro/Aion-Looper/releases/tag/v0.4.3-preview.20270101.2) from newer work on the main branch.

| Milestone | Status | What it means for players |
| --- | --- | --- |
| 1. Live looping | In the preview | Record, overdub, sync, undo edits, use MIDI and reopen projects. |
| 2. Drones, samplers and sequencing | In the preview | Play analog tones, percussion and evolving textures, trigger samples and sequence loops. |
| 3. Inputs and plugins | In the preview | Scan multiple folders, play hosted instruments and use VST3 or LV2 effects. |
| 4. Recording and export | In the preview | Record the master, export WAVs and move loops into REAPER. Full performance export is still evolving. |
| 5. Natural percussion and plugin recall | Newer source | Play a model based on struck skins and wood, and capture updated instrument settings when saving. |
| 6. Plugin timing | In progress | Keep monitored audio, captured loops and exported tracks aligned when a plugin adds latency. |
| 7. Preset editors and diagnostics | In progress | Edit and exchange chains and full presets, inspect live audio settings and copy a diagnostic report. |
| 8. Stage reliability | Ongoing | Test more devices, plugins and long sessions on Windows and Linux. |
| 9. Native JUCE interface | Planned after feature migration | Compare three visual prototypes before redesigning the controls and navigation. |

## How Aion is made

**Aion is coded with AI assistance.** Jorge Salgueiro directs the project, defines the musical behaviour and tests it by playing. OpenAI Codex and DeepSeek through OpenCode Go help write code, investigate bugs, build tests and review changes. Separate AI sessions review the work, alongside automated audio, project and interface tests.

The tests check timing and signal levels. We also want to know how Aion feels to play. If something sounds wrong, [open an issue](https://github.com/jorgesalgueiro/Aion-Looper/issues) with what you played, what you expected and what you heard. Include your build, operating system, audio device, sample rate and buffer size if you know them.

## For developers

[Build guide](docs/BUILDING.md) · [Architecture](docs/ARCHITECTURE.md) · [Validation](docs/VALIDATION.md) · [Development workflow](docs/DEVELOPMENT_WORKFLOW.md) · [CLI guide](docs/CLI.md)

The standalone app uses C++20 and JUCE for audio. An embedded, offline HTML, CSS and JavaScript interface shares the engine with the command-line client. Python is only needed for development tools such as the CLI.

### Command-line control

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
additional internal slots for compatibility. See the CLI guide for command limits.
With several Standalone instances open,
select one with `--instance INSTANCE_ID`. This client controls the already
running app on the same computer and OS user. It does not control DAW plugin
instances. It is a development tool, currently distributed as source.

The goal is CLI access alongside every newly ported feature. Current commands,
MIDI Learn examples, JSON requests and result/timeout behavior are documented in
the [CLI guide](docs/CLI.md).

### Build from source on Linux

You need **Git, CMake 3.22+, a C++20 compiler and Python 3.8+**. Dependencies are
downloaded at pinned revisions on the first configure. Node.js is optional for
additional frontend/reference tests. Run the following commands from a terminal:

```sh
git clone https://github.com/jorgesalgueiro/Aion-Looper.git
cd Aion-Looper
```

#### Ubuntu / Debian-based Linux

These package names match the Ubuntu build setup. Other distributions may use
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
development libraries enable the corresponding JUCE backends. Physical device
and low-latency performance still need testing with your own setup.

Additional development commands, core tests and dependency overrides are in the
[build guide](docs/BUILDING.md). Development
builds are not release-ready products.

## Credits and licensing

See [Credits](CREDITS.md) for the people and projects whose code powers
Aion-Looper, with source revisions, adaptations and license notices.

Aion-Looper continues Jorge Salgueiro's Ascii-Looper, preserving its visual identity
and using its original behavior as the reference for the native migration.

**Aion-Looper is free and open-source software.** Project-owned code is licensed
under **AGPL-3.0-only**. See [LICENSE](LICENSE). This choice matches JUCE 9's
open-source licensing route. You can study, modify and share the software under
those terms. Distributing it includes obligations to provide corresponding source.

Original Ascii-Looper UI files retain their GPL-2.0 notices. Third-party libraries
and SDKs retain their own licenses. Rights/permissions for combining the original
GPL-2.0-only assets with the AGPL application and the remaining dependency inventory
must be checked before release. The new license does not relicense third-party
work. See [LICENSING.md](docs/LICENSING.md).
