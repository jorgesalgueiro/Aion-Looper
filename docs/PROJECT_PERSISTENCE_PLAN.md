# Native project persistence plan

Prepared 10 December 2026 against the working tree at `09f7747bbd68`, which is
the handoff checkpoint `main 1ef3e81` plus the accepted D2b25 import work and its
audit fix. This is a design/inventory task only: no product source, archive
format, CMake target, private/protected file or GUI behavior was changed. No
build or test matrix was run for this docs-only slice.

The problem is real: native loop audio and names are session-only. The native
control text says so directly (`resources/native/looper.js:17`), and the parity
table lists `.alp`/native projects as not ported (`docs/PARITY.md:72`). The
existing browser `ProjectManager` is preserved reference code, not the native
path (`resources/ui/Modules/projectManager.js:21`, `:218`).

## 1. Verified current state

### 1.1 Legacy `.alp` (reference)

`ProjectManager.save()` builds one JSON text document and downloads it as
`<safe-name>.alp`; it is not a ZIP or a binary archive
(`resources/ui/Modules/projectManager.js:96-199`). The extension is `.alp`; the
saved `version` field is the application version (`VERSION = "v0.76.16"` in
`resources/ui/main.js:9`), not a schema version. No schema/format version,
checksum, atomic write or transactional open exists.

Observed top-level save keys (`resources/ui/Modules/projectManager.js:96-191`):
`version`, `projectName`, `bpm`, `fxMixTime`, `timeSig`, `bars`, `syncEnabled`,
`syncMode`, `dynamicSnapWindow`, `dynamicStartQuantize`, `inputLatencyMs`,
`autoPlayAfterRecord`, `autoRecordNext`, `metronomeVolume`, `countIn`,
`inputParams`, `inputChain`, `inputEffectsState`, `inputActivePresets`,
`masterVolume`, `masterFx`, `masterMixVolume`, `inputTracks`, `drone`,
`effects`, `customEffects`, `tracker`, `keyMapping`, `loops`, `samplers`,
`fxPresets`, `globalPresets`, `effectPresets`.

Each saved loop (`projectManager.js:50-68`) has `id`, `name`, `state`,
`duration`, `volume`, `muted`, `pan`, `playbackRate`, `feedback`, `startDelay`,
`signalChain`, `effects`, `activePresets`, `originalBpm`, `dynamicRecorded`,
`params` and `audioWavBase64`. `state` is written as only `"stopped"` or
`"empty"`; audio presence is the real discriminator. The WAV is the reference
PCM16 encoder (`resources/ui/Modules/audioEngine.js:542-572`), clipped to ±1
and base64-embedded. Reverb impulse responses are not saved; they are
regenerated on load (`projectManager.js:572-574`).

Load is deliberately forgiving but not transactional: it parses JSON
(`projectManager.js:230-239`), stops/destroys current work (`:249-257`), skips a
loop whose WAV or restore fails (`:541-550`), and can therefore leave a partly
loaded project. There is no version gate, corruption checksum or all-or-nothing
commit. The legacy `ProjectManager` is also not executed by the native UI: its
inline handlers are stripped (`resources/native/looper.js:29-34`).

### 1.2 Native host state

`AionProcessor::getStateInformation()` writes one `AionState` binary XML block
(`source/plugin/Processor.cpp:940-972`). It contains:

- APVTS parameters declared at `source/plugin/Processor.cpp:82-94`: `masterGain`,
  `inputMonitor`, `autoPlayAfterRecord`, `syncMode`, `syncBpm`, `syncBars`,
  `syncNum`, `syncDen`, `countInVisual`, `countInAudio`, `metronomeEnabled`,
  `metronomeVolume`.
- `MidiSettings` version 14 with `enabled`, `eqTrack` and 184 bindings
  (`Processor.cpp:6388-6391`; target count/layout in
  `source/core/MidiController.h:8-12`). Targets 0..178 are the historical v13
  bank; 179..183 are the native INPUT strip trim/fader/pan/mute/solo. Loading
  v1..v13 reads exactly that version's historical binding prefix (v13 179,
  v12 170, v11 167, v10 159, v9 157, v8 153, v7 147, v6 133, v5 124, v4 117,
  v3 93, v2 73, v1 33) and leaves the newer slots empty
  (`Processor.cpp:736-758`).
- Versioned per-track effect banks: `LoopEqualizers` v1,
  `LoopCompressors` v1, `LoopSignalChains` v1, `LoopDrives` v1, `LoopArps` v2,
  `LoopDelays` v1, `LoopReverbs` v3, `LoopDusks` v1, `LoopZigZs` v1,
  `LoopGriz` v1 (`Processor.cpp:957-967`; examples
  `source/plugin/ProcessorSignalChain.cpp:8-35`,
  `source/plugin/ProcessorDelayState.cpp:18-24`).
- `AfxRegistry` version 2: validated identity, display name, colour, chain
  letter, backend/processor/version, canonical parameter descriptors and
  per-track enabled/value state (`source/plugin/ProcessorAfx.cpp:1044-1096`).
- A still-valid accepted `FullPresetIntent`, never an adoption claim
  (`Processor.cpp:968-971`).

Load validates every effect bank and the file-defined registry before mutating
anything (`Processor.cpp:974-984`), caps the state block at 1 MiB (`:975`), and
then applies parameters/effects through the ordinary accepted-intent services.
It does **not** contain loop PCM, loop names, loop volume/pan/mute/solo,
feedback/start-delay/rate/reverse, project name, undo/redo history, transport
position or per-loop effect-preset display names. Track names live only in
`trackNames`/`nameSerials` on the message thread (`source/plugin/Processor.h:258-260`)
and are cleared when the audio-owned clear epoch or audio reset changes
(`source/plugin/Processor.cpp:258-266`). A sample-rate re-prepare clears session
PCM and names (`docs/ARCHITECTURE.md:180-182`).

### 1.3 Native versus unported

