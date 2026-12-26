# Native tracker (first loop-target slice)

The preserved tracker markup and controls in `resources/ui/index.html` remain
the interface. The native page policy blocks original page scripts, so
`resources/native/looper.js` provides a self-contained native tracker
controller/renderer that uses `resources/ui/Modules/tracker.js` and
`resources/ui/main.js` as the workflow reference and wires the preserved
transport, pattern, sequence, canvas, follow and `.trk` controls directly.

## Supported semantics

Reference: `TrackerManager.executeRow`/`triggerCommand`/`schedule` in
`resources/ui/Modules/tracker.js`.

- One row per bar: row duration is `max(0.1 s, (60 / bpm) * timeSig.num)`,
  matching the reference safety floor. Pattern mode and SONG playlist mode both
  wrap at row/pattern/playlist ends.
- Playing starts sample-accurately: with sync enabled, on the next bar grid from
  the native sync origin with the original 30 ms minimum lead; otherwise 50 ms
  after the request. Row events execute at the first native sample at or after
  their deadline.
- `ON`: restarts a playing loop at the row sample, preserving its configured
  start delay; otherwise starts any loop that is not recording (stopped, queued
  or stopping) at the row sample using the native sync-phase policy; then
  unmutes if muted.
- `OFF`: immediately stops a playing/overdubbing loop at the row sample.
- `MUT`/`UNM`: change mute only when it differs.
- `LOP`: after the row executes, reset the row to zero and (in SONG mode) the
  playlist to zero. It is not a loop audio command.
- `pause` stops scheduling while retaining the next row/playlist cursor. A pause
  landing during an active row is row-atomic: the already-started row finishes
  its remaining columns, advances the row/playlist cursor once and then stops,
  so resume never replays an already-applied column. `stop`, STOP ALL, `clear`,
  `clearAll`, prepare, project open and state restore cancel playback, abort any
  in-flight row and reset the cursor. Starts admitted before a cancellation
  epoch are rejected. The cancellation/reset epoch is an audio-visible stop
  fence checked at the start of every callback, again before reading a row
  snapshot and before executing row commands, so an in-flight callback cannot
  execute a row from a replacement snapshot published by a stop, project-open
  adoption or host-state restore. Project open stops/fences tracker playback at
  admission and again immediately before submitting the audio install
  transaction; the audio owner also cancels tracker playback at the accepted
  install boundary before any row tick, so old-song rows never start or mutate
  newly installed project clips before message adoption. Replaced/edited plans
  apply on the next row without stale resurrection.
- `play` may omit `row` and `playlistIndex` to resume the audio-retained next-row
  and playlist cursors; explicit indices override only the supplied cursor.
  Queue-full play rejection is atomic: persisted mode/selection, revision and the
  live snapshot are unchanged. A play that changes the persisted mode or pattern
  selection counts as a durable project/autosave edit.
- Live mode changes reach the next row. Pattern count is bounded to 64, rows to
  512 and playlist length to 512. Compact pattern/state bytes validate full ASCII
  code units (non-ASCII UTF-16 is rejected, never truncated to a command).
- Tracker status carries a monotonic native restore/content `epoch` that is not
  persisted. Host-state restores and project-open adoption replace the song while
  preserving the archived revision; `.trk` load and clear also advance it. The
  native GUI includes the epoch in its status key so a restore with colliding
  revision/pattern-count/playlist/selection/mode still refreshes the grid and
  canvas. Rejected optimistic cell, mode, selection, playlist and add-row writes
  roll back to the authoritative state; failed status fetches retry/reload, and a
  `.trk` load fences any in-flight structural sync before importing.

## Not supported yet

Drone and sampler columns are not represented in the native snapshot. They need
the accepted sampler base and their own native voice ownership. The original
`.trk` schema still round-trips through the shared CLI path and the preserved
GUI dialogs; columns that originally addressed drone/sampler targets are dropped
on native import rather than shifted onto loop columns. The native GUI keeps the
reference station at 20 loop columns for this slice and bypasses the reference
drone-column instantiator while loading `.trk` files.

