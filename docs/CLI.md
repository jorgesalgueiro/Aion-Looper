# Running-Standalone CLI

This development CLI controls an already running, newly built Aion-Looper
Standalone. It shares the GUI's processor, audio/MIDI devices, parameter IDs,
loop commands and session. It does not launch a second audio engine or control
DAW plugin instances. Python 3.8+ is required; there are no third-party Python
dependencies. Current Windows development preview ZIPs include `tools/aion.py`;
a compiled CLI and release-ready packaging remain future work.

From the repository, start the development Standalone built as described in
BUILDING.md, then run:

```sh
python tools/aion.py instances
python tools/aion.py status
python tools/aion.py parameter masterGain 0.5
python tools/aion.py parameter syncBpm 120
python tools/aion.py loop record 1
python tools/aion.py loop finish 1
python tools/aion.py loop play 1
python tools/aion.py loop stopImmediate 1
python tools/aion.py rename 1 "My loop"
python tools/aion.py metronome
python tools/aion.py midi learn --data '{"target":0}'
python tools/aion.py midi clear --data '{"target":0}'
python tools/aion.py midi save
```

Use several controllers together by enabling their inputs in the native MIDI
panel. When controls overlap, configure each controller to send on a different
MIDI channel. The panel's **Next Learn** selector and the optional CLI `channel`
field select which channel may complete the next Learn. `0` (or omission) means
any channel; `1`–`16` stores an exact channel in the binding. The selector does
not alter a Learn already in progress. Existing mappings retain their channels.

```sh
python tools/aion.py midi learn --data '{"target":147,"channel":1}'
# Move the first controller's Delay Time knob, then:
python tools/aion.py midi learn --data '{"target":150,"channel":16}'
# Move the second controller's Delay Mix knob (it may use the same CC number).
python tools/aion.py midi save
```

Other channels continue controlling their existing mappings while Learn waits.
An any-channel binding conflicts with that same message on every channel;
disjoint exact-channel bindings can coexist. Save/restore uses the existing
versioned mapping format. The next-Learn selector is a temporary editor choice.
Identical messages on the same channel cannot yet be separated by device name.
FCB1010/Oxygen 49 physical coexistence and disconnect/reconnect tests are pending.

The JSON quoting above is valid in PowerShell and Bash. Named track arguments
are **1..20**. Loop actions and values use the native handler's conventions;
for example `loop volume 1 0.8`, `loop pan 1 3`, `loop undo 1`, `loop redo 1`,
`loop normalize 1`, `loop reverse 1 1`, and `loop stopAll`. MIDI target IDs are
the existing native IDs, not display track numbers. MIDI Learn still requires
an incoming routed MIDI message. Native input availability, queue bounds,
capture exclusivity and state guards remain enforced.

EQ slider targets **93..116** follow the selected EQ loop tab (one binding per
parameter, matching the original effect-controller workflow). Order: lcFreq,
lsFreq, lsGain; P1 through P6 frequency/gain/Q; hsFreq, hsGain, hcFreq.
Select the controller destination from the running app or CLI (this MIDI field
uses the native **0..19** track index):

```sh
python tools/aion.py midi eqTrack --data '{"track":19}'
python tools/aion.py midi learn --data '{"target":97}'
python tools/aion.py midi cancelLearn
python tools/aion.py midi clear --data '{"target":97}'
python tools/aion.py midi save
```

Target 97 is P1 gain. Send a CC to learn it; its first packet is consumed, then
later values apply continuously, including zero. Right-click the corresponding
EQ slider to learn, Shift+right-click to clear, Escape or ten seconds to cancel.
Mappings use original slider bounds, clear the preset name to Custom, and do
not enable bypassed EQ or trigger transport. The selected tab and mappings
persist in native state and keep working without an editor. Existing channel
filters/conflict rules apply; physical controller verification remains separate.
CC120/123 retain the existing native panic behavior and cannot be learned as EQ.


### Factory chain presets

```sh
python tools/aion.py chain 1 presets
python tools/aion.py chain 1 preset --name "Master Glue"
python tools/aion.py chain 1 preset --name "Vocal Air"
python tools/aion.py chain 1 get
```

Factory chain presets change routing order only. They do not enable effects or
load effect parameters. `presets` returns the 27 validated names/canonical
orders; unknown names are rejected without changing the chain.

### Factory loop FULL PRESET

```sh
python tools/aion.py fullpreset 1 list
python tools/aion.py fullpreset 1 apply --name "Voice (Lead)"
python tools/aion.py fullpreset 1 get
```

Track arguments are **1..20**; native indices are **0..19**. `list` returns the
original 21-entry catalog in order with `available`, `status` and `reason`. The
three Machine entries (`Guitar (Noise)`, `Ambient Wash`, `Drone (Deep Space)`)
remain `needsDecision` and are rejected before admission; they are not
approximated.

`apply` sends exactly one native `fullPreset/apply` request carrying the current
`generation` and `--name`, then waits only for that request's own retained
terminal evidence. Admission (`queued`) is not adoption: the command prints
`applied:true` and exits 0 only for its own `status:"ready"`/`accepted` terminal.
A `superseded` terminal keeps `audioReady:true` (the audio commit happened) but
reports `applied:false`; `cancelled`, `busy`, `stale`, `adoptionRejected` and
failure are also `applied:false` with the exact status and no partial rename. An
outcome that never becomes observable before the deadline prints `unconfirmed`
and exits 1. Check the loop state and choose again explicitly if you intend to
retry; the CLI never resubmits a dispatched request.

`get` is read-only. It never admits, renames, prepares a bank or advances a
request ID/serial. It returns:

- `track`, `generation`, `clearEpoch`, `name` and `settings`: the target's current
  stored FX controls/chain, serialized by the same per-track functions
  `snapshot` uses (`signalChain`, `equalizer`, `compressor`, `drives`, `delay`,
  `reverb`, `dusk`, `zigZ`, `griz`, `arp`).
- `fullPreset.pending`, `pendingRequest`, `pendingTarget`: the one in-flight
  request, if any.
- `fullPreset.outcome`: evidence scoped to THIS track -- `phase`
  (`pending`/`terminal`/`none`), `request`, `target`, `generation`, `status`,
  `accepted`, `audioReady`, `callbackSerial`, `settingsMatch` and `lifecycle`
  (`pending`, `current`, `modified`, `reconfigured`, `notAdopted`, `none`).
- `fullPreset.latestTerminal`: the single retained global terminal, always
  labelled with its own `target` and `owned` flag. A terminal owned by another
  track is never presented as this track's outcome.

A historical `status:"ready"`/`audioReady:true` proves that exact request reached
audio; it does not prove the current controls still match it. After a manual or
MIDI edit, a clear, or a reprepare, `settingsMatch` is false and `lifecycle` moves
to `modified`/`reconfigured`; no factory label is implied. A factory label also
requires the editor to have issued that request, so a CLI-driven apply correctly
leaves the original selector unselected (`get` still reports the native name and
settings). Numbers preserve the native 17-digit formatting.

### Gristleizer (G)

```sh
python tools/aion.py griz 1 preset --preset vinyl-crackle
python tools/aion.py griz 1 on
python tools/aion.py griz 1 set --parameter rate --value 7.123456789012345
python tools/aion.py griz 1 set --parameter wave --value 2
python tools/aion.py griz 1 get
python tools/aion.py griz 1 reset
python tools/aion.py griz 1 off
```

G has nine controls (rate, wave, depth, bias, drive, vcfMode, makeup,
slewLimit, mix) and six presets. `vinyl-crackle` reports the stored
`slewLimit=5`; ordinary `set` accepts the panel range 0–1. The snapshot uses
`griz`, `grizBusy`, `grizPending`, `grizReady` and `grizRequestId`.

Delay (D) has development GUI/CLI access to the same native per-loop owner:

```sh
python tools/aion.py delay 1 preset --preset dub
python tools/aion.py delay 1 on
python tools/aion.py delay 1 repeats --mode exact --count 3
python tools/aion.py delay 1 repeats --mode feedback --count 3
python tools/aion.py delay 1 set --parameter repetitions --value 6
python tools/aion.py delay 1 set --parameter time --value 0.375
python tools/aion.py delay 1 get
python tools/aion.py delay 1 reset
python tools/aion.py delay 1 off
```

Use `python3` on Linux where required. Tracks are 1..20. `toggle` also works.
Original parameters: `time`, `repetitions`, `damp`, `mix`, `panSpeed`, `panDepth`,
`sync` (0 or 1). Presets: `default`, `slapback`, `dotted8th`, `dub`, `infinite`,
`ping-pong`, `short-ambience`, `tape-echo`, `rhythmic`. Manual edits select Custom.
Presets restore Feedback mode; `reset` restores defaults and Feedback/count 1,
preserving enabled/bypass. Feedback uses the original Reps decay control;
Exact selects 1–10 feed-forward echoes with a fixed taper and short damping tail.
The count is retained while Feedback is selected. The GUI uses the original
Delay sliders/presets plus the requested repeat mode/count selectors.

Mutations wait for the exact D receipt; an unrelated transport ID cannot prove
success. Before admission, CLI waits for pending restore/edit/clear and owner
crossfade readiness. It never retries an admitted failed action automatically.
Queue/budget/allocation failure or cancellation leaves prior confirmed settings;
inspect `delayBusy`, `delayPending`, `delayReady` and `delayRequestId` in `status`.
Accepted intent is included in immediate native settings saves; stored loop PCM
is still temporary. Physical-controller and listening/device acceptance remain pending.

Right-click the six original Delay sliders to learn a continuous CC;
Shift-right-click clears it and Escape/10s cancels learning. Targets 147–152
are Time, Reps, Damp, Mix, Pan Speed and Pan Depth. They follow the selected loop
tab, as EQ/Arp/drive bindings do. For example:

```sh
python tools/aion.py midi enable --data '{"enabled":true}'
python tools/aion.py midi eqTrack --data '{"track":0}'
python tools/aion.py midi learn --data '{"target":150}'
python tools/aion.py midi cancelLearn --data '{"target":150}'
```

Send a CC after `learn` to assign Mix. The first packet is consumed by Learn;
subsequent values, including zero and same-block messages, apply at their sample
offsets. Existing channel/conflict rules apply. MIDI schema 8 preserves older
IDs/states and appends these six slots. Sync, bypass, mode and count selectors
remain unmapped; Reps controls the stored Feedback value, not the exact tap count.
D MIDI pauses while its owner/restore proof is unavailable, and unresolved
failed-restore intent must be resolved by explicit recovery/clear. Receipt-queue
saturation rejects before changing DSP; `midi.rejected` reports rejection.

Arp Delay now has development GUI/CLI access to its original controls and eight
presets. Commands operate on the same persistent per-loop native graph:

```sh
python tools/aion.py arp 1 preset --preset sync-trip
python tools/aion.py arp 1 on
python tools/aion.py arp 1 set --parameter time --value 0.4
python tools/aion.py arp 1 set --parameter stay --value 1
python tools/aion.py arp 1 get
python tools/aion.py arp 1 off
```

Tracks are 1..20; `toggle` is also available. Parameter names are `time`,
`repetitions`, `mix`, `stay`, `scale`, `sync`, `amplitude`, `range`, `humanize`,
`panSpeed`, `panDepth`. A manual edit clears the preset name. `on` prepares storage
on the worker; CLI success waits for that request's exact Arp receipt, including
failure/cancellation, rather than an unrelated transport acknowledgement. It never
blindly retries an admitted command. Original double values survive native state
round trips; legacy native sessions without an Arp bank load defaults/off.
The native mailbox retains a bounded reply if publishing `response.json` fails
and retries only that publication on a later message tick. It does not execute
the accepted action again. A client timeout still requires inspecting state.

Master timing changes now update active Arp graphs automatically, preserving
their delay/STAY state. A following CLI Arp mutation waits for timing maintenance
before admission and aborts if track ownership changes while waiting.
Arp's nine sliders share continuous MIDI targets 124..132 (Time, Reps, Mix,
Note Vol, Oct Range, Feel, Scale, Pan Spd, Pan Dpt). For example:

```sh
python tools/aion.py midi eqTrack --data '{"track":19}'
python tools/aion.py midi learn --data '{"target":125}'
python tools/aion.py midi cancelLearn --data '{"target":125}'
python tools/aion.py midi clear --data '{"target":125}'
```

`eqTrack` is the existing shared selected-loop command, with zero-based native
track IDs; `arp` commands above use 1..20. Learning consumes its first CC, then
following values apply immediately, including zero. Right-click the GUI slider
to learn, Shift-right-click to remove. Sync/STAY/enable are not slider CC targets.
Busy graph preparation or a full exact-value receipt journal rejects CC edits
before changing audio; it does not silently change persisted originals.
This remains an Arp preview: the requested new-instance organic voicing remains
pending. A control gesture captures the current Master BPM;
the `sync` checkbox selects the existing verified native subdivision behavior.
The chain remains user-editable: omission of A bypasses routing without erasing
its controls, and reinsertion can place it before, between or after other effects.

The compressor commands are:

```sh
python tools/aion.py comp 1 preset --preset drums
python tools/aion.py comp 1 on
python tools/aion.py comp 1 set --values '{"threshold":-24,"ratio":4,"mix":0.5}'
python tools/aion.py comp 1 get
python tools/aion.py comp 1 curve
python tools/aion.py comp 1 reset
python tools/aion.py comp 1 off
```

`comp` tracks are 1-based (1..20). `toggle` is also available. The seven names are
`threshold`, `ratio`, `knee`, `attack`, `release`, `gain` (linear), `mix`.
Presets retain the original computed makeup gain. `reset` restores untouched
original values without changing bypass. Invalid batches apply no controls.
CC targets 117..123 follow that parameter order and the shared `midi eqTrack`
selection (native 0-based index), with the same learn/clear/cancellation commands
above. No second DSP process or product AudioContext is created.

Distortion, overdrive and fuzz also share this processor:

```sh
python tools/aion.py distortion 1 preset --preset tube-warmth
python tools/aion.py distortion 1 on
python tools/aion.py overdrive 1 preset --preset "American Sparkle"
python tools/aion.py overdrive 1 on
python tools/aion.py fuzz 1 preset --preset "Big Muff"
python tools/aion.py fuzz 1 on
python tools/aion.py fuzz 1 set --values '{"gain":35,"bias":0.1,"mix":0.7}'
```

All three accept `get`, `off`, `toggle` and `reset`; reset keeps the current enable
state. Invalid batches change nothing. Fourteen appended MIDI targets 133..146
follow the selected loop tab, without moving earlier binding IDs. Original
control ranges/presets, supported names and model details: [DRIVE.md](DRIVE.md).

For the chain:

```sh
python tools/aion.py chain 1 get
python tools/aion.py chain 1 set CQ
python tools/aion.py chain 1 set QCATFODBVKZG
python tools/aion.py chain 1 reset
```

`chain` tracks are 1-based (1..20). `CQ` runs compressor before EQ; `Q` omits
compressor even when enabled. Q, C, A, T, O and F have native processing; remaining
codes retain their positions for later ports. Lowercase/repeated codes normalize as
in the original manual field. Empty/invalid-only text or `reset` restore the
default. Reordering applies live during overdub, substitute, MULT and scheduled
STOP, as approved by the owner. It does not change captured PCM or a STOP deadline.
Chain presets and custom effects remain unported. Current evidence and limits:
[SIGNAL_CHAIN_MIGRATION.md](SIGNAL_CHAIN_MIGRATION.md).

MERGE also uses the shared loop command:

```sh
python tools/aion.py loop merge 1 1
```

This merges source **Loop 2** into destination **Loop 1**: the destination track
argument is 1-based, while the generic action's numeric `value` retains the
native **0-based source ID**. A queued source is supported before and after graph
construction; its stored audio is copied/mixed without changing its playback grid.
An empty destination stays stopped; an existing destination gains one local/global
Undo entry. The original editor asks whether to clear the source after success.
Declining preserves it. Queued destinations also retain their original playback
grid and source snapshots during the mix. A source and/or destination already
waiting for scheduled STOP also keeps its existing stop deadline; finishing the
worker after that deadline never restarts playback. As with other generic
loop actions, native capture/worker/state guards apply; a rejected command is not
replayed. Raw `clearMergedSource` requires the current destination merge serial,
source identity and clear epoch; clients must not blindly clear a source.

If multiple Standalone instances are running, select explicitly:

```sh
python tools/aion.py --instance INSTANCE_ID status
```

Use the ID returned by `instances`. Ambiguous selection fails without submitting
a command. `instances` lists discovered endpoints, not a guarantee of liveness;
an endpoint left by an app crash may time out. Clean app shutdown removes its
endpoint. The client never kills processes or deletes another instance's files.
Run the client as the same user and on the same OS as the app; cross-OS or remote
mailbox access is not supported.

`request` exposes every existing native JSON operation without changing its
field conventions, including zero-based native track fields:

```sh
python tools/aion.py request '{"operation":"midiDevices"}'
python tools/aion.py request '{"operation":"midiConfig","action":"enable","enabled":false}'
```

`project save --path ABSOLUTE_PATH.aionp [--name NAME] [--overwrite]` writes a
versioned native archive containing loop audio, names, controls and native state.
Omitting `--name` saves the current shared native project name; an explicit
`--name ""` stores an empty name. A successful explicit name becomes the native
owner unless a newer accepted name edit wins. `project name --name NAME` (or an
explicit empty string) sets that shared metadata without saving, and an accepted
project open adopts the archive name. It waits for the matching save outcome; a
timeout reports an unconfirmed outcome, so inspect `project status` before retrying. `project cancel` cancels an active
chooser, save or inspect before publication; cancellation after atomic save
publication leaves the completed save intact. Existing destinations require
`--overwrite`; without it, a competing file created during writing is also
preserved. The GUI SAVE button uses the same native operation and a destination
picker.

`project inspect --path ABSOLUTE_PATH.aionp` validates a saved archive without
restoring it. It reads the version-1 ZIP within bounded entry/size limits, rejects
unsafe/duplicate/unexpected names, encryption, compression, hash/schema/state/WAV
inconsistencies and non-finite project PCM, and reports a summary (project name,
rate, frame, track/hash identity). The same-rate float32 project PCM is checked
bit-for-bit, including signed zero, subnormals and headroom above 1.0. Files are
never extracted to arbitrary archive paths and the live session is untouched on
success or failure. `project status` exposes the inspect state/request/summary.
`project open --path ABSOLUTE_PATH.aionp [--replace]` restores a saved archive at
the exact current engine sample rate. Without `--replace` it requires an entirely
empty, idle session. With the explicit `--replace` flag it may additionally
replace a fully idle stopped session: every track must be empty or stopped, and
playing, queued, recording, overdubbing, substituting, finalizing, multiply,
pending source/edit/export/save ownership and inconsistent history are refused.
The archive is read once into detached staged PCM/names/controls/APVTS/MIDI/FX/
AFX state, prepares the existing effect storage and deferred effects/AFX
resources off audio, then one core boundary revalidates the admission pins and
adopts prepared FX/AFX plus clips/controls together. Only after that audio
receipt are names, global/MIDI and owner caches applied, with a short bounded
confirmation before `opened` is published. The pins include every stored take's
clear/waveform identity and both Undo/Redo depths; a change while the read,
preparation or confirmation is pending rejects without retargeting a newer
session or discarding its names/settings. Incoming empty track IDs clear the old
names, PCM, history and meters, and the installed session starts stopped at zero.
Nonempty/unsupported-state, rate mismatch, save/inspect conflicts, stale pickers
and archive corruption/OOM/cancel refuse before the commit and leave the live
session untouched; there is no compensating live restore. The command waits for
the matching terminal state; a timeout reports an unconfirmed outcome, so inspect
`project status` before retrying. The GUI LOAD button uses the same native
operation: an empty session opens directly, while a stopped nonempty session
shows an in-page ASCII confirmation naming the archive; REPLACE continues and
CANCEL preserves the session. This slice does not resample, import legacy `.alp`
files or provide autosave/last-project recovery.

`release-stutter`, `cancel-export`, and `export TRACK FILENAME.wav [--format pcm16|float32]` expose the
corresponding existing operations. Export retains the native save picker and
current stored-clip identity validation; it is not unattended rendering. Export defaults to PCM16; `--format float32` writes format-3 IEEE float. Raw loop
requests retain the native generation/expiry requirements. The named `loop`
command obtains a current generation, submits once and waits for that exact
native request outcome. It fails if the audio owner rejects it or a concurrent
controller advances past its outcome before it can be observed. `applied:true`
means the engine accepted the action, not that recording/finalization/export has
finished. Inspect `status` for those longer workflows.

### REAPER single-loop export

```sh
python tools/aion.py reaper export 1 --output "C:/Exports"
python tools/aion.py reaper export 20 --output "C:/Exports/My Loop.rpp"
```

This writes exactly one `.rpp` and one relative media `.wav` for a committed,
stopped loop. The project stores the committed session BPM and sample rate, the
loop name as the track/item name, and the loop length. The loop's Start phase is
the item's REAPER source offset (`SOFFS`) with `LOOP 1`, so one complete cycle
plays from the same phase; the item is at the project origin. The directory form
derives `loop-NN-<safe-name>.rpp/.wav`; an explicit `.rpp` path uses that name and
its parent directory. Existing destinations are refused, never overwritten.
Names are UTF-8 with quote/backslash/newline handling; the command does not add a
GUI panel, DSP work or saved-state fields. REAPER has no backslash escape in RPP
tokens, so backslashes stay literal and embedded quotes use an alternate RPP
delimiter; a newline is written as the visible `\n`. Inspect `status` for
`reaperExportState`/`reaperExportStatus` if the CLI reports an unconfirmed
outcome.

### REAPER complete-performance export

```sh
python tools/aion.py reaper export-performance --output "C:/Exports"
python tools/aion.py reaper export-performance --output "C:/Exports/Set.rpp"
```