| Area | Native today | Persistence consequence |
| --- | --- | --- |
| Loop PCM, names, transport | Capture/import/export and 20 names work; session-only | Must add PCM + names to the project; transport/history stay transient |
| Loop simple controls | Volume, mute, pan, feedback, speed, start delay, reverse, original BPM, dynamic flag are audio-owned `LoopView` state (`source/core/LoopBank.h:48-110`) | Not in host state; capture them in the snapshot manifest |
| Per-loop FX | Q/C/chain/T/O/F/D/B/K/Z/G and Arp, per-track settings, AFX registry | Already in `AionState`; reuse that block, do not duplicate validators |
| Global sync/transport | APVTS BPM, bars, time signature, count-in, metronome, master, auto-play, monitor | Already in `AionState` |
| MIDI mappings | Versioned native state (v14), 184 targets | Already in `AionState` |
| Input tracks/routing, master bus FX/mix, drone, sampler, tracker, key/gamepad map, keyboard SUS, effect preset catalogs | Not ported (`docs/PARITY.md:53`, `:68-69`, `:72`) | Native projects cannot claim these; legacy import must report them, not drop them silently |
| Undo/redo, meters, stutter/merge/capture tails, pending edits, learn, tap tempo, chooser state | Transient by design | Never saved as project state |

## 2. Required persisted data and precision

| Data | Proposed representation | Rule |
| --- | --- | --- |
| Project name | UTF-8 JSON string, existing `#projectName` ID (`resources/ui/index.html:77-80`) | Empty allowed; not used as the only filename identity |
| Loop audio | One float32 format-3 WAV per non-empty loop (`source/core/Wav.h:8-15`) | Preserve finite sample bits exactly; no normalization or clipping. `encodeWav` provides this; project decode still needs the distinct validation policy described below |
| Channels | WAV channel count equals saved `sourceChannels` (1 or 2) | Mono stays mono on disk and plays dual-mono after load; no silent upmix of file bytes |
| Sample rate | Project-level `sampleRate`; every WAV must match | Open at the same rate keeps exact bits. Only the existing 44.1↔48 kHz conversion is permitted (`Wav.h:57-69`); every other mismatch is an explicit all-or-nothing rejection, never silent resampling |
| Length | Exact frame count in manifest and WAV | Must agree with decoded frames; duration is derived |
| Loop names | UTF-8 JSON strings, ≤4096 bytes | Exact restore; no HTML interpretation |
| Per-loop controls | Manifest numbers/bools: volume 0–2, pan 0–10 integer, feedback 0–1, playbackRate 0.25–2, startDelay 0–1, muted, reverse, originalBpm (positive or null), dynamicRecorded | Validate with the same ranges as `LoopBank::apply` (`source/core/LoopBank.cpp:882-893`, `:949-999`) |
| Per-loop FX/chain/drive/Delay/Reverb/Dusk/zigZ/Griz/Arp | The exact `AionState` binary block in `state.bin` | One source of truth; existing `read*` validators and version migrations remain authoritative (`Processor.cpp:977-980`) |
| Custom `.afx` | `AfxRegistry` v2 in `state.bin` (`ProcessorAfx.cpp:1044-1096`) | Identity/letter/backend/parameters/per-track values suffice to restore the native effect. The original document text is not currently retained; add bounded source entries keyed by identity if exact source round-trip is required |
| MIDI/global settings | `AionState` binary block | Existing version 1–14 migrations (v1..v13 load their exact historical prefixes) and strict malformed-state rejection remain unchanged |
| Project metadata | `formatVersion`, `appVersion`, `createdUtc`, snapshot frame/rate, per-track identities | `appVersion` is diagnostic only; `formatVersion` is the gate |

Transient by contract: transport state/position, `solo`, meters, undo/redo and
history stacks, STUT/merge/capture tails, queued commands, MIDI learn, tap
tempo, pending effect previews/restores, active chooser/dialog state and
waveform caches. Saving these would create false state or unbounded files.

Unsupported legacy data is not silently discarded. A native `.aionp` stores
every data class above. A later `.alp` importer must map only exact native
equivalents and, by default, refuse a file containing non-empty unsupported
sections (drone, sampler, tracker, input routing, master bus, key/gamepad
mapping, browser custom-effect code), naming the sections. Any explicitly
approved lossy import must say so and emit a report; browser JavaScript is never
executed. Stable loop IDs 0–19, parameter IDs, MIDI target IDs and AFX identities
are preserved, never renumbered.

## 3. Proposed native container

Use a new `.aionp` file, distinct from legacy `.alp`, as a ZIP archive. JUCE
already reads ZIP archives (`source/ui/WebEditor.cpp:8`) and writes temporary
files atomically (`source/plugin/Processor.cpp:670-673`); no new dependency or
audio engine is needed. Store WAV entries uncompressed (`STORE`) for
deterministic bytes and simple recovery; `manifest.json`/`state.bin` may use
normal ZIP compression.

```
manifest.json
state.bin                  exact AionState binary block, ≤1 MiB
audio/loop-00.wav          one entry per non-empty loop (float32, STORE)
...
```

`manifest.json` (version 1, compact example):

```json
{
  "format": "aion-project",
  "formatVersion": 1,
  "appVersion": "v0.76.16",
  "createdUtc": "2026-12-10T12:00:00Z",
  "projectName": "My Project",
  "sampleRate": 48000,
  "snapshotFrame": 123456,
  "state": "state.bin",
  "stateSha256": "...",
  "tracks": [
    {
      "id": 0,
      "name": "Bass",
      "sourceChannels": 2,
      "length": 96000,
      "volume": 1.0,
      "pan": 5,
      "muted": false,
      "feedback": 0.8,
      "playbackRate": 1.0,
      "startDelay": 0.0,
      "reverse": false,
      "originalBpm": 120.0,
      "dynamicRecorded": false,
      "audio": "audio/loop-00.wav",
      "audioSha256": "..."
    }
  ]
}
```

The example is abridged; the real manifest has exactly 20 track entries with
IDs 0–19, in order and unique. A missing audio entry means an empty track; no
duplicate entries; manifest/state/audio sizes and counts are bounded before
allocation; SHA-256 is verified for every audio entry and the state block; an
unknown `formatVersion` or unknown required field is rejected whole. Empty audio
is never represented by a zero-length WAV.