## Ownership and bounds

- `aion::TrackerSong` is message-owned (`AionProcessor::trackerSession`) and
  guarded by the recursive `midiSettingsMutex`, because host-thread
  `setStateInformation` restores replace the session; tracker requests, status
  reads and project-open revision classification use the same lock.
- `aion::TrackerSnapshot` is a fixed POD snapshot published to the audio owner
  through a wait-free triple buffer.
- Audio walks one row at most per sample, scans 20 columns at a row boundary,
  allocates nothing and takes no locks. A row that is more than one row late is
  realigned instead of flooding stale events.
- STOP/panic/clearAll increments a cancellation epoch and resets the cursor;
  pause increments only the cancellation epoch and stops at the next completed
  row boundary without replaying applied cells. Prepare, project open and state
  reload stop playback and reset the cursor. The playback queue is an 8-entry
  bounded SPSC queue.

## Commands

Bridge/CLI operation `tracker`:

`get`, `status`, `play`, `pause`, `stop`, `clear`, `setPattern`, `addPattern`,
`deletePattern`, `clonePattern`, `addRow`, `setPlaylist`, `setMode`,
`selectPattern`, `setCell`, `clearCell`, `save`, `load`.

CLI examples:

```
python tools/aion.py tracker status
python tools/aion.py tracker set 0 --rows 4 --data '{"0_0":"ON","1_0":"OFF"}'
python tools/aion.py tracker playlist 0,1
python tools/aion.py tracker play --mode song
python tools/aion.py tracker pause
python tools/aion.py tracker stop
python tools/aion.py tracker save song.trk
python tools/aion.py tracker load song.trk
```

The GUI wires the existing transport, pattern, playback-mode, sequence, canvas
cell-edit, add-row, follow and `.trk` save/load controls; no new controls or
layout are introduced. The native renderer draws loop columns 0..19 on the
preserved canvas with the reference colors, row highlight, pan/DPR scaling and
click-cycling commands. No original page script, `TrackerManager` global or
product AudioContext is required. Saved `.trk` tempo/time-signature fields are
validated but do not silently rewrite native sync settings.

## Persistence

`TrackerState` version 1 is an optional section of the native `AionState` XML.
Sessions written before this section simply load an empty tracker. Pattern rows
and loop columns are stored as compact codes (`. N F M U L`), the playlist as
comma-separated indices. The original `.trk` JSON schema is exported/imported by
the `save`/`load` actions; `load` validates the complete document before touching
native state, mirrors the reference loader's key/command/row/tempo/time
signature checks, drops unsupported non-loop columns (columns >= native loop
columns after the reference `loopColumns` remap) from both working/saved state
and the native song, stops tracker/loop/drone playback, resets the row/playlist
cursor, selects pattern zero and publishes the replacement once. GUI and CLI use
that same bounded native `load` action; rejected documents leave the live song,
playback and revision unchanged.

### Transport bounds for `.trk` documents

The native song model is bounded (64 patterns x 512 rows x 20 loop columns), but
the shared CLI mailbox transport is also bounded: **32 KiB per request**
(including the `.trk` file's complete JSON document and envelope) and **2 MiB per
reply**. This is not an unlimited original `.trk` roundtrip:

- `tracker load` sends the whole `.trk` document in one request. A file whose
  serialized request exceeds 32 KiB is rejected by the CLI client before
  submission (`CLI request exceeds 32768 bytes; no command was submitted`); a
  direct oversized raw mailbox request is rejected by the native server with
  `CLI request exceeds byte limit`. Neither changes the live song. Files that fit
  inside the bound use the same validated native load action as the GUI file
  input.
- Large populated songs can make `tracker get`/`save` replies exceed the 2 MiB
  reply bound; the native server returns `CLI reply exceeds byte limit; inspect
  state before retrying` instead of emitting an unbounded reply. The native
  state, project archive persistence and in-process save validation are separate
  from this CLI transport bound. The GUI `.trk` file input uses the preserved
  WebView bridge and shares the same bounded native song validation; no claim is
  made that a maximum-capacity song fits the CLI envelope.