This writes one `.rpp` containing every committed, stopped loop as its own
track/item, plus one relative media `.wav` per included loop. Tracks appear in
slot order (`loop-01-...`, `loop-02-...`) and keep their loop name, full committed
length, and Start phase as `SOFFS` with `LOOP 1`; each item is at the project
origin. The project stores the session BPM and sample rate, and every media path
is relative to the `.rpp`. Immediately after each track `NAME` it also stores the
committed loop mixer state as `VOLPAN <gain> <pan>` (gain 0..2 where 1 is unity;
pan 0..10 where 5 is centre, emitted as REAPER's -1..+1 with 0 at centre) and
`MUTESOLO <mute> <solo> 0`. REAPER 7.82 reads the
two-token `VOLPAN` form with the project-default pan law (`D_PANLAW=-1`) and
normalizes it to `-1 -1 1` when saving; the emitted gain and pan are preserved
exactly. Track mixer state is `MUTESOLO`, with the mute and solo flags; a bare
track-scope `MUTE` is item state that REAPER ignores, so exports before this
repair opened unmuted. Genuinely unused slots are skipped.
The export is
refused atomically when the session has no committed loops, when any used slot
is playing, recording, finalizing, armed, stuttering, stop-pending or otherwise
uncommitted, or when the project or any derived media destination already exists.
The directory form uses `performance.rpp`; an explicit `.rpp` path names the
project and keeps media beside it. Names use the same UTF-8/quote/backslash/
newline handling as the single-loop form. Inspect `status` for
`reaperExportState`/`reaperExportStatus` and `media` for the media path list if
the CLI reports an unconfirmed outcome.

### REAPER completed master-take and stem export

```sh
python tools/aion.py reaper export-master --output "C:/Exports"
python tools/aion.py reaper export-master --output "C:/Exports/Set.rpp"
python tools/aion.py reaper export-master --output "C:/Exports/Set.rpp" --overwrite
```

This is the offline REAPER project export for the latest completed saved
`RECORD MASTER` take, not a render of the current session. It reuses the exact
finalized saved take and stem WAV PCM (no DSP, re-render, resampling, mastering
or normalization): the performed unmastered master mix plus the complete aligned
EXP INPUT and EXP ALL stem set that were saved with that take (InputId 0 DRY/WET,
loop track DRY/WET pairs, drone DRY/WET pairs and sampler DRY/WET pairs in their
stable snapshot order). All media are the existing canonical format-3 stereo
32-bit IEEE float WAVs with the take's exact frame count and capture sample rate,
copied through bounded message-worker temporaries; the take and stems on disk
are never modified. It does not synthesize missing stems, add hosted instrument
tracks, apply mastering, write `.trk` replay data or create a live REAPER host or
MIDI-clock integration. External REAPER/DAW loading and playback validation are
separate host work and are not implied by this command.

The directory form writes `master-performance.rpp`; an explicit `.rpp` path names
the project and all media stay beside it with that project base. Media names are
derived deterministically: `<base>.wav` for the performed master and the existing
saved-stem naming `<base>.input0-dry.wav`, `<base>.input0-wet.wav`,
`<base>.loop<id>-dry.wav`, `<base>.loop<id>-wet.wav`,
`<base>.drone<id>-dry.wav`, `<base>.drone<id>-wet.wav`,
`<base>.sampler<id>-dry.wav`, `<base>.sampler<id>-wet.wav`. The deterministic
`.rpp` has one track/item per file in stable order (Master, Input 0 DRY/WET, loop
pairs, drone pairs, sampler pairs), each with relative `FILE` path, `POSITION 0`,
`SOFFS 0`, `LOOP 0` and `LENGTH` equal to the take's exact frame duration, with
the project `SAMPLERATE` set to the saved take capture rate and `TEMPO` from the
current session. Existing project or media destinations are refused unless
`--overwrite` explicitly authorizes replacing the complete set; overwrite stages
backups and rolls back on failure. Missing, in-progress or invalid saved take
files are refused; canceled/stale choosers, editor close and injected
write/publish failures roll back publication and remove temporaries, while
cancelling an active write (including an overwrite after backups are staged)
restores any previous set. Cleanup after publication is best-effort: a cleanup
failure returns an explicit recovery error for manual cleanup and may leave
surviving published media files (for example read-only media on Windows), while
the project file is not published and later media are still removed. Inspect
`status` output (`reaperExportState`,
`reaperExportStatus`, `project`, and the `media` list) if the CLI reports an
unconfirmed outcome. This export does not change visible UI, saved-state schemas
or existing loop/single-loop REAPER exports.

### RECORD MASTER (first delivery)

```sh
python tools/aion.py master record --output "C:/Exports/Set-master.wav"
python tools/aion.py master status
python tools/aion.py master stop
python tools/aion.py master save --output "C:/Exports/Set-master.wav"
```

The existing project/menu `[M]ASTER REC` button and `M` key start capture
immediately on one press into a unique local take directory (under
`Aion-Looper/MasterTakes` in the platform application-data directory); no
destination picker opens before capture. The next press stops and finalizes the
complete local take. `masterRecord` action `start` with `local: true` is the
shared GUI request; the explicit `master record --output` path still records
directly to an authorized destination. `master stop` stops at an exact sample
boundary and waits for the finalized file. Explicit save/export after stop is
`master save --output` (or the `masterRecord` `save` request, with `choose: true`
for the native destination dialog): the existing `EXP MASTER`, `EXP INPUT` and
`EXP ALL` project controls open that save chooser for the completed local take.
It copies the finalized master plus all aligned stems transactionally to the
chosen `.wav` base, refuses existing destinations/derived stems unless overwrite
is authorized, and keeps the completed local take recoverable if the save is
cancelled or fails. The save-chooser selection authorizes replacing the chosen
master and its derived stems consistently; a cancelled/failed save clears stale
outcome/export fields while keeping the completed take. Snapshot
fields report `masterRecordLocal`, `masterRecordLocalDirectory`,
`masterRecordSaveBusy`, `masterRecordSaveOutcome`, `masterRecordExportPath` and
`masterRecordExportStems` in addition to the take path/stems. No second recorder
or DSP graph exists. Capture is the performed input+loop mix after loop gain/pan/
mute and the MASTER fader, before the output limiter, and excludes the metronome
and count-in. The first delivery writes canonical format-3 32-bit IEEE float WAV
without normalization or limiting, so headroom above 0 dBFS is preserved; it is
deliberately labelled unmastered and is not the future maximized EXP MASTER.

Each take also writes the approved InputId 0 dry/wet EXP INPUT stems beside the
master destination as `<master-base>.input0-dry.wav` and
`<master-base>.input0-wet.wav`, in the same rendered sample frames and with the
exact take duration. DRY is after source/channel selection and before input
trim, FX, fader, pan and mute; WET is after trim/empty FX and before fader, pan,
mute, solo and monitor. Input mute, monitor-only solo, `inputMonitor` and monitor
level never gate the stems. `master stop` and `master status` report `stems`
entries with stable `inputId:0`, `tap` and `path`; snapshots expose the same
`masterRecordStems`. `--overwrite` authorizes replacing the complete set for the
direct record path; its native chooser covers the selected master destination
and rejects an existing derived stem rather than silently replacing it, while
the explicit completed-take save chooser authorizes replacing master and derived
stems as one set. The audio callback
writes only to prepared
bounded storage; the message timer drains it to temporary siblings and publishes
the complete master + stem set after successful header finalizes. Disk/write/
header/finalize/publish failure, prepared-storage overflow or an explicit cancel
deletes the temporaries and never leaves a partial set; a failed authorized
overwrite restores the previous set. A take stops automatically at 30 minutes or
the float32 WAV frame ceiling. Live input is part of the performed mix only while
native monitor is enabled, but unmonitored non-muted input remains in the master
take and both stems. Only InputId 0 exists and its input FX slot is empty, so
`WET = trim * DRY`.

When a take starts, every currently audible committed loop track (playing,
stopping, overdubbing, substituting or multiplying with committed clip length
and waveform identity; stopped, empty, armed and uncommitted tracks excluded)
also gets two sibling stems: `<master-base>.loop<trackId>-dry.wav` and
`<master-base>.loop<trackId>-wet.wav`, with stable zero-based loop `trackId`
(0..19). Loop DRY is the loop source bus before its FX chain; loop WET is after
the complete loop FX chain and before loop fader, pan, mute, solo and queued gain
gating, so mute/solo/fader changes remain remixable. All files share the exact
master take frame range and hard cut. `masterRecordStems`/`stems` appends loop
entries `{trackId, tap, path}` after the input 0 entries; the saved status and
native GUI status report the loop-stem count. Loop stems require the same
explicit overwrite authorization as input stems and join the same temporary
write, finalize, backup, atomic publish, rollback and failure cleanup set; the
audio callback performs no allocation or I/O.

Active committed drone tracks (`playing` transport intent at admission;
armed starts retain that intent, while stopped/stopping drones whose stop
request cleared it are excluded) also get sibling stems
`<master-base>.drone<droneId>-dry.wav` and `<master-base>.drone<droneId>-wet.wav`
for stable zero-based `droneId` (0..19). `masterRecordStems`/`stems` appends
`{droneId, tap, path}` entries after loop entries, and all files join the same
exact take frame range, hard cut and complete transactional overwrite/failure/
rollback/cleanup set. Drone stems reuse the existing native per-drone audio bus
taps: DRY is the pre-FX drone bus and WET is its post-FX output. Unlike loop
stems, the existing native drone synth applies its volume, pan and mute controls
on that bus before the FX chain and has no separate post-FX fader/pan/mute;
exclusive drone solo uses the same native bus gain and silences excluded drones;
therefore both stems inherit the existing pre-FX volume/pan and a muted or
solo-excluded active drone writes aligned silence, preserving unchanged live
drone playback and sample-exact drone export behavior.

Active committed native sampler tracks (`playing` transport intent and an
immutable committed clip at admission; stopped/empty samplers excluded) also get
sibling stems `<master-base>.sampler<samplerId>-dry.wav` and
`<master-base>.sampler<samplerId>-wet.wav` for stable zero-based `samplerId`
(0..9). `masterRecordStems`/`stems` appends `{samplerId, tap, path}` entries after
drone entries, and all files join the same exact take frame range, hard cut and
complete transactional overwrite/failure/rollback/cleanup set. Sampler stems
reuse the existing native sampler voice pass. DRY is the pre-FX per-track source
bus after clip interpolation/rate/loop/start and the non-destructive chain
Reverse flag, before the per-track FX chain and before gain ramp/volume/pan/
mute/solo. WET is the actual post-FX output before that same gain/pan/mute/solo
stage, so present sampler effects produce distinct aligned DRY/WET pairs while
an empty or neutral default (all-disabled) chain remains the exact source-bus
pair. Sampler volume, pan, mute and
solo remain live-output controls and still write full-length unaffected source
stems, matching the loop/input remixable-stem contract. EXP ALL beyond these
sampler tracks and hosted instrument tracks, mastering/normalization, `.trk`
replay, a common multi-export timeline and physical device/listening checks
remain separate.

### Native drone FX chain and B Reverb

The shared `drone` request exposes the per-drone regular FX chain (`chainGet`,
`chainSet`, `chainPreset`, `chainPresetById`, `chainReset`), while
`python tools/aion.py drone get ID` reports each drone's accepted chain,
`signalChain`, `fxMask`, `delayPending`, `reverbPending`, `delayRestoreRefused`,
`reverbRestoreRefused` and `arpRestoreRefused`. New drones and legacy state missing chain data start
with the neutral canonical order `QCATFODBVKZG` (all effects disabled/bypassed),
so the displayed and native orders agree on the first effect edit. `chainSet`
edits order and/or one regular effect:

```sh
python tools/aion.py request '{"operation":"drone","action":"chainSet","id":0,"order":"QB","effect":"reverb","enabled":true,"preset":"hall"}'
python tools/aion.py request '{"operation":"drone","action":"chainSet","id":0,"effect":"reverb","values":[1,0.4,2.5,1.8,5300,0.02]}'
```

An effect-only `chainSet` preserves the current order (canonical default, custom
or explicitly empty); it never materializes the default onto an explicit empty
chain. `chainSet` with `order:""`, and `chainReset`, remain explicit exact
bypass and roundtrip unchanged through saved state; custom orders and legacy v1
(`Chain`-less) neutral defaults stay compatible. Legacy v4 states whose saved
`signalChain` is nonempty while the native `Chain` order is still empty (saved
before this repair) reconcile to that displayed canonical/custom order on load;
the shared regular drone checkboxes and effect panels carry their target's
revision-fenced current order with every edit and heal only the same legacy
mismatch. Explicit empty, custom matching, optimistic and stale views stay
unchanged.

Drone B uses the shared convolution Reverb kernel with prepare-time IR/FFT
storage; `preset` accepts the shared room names or integer IDs, manual values
clear the preset identity while preserving the room, and reset restores studio
defaults while retaining the enable flag. Shape changes (duration/decay) use a
bounded off-audio replacement candidate adopted before the chain publishes it;
stale-revision, malformed/out-of-range or Machine-engine chain edits reject
atomically, while export/solo requests retain their generation/expiry fences.
Drone A uses the shared `ArpDelay` kernel, `ArpSettings` controls/presets and
prepare-time ring storage for every stable drone ID. `effect: "arp"` (or
`"arpDelay"`) accepts the shared preset names or IDs, the eleven control
`values`, `voicing: "original"|"loose"` and `reset: true`; parameter edits are
live and allocation-free, while disable/clear resets the tail and returns exact
dry output. Enabling A when this session's prepare-time Arp storage is
unavailable rejects atomically with a fresh-audio-prepare error (and copy to
such a target rejects); saved enabled A restored in that state is honestly
disabled with `arpRestoreRefused` until an accepted edit/copy or a later
prepare/reload can render it. A failed enabled A never silently bypasses to dry
audio. `DroneState` v6 persists the optional `arp`, `arpEnabled`, `arpPreset`
and `arpVoicing` Chain fields; older states load disabled neutral Arp defaults,
and malformed fields reject atomically. Known unsupported drone letter `V` stays
as canonical chain metadata, reported unavailable in presets/UI; the embedded
drone panel also still marks `A` unavailable because its visible controls are
unported, while this shared native CLI/state path renders A. Arp settings follow
the shared chain order and presets, dry/wet export and `RECORD MASTER`/EXP ALL
drone stems; solo/mute/loop-solo gating remains after FX as before.

```sh
python tools/aion.py request '{"operation":"drone","action":"chainSet","id":0,"effect":"arp","enabled":true,"preset":"maj-chord"}'
python tools/aion.py request '{"operation":"drone","action":"chainSet","id":0,"effect":"arp","values":[0.4,2,0.5,0,2,0,1,1,0.35,0,0.8]}'
```

### Native drone dry/wet WAV export

```sh
python tools/aion.py drone export 0 Drone_1.wav
```

The existing drone card WAV control and this CLI command share one native
`drone`/`export` request (`id`, `generation`, `expiresAt`, suggested `.wav`
filename). The worker renders that drone's current notes, sequence, synth
parameters and FX chain in isolation through the native `DroneBank` for the
session grid duration (`bars * numerator * 60 / bpm`) plus three seconds of tail
at the current sample rate. At most 8,388,608 frames are accepted; longer
requests fail without opening a chooser. Output is canonical stereo 16-bit PCM
WAV.

The chosen destination is the wet WAV and the dry pre-FX companion is written
beside it as `<stem>.dry.wav` (for example `Drone_1.dry.wav`). Both files are
written to temporary siblings and published atomically with rollback: a failed
one-file write, missing/invalid folder or broken sibling never replaces the
previous pair. Choosing an existing wet destination authorizes replacing both
existing siblings; an existing dry sibling without a wet destination is refused.
Cancel/error/overwrite handling and the `exportBusy`/`exportStatus`/
`exportFilename` snapshot fields are shared with loop WAV export, with the
published pair exposed as `exportDryPath`/`exportWetPath`. Audio generation
changes during rendering or an open chooser cancel it and stale callbacks
cannot write; expired or generation-mismatched requests are rejected at
admission. Export never mutates live synth/note/chain/transport state and adds
no audio-callback allocation or file I/O. Device/listening and OS-dialog button
behavior remain separate checks.

### Native drone solo

```sh
python tools/aion.py drone solo 0
```

The existing drone rack SOLO control and LIVE mixer `live_mm_solo_d_<id>`
button dispatch the same shared `drone`/`solo` request (`id`, `generation`,
`expiresAt`, optional boolean `value`; omitted toggles). Only one drone is
soloed at a time: repeating the same drone clears it and selecting another
drone transfers the solo. A muted drone stays silent even when soloed, while
other drones are silenced; the soloed drone keeps its sequence/voice
processing. A loop solo silences every drone, starting a loop solo clears an
accepted drone solo, and starting/transferring a drone solo stops any loop solo
and silences loops. The transient solo id is reported as snapshot
`droneSoloId`, per-drone `solo`, and drone-get fields; it is not saved and
project/host restoration clears it. Commands require current prepared audio
and reject stale generation/expiry, invalid ids/types, or unprepared audio
without mutating state. Runtime live controls remain the reference drone rack
and LIVE mixer controls (no new widget or DSP path).

### Native drone percussion models

Dedicated percussion synthesis is available through the same shared `drone`
request, CLI and the single per-drone `MODEL` dropdown (`Analog`, `Kick`,
`Snare`, `Metal`, `Texture`, `Natural`):

```sh
python tools/aion.py drone param 0 model kick
python tools/aion.py drone param 0 pitchAmount 18
python tools/aion.py drone param 0 strike 0.65
```

`drone param ID KEY VALUE` sends the native `{"operation":"drone","action":"param",...}`
request (the value accepts JSON numbers/booleans/strings or plain model names).
`model` accepts `analog`/`0` (the unchanged default analog voice), `kick`/`1`,
`snare`/`noise`/`2` and `metallic`/`metal`/`modal`/`3`. The appended bounded
percussion parameters and defaults are `strike` (0..1, 0.55), `pitchAmount`
(0..48 semitones, 18), `pitchDecay` (0.001..2 s, 0.035), `ampDecay`
(0.005..5 s, 0.4), `tone` (0..1, 0.6), `brightness` (0..1, 0.55),
`variation` (0..1, 0.25) and `modal` (0..1, 0.55). They reuse the existing step
pitches/gates/velocities, scale/tuning table, volume/pan/mute, `drive` and
`noiseType`, note generation, CLR, complete copy, FX chain and dry/wet export or
stem buses; existing analog-only controls and presets keep their meanings.

`DroneState` v5 adds these parameters as optional drone attributes; older v1-v4
states and projects default to the neutral analog model, while malformed or
out-of-range values reject atomically. Snapshot `params` reports all values and
the same command works for every stable drone ID; DroneId 0 is the validated
production percussion playback target. Listening and physical-device checks are
separate.

### Native drone evolving-texture model

The bounded evolving-texture synthesis model is selectable beside the existing
models through the same shared `drone` request and CLI:

```sh
python tools/aion.py drone param 0 model texture
python tools/aion.py drone param 0 textureMorph 0.35
python tools/aion.py drone param 0 textureMotion 0.60
python tools/aion.py drone param 0 textureGrain 0.45
```

`model` also accepts `graintable`/`grain`/`wavetable` or `4`. Four fixed-size
wavetables and three overlapping Hann grains run from construction-time storage
with a slow morph sweep and grain windows that evolve independently of note
pitch, while the pitched layer still follows the shared drone scale/tuning
table. The appended bounded controls are `textureMorph` (0..1, 0.35),
`textureMotion` (0..1, 0.30) and `textureGrain` (0..1, 0.45). They reuse the
existing notes/gates/velocities, tuning, volume/pan/mute, solo, ADSR, drive and
dry/wet export or stem buses; they are inert for analog and percussion models and
do not change existing presets.

`DroneState` v6 persists the appended texture parameters while v1-v5 states and
projects load the neutral analog defaults; malformed or out-of-range values
reject atomically.

### Native drone natural skin/wood model

The bounded natural struck-skin/wood percussion model reuses the existing
percussion controls through the same shared `drone` request and CLI:

```sh
python tools/aion.py drone param 0 model natural
python tools/aion.py drone param 0 strike 0.65
python tools/aion.py drone param 0 modal 0.55
```

`model` also accepts `skin`/`wood` or `5`. A short strike excitation and noise
transient, a tension-swept skin fundamental plus upper membrane modes and short
wood-bar body modes follow the shared drone scale/tuning table. Existing
`strike`, `pitchAmount`, `pitchDecay`, `ampDecay`, `tone`, `brightness`,
`variation`, `modal`, `noiseType`, `noiseMix`, `volume`, `pan` and `drive`
controls stay applicable with velocity-aware brightness/tone and deterministic
bounded variation. Factory presets are grouped under `Natural`. `DroneState` v7
appends this model value over the same controls; older v1-v6 states and projects
load unchanged neutral defaults and malformed/out-of-range values reject
atomically. Notes, gates, CLR, copy, mute/solo, FX chain, dry/wet export and
stem routing remain shared; listening and physical-device checks are separate.

### Drone model dropdown, model-aware presets and user library

Every drone card and its compact LIVE card reuse the existing ASCII synth panel
and per-track transport/FX links. The rack card exposes one `MODEL` dropdown
per drone; there are no duplicate model buttons or fake controls. Selecting a
model shows only applicable existing engine parameters: Analog keeps all
original controls, Kick/Snare/Metal/Natural expose strike, pitch, body/modal,
decay, tone, brightness, drive and variation where the model uses them (Snare
and Natural add noise type/mix), and Texture exposes morph, motion, grain, tone,
brightness, drive, variation and ADSR. NOTES, gates, velocities, CLR, copy, tuning, scale,
rate, FX chain/settings and other tracks stay independent of sound presets.
Changing or recalling a sound preset never touches the FX chain or full
presets. The compact LIVE card carries one preset selector and exactly three
model-relevant performance controls (Analog: cutoff/res/drive; Kick:
strike/pitch/decay; Snare: strike/tone/decay; Metal: strike/body/decay;
Texture: morph/motion/grain; Natural: strike/tone/body).

The native catalog exposes the original 23 analog factory presets first, with
their exact names, values, order and group metadata (`Ambient/Drone` 7,
`Rhythm/Perc` 11, `Bass/Lead` 4, `FX/Other` 1; `Dark Kick` and all original
percussion presets remain Analog), followed by model-specific factory presets
(grouped `Kick`, `Snare`, `Metal`, `Texture`, `Natural`). Each catalog entry reports
`model` (0..5) and `modelName`. The PRST menu renders real `<optgroup>` menus
in catalog order and appends `User/Other` when populated; user presets retain
their model rather than being mixed with factory names.

User presets capture the full sound (model + all percussion/natural/texture and analog
sound parameters; notes, sequence timing/scale, transport and FX are excluded).
Legacy 26-value `DroneState` v6 user presets load as Analog and remain
applicable; new saves write all 38 values with the same stable IDs, bounded
capacity and exact state roundtrip. A pre-change saved user preset whose name
matches one of the added factory names (for example `Sub Kick` or `Noise
Snare`) still loads with its exact ID, name, 26-value Analog sound and
remembered drone label, and survives project/host saves. Native lists and the
grouped PRST catalogs expose it under `User/Other` alongside the same-named
factory preset as a distinct selectable entry (user entries use a stable
`user:<id>` option value only when their label collides); applying either uses
the exact factory name or user ID. New `userPresetSave` and a rename to a
different factory name still reject the collision atomically, while confirming
an unchanged legacy name is a no-op. `userPresetList`, `userPresetSave`,
`userPresetApply`, `userPresetDelete` and `userPresetRename` share the native
revision/time/generation fences:

```sh
python tools/aion.py drone preset 0 "Sub Kick"
python tools/aion.py drone user-preset-save 0 "My Kick"
python tools/aion.py drone user-preset-apply 0 1
python tools/aion.py drone user-preset-rename 1 "My Kick Renamed"
python tools/aion.py drone user-preset-delete 1
```

The existing SAVE/LOAD controls and the RENAME button use the same shared
path; rename keeps the stable ID and sound parameters, updates remembered drone
labels and advances only the library revision. Native catalog/model metadata is
also exposed through `drone presets`, `drone get` and the snapshot
(`droneUserPresets` entries include `model`); no audio callback allocates or
locks, and OS/device listening checks remain separate.

`load TRACK FILE.wav` imports an empty loop's PCM. The native import slice accepts
RIFF/WAVE signed PCM16, PCM24 or format-3 32-bit IEEE float, mono or stereo, at the
current engine sample rate (8 kHz through 384 kHz). Conversion between 44.1 and
48 kHz is supported by offline band-limited preparation; other mismatched
rates are not resampled. It rejects other formats, bit depths, channel counts and
sample rates, files whose raw length exceeds 64 MiB, and decoded audio longer than
the session pool. Imported audio is stored as float; same-rate float samples are
preserved exactly, including signed zero and finite headroom above 1. Conversion
filters the samples and rounds duration to the nearest output frame, half up;
it uses a centred 161-tap Kaiser-windowed sinc with zero-padded edges, a passband
through 90% of the lower Nyquist and a stopband from 98%. No clipping or amplitude
normalization is applied. Supported input headroom is |sample| <= 16.0; filtering
can produce transient overshoot. Any nonfinite input sample or |sample| > 16.0
rejects the whole import as a terminal error without partial installation, never by
silently normalizing or clamping. A later WAV export defaults to the existing 16-bit
PCM encoder, so a 24-bit or float import is not a byte-identical PCM16 roundtrip;
use --format float32 to preserve float bits and headroom. The target must be empty and the saved clear
epoch must still match. Import is stopped/start0,
preserves the target's FX and mixer settings, and returns admission (inspect
`status` for `loadBusy`, `loadStatus` and the committed waveform identity). The
GUI uses the same operation through its native picker; `request` can submit
`loadLoop` directly with `track`, `path`, `generation` and `clearEpoch`.