## 4. Save: coherent snapshot, bounded work, atomic file

1. **Admission.** A GUI/CLI `project save` carries an absolute path, request ID,
   `generation` and short `expiresAt`, matching the existing command identity
   rules (`Processor.cpp:1416-1439`). Reject while any capture/finalization,
   effect restore or project-affecting pending edit is active; do not create a
   hybrid or half-adopted archive.
2. **Message fence (required, not yet implemented).** Under the existing settings owner, serialize
   `AionState` with a helper that reuses `getStateInformation()`'s accepted
   caches, capture `trackNames`/`nameSerials`, project name and the current
   `EngineView`. Pin the generation/rate and per-track `clearEpoch`/`waveformId`.
   Merely blocking edits until enqueue is insufficient: an accepted rename,
   APVTS change or MIDI control can precede audio capture. Hold an appropriate
   admission fence through acknowledgement, or validate monotonic per-owner
   revisions against the captured audio settings. State caches represent accepted
   intent, not automatically the settings adopted by audio. Refuse pending FX
   adoption and prove matching source/control/FX/global/name revisions; source
   waveform/clear identities alone do not establish whole-project coherence.
3. **Audio snapshot.** A fixed `ProjectSnapshotRequest` in `Engine`/`LoopBank`
   pins exactly one stored source `Clip` per non-empty track (`Track::clip`, the
   same source the WAV export path pins, `source/core/LoopBank.cpp:187-193`) with
   `Clip::leases.fetch_add` (`source/core/LoopBank.h:424-431`). It copies the
   `LoopView` metadata and identities into fixed storage; temporary reverse/hold
   playback views are not stored. No allocation, PCM copy or lock occurs in the
   callback. If any identity changed before the callback, reject and retry; never
   mix clips and metadata from different instants. Use the existing
   `loadCancellation` monotonic barrier for an explicit open/reconfigure
   cancellation, not for an ordinary save (`LoopBank.h:274-278`).
4. **Worker.** Encode each leased clip to float32 WAV and the exact state block
   to the archive. Encoding runs on the `LoopBank` worker or on a dedicated
   project worker that `LoopBank::prepare`/shutdown drains before `owned.clear()`;
   otherwise a rate re-prepare could destroy a pinned clip
   (`source/core/LoopBank.cpp:25-50`, `:88-100`). Copy/encode is off audio and
   release happens only after the bytes are captured. One save request is
   outstanding; total bytes are bounded by the 64 MiB pool (`LoopBank.h:118-121`)
   plus headers and the 1 MiB state.
5. **Atomic write.** Write to a sibling temporary file, flush and verify status.
   The commit point is a single no-replace publication when overwrite is not
   authorized: `MoveFileExW` without `MOVEFILE_REPLACE_EXISTING` on Windows, and
   `link()` followed by unlinking the temporary name on POSIX. A destination
   created after admission but before this point is never replaced; a filesystem
   without the primitive fails clearly instead of falling back to a deleting
   rename. An explicitly authorized overwrite keeps the atomic
   `TemporaryFile::overwriteTargetFileWithTemporary` replacement. Cancellation
   observed before the commit point removes the temporary and leaves any previous
   or newly created destination byte-identical; cancellation after it cannot undo
   the completed archive. A failed save is immediately retryable.
6. **Lifetime.** The chooser is message-owned with a token/generation/sequence;
   closing/navigating/destroying the editor cancels an unchosen dialog, matching
   the existing export/load guards (`Processor.cpp:589-630`,
   `source/ui/WebEditor.cpp:78`). Once a destination is selected, the worker
   owns the snapshot and may finish after the editor closes. A late chooser
   callback cannot save into a newer session.

Observation: a save represents the instant of its audio snapshot. Playback may
continue; the archive is consistent because clips are immutable and metadata
comes from the same callback view.

## 5. Open: validate and prepare, then one all-or-nothing commit

1. **Parse.** Read only bounded header/manifest/state sizes, verify ZIP entry
   names, no duplicates, 20 unique IDs, UTF-8, hashes and exact types. Reject
   directory traversal, encrypted/unsupported entries, unknown required fields,
   oversized entries or a state block over 1 MiB.
2. **Validate native state.** Refactor the current pre-mutation portion of
   `setStateInformation()` into a parser that fills a staging object, without
   touching live APVTS/owners. Reuse `readAfx` then the effect-bank readers in
   the existing order (`Processor.cpp:974-984`), including version 1–14 MIDI
   migration and `AfxRegistry` v2. No state is committed yet.
3. **Prepare audio and DSP.** A worker decodes every WAV with
   a project-specific strict decoder into the target engine rate, validates exact frame
   count/channel count/hash and builds the immutable clip buffers. Prepare every
   per-track DSP resource required by the staged `LoopFxSettings` before
   admission, using the existing prepared-storage/coordinated-bank ownership
   (`source/core/Engine.h:216-219`; the coordinated effects pattern in
   `source/core/EngineArpBank.cpp`). OOM/cancel/rate mismatch/unsupported stage
   fails here, before old work is retired.
4. **Commit.** One `ProjectOpen` audio transaction validates the pinned
   generation/rate, total block capacity and cancellation epoch, then swaps all
   track clips, metadata and validated effect settings in one callback. No
   allocation, PCM copy or lock. It retires old clips/history/undo/redo and
   clears queued transport work; clear epochs and source revisions advance so
   stale commands cannot land on the new take. Publish the exact request ID,
   generation, per-track clear epochs/waveform IDs and terminal status. If any
   pre-commit check fails, retire prepared work and leave the current session
   untouched.
5. **Message commit.** Only after the audio transaction succeeds, install names
   (setting each `nameClearEpoch` to the new clear epoch and bumping the name
   serial), project name, MIDI/global state and UI in the same message turn.
   These values were fully validated and cannot fail partially; if the design
   cannot guarantee that for a section, reject the whole open before step 4
   instead. A process death between the audio commit and this small message
   commit can leave new PCM with old labels/global settings; PCM is never
   partial, and re-opening the archive converges the metadata. State this window
   honestly rather than claiming crash-atomic metadata.
