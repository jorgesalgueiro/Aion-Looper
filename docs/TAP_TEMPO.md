# Native tap tempo

The compact `TAP` button beside the original BPM field and the running-app CLI
`tap` command share one estimator in the native message owner. Clients send no
browser, CLI or wall-clock timestamp: `AionProcessor::request` stamps each tap
with `juce::Time::getMillisecondCounterHiRes()` while handling the request.

## Semantics

- The first tap after start/reset arms the sequence and never changes BPM.
- Taps less than 80 ms apart are `ignored` (`reason: debounce`) and do not move
  the last accepted tap time.
- Gaps from 80 ms through 199 ms are `ignored` (`reason: too_fast`). They are
  outside the 30..300 BPM range, so they are never clamped into a plausible
  tempo. They also do not move the last accepted tap time.
- Gaps from 200 ms through 2000 ms are accepted. The app keeps the newest eight
  intervals and applies the median, rounded to the nearest whole BPM. This makes
  one jittery/late tap an outlier rather than an immediate tempo jump.
- A gap above 2000 ms cannot represent 30..300 BPM. It `reset`s the sequence
  (`reason: too_slow`); above 3000 ms the reason is `inactivity`. The tap that
  caused the reset becomes the first tap of the new sequence.
- A backwards clock sample resets the sequence and becomes its new anchor
  (`reason: clock`). A non-finite timestamp or current BPM is `ignored` without
  changing the existing sequence or arming an unarmed estimator.
- A manual BPM edit (GUI, CLI or host state restore) and any prepare/reconfigure
  clear stale tap history. Tap-tempo itself applies through the existing
  validated `syncBpm` APVTS setter, preserving gesture notifications and Arp
  tempo ordering.
- The operation never enqueues a loop/transport command and adds no audio-callback
  work. No parameter ID, saved-state schema or preset identity changes.

## Status contract

Every tap reply contains `ok`, `status` (`armed`, `applied`, `ignored`, `reset`),
`reason`, `bpm`, `syncBpm`, `intervalMs` and `intervals` (bounded to 8). `bpm`
and `syncBpm` are the native BPM after the operation, so a reset/ignored tap
reports the unchanged tempo. `intervalMs` is nonzero only for an accepted tap.

## Usage

```text
# GUI: click TAP beside BPM; first click arms, subsequent clicks set tempo.
python tools/aion.py --root <cli-root> tap
```

For a deliberate sequence, invoke the CLI tap repeatedly 200–2000 ms apart.
Process start-up time counts because the running app timestamps arrival, which
is the same authority used by the GUI. `python tools/aion.py ... request
'{"operation":"tapTempo"}'` is equivalent when scripting the client directly.

Native arrival time excludes client clock skew, but IPC/dispatch jitter can still
affect tap intervals. This is not a hardware-timestamped beat or MIDI-clock input.