Preparation is asynchronous: existence, size and format failures are terminal
`loadStatus` values (file not found, empty file, too large, unreadable, unsupported
WAV format/bit depth/channels/rate, nonfinite/out-of-range float, longer than the
pool, or out of memory) and never install partial PCM. A successful admission is only the start of work; poll
`status` for the committed waveform/length or the terminal error. Only one import
runs at a time; a new `loadLoop` while one is working is rejected as busy rather
than joining it.

A successfully loaded file names an empty/default `Loop ` label from its filename,
removing only a final `.wav` suffix. Custom labels and names edited while loading
are preserved. Naming waits for matching source telemetry; a stale completion
cannot name a cleared or replacement loop.

One audio-published cancellation barrier covers the picker intent, background
read/decode, queued admission and audio adoption. GUI/CLI STOP ALL, native MIDI
Stop (0xFC) and native CC120/123 panic publish it; audio reconfiguration also
retires older admissions. Editor close and explicit `cancelLoad` cancel the
picker/preparation directly. A request admitted before the barrier never installs,
even if it was paused before reaching the audio owner, and a picker completion
that began before the barrier cannot start a fresh uncancelled import. A load
admitted after the acknowledged barrier uses the new revision and proceeds
normally. DEL/clear still retires the target through its clear epoch.