6. **Empty/non-empty.** The same transaction serves both. For a new/empty
   session it is a pure install; for a loaded session it retires old work only
   after all preparation succeeded. Opening while recording/finalizing is
   rejected before commit.
7. **Recovery/lifetime.** Corruption, OOM, cancel or a rate change leaves the
   current session and its names/PCM unchanged. A late chooser token cannot
   replace a newer session. The open chooser is cancelled on editor close,
   navigation or destruction; a selected archive's worker is joined before
   processor destruction. A crash during save leaves the old target and a
   removable temporary. A crash before the open audio commit leaves the previous
   session; after it, PCM is already the new project and the archive can be
   re-opened to converge the small metadata window described above.

## 6. Shared GUI/CLI ownership (Windows/Linux Standalone only)

Extend the existing native request layer (`AionProcessor::request`,
`source/plugin/Processor.cpp:1056-1104`) with one operation family, for example
`project` with `save`, `open`, `cancel` and `status`. The GUI and CLI are thin
clients; parsing, validation, workers, atomic I/O and audio transaction stay in
the shared processor/engine. Do not add a second parser or a browser
`ProjectManager` path.

- GUI: bind the preserved original IDs `#btnSaveProj` and `#btnLoadProj`
  (`resources/ui/index.html:81-84`) after native handlers are stripped
  (`resources/native/looper.js:29-34`); read/write the preserved `#projectName`
  input. Use native `FileChooser` (save: warn on overwrite; open: `.aionp`
  filter). Expose the same busy/status text and cancellation in the existing
  panel. Keep LOAD honestly unavailable/disabled until its slice is implemented.
- CLI: `python tools/aion.py project save --path <absolute> [--overwrite]` and
  `project open --path <absolute>`, plus `project cancel`. Reuse the CLI's
  existing snapshot/request/terminal-wait conventions (`tools/aion.py:247-288`);
  report the server's request ID/status and exit nonzero on refusal.
- Gate project operations to Standalone (`JucePlugin_Build_Standalone` /
  runtime wrapper type). Plugin host sessions retain their existing state
  behavior; this plan does not claim DAW PCM persistence.

## 7. Exact first implementation slice (S1: save only)

Audit prerequisite S0: first implement and test the internal bounded, coherent
all-track clip/metadata snapshot and worker-owned lease lifecycle. No archive,
GUI save claim or PCM restore is exposed in S0. This isolates ownership from the
message-state revision fence and file writer that S1 must subsequently complete.

**S0 status (10 December 2026).** Implemented in `LoopBank`/`Engine`:
`requestProjectSnapshot`, `popProjectSnapshot` and `cancelProjectSnapshot` with
one outstanding request/result, generation/rate validation, caller-pinned
per-track clear/waveform identity validation, all-or-nothing stored-clip lease
pinning, fixed prepare-time capture storage, worker PCM copy and lease release,
and prepare/destruction drain. Terminal statuses are accepted, busy, stale,
cancelled, outOfMemory and failed. Playback may continue; recording, overdub,
substitute, multiply, finalization and unsafe pending source ownership are
rejected as busy. No archive, GUI/CLI command, name/APVTS/FX revision fence,
project open or product persistence path exists yet. Focused evidence:
`tests/ProjectSnapshotTests.cpp` (compiled into the existing core aggregate
target because CMake is owner-protected), native 64/128 and a narrow Linux core
run from a unique temp tree, logs under `build/d2b27/`.

S1 is deliberately one-way and small: produce a complete, validated `.aionp`
backup without the destructive multi-track open transaction. It produces an
inspectable archive; native recovery remains unavailable until open is implemented.

**S1 status (10 December 2026).** Implemented as a save-only Standalone slice:
the shared `project` request serves GUI `#btnSaveProj` and
`tools/aion.py project save`; `LoopBank`/`Engine` capture the accepted S0
snapshot plus an audio-owned per-track revision fence; the Processor captures
the accepted native state and message-owned Unicode names once, revalidates both
after the audio boundary (and rejects any rename/FX/MIDI/global/reconfigure
change), then writes one bounded worker-owned version-1 ZIP with exactly 20
ordered track records, `state.bin` and float32 WAVs. Overwrite is explicit;
a sibling no-replace publication (or the authorized atomic replacement) keeps a
newly created destination intact on refusal, failure or cancellation. Project
LOAD remains visibly disabled and no native recovery/import/open claim is made.
Focused tests: `tests/ProjectSaveTests.cpp` (embedded in the existing
production-processor target), independent `tests/ProjectSaveCliTests.py`
archive/hash inspection, actual external CLI save, and a trusted WebView2 64 save
with an injected test destination. The suite includes ready-receipt,
pre-capture, paused-validation and reconfigure cancellation plus deterministic
pre-commit/post-commit holds. OS-dialog visibility, physical devices, native
project open and Linux GUI remain separate checks. Logs are under
`build/d2b28-1/`.

**S2a status (10 December 2026).** Implemented as a read-only inspect slice,
without project open or destructive restore. The shared `project` request serves
`tools/aion.py project inspect --path`; one owned background reader validates the
version-1 ZIP central directory before reading (entry count/names/duplicates/
traversal/encryption/compression/declared sizes), then the manifest (strict types,
exactly 20 ordered tracks, bounded UTF-8), `state.bin` SHA-256 and a staged reuse
of the host state validators (AFX/effect banks/APVTS/MIDI/deferred intent), and
each canonical float32 WAV (hash, header/length/channel/rate consistency and
finite-only PCM). Project PCM keeps same-rate bits exactly, including signed zero,
subnormals and >16 headroom; external WAV import limits are unchanged. Inspect
publishes only a bounded summary, rejects overlapping conflicting project work,
and supports matching request/terminal identity, cancellation, OOM, reconfigure
and destruction safety. GUI LOAD stays disabled. No file parsing/allocation/locks
occur on the audio callback and no arbitrary archive path is extracted. Focused
tests extend `tests/ProjectSaveTests.cpp` with independent malformed fixtures
(hash/size/entry/schema/state/WAV/nonfinite), >16 exact PCM, OOM/cancel/
reconfigure recovery, live PCM/settings/names/transport/history/mapping
unchanged, actual external CLI success/error identity, and native Windows 64/128.
Native Linux inspect also passes at 64/128 from an isolated worktree at the same
committed base with only these changes applied. Logs are under `build/d2b29/`.

**S2b core status (10 December 2026).** Implemented only the bounded core
transaction that product open will later use; no archive reader binding, APVTS/
FX/name adoption, GUI LOAD, CLI `project open` or full-restoration claim is
exposed. `LoopBank`/`Engine` accept prepared float PCM and validated loop
metadata for exactly 20 stable IDs with caller-pinned generation, rate,
cancellation revision and empty-session clear/waveform identities. The worker
validates total pool/frame/channel/finite bounds, builds waveform peaks and
registers every immutable clip or rolls back every nth-track allocation/
registration failure. One audio boundary revalidates all pins, rejects any
capture/finalization/import/nonempty/conflicting-snapshot session, and installs
all clips plus volume/pan/feedback/mute/rate/reverse/Start/BPM/dynamic controls
or none. Opened tracks are stopped at source position zero; `startDelay` remains
metadata for the next start. Clear/source/AFX/storage identities advance so old
pins and queued FX edits cannot target the new project. Failed/disposed requests,
prepared clips and cancellation drain exactly once on the worker/shutdown; no
allocation, free, lock, PCM scan or large stack frame occurs on audio. Focused
tests `tests/ProjectOpenTests.cpp` (compiled into the existing core aggregate
target because CMake is owner-protected) cover 64/128 mono/stereo/empty sets,
exact bits/headroom/controls/new identities, one-boundary visibility, stale pin/
clear/generation/capture/nonempty/cancel/rate rejection, total-capacity and
nth-track rollback/recovery, saturation and prepare/destruction drain with zero
callback new/delete. FX preparation and binding the validated reader + state/
metadata into this transaction remain S2c; no product open is claimed.

**S2c product open status (10 December 2026, D2b31-1 repair).** The strict reader
stages the validated state into a detached `ProjectOpenStaged` object: APVTS
values, MIDI settings, names, every effect bank, the AFX registry and the
deferred full-preset intent. It never calls the live host-state setter. The
existing Arp/Delay/Reverb prepared-storage ownership builds the staged graphs off
audio under an exclusive deferred bank; the AFX snapshot is validated but not
installed. A deterministic test hold can stop after staging or after the prepared
bank. While held, live APVTS, MIDI mappings, names, FX/AFX state and PCM remain
exactly the admitted empty session.

At the single core commit, `ProjectOpenRequest` revalidates generation, rate,
cancellation, clear/waveform pins and the deferred bank identity, prepares the
staged graphs, installs the AFX registry, commits the coordinated effects bank
and installs every clip/loop control in one audio callback. No allocation, free
or lock is added to that boundary. Rejection/cancel/OOM before it leaves the
session untouched; there is no compensating live restore. Only after the accepted
audio result does the message owner adopt the prevalidated APVTS values,
names and owner caches, then wait for one audio view carrying the new
MIDI revision before publishing `opened`. That small message acknowledgement
window is documented rather than claimed crash-atomic; PCM and FX are already
committed together. A failed/cancelled pre-commit stage cancels the deferred bank
and reports the terminal state without touching live settings.

Focused tests now cover the two preparation holds, unchanged APVTS/MIDI/names/FX/
AFX/PCM while held, injected stage-two failure, exact stored `state.bin` identity
after open, and a rendered comparison at 64/128 between the restored path and the
same stored FX/AFX state applied through the existing host restore. Windows 64/128
project save/open, core project-open, full-preset processor/audio, coordinated
Delay/Reverb banks, normal Dusk processor suites and the trusted WebView2 64
SAVE/LOAD check pass; Linux core project-open and 64/128 project save/open pass.
Logs are under `build/d2b31-1/`. This slice does not replace a nonempty session,
resample, import legacy `.alp`, autosave, or claim OS-dialog/physical-device/
release validation.

**D2b31-2 post-commit adoption repair (10 December 2026, accepted).**
The audit's remaining post-success hazards are repaired. The
validated saved MIDI intent joins the one audio install transaction: a
non-failing callback inside `installProjectOpen` adopts the fixed settings,
drains older bounded MIDI configuration entries and retires stale held presses,
deferred tasks, learn ownership, SUS and performance mode at that sample. The
accepted `ProjectOpenResult` carries the exact audio MIDI revision and learn
token, so the message owner adopts its caches/APVTS/names/AFX/MIDI without the
ordinary capacity-limited `configureMidi` push. The complete accepted result
(including all audio-owned effect revisions and the MIDI identity) is copied to
the message owner, and the deferred project bank has its own bounded result
channel so unrelated Arp owner services cannot consume its receipt. A stale
project bank is drained before recovery admission; the project request id stays
monotonic across opens. `getParameters()` is read through an immutable reference,
and `AfxRegistryOwner::adoptCommitted` uses a fixed bounded reason buffer instead
of a post-commit string allocation. New focused checks pause between the accepted
audio commit and adoption, arm a deterministic allocator fault (adoption must
complete with zero heap new/delete), use nonempty custom AFX display strings,
saturate the MIDI configuration queue while audio is paused and pre-hold
MUTE/learn/SUS/mode work. Windows focused evidence now passes: project
save/open 64/128, core project-open, MIDI processor, AFX/effects-restore
processor, Reverb delayed-transition PCM and coordinated Delay/Reverb bank
suites (logs under `build/d2b31-2/`). The full core suite was not completed in
this session (the long-running suite was stopped after all directly relevant
filters passed). Independent final audit checks pass on Windows and a clean
tracked-source Linux snapshot: core project-open and project save/open at 64/128.
The audit also made the staged MIDI reservation atomic, retained it across
cancellation until the terminal receipt, and bounded the MIDI queue drain to
entries published at the install boundary. Final logs are under
`build/agent-automation/runs/audit-9cc5b0809e4a49eaada94823018901a9/`.
Two failed Linux setup attempts are retained there; the successful complete
snapshot run is `linux-persistent-20261210T204145295668Z-3875facd.log`.
No listening/device/OS-dialog/format-wrapper/package claim follows.