```sh
python tools/aion.py load 1 take.wav
```

Apply, Q, nudge, Speed, RTRG, NORM, MULT and local Undo/Redo convenience commands
wait for their target to leave `finalizing` **before submission**, using a three-second admission
deadline. Generation changes, track deletion or an expired admission deadline
return `applied:false` without submitting that action. Existing mailbox lock and
response timeouts can add elapsed time; a late snapshot cannot authorize an
expired gesture. An intervening controller can still change the state after the
snapshot: native state guards then reject it explicitly, with no automatic replay.
Raw `request` bypasses this client wait and keeps the native guards. Global Undo/Redo
wait for all finalizing tracks, then let the audio owner select the current global
history target. Clearing any track during that global wait cancels admission.
MULT retains its original local-only history behavior; this wait does not create
a global history entry.

```sh
python tools/aion.py loop applyStart 1
python tools/aion.py loop quantizeStart 1
python tools/aion.py loop nudgeStart 1 -1
python tools/aion.py loop speed 1 0.5
python tools/aion.py loop retrigger 1
python tools/aion.py loop normalize 1
```

Pan uses the original integer range **0..10**, with **5** at center; volume uses
**0..2**. Speed and other state-dependent controls keep their native restrictions.

RTRG uses the same action as the original button and `/` shortcut. A stopped
loop, an unborn queued PLAY, or a loop with STOP pending starts immediately,
retiring its old start/stop and temporary STUT/Start events. An already healthy
playing or constructed queued source keeps its 5ms replacement timing. Stored
audio and Undo/Redo history are preserved; capture/empty-state guards and the
finalization admission wait above still apply.

Undo/Redo restores stored audio while a constructed queued PLAY has STOP pending,
preserving that source's original start and stop. It also keeps the audio already
playing during a scheduled STOP. The next PLAY uses the restored buffer.

```sh
python tools/aion.py loop undo 1
python tools/aion.py loop redo 1
python tools/aion.py loop undoGlobal
python tools/aion.py loop redoGlobal
```

Unported drone/sampler tracker columns/FX and remaining persistence/routing
features are not implemented by the CLI. Sampler tracks and their regular FX
chain, InputId 0, loop FX, drone synth/export and native loop-target tracker
song, editing and transport commands share the native command layer described
above. Native tracker commands are documented in `docs/TRACKER.md`; GUI and CLI
`.trk` import share the bounded native validation/pruning load action, including
stop/reset/select while playing and retained pause/resume cursors. Tracker
`.trk` load sends the complete document in one request, so the 32 KiB request
and 2 MiB reply bounds below apply explicitly: oversized files or replies fail
with clear byte-limit errors and leave the live song unchanged (see
`docs/TRACKER.md`). Unknown operations are rejected. Newly ported features must
extend the shared native command layer and CLI coverage together.

## Results and transport

Successful command results are JSON on stdout. Exit 0 means native success;
exit 1 means a native rejection or unconfirmed loop outcome; exit 2 means CLI
usage, discovery or transport failure. Raw `request` returns native acknowledgments
unchanged, including `queued:true` where applicable. A queued acknowledgment alone
does not prove successful audio-side application. Shell argument errors use
normal argparse diagnostics on stderr.

The local protocol is version 1, with a private per-instance directory/token,
random request ID and bounded deadline. Requests are limited to 32 KiB, replies
to 2 MiB and JSON nesting to 32 levels. Clients serialize through a kernel-owned
file lock; process exit releases the lock. The app claims one request per 25ms
message tick, parses it and invokes the existing handler on the message thread.
No command file, JSON or CLI work runs on the audio callback. This polling
transport is for control, not sample-accurate MIDI or realtime automation.

The most recent dispatched native request's result is cached for an immediate
same-ID reply retry. The client does **not** automatically resubmit commands.
An unanswered command can already have executed: after timeout, inspect status
before retrying a mutating action. Timeout is not cancellation; a command already
accepted into the native queue may still execute when paused audio processing
resumes. Every request has an expiry checked before
invoking the handler. Reply-read sharing violations during Windows replacement
are retried within the original response deadline, without resubmission.

Set `AION_CLI_DIR` to the same **absolute directory** in both app and CLI processes
to override discovery, or use client `--root` to point to the app's directory.
Defaults are the user's application-data directory under `Aion-Looper/cli`.
Each app instance owns only its generated subdirectory and fixed mailbox files.
No network port is opened. Keep runtime files outside the reference/UI folders.

Windows/Linux native tests run external Python CLI processes against isolated
production processors with synthetic audio and the actual JUCE message loop.
They do not prove physical device behavior, OS audio-driver latency, DAW/plugin
control, Apple operation, or full migration parity. See VALIDATION.md for executed
results and remaining validation.

NORM accepts a queued loop with committed audio before or after its graph
callback. It retains the original play receipt and start grid; normalization does
not itself create a source. The existing asynchronous worker commits new PCM;
use `status` to distinguish acceptance, finalization and playback. Sources take
the PCM committed at construction; reversed snapshots remain independent. The
command controls the running session and does not create a second audio engine. A loop
awaiting scheduled STOP also accepts NORM. Its current stop/phase deadlines and
history remain intact; a worker result arriving after STOP never restarts it.
Forward sources observe normalized stored PCM; already constructed reversed
sources retain their own snapshot until source replacement.

## History during scheduled STOP

`loop undo TRACK`, `loop redo TRACK`, `loop undoGlobal` and `loop redoGlobal`
also accept loops awaiting scheduled STOP. Stored PCM/history change immediately;
the already sounding source (including its old length/direction) and original
stop deadline continue. A new play uses the restored buffer. The original local
and global buttons share this processor behavior; global buttons also reflect
already-supported queued history. Growth that cannot fit storage is rejected
without changing PCM, history or source ownership.

## Queued history

`loop undo TRACK` and `loop redo TRACK` now also work while PLAY is queued and
its independent source callback has not run. They restore stored audio and
history depth without changing the original start grid or callback deadline.
The callback uses the restored buffer, including its new length and current
direction. After source construction (and while playing), history schedules a
replacement source 5ms after audio-owner admission (not after typing the CLI
command; mailbox dispatch has its own cadence). Existing sources retain their buffers/lengths and
prior stops; the original grid still gates audible output. Global
`loop undoGlobal` / `loop redoGlobal` share the same implementation. Stopped
history does not start playback. Pending-stop queued history remains unavailable.
Storage/event/overlap-capacity rejection leaves PCM, history and sources unchanged.

## Multiply during scheduled STOP

`loop multiply TRACK` doubles stored PCM while the loop awaits scheduled STOP,
even with input available. It adds one local Undo entry; the sounding source,
its old length/rate and any earlier Start event keep their original STOP deadline.
The playhead uses the new stored duration, as in the original interface. The
MULT button and keyboard use the same processor command. Undo/Redo and NORM may
then edit storage without restarting that source. A delayed worker can commit
after STOP but cannot revive playback; allocation/capacity failure preserves
the previous PCM/history. The constructed queued-source case is described below.

`loop multiply TRACK` also accepts a constructed PLAY source with STOP pending
before its initial start. It retains both original start and STOP deadlines,
stays silent until the start, doubles stored PCM/local history and does not
capture input. The original MULT button uses the same command. If STOP resolves
before a delayed worker, its result can commit storage but cannot start playback.
Queued STOP history/RTRG retain their existing eligibility.

## Queued Multiply

`loop multiply TRACK` also doubles a queued loop before its source callback has
constructed playback. It adds one local history entry, retaining the original
PLAY receipt and grid; `loop undo TRACK` / `loop redo TRACK` use that same history.
The native worker builds PCM outside audio processing. A graph callback arriving
during doubling waits in one bounded audio-owner slot until completion, retaining
its original identity. STOP/STOP ALL, DEL, cleanup or prepare still cancel playback.
Allocation/capacity failure retains old PCM/history. After source construction,
input/no-input behavior is described below; an already pending STOP uses stored
doubling as described above.

## Constructed-source Multiply without input

When native input is unavailable, `loop multiply TRACK` uses instant buffer
doubling even after the queued source has been constructed. Existing sources
keep their own PCM/lengths/stops; the original grid gates their output. The worker
commits doubled storage/history only after reserving a replacement source for
5ms after audio-owner completion. Playing no-input doubling uses the same timing.
The GUI/keyboard and CLI share this implementation. OOM or event/overlap-capacity
failure preserves old storage/history; inspect `finalizationFailed` in snapshot.
An already pending STOP uses stored doubling as described above.

## Constructed-source Multiply with input

With native input available, `loop multiply TRACK` starts capture on an already
constructed queued graph, retaining its original audible grid. Recording starts
at the accepted command; crossing the grid starts playback while capture continues.
A second `loop multiply TRACK` or `loop finish TRACK` appends the conditioned take,
adds one local history entry and schedules the replacement source 5ms after worker
completion. Fewer than 128 captured samples leave the old PCM/history unchanged.
Undo/Redo restores the corresponding stored clip. The original MULT/main FINISH
buttons and CLI use this same processor path; no input flag is required from the
client. This is implemented in the native preview; see MIGRATION_CURRENT.md for
executed Windows/Linux coverage and the remaining integration observation.

### Input FX (native EQ, Compressor, Delay, Drive, Fuzz, Reverb, Dusk, ZigZ and Griz backends)

InputId 0 has four bounded placement slots with stable indices 0..3. Implemented
backends are `native:eq` (existing stereo native EQ and its parameter names/ranges),
`native:compressor` (existing native Compressor DSP, fixed 7 parameter names/
ranges, frozen preset names and manual enable/bypass transition),
`native:delay` (existing native Delay DSP, fixed original 7 parameter names/
ranges, frozen 9 preset names and existing manual bypass/no-allocation
transition), `native:drive` (existing native Drive DSP with the fixed
owner-approved distortion `DriveKind`: existing `amount`/`shape`/`tone`/`volume`/
`mix` control names/ranges, frozen 6 `distortionPresets` names and existing
10 ms parameter/bypass smoothing; there is no kind request field or kind UI),
`native:fuzz` (the same existing native Drive kernel with the fixed
owner-approved fuzz `DriveKind`: existing `gain`/`bias`/`tone`/`volume`/`mix`
control names/ranges, frozen 5 fuzz preset names and the same 10 ms
parameter/bypass smoothing; no input-only DSP or second widget catalog),
`native:reverb` (existing native Reverb convolution DSP for the fixed
convolution engine: existing `volume`/`mix`/`duration`/`decay`/`damp`/`predelay`
control names/ranges, frozen 17 convolution preset names/values and existing
control/predelay smoothing and 20 ms prepared-graph crossfade; the regular engine
control stays fixed/disabled to convolution with no machine engine field or kind
UI) and `native:dusk` (existing native
Dusk DSP with its fixed 8 controls `time`/`grainMix`/`grainSize`/`haunt`/
`shimmer`/`verbMix`/`panSpeed`/`panDepth`, existing ranges, frozen 8 preset
names/values and existing control/preset transition behavior; there is no new
DSP, preset set or engine/kind UI) and `native:zigZ` (existing native ZigZ pan
DSP with its fixed 3 controls `rate`/`depth`/`phase`, existing ranges, frozen 7
preset names/values and existing 20 ms control/enable smoothing and
replace-at-now Phase behavior; tempo follows the current BPM and no new DSP,
preset set or widget is added), `native:griz` (existing native Griz DSP with
its nine original controls `rate`/`wave`/`depth`/`bias`/`drive`/`vcfMode`/
`makeup`/`slewLimit`/`mix`, existing ranges, frozen 6 preset names/values and
existing internal ramps; prepared only on the stopped prepare boundary).
The input strip uses the same regular loop-track FX workflow: an FX button, FULL
PRESET (complete input FX settings), CHAIN PRESET (order only), an editable
effect-letter CHAIN field (bounded text, never truncated to four characters) and
one bypass checkbox plus regular effect-label hyperlink per placement (the same
labels/colours as loop tracks; duplicate placements each get their own toggle).
Links select that input's tab in Effects Controls and reveal that placement's
panel. No Reverse control or loop-only effect is added to inputs. All factory
chain presets are listed in full instead of silently filtering out unsupported
letters or over-capacity orders; selecting one that input capacity/backends
cannot represent (input supports up to four of Q C D T F B K Z G) is rejected with an
honest error and no truncated order is sent. Saved input presets also provide
order-only chain recall through `applyChainPreset`.
Input placements use the SAME regular effect presentation components as loop
track FX (`equalizer.js`, `compressor.js`, `delay.js`, `drive.js`, `reverb.js`,
`dusk.js`, `griz.js` and the shared catalog/panel provisioning in `equalizer.js`) through
explicit target adapters carrying `inputId` and `slot`. There is no second
effect catalog or input-only slider/card approximation. Each occupied placement
renders its own regular panel with prefixed unique DOM IDs: the interactive EQ
canvas/band handles/sliders and presets, Compressor curve and controls, Delay
controls, Distortion/Fuzz controls, fixed-convolution Reverb controls, Dusk
controls and Griz controls, plus the regular effect preset selectors for the
backends that store presets. Input EQ has no stored native preset-name/settings field, so its
regular preset selector applies the same native EQ preset values through the
existing input placement `parameters` command while the current values match;
the regular Reset button restores flat native defaults. Repeated placements (for
example two Distortion or two Reverb occurrences) render independent regular
panels. The GLOBAL/FULL preset library stays below the panels; routing and gain
controls stay in the mixer.

`mixer` action `chain`, `inputId:0`, `order:"Q[C1]TC[C1]D"` edits the whole input
chain atomically. Native letters are Q (EQ), C (Compressor), D (Delay),
T (Distortion), F (Fuzz), B (Reverb), K (Dusk), Z (ZigZ) and G (Griz); up to
four native placements and up to sixteen bracketed verified library effect
references may be interleaved in one 256-byte order. References resolve on the
message thread through `core/PluginChain.h`; instruments, unknown/malformed
aliases, reverse/loop-only letters and over-capacity orders reject without
loading plugins or changing state. Each occurrence of the same reference creates
an independent instance with a durable per-input placement ID and opaque state;
reordering preserves retained instances, renames update display aliases without
changing bindings, and removal retires only unmatched instances. Bracket edits
and edits/recalls touching hosted placements require a current `generation` and
a valid `expiresAt` envelope (same 0..5000 ms window as hostedEffect);
native-only edits retain the historical generation-fenced path. Empty order
clears both native and hosted placements. Legacy single-insert state remains
compatible; the direct path is unchanged when no hosted placement is active.
`fx` requests may also supply `expectedBackend` to reject a stale
placement instead of replacing another effect, `reset:true` (exclusive with
preset/parameters/width from a populated slot) to restore that backend's native
defaults, and EQ-only `width:{"band":1..6,"edge":frequency}` to apply the same
native bandwidth-to-Q calculation as the interactive input EQ graph. Read-only
`equalizer`/`compressor` `action:"curve"` with `inputId:0` and `slot` returns the
same native response data used by the shared regular input panels. The
development CLI shares these commands with the GUI. This is native input
processing, not plugin hosting.

`mixer` action `applyChainPreset` with `inputId:0` and a valid `presetId` recalls
only a saved input preset's chain order, preserving current settings for retained
occurrences. `applyPreset` continues to recall its complete FX state. Both use
stable preset IDs and reject unknown IDs without changing the mixer.

Use the current `generation` from `status` in the request (replace `123` below):

```sh
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":0,"backend":"native:eq","enabled":true,"parameters":{"p1Freq":1200,"p1Gain":6},"generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":0,"enabled":false,"generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":0,"backend":"empty","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":1,"backend":"native:compressor","enabled":true,"preset":"drums","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":1,"backend":"native:compressor","parameters":{"threshold":-24,"ratio":6},"generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":1,"backend":"native:delay","enabled":true,"preset":"dub","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":1,"backend":"native:delay","parameters":{"time":0.25,"mix":0.6,"sync":1},"generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":2,"backend":"native:drive","enabled":true,"preset":"tube-warmth","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":2,"backend":"native:drive","parameters":{"amount":55,"shape":0.6,"tone":4500,"volume":0.75,"mix":0.8},"generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":2,"backend":"native:fuzz","enabled":true,"preset":"Big Muff","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":2,"backend":"native:fuzz","parameters":{"gain":42,"bias":0.2,"tone":4200,"volume":0.6,"mix":0.85},"generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":3,"backend":"native:reverb","enabled":true,"preset":"hall","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":3,"backend":"native:reverb","parameters":{"volume":1.1,"mix":0.4,"damp":6500,"predelay":0.03},"generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":1,"backend":"native:dusk","enabled":true,"preset":"ghost-choir","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":1,"backend":"native:dusk","parameters":{"time":1800,"haunt":120,"shimmer":0.25,"verbMix":0.55},"generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":1,"backend":"native:zigZ","enabled":true,"preset":"fast-chop","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":1,"backend":"native:zigZ","parameters":{"rate":2.5,"depth":0.6,"phase":0.25},"generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":2,"backend":"native:griz","enabled":true,"preset":"slow-grind","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":2,"backend":"native:griz","parameters":{"rate":2.5,"wave":1,"depth":0.6},"generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":0,"backend":"native:eq","expectedBackend":"native:eq","width":{"band":1,"edge":1800},"generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"fx","inputId":0,"slot":0,"backend":"native:eq","expectedBackend":"native:eq","reset":true,"generation":123}'
python tools/aion.py request '{"operation":"equalizer","action":"curve","inputId":0,"slot":0}'
python tools/aion.py request '{"operation":"compressor","action":"curve","inputId":0,"slot":1}'
```

Replies acknowledge admission through the existing mixer owner; snapshots expose
`mixer.inputs[0].fxSlots` with `backend` plus `enabled` and backend-specific
`parameters`, plus `mixer.inputs[0].chainOrder` and `hostedEffects` for the
complete ordered chain. Top-level `hostedEffectChain` exposes `order`,
`nextPlacementId` and placement records (`placementId`, `libraryKey`,
`reference`, `status`, `bypass`, `latencySamples`, `stateBytes`, `error`);
`hostedEffect get --placement-id N` returns one placement's exact opaque state.
Compressor, Delay, Drive, Fuzz, Reverb, Dusk, ZigZ and Griz slots also expose their
frozen preset name or empty for custom values. Invalid slot/backend/preset/parameter/
range or stale generation is rejected atomically. EQ enable/bypass ramps over
20 ms with existing native EQ smoothing; Compressor enable/bypass uses the
native Compressor manual transition and parameter updates use its existing
target smoothing. Delay uses the existing native Delay DSP and manual
enable/bypass smoothing, including its frozen presets and feedback-mode time
transitions; its ring storage is allocated only on the stopped prepare boundary,
so live enable/bypass and parameter/preset changes do not allocate on the audio
callback. Drive reuses the existing native Drive DSP for the fixed distortion
kind with its existing 10 ms parameter/bypass smoothing and frozen distortion
presets; its fixed-storage objects are prepared only on the stopped prepare/open
boundary, so live enable/bypass and parameter/preset changes do not allocate on
the audio callback. Fuzz reuses that same Drive kernel and fixed-storage contract
with the fixed fuzz kind, its five controls/ranges and frozen fuzz presets. Reverb reuses the existing native convolution DSP and frozen
convolution presets; its fixed-size prepared-graph pool is initialized on the
stopped prepare/open boundary, while live shape/preset replacements are prepared
off the audio callback into the bounded pool and handed across lock-free, so the
audio callback allocates, frees and locks nothing and crossfades to the new
prepared graph over 20 ms while live controls/bypass use existing Reverb
smoothing. Dusk reuses the existing native Dusk DSP, fixed 8 controls/ranges and
frozen 8 preset names/values for its fixed per-slot seed and bounded
prepared-object pool; all Dusk storage is prepared off the audio callback, live
enable/bypass/parameter/preset edits reuse the existing Dusk instance smoothing,
and replacement objects are handed off/retired lock-free with a bounded
saturation refusal that recovers after off-callback collection. ZigZ and Griz
reuse their existing native loop kernels, fixed controls/ranges and frozen
presets; their storage is prepared only on the stopped prepare boundary
(including rate changes) and live enable/bypass/parameter/preset edits reuse
the prepared instances, so the audio callback allocates, frees and locks
nothing. Each slot has
independent state. DRY remains after channel selection and before trim; WET
includes trim and input FX before fader/pan/mute. Wet loop capture, wet stems and
the performed mix consume this same stream once, while dry stems/capture
preserve the source. Monitoring does not gate input capture. No latency
compensation is added.

Mixer state version 3 stores slot/backend/enabled/parameter values (plus the
Compressor, Delay, Drive, Fuzz, Reverb, Dusk, ZigZ or Griz preset index when applicable; Delay,
Drive, Fuzz, Reverb, Dusk, ZigZ and Griz parameter values are stored as exact IEEE double state)
and the FX-only preset library. Existing version-1 empty chains, version-2 FX chains and projects
without MixerState still load (with an empty preset library). Unknown or
malformed effect or preset state is refused without replacing the session. The
schema can gain backend IDs later; the current backend list is a supported
implementation boundary, not a permanent effect-file catalog. Hosted plugin
identity and opaque plugin state live in a separate versioned
`HostedInstrumentState` section (`version=1`, `format`, `identifier`, `name`,
`manufacturer`, `pluginVersion`, `uniqueId`, base64 `state`) so existing
MixerState v1-v3 files stay unchanged. Malformed/future sections and unavailable
plugins reject the complete host/project restore before any live mixer, plugin
or audio mutation; the previous session remains intact and fail-closed.

### Input FX preset library (FX-only)

The InputId 0 FX chain can be saved in a bounded session library of named
presets. A preset captures only the four FX slots (backend, enabled, parameters);
it never stores or changes source, trim, fader, pan, mute, solo, loop capture tap
or monitor level. Preset IDs are stable, monotonically increasing, and never
reused after deletion; user-facing names are separate labels of 1..64 valid
UTF-8 bytes with no control characters and unique within the library.

Use the current `generation` for mutating requests (replace `123` below):