**D2b33-4 audio-acknowledgement repair (11 December 2026, superseded by
D2b33-5).** An accepted
priority clear now remains owned past FIFO admission until the audio view's
exact target clear epoch has advanced and message name reconciliation has
consumed that view. Until then ordinary edits and new opens are refused;
terminal project state and unrelated command identities never release the guard.
STOP ALL remains complete at dispatch, and stale-generation barriers retire
instead of blocking recovery. The audit handoff-to-execution reproducer now
refuses a rename after admission, executes/reconciles the clear, then accepts a
new rename and project open. Windows and clean tracked-HEAD Linux project-save
64/128 plus core project-open pass; logs are under `build/d2b33-4/`. No
commit/push; listening, device, OS-dialog, wrapper and package checks remain
unrun. Historical failures follow.

**D2b33-5 exact clear receipts (11 December 2026, accepted).** Supersedes the
generic clear-epoch claim above: the retained guard is released only by the exact
admitted clear request's own audio receipt, after its view is reconciled. A first
clear's epoch can never acknowledge a second clear pinned from the same view;
terminal state, unrelated command identities and stale generations still never
release it. Independent review and the terminal Windows/Linux project-save 64/128
plus core project-open gate pass; real WebView2 pointer SAVE/LOAD/REPLACE/CANCEL
at 64 passes. Evidence:
`build/agent-automation/runs/c5afffc69d11487d885f0f8be1921d6c/validation-44f036c0680e448b824abb403392c1be.json`
and
`build/agent-automation/runs/audit-0d93171d74ab4fd3bebffd6f7784594d/project-ui64-20261211T130923525439Z-7f31f777.log`.
Injected destinations are not physical OS-dialog/device validation.

**D2b33-6 operation-scoped read-only guard (11 December 2026, accepted).**
Read-only classification now depends on the exact operation and its supported
read-only action instead of any ignored status/get/list field. Rename, loop,
parameter and WAV-load requests stay commit-guarded and revision-tracked even
with a disguised action, protecting preparation, commit and pending-clear; the
effect get/curve/presets projections, AFX status/list/cancel/choose, full-preset
list/get, MIDI save/cancelLearn, project transactions and fixed transient
operations remain read-only. Focused regressions cover ignored-action refusal
during a retained second clear, during replacement preparation and at the commit
fence. Independent Codex review and the coordinator Windows/Linux core/open and
processor project-save 64/128 gates pass. Exact-input validation report:
`build/agent-automation/runs/834a5fbe89b34523982856e1a468f055/validation-4fd34aa3dadd4fefa17309d20d1c0706.json`.
The preceding real WebView2 pointer SAVE/LOAD/REPLACE/CANCEL evidence remains
scoped to the unchanged UI routing at 64; physical dialogs, listening and devices
remain untested. S3b is accepted for the documented stopped-session scope.

**D2b34 project-name metadata (11 December 2026, accepted through repair -3).** The processor now
owns one message-thread `projectName` plus a monotonic revision, published in
snapshot/project status. `project name` validates bounded UTF-8 and is a durable
edit (replacement preparation/commit fences and priority clears apply). A save
with `projectName` uses that explicit value and adopts it on success only if no
newer name edit occurred; omitting it saves the current owner. CLI `project save
--name` is now optional (omitted keeps the owner) and `project name --name=`
accepts an explicit empty value. An accepted open adopts the manifest name only
while its admission revision is current; cancelled, rejected and failed opens
preserve the previous name. A chooser save pins the owner revision it admitted,
so selecting its destination after a newer accepted name edit cannot move that
fence or overwrite the newer name; both explicit and omitted requests keep the
admitted name in the archive. The native GUI input follows accepted state, keeps
active typing against stale polls, advances its local edit identity on input and
releases the field only after a matching native revision arrives, including the
LOAD flush. Successful native revisions fence stale telemetry independently of
local edit identity, including replies arriving after newer input but before blur.
Independent review and the terminal frontend plus Windows/Linux core/open and
processor project-save 64/128 checks pass. Exact report:
`build/agent-automation/runs/b97bee99997b42be856bf491943b5e07/validation-d9e92f1d38f744308903e0f91990c0b6.json`.
`FrontendTests.cjs` is now mapped before native checks. Trusted WebView2
SAVE/LOAD/REPLACE/CANCEL/name checks at 64/128 also pass for the final -3 tree;
logs are under `build/agent-automation/logs/d2b34-3/`. Those UI runs are manual
evidence, separate from the mapped gate. No physical dialog, listening or device
claim; no manifest/state format change or DSP/audio work.

**D2b33 late-edit fence repair (10 December 2026, superseded by D2b33-4).** The
audit of D2b33-3 verifies retained retry under backpressure, but finds a
remaining handoff-to-execution gap: the pending guard disappears when DEL enters
the audio FIFO, so a newer accepted rename is erased when that DEL later
executes. The independent regression and failure are retained at
`build/agent-automation/runs/audit-77a7cd09596244c58fe9aa59b8f9cdbd/barrier-ack-gap-repro64-20261211T113125560589Z-9ac32588.log`.
The earlier audit
of D2b33-2 confirms the original STOP ALL refusal is repaired, but independently
reproduces loss of an acknowledged DEL under downstream command backpressure.
`flushProjectOpenBarriers` ignores failed dispatch and drops the entry. The
retained paused-audio saturation regression fails at "accepted DEL clears the
installed track"; evidence:
`build/agent-automation/runs/audit-844318d6c1614e87ba79875cc95489fe/barrier-backpressure-repro64-20261211T110142376135Z-d1ca66ef.log`.
Accepted barriers must survive capacity backpressure and terminal transitions;
this product slice remains under repair and unpushed.
The preceding audit
has reproduced a remaining blocker: the broad mutation guard refuses STOP ALL
during a held post-audio/pre-adoption phase. The failed regression is retained
in `tests/ProjectSaveTests.cpp` and
`build/agent-automation/runs/audit-8d1023c8df3c47b7b93c93fbb187340c/panic-fence-repro64-20261210T235743751181Z-255177d4.log`.
Safety/deletion barriers must keep their priority and cannot be treated as
ordinary deferred edits. This product slice remains unaccepted/unpushed.
The earlier audit
stage-two regression is fixed without changing the accepted rename behavior: a
monotonic message edit revision captured at admission is bumped by every
accepted durable GUI/CLI edit (name, APVTS/global, MIDI mapping, FX/AFX, loop
control/activity). The replacement rechecks that revision and the exact admitted
state block immediately before submission, and the audio install compares the
same revision at both claim and commit boundaries, so an edit during either
preparation hold or the submission-to-install window rejects the replacement and
preserves the old PCM/names. Once submitted, ordinary mutations are refused
explicitly until terminal; a direct host APVTS change after the audio boundary
is retained during adoption, and host `setStateInformation` is refused while the
commit fence is active. A GUI replacement chooser now fails closed if its witness
cannot be captured. Tests cover stage 1/2 name+global+MIDI edits, confirmed GUI
replacement, post-submission refusal and APVTS preservation, chooser witness
failure and fresh recovery. Windows processor project-save 64/128 and core
`--project-open` pass; a clean tracked-HEAD worktree with the task patch and
pinned `.deps` passes Linux processor project-save 64/128 and core
`--project-open` (Debug). Actual WebView2 pointer REPLACE/CANCEL evidence is
unchanged from the prior S3b run; UI was not rerun because no GUI routing/markup
changed. OS-dialog, listening, device and wrapper/package checks remain unrun.
Logs are under `build/d2b33/`; no commit/push.

**D2b32 core replacement status (10 December 2026, accepted).** Added the opt-in
`ProjectOpenPolicy::replaceStopped` to the existing prepared transaction; the
default `emptySession` policy still refuses nonempty sessions exactly as before.
Replacement admits only same-rate, fully idle empty/stopped tracks and rejects
playing/stopping/capture/overdub/substitute/finalizing/multiply, pending
source/edit/export/save ownership, scratch blocks and inconsistent history
stacks without stopping or clearing them. Pins now carry clear/waveform identity
plus both undo/redo depths. The worker still prepares and registers every
incoming clip off audio. At one audio boundary the install validates retirement
room against a fixed 260-lease bound (512-slot queue), retires old current,
history and reversed/forward leases, then installs all 20 tracks; incoming empty
IDs clear old content. A failed retirement/capacity/pin/OOM/nth-registration
check leaves live PCM, FX and MIDI untouched, and the deferred effects/MIDI
commit hooks keep their existing order after the retirement reservation.
Focused `--project-open` coverage includes exact old/new PCM, controls and
identities, history retirement, mixed empty/stopped tracks, shorter/longer and
full-pool cases, every rejection/failure plus fresh recovery, stale-command and
FX preservation, 64/128 and zero callback new/delete. Windows core project-open/
snapshot and processor project save/open 64/128 pass; a temp tracked-HEAD Linux
tree with the task patch passes core project-open 64/128. Product GUI/CLI OPEN
still refuses nonempty sessions; no listening, device, wrapper or package claim.
Logs are under `build/d2b32/`.
The independent audit reproduced missing old meter-lifecycle retirement, then
added bounded window/ticket/queue cleanup and ordered `cleared` receipts before
replacement buffer receipts, including incoming empty tracks. The regression
uses the production accepted-playback scope and checks an actual old window
ticket loses ownership. Final Windows/Linux core project-open 64/128 and Windows
processor project save/open 64/128 pass after this repair; unchanged worker
snapshot evidence is retained. The failed reproducer and passing final logs are
under `build/agent-automation/runs/audit-baa580d009cb4a14aad491df11fe7a96/`.

**D2b33 stopped-session replacement status (10 December 2026, in review).**
Exposes the accepted `replaceStopped` core policy through the shared processor,
GUI LOAD and `tools/aion.py project open --replace`. Default API/path opens still
refuse a nonempty session. Admission pins every stored take's clear/waveform
identity and Undo/Redo depths plus message state/names/owner revisions in one
witness; a GUI chooser captures the same witness before launching the picker.
A GUI-origin replacement reads and validates the archive first, then waits in
`awaitingReplace` for the in-page ASCII confirmation (REPLACE/CANCEL) naming the
archive; the confirmation request must match the pending request id, generation
and unchanged witness. Cancel, STOP ALL, DEL, edits and audio-rate changes
abort before the one commit. CLI `--replace` is the explicit noninteractive
authorization and needs no in-page prompt. The installed session starts stopped
at zero; incoming empty IDs clear old names/PCM/history/meters. Windows processor
project save/open 64/128, focused core `--project-open` 64/128 and the actual
WebView2 mouse-host pointer REPLACE/CANCEL flow 64/128 pass. Linux processor/UI,
listening, OS-dialog and wrapper/package checks were not run for this slice.

**D2b30-1 ownership/install repair (10 December 2026).** The audit's retained
held-worker rejection regression now passes at 64/128. Admission counts every
live request allocation, including consumed terminal results awaiting disposal,
so the storm cannot grow storage past four; a bounded SPSC fallback holds the
fourth handoff when the primary disposal queue is full and both paths delete
exactly once on the worker or the joined shutdown drain. Install now preserves
the unowned per-loop FX settings/revision/request metadata instead of zeroing the
view while the live DSP owners keep running; an explicit atomic FX reset remains
out of this slice. Ordinary Engine loop commands carry the audio-owned install
boundary and are refused if admitted before a project install, while newly
admitted commands and their receipts behave normally. Focused tests add 64/128
held-worker nonempty/busy/cancelled/stale storms beyond queue capacity,
exactly-once reclamation, fresh readmission, pre-install volume/PLAY rejection,
post-install control/PLAY, and a nondefault empty-track Dusk fixture kept
coherent with its DSP owner. Windows Release project-open/snapshot/load/export/
loop-edit suites and an isolated clean-tree Linux Release + ASAN/UBSAN
project-open/snapshot run pass; logs are under `build/d2b30-1/`. No reader
binding, product open, GUI/CLI open, full FX/name adoption or package follows.