```sh
python tools/aion.py request '{"operation":"mixer","action":"savePreset","inputId":0,"name":"Guitar DI","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"presets"}'
python tools/aion.py request '{"operation":"mixer","action":"applyPreset","inputId":0,"presetId":1,"generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"renamePreset","inputId":0,"presetId":1,"name":"Guitar DI Lead","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"duplicatePreset","inputId":0,"presetId":1,"name":"Guitar DI Copy","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"movePreset","inputId":0,"presetId":1,"direction":"up","generation":123}'
python tools/aion.py request '{"operation":"mixer","action":"deletePreset","inputId":0,"presetId":1,"generation":123}'
```

`savePreset` captures the current accepted FX chain and returns `preset` with the
assigned `id`. `applyPreset` replaces the complete FX chain through the existing
mixer queue while preserving all strip/monitor fields. `renamePreset` validates
the UTF-8 name bounds and uniqueness (excluding itself) before updating only the
label, returning the updated `preset`; it preserves the stable ID, current chain
and other presets and rejects malformed/duplicate/unknown requests atomically.
`duplicatePreset` copies an existing preset's FX chain to a fresh monotonic ID
with the supplied validated unique UTF-8 name, returns the new `preset` and
metadata `mixer`, preserves the source/other presets and current chain untouched,
and rejects unknown/malformed/duplicate/full-library/ID-exhaustion requests
atomically before mutation. `movePreset` requires an existing `presetId` and
exact `direction` `"up"` or `"down"` and validates the target bounds before
swapping only the adjacent stored library entry order; it returns the moved
`preset` and metadata `mixer`, preserves stable IDs, names, chains, the
`nextPresetId` anchor and the current FX chain, and never queues an audio
mixer update. `deletePreset` removes only the library entry and never edits the
current chain. `presets` is read-only and returns full `{id,name,fxSlots}`
entries; snapshots expose only metadata `mixer.presets: [{id,name}]` so polling
stays bounded. The native INPUT strip exposes the same selector, name field,
SAVE PRESET, RENAME PRESET, DUPLICATE PRESET, MOVE UP, MOVE DOWN and DELETE
PRESET controls, with MOVE buttons disabled at the first/last visible slot.
Library state lives on the message owner; the audio callback receives only the
resolved chain and adds no allocations or locks. This slice does not implement
factory catalog import/export, whole-mixer scenes, hosting or a native CLI pair;
physical device/listening checks remain separate.

### Input strip and FX CLI

The `input` group reuses the native `mixer` owner. `get` reads the shared
snapshot; every other action sends exactly one existing native request.

```sh
python tools/aion.py input get
python tools/aion.py input set --trim 0.5 --fader 1.25 --pan 7 --mute on --solo on --source mono-left --capture dry
python tools/aion.py input set --source hosted-instrument
python tools/aion.py input monitor 0.75
python tools/aion.py input chain QD
python tools/aion.py input fx --slot 0 --backend native:eq --enabled on --parameters '{"p1Freq":1200,"p1Gain":6}'
python tools/aion.py input fx --slot 1 --preset Drums
python tools/aion.py input fx --slot 1 --parameters '{"threshold":-24,"ratio":6}'
python tools/aion.py input fx --slot 0 --reset
python tools/aion.py input fx --slot 0 --expected-backend native:eq --width-band 1 --width-edge 1800
python tools/aion.py input fx --slot 2 --backend empty
python tools/aion.py input presets
python tools/aion.py input save-preset --name "Guitar DI"
python tools/aion.py input apply-preset --preset-id 1
python tools/aion.py input apply-chain-preset --preset-id 1
python tools/aion.py input rename-preset --preset-id 1 --name "Guitar DI Lead"
python tools/aion.py input duplicate-preset --preset-id 1 --name "Guitar DI Copy"
python tools/aion.py input move-preset --preset-id 1 --direction up
python tools/aion.py input delete-preset --preset-id 1
```

`set` accepts any subset of `--source`, `--trim`, `--fader`, `--pan`, `--mute`,
`--solo` and `--capture`; `--mute`, `--solo` and `fx --enabled` take `on`/`off`.
`--capture` selects the loop-capture tap (`dry`/`wet`). `--source` accepts
`stereo`, `mono-left`, `mono-right` or `hosted-instrument` (the last requires a
loaded hosted instrument, otherwise the native owner rejects it atomically).
Mutating commands accept
`--input-id` (default 0); only InputId 0 exists, and any other ID is rejected by
the native owner with its existing `Unsupported input ID` error. `monitor`,
`get` and `presets` carry no input ID. Ranges, preset names, slots and backends
are validated by the native owner; a rejected request changes nothing and the
CLI reports its error unchanged, never success. The read-only input
`equalizer`/`compressor` `action:"curve"` request still has no dedicated CLI
surface; use `request` for it. Loop FX commands are unchanged.

### Native VST3/LV2 hosted instrument for InputId 0

InputId 0 can use a hosted stereo instrument instead of the hardware pair. Plugin
discovery and instance ownership run through JUCE VST3/LV2 format managers off
the audio callback. Only instruments are selectable; the stable identity is
format + `identifier` (JUCE file/URI) + `uniqueId` plus descriptive metadata.
`load` switches the strip source to `hosted-instrument` atomically after the new
instance is created, prepared and optionally restored off audio; `setState`
applies validated base64 opaque state by creating and preparing a fresh instance
before publishing it; `unload` explicitly returns the strip to `stereo`. The
audio callback consumes one lock-free handoff, renders through the existing
DRY -> trim/input FX -> WET -> fader/pan/mute -> performed master path, writes
armed-loop WET and RECORD MASTER/EXP INPUT/EXP ALL DRY/WET stems, and retires
old instances to the message owner for deletion off audio. Missing, unavailable
or failed instruments output silence (never hardware substitution); unavailable
or malformed saved plugin state invalidates the whole restore atomically.

```sh
python tools/aion.py hosted formats
python tools/aion.py hosted discover --path "C:/Program Files/Common Files/VST3"
python tools/aion.py hosted get
python tools/aion.py hosted load --format VST3 --identifier "C:/Plugins/MySynth.vst3" --unique-id 1234567
python tools/aion.py hosted set-state --state "AQIDBAU="
python tools/aion.py hosted unload
python tools/aion.py input set --source hosted-instrument
```

Live plugin state capture boundary: the opaque state stored in
`HostedInstrumentState`, returned by `hosted get`, and saved with host/project
state is captured when the runtime is created by `load`, `setState`, host state
restore or project open, and is recaptured from the live plugin on host/project
save. Recapture uses a bounded off-audio worker after the active InputId 0
runtime is detached through lock-free audio activity gates, so the plugin's
`getStateInformation` is never called from the audio callback or concurrently
with `processBlock`. The existing runtime is returned to the pending handoff
after capture; the audio source is silent only while the runtime is detached.
A failed, unavailable, busy, superseded or timed-out (250 ms budget) recapture
keeps the previous committed state intact instead of writing an empty, partial
or oversized blob. Snapshot/`hosted get` expose `recaptureStatus`
(`none`/`idle`/`captured`/`failed`/`timeout`/`busy`/`stale`), `recaptureError`
and the existing `error` field for the reported failure. Generation, serial and
publication-epoch guards reject stale results after rapid save/setState/load/
unload or host generation changes. The XML `HostedInstrumentState` v1 schema and
legacy states without that section are unchanged.

Mutating hosted commands and mixer requests require the current audio
`generation`; hosted commands also require a fresh `expiresAt` within five
seconds. `get` and snapshot `hostedInstrument` report identity, selected/ready/
failed status and state byte count without dumping the blob; `get` includes the
base64 state. No speculative Plugins tab or visible control is added by this
foundation. Incoming MIDI channel events are forwarded to the active instrument
on the audio callback. MIDI learn/note routing to instrument parameters, plugin
editors, parameter automation UI, latency compensation and loading a plugin
outside these CLI/state paths remain unported. The host catches load/state and
C++ callback exceptions and latches silence, but a native hard crash/segfault
inside an untrusted plugin binary is not process-isolated; deterministic tests
use an in-process JUCE `AudioPluginInstance` through the same production owner
path, not external plugin binaries or physical audio devices.

### Native plugin library for Inputs & Plugins

The approved Inputs & Plugins workspace has a Plugins library under the shared
`pluginLibrary` owner. `list` (also `get`) is read-only; `scan`, `add`,
`remove`, `rename` and `open` require the current audio `generation` and a
fresh `expiresAt` within five seconds. References are canonical
case-insensitive aliases (1-16 ASCII chars starting with a letter, then
letters/digits/underscore/hyphen) independent of the stable numeric library
`key` and verified plugin identity. `scan` uses the existing in-process JUCE
VST3/LV2 discovery on the message thread, off the audio callback, returns real
plugin identities and updates library status (`unscanned`, `ready`, `missing`,
`failed`). By default `plugins scan` is synchronous; `--no-wait` or
`--timeout SECONDS` opt into the same native asynchronous scan worker with
explicit `--path` values and the shared snapshot wait described below.
Discovery is only C++ exception-isolated: when a VST3 bundle lacks
`moduleinfo.json`, JUCE loads the VST3 module in-process and calls its factory,
so scanning may execute native plugin code and a hard crash is not
process-isolated. `add` accepts only a currently verified identity and preserves
instruments and effects as distinct types.
`rename` changes only the display reference; `remove` deletes only that entry
and never reuses its key. Instruments retain the existing InputId 0 hosted
instrument load path (`open` switches the strip source atomically). Effects
load into the ordered InputId 0 WET hosted chain (`open` appends to an existing
ordered chain or replaces the legacy single insert), using the same bracket
references and durable placement IDs as `input chain`. Effects process in exact
native+hosted chain order before fader/pan/meter/master and leave DRY
unprocessed; `bypass` and `unload` accept an optional `--placement-id` to target
one duplicate placement without recreating the plugin or losing its
internal/opaque state, while keeping the library entry. Loading is atomic: a
failed create/prepare/state load leaves the previous chain identity, opaque
state, bypass, instances and PCM untouched. `status` reports `empty`, `ready`,
`failed`, `missing` or `unavailable` honestly; `latencySamples` is the prepared
plugin-reported latency and `latencyCompensated` states whether the placement is
available, ready and included in the bounded InputId 0 D6 alignment (missing,
failed or unavailable placements report false instead of claiming compensation).
The prepared InputId 0 hosted instrument/effect-chain latency is applied only
there: DRY gets the hosted-effect-chain delay, WET keeps the plugins' own
prepared delay, and zero-latency native buses/stems plus the monitor-only
click/count-in shift by the total hosted input latency so DRY/WET, performed
master, monitor and EXP INPUT/ALL stems share one timeline. Armed-loop capture
removes that total latency once during off-audio finalization so the recorded
clip sits on the transport/grid timeline and plays back aligned with click and
native loops without double delay (hard-cut tail, no extension).
Values above the bounded 4096-sample limit are rejected/quarantined rather than
adding unbounded latency; bypass preserves the reported latency on its dry path
and a reported 0 keeps the native path unchanged. Delay storage is allocated at
prepare/construction only; callbacks perform no allocation/free/I/O/locks. Save
recapture holds the prior alignment while the instrument is detached and
fail-closed silence leaks no stale delayed audio. WAV/stem schemas and
HostedInstrumentState v1/MixerState v3 are unchanged; the current no-metadata
decision is reconciled in `docs/INPUT_MIXER_ROUTER_DECISIONS.md` (runtime
alignment and snapshot/CLI latency fields only; no per-file offset metadata;
unavailable pre-roll/hard-cut tail is zero). Missing plugins on host/project restore retain identity, opaque state and
bypass with visible `missing` status and transparent WET instead of substituting
another effect. Legacy states without `HostedEffectState`/`HostedEffectChain`,
and all existing MixerState versions, load unchanged; legacy `.afx` chains
remain unchanged.