Affected files/operations (names are guidance; keep existing architecture):

- `source/core/LoopBank.*` and `source/core/Engine.*`: fixed project snapshot
  request, lease/identity capture, worker encode/release, cancellation/status.
- `source/plugin/Processor.h`, `source/plugin/Processor.cpp`, new
  `source/plugin/ProcessorProject.cpp`: `project save/cancel/status` request,
  state/name capture, bounded archive writer, atomic temporary replace,
  chooser/lifetime guards. `CMakeLists.txt` is owner-protected in the current
  checkout; use existing translation units/test targets for now. Do not edit
  protected configuration as part of this assignment.
- `resources/native/looper.js`: bind `#btnSaveProj`, read `#projectName`, show
  busy/error status; leave LOAD disabled.
- `tools/aion.py`: `project save` command.
- `tests/ProjectSaveProcessorTests.cpp`, `tests/ProjectSaveCliTests.py`; no
  DSP/APVTS/parameter ID change.

Observable acceptance:

1. Save a session with at least two non-empty loops (one mono, one stereo),
   Unicode names, distinct loop controls/FX/AFX/MIDI/global settings. The archive
   opens as ZIP, manifest/hashes validate, every WAV decodes to the exact stored
   float32 length/channels/rate, and samples match the accepted float reference
   bit-for-bit. Names/controls/project name and `state.bin` match the snapshot;
   `state.bin` still round-trips through the existing native state validation.
2. No audio callback allocation/copy/lock; save can run during playback, but is
   cleanly refused during capture/finalization/effect restore.
3. Injected OOM/encode/write/rename failure leaves the previous target
   byte-identical and removes the temporary; a retry succeeds. A destination
   created during the deterministic post-write/pre-commit hold is refused with
   identical bytes and no leftover temporary, and an authorized retry recovers.
4. Chooser cancel/editor close before selection creates no file; a selected
   write completes. STOP ALL/DEL/rate re-prepare during a save cannot corrupt
   the archive or free a pinned clip.
5. Actual external CLI save succeeds and invalid/expired requests fail without
   touching the target. A trusted WebView save-button smoke uses the test
   destination seam; real OS-dialog visibility remains a separate manual check.

Focused tests only: archive/schema unit tests, production processor save with
synthetic imported WAVs and real state, failure injection, zero callback
allocation at 64/128, and one external CLI run. No broad matrix for S1.

## 8. Follow-on slices, in order

| Slice | Scope | Gate |
| --- | --- | --- |
| S2 | Reader + open into an empty session, atomic `ProjectOpen`, names/state commit, GUI LOAD, CLI `project open` | Accepted: exact PCM/name/FX/AFX/MIDI/global round-trip, empty/rate/metadata/chooser/conflict refusal, cancellation/restore recovery, external CLI and WebView2 64 SAVE/LOAD. D2b31-2 final core/open regressions pass on Windows/Linux at 64/128. Nonempty replacement remains S3 |
| S3 | Replace a non-empty session atomically; retire old work; recovery/autosave/last-project/recent; project-name UI polish | Old session remains intact on every pre-commit failure; crash/retry recovery; playback/streaming checks |
| S4 | Legacy `.alp` importer with explicit mapping/refusal report; PCM16→float; custom-effect boundary | Fixtures for every legacy section; unsupported data never silently lost; no browser JS execution |
| S5 | Optional bounded `.afx` source retention, project format migrations, broader host/platform integration only if requested | Version migration from v1, exact AFX round-trip, documented limits |

Legacy import MIDI note: the `.alp` importer in `tools/aion.py` intentionally
rewrites the scaffold's `MidiSettings` to the historical v13 form (179 bindings,
no INPUT strip) because the produced archive is migrated on load by the native
v1..v14 reader. `tests/ProjectSaveCliTests.py:441` therefore asserts v13; keep
it at v13 unless `LEGACY_DEFAULT_STATE_B64` itself is regenerated. Note that
`ProjectSaveCliTests.py ARCHIVE` takes an archive path: `ARCHIVE` in the usage
line is a placeholder, not a mode. `--legacy-selftest` remains the separate,
archive-free self-test mode.

## 9. Open decisions / honest uncertainty

- Audit correction: the general WAV importer rejects float input above +/-16,
  while the export encoder and native stored PCM can contain larger finite
  samples (including conversion overshoot). Project decode must use an explicit
  finite-only policy with its own strict container/frame/memory validation;
  preserve the external WAV import cap. Otherwise a valid saved archive could
  fail to reopen. Same-rate project PCM stays bit-exact; cross-rate conversion
  is explicitly lossy and must never be described as exact restoration.
- The manifest/container is provisional until fixture-based reader/writer
  validation fixes the version-1 contract. Do not silently add an incompatible
  cap or change channel semantics after shipping saved files.
- The exact all-or-nothing DSP-preparation integration is the hard part. The
  plan reuses the existing coordinated prepared-bank pattern but has not proved
  that every effect stage can be prepared and committed for all 20 tracks in one
  transaction. If a stage cannot, S2 must reject that project explicitly before
  commit rather than install partial audio.
- The current AFX registry stores descriptors, not original document text; that
  restores native DSP but not the source `.afx` file. Decide whether S1/S2 adds
  bounded source retention.
- The legacy `.alp` `customEffects` are browser worklet code and cannot be
  executed; the importer boundary needs fixtures before claiming mapping.
- Whether `solo`/reverse/history should be persisted is intentionally decided
  here: `solo` and undo/redo stay transient; reverse is saved as a loop control.
  Revisit only with an explicit product decision.
- Save currently is proposed to refuse during capture/finalization/restore.
  Allowing it would need a clear "last committed take" rule and tests; do not
  silently save an in-progress capture.
- No physical listening, device, OS-dialog, DAW or Linux GUI check is implied by
  this document. The existing WAV import/export evidence remains scoped to its
  recorded tests.

## 10. Evidence

Compact source citations and verification notes are under `build/d2b26/`.
No archive, audio dump, build matrix or historical handoff log is included.