```sh
python tools/aion.py plugins list
python tools/aion.py plugins scan --path "C:/Program Files/Common Files/VST3"
python tools/aion.py plugins scan --path "C:/Plugins" --timeout 30
python tools/aion.py plugins scan --path "C:/Plugins" --no-wait
python tools/aion.py plugins add --reference C1 --format VST3 --identifier "C:/Plugins/Comp.vst3" --unique-id 1234567
python tools/aion.py plugins rename --key 1 --reference C1
python tools/aion.py plugins open --key 2
python tools/aion.py plugins bypass --key 2
python tools/aion.py plugins bypass --key 2 --off
python tools/aion.py plugins bypass --key 2 --placement-id 2
python tools/aion.py plugins unload --key 2
python tools/aion.py plugins unload --key 2 --placement-id 2
python tools/aion.py plugins remove --key 1
```

### Persistent plugin scan folders and asynchronous folder scans

The same native `pluginLibrary` owner exposes the Inputs & Plugins Config
workspace's persistent plugin scan folders and asynchronous folder scan without
adding a second discovery path, visible UI change, DSP work or saved-state
schema. Folder commands reuse the existing app-level Config metadata file
`plugin-scan-folders.json` (beside recent-project metadata, or under
`AION_STANDALONE_SETTINGS_DIR` when set), never the project archive or
autosave. The native bounds and validation are unchanged: at most 32 folders,
existing directories only, canonical duplicate paths rejected and unknown
removal rejected. Successful folder replies carry the authoritative `folders`,
`scanState` and optional `warning` (for example backup cleanup recovery)
returned natively. Folder add/remove and folder scans are Config-level
operations, not durable project edits or autosave triggers. `get-paths`,
`scan-state` and `scan-result` are direct native reads; `cancel-scan` is a direct
native cancellation request; `add-path`, `remove-path` and `scan-folders` attach
the current snapshot `generation` and a fresh `expiresAt` like other mutating
plugin requests.

```sh
python tools/aion.py plugins get-paths
python tools/aion.py plugins add-path "C:/Plugins"
python tools/aion.py plugins remove-path "C:/Plugins"
python tools/aion.py plugins scan-folders
python tools/aion.py plugins scan-folders --no-wait
python tools/aion.py plugins scan-folders --timeout 30
python tools/aion.py plugins scan-state
python tools/aion.py plugins cancel-scan
python tools/aion.py plugins scan-result
```

Argparse aliases `paths`/`folders`/`getPaths`, `add-folder`/`addPath`,
`remove-folder`/`removePath`, `scanFolders`, `cancelScan`, `scanState` and
`scanResult` issue the same native requests. `scan-state`, `scan-result`,
`get-paths`, folder-change successes and `cancel-scan` add a derived `state`
field beside the native raw fields. Its values are `idle`, `active`,
`completed`, `cancelled`, `failed`, `failed-start` (a scan serial was assigned
but never completed or the worker could not start) and `stale-generation` (the
scan state's serial/completed relationship is inconsistent). `scan-result`
keeps the native read-request `ok` status, so callers must check `state` before
treating `plugins` as a completed scan. Partial or empty plugin arrays from
cancelled or failed scans are not completed discovery results.

`scan-folders` starts the native asynchronous `scanFolders` worker (scanning
the default VST3/LV2 plugin locations when no Config folders are configured) and,
without `--no-wait`, polls the shared `snapshot` `pluginScan` state (50 ms interval)
until that exact started serial completes, then reads the native `scanResult`.
Completed scans return `ok: true`, `state: "completed"` and the native
`plugins`, `truncated`, `status`, `error`, `completedSerial`, `scanState` and
`folders`. Cancelled, failed and failed-start scans return `ok: false` with
their truthful `state`, error and observed state rather than fabricating
results. `--no-wait` returns immediately after start with `state: "active"`.
`--timeout SECONDS` bounds the wait (default 120; 0 polls once); an expired wait
returns `ok: false`, `state: "active"` with the last observed `scanState` and
does not cancel the scan. If the snapshot already reports an active scan,
`scan-folders` returns `ok: false`, `state: "active"` without issuing a second
start; a racing native already-running rejection is reported the same way. If
the audio `generation` changes while waiting or the native scan serial is
superseded, it returns `ok: false`, `state: "stale-generation"` with the
observed state and never fabricates a completion. The native scan may still be
running after timeout, stale-generation or `cancel-scan`; inspect it with
`scan-state`/`scan-result` or request cancellation instead of starting another
scan. `cancel-scan` reports the immediate native state (for example `active`
with "Cancelling plugin scan..."), not an already-finished cancellation.

`plugins scan` uses that same native asynchronous worker when `--no-wait` or
`--timeout SECONDS` is supplied; without either option it stays the synchronous
discovery command and sends no `async` flag. Asynchronous `scan` sends
`async: true` plus the repeatable explicit `--path` values (native limit eight,
existing path validation) and follows the same snapshot wait, serial/generation
checks, `scanResult` read and terminal-state classification as `scan-folders`.
Completed scans return `ok: true`, `state: "completed"` and the native
`plugins`, `truncated`, `status`, `error`, `completedSerial`, `scanState` and
`folders`; cancelled, failed, failed-start, stale-generation and active-timeout scans keep
the same truthful non-completed states and never fabricate results.
`--no-wait` returns immediately after start with `state: "active"`;
`--timeout SECONDS` both opts into async mode and bounds the wait (`0` polls
once), because omitting both options preserves the synchronous default. An
already-active scan or racing native already-running rejection returns
`ok: false`, `state: "active"` without issuing a second scan.

Honest limits: these commands expose only the existing native Config folder and
scan state (no `browsePath` UI chooser); `scan` is synchronous by default and
uses the existing off-audio native scan worker only with `--no-wait` or
`--timeout`, while `scan-folders` always runs asynchronously. Asynchronous
`scan` forwards explicit `--path` values; with no `--path` it uses the
configured Config folders. When that effective folder list is empty, the native
start request falls back to scanning the default VST3/LV2 plugin locations
(`Scanning default VST3/LV2 plugin locations...`), matching the native Inputs &
Plugins folder scan instead of completing with no discovery. As with the
synchronous scan, discovery is only C++ exception-isolated and can execute
native VST3/LV2 plugin code in-process; the CLI does not isolate a hard crash.
`scan-result` is the last native scan state only (cleared when a new scan
starts), not per-serial history. Cancellation, timeout and stale-generation are
asynchronous and do not promise immediate worker termination. No visible UI,
saved-state schema, DSP or new discovery path is added.

Snapshots expose `pluginLibrary.entries` with reference, name, format, type,
status, error, stable key and active-effect flags, plus `pluginScanFolders` and
`pluginScan` for the persistent Config folder and scan state; `hostedInstrument` remains
the active InputId 0 instrument snapshot and `hostedEffect` exposes the insert
identity, status, bypass, state byte count and reported `latencySamples` /
`latencyCompensated`; `hostedEffectChain` and `hostedInstrument` also report
their total `latencySamples` and honest `latencyCompensated` flag.
`hosted-effect` shares the same generation/expiry-fenced insert owner:

```sh
python tools/aion.py hosted-effect get
python tools/aion.py hosted-effect get --placement-id 2
python tools/aion.py hosted-effect bypass --placement-id 2
python tools/aion.py hosted-effect bypass --placement-id 2 --off
python tools/aion.py hosted-effect set-state --placement-id 2 --state "AQIDBAU="
python tools/aion.py hosted-effect unload --placement-id 2
python tools/aion.py input chain "Q[C1]TC[C1]D"
```

Opaque state is captured when a runtime is created by open, setState, host
state restore, preset recall or project open (same message-thread capture
boundary as the hosted instrument). Plugin library entries/keys, `InputFxLibrary`
version 3 (hosted chain state and chain-preset bindings), and `HostedEffectChain`
version 1 persist order/placement IDs/bindings/opaque state in host and project
state; legacy `HostedEffectState` single inserts and older mixer/library versions
remain readable, and restored library entries return honestly as `unscanned`
until a fresh scan. Chain and full input presets persist hosted order/bindings
and opaque state; missing plugins retain identity/state with transparent WET.
Polling snapshots never scans or loads plugins.

### Native sampler FX chains and chain presets

Each of the ten stable samplers owns an isolated regular FX chain in the
`sampler` operation. `chainGet` returns `chainRevision` and the canonical
`chain` object; `chainSet` accepts `order` (bounded chain routing text),
`effect` plus shared panel edit fields (`enabled`, `preset`, `values`, `reset`,
`width` for EQ bandwidth, `repeatMode`/`repeatCount` for Delay), and optional
`expectedRevision`. `chainPreset` recalls a factory chain order;
`chainPresetById` recalls a shared user chain preset by stable ID; `chainReset`
returns the exact empty bypass chain; `fullPreset` applies a compatible factory
full preset's complete FX state atomically. Unknown/duplicate letters, malformed
fields, conflicting revisions, unsupported full presets (for example requiring
Arp or Machine Reverb) and invalid effect edits reject without changing the
previous chain or PCM. Chain order letters A/V/H are preserved as unavailable
metadata positions, never silently dropped; the native sampler processes
Q/C/T/F/O/D/B/K/Z/G through the shared loop effect kernels. `reverse` is a
non-destructive pre-FX source toggle and remains independent of the destructive
sample-clip `reverse` transform. Delay exact-repeat/shape changes and Reverb
preset/shape changes prepare replacement storage off the audio callback and
commit through a bounded handoff, while normal live edits apply on the next
coherent audio snapshot. `SamplerState` version 2 persists the chain; new
samplers and legacy state missing chain data load the neutral default chain
`QCTFODBKZG` derived from the regular loop default order, while explicitly empty
and custom saved chains round-trip unchanged. GUI sampler cards expose the
same FX button, FULL PRESET, CHAIN PRESET, editable chain field, colored
hyperlinks and bypass checkboxes plus named per-sampler Effects Controls tabs
and back-to-source navigation as regular loop tracks, with sampler targets and
presets isolated from loops, inputs and drones.

Use the current `generation` from `status` (the development CLI adds it
automatically; the snippets below show the equivalent native operations):

```sh
python tools/aion.py sampler chain 0 get
python tools/aion.py sampler chain 0 set QCDB
python tools/aion.py sampler fx 0 equalizer --on --preset 1
python tools/aion.py sampler fx 0 reverse --on
python tools/aion.py sampler fx 0 delay --on --preset 1 --repeat-mode exact --repeat-count 5
python tools/aion.py sampler fx 0 reverb --on --preset hall
python tools/aion.py sampler chain 0 preset "Master Glue"
python tools/aion.py sampler chain 0 full "Init / Clean"
python tools/aion.py sampler chain 0 reset
python tools/aion.py chainpreset save --name "Sampler QCG" --sampler 0
python tools/aion.py chainpreset apply --preset-id 1 --sampler 0
```

### Shared user chain presets

Order-only chain presets are shared by loop chains, InputId 0 and the native
sampler chains. Recall keeps each matching placement's settings and only changes
order; it never enables an effect, loads parameters or edits PCM/transport.

```sh
python tools/aion.py chainpreset list
python tools/aion.py chainpreset save --name "Verse QD"
python tools/aion.py chainpreset save --name "Loop CQ" --track 2
python tools/aion.py chainpreset save --name "Sampler QCG" --sampler 0
python tools/aion.py chainpreset apply --preset-id 1
python tools/aion.py chainpreset apply --preset-id 1 --track 2
python tools/aion.py chainpreset apply --preset-id 1 --sampler 0
python tools/aion.py chainpreset rename --preset-id 1 --name "Verse Renamed"
python tools/aion.py chainpreset duplicate --preset-id 1 --name "Verse Copy"
python tools/aion.py chainpreset move --preset-id 1 --direction up
python tools/aion.py chainpreset delete --preset-id 1
```

Without `--track` or `--sampler`, save/apply use InputId 0 (the input FX owner);
with `--track 1..20` they use that loop's signal chain; with `--sampler 0..9`
they use that sampler's isolated chain. Unsupported letters, repeat letters on a
loop, more than four input placements and malformed or duplicate requests are
rejected by the native owner without changing the previous library or chain
order. Sampler chain presets containing letters the sampler does not render are
listed but marked unavailable in its selector; saved metadata positions remain
canonical.
