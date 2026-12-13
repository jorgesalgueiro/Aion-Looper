# Owner requirements: performance recording and export

Confirmed 13 December 2026. Planned behavior; not an implementation claim.
Priority after the active REAPER GUI task: RECORD MASTER and performance exports.

- RECORD MASTER: explicit start/stop recording of the complete live master performance, including routed inputs/instruments and audible performance. No unlimited background recording.
- EXP INPUT: two WAVs per input, dry and wet (before/after its FX chain), captured while master recording is active.
- EXP MASTER: mastered, volume-maximized performance WAV plus a `.trk` file for Aion's tracker to repeat the performance in the future.
- EXP ALL: dry/wet WAVs before/after each FX chain for all tracks: loops, drones, samplers and hosted instrument tracks.
- Recordings must align on a common performance timeline. Existing loop WAV and REAPER exports remain distinct.

Unresolved: loudness/true-peak targets, limiting/normalization, stop/tail behavior, monitoring/click inclusion, bit depth, `.trk` schema and replay scope. Do not silently maximize by clipping or alter live gain to master a saved file. Investigate existing tracker support and the media/plugin-state/event dependencies required for future replay; an audio-only file is not tracker replay. Unimplemented drones/samplers/hosting must be reported honestly.

Next handoff: independently accept the active task, then use fresh LOW read-only assessment of the master path, recorder primitives and tracker capability to assign the smallest HIGH RECORD MASTER slice. Avoid repeating passing REAPER checks. Require native GUI/CLI/audio ownership, explicit start/stop, bounded real-time work, off-audio disk writing, disk-error/cancellation handling and independent audio/concurrency/state review. A user-facing RECORD MASTER control is required; CLI-only is not final delivery. Carry all remaining owner requirements forward and label partial delivery honestly. Propose mastering policy before implementing it.

## Input mixer/router foundation — owner priority, 13 December 2026

The owner stresses that the input mixer must be thought through because it feeds all recording/export paths. Define the shared signal-flow contract before implementing the master recorder; avoid an isolated recorder that later needs a routing rewrite. This is a focused architecture/design prerequisite, not authorization for a speculative Plugins tab or a broad backend rewrite.

Each physical or hosted-instrument input has its own FX chain and access to global presets. Specify source/channel mapping, gain/pan and meter positions, dry/wet recording taps, monitoring, destinations for armed-loop capture, input-track recording and master recording. Distinguish mute/solo/monitor behavior at each destination, avoid accidental double summing/feedback, and account for plugin latency and bypass/tails. Preserve one native audio ownership path and a shared recording timeline; hardware latency/listening remain separate validation.

Present a small signal-flow proposal and explicitly identify decisions requiring owner agreement: whether dry is before/after input trim, whether wet includes channel fader/pan, whether mute affects recording or monitoring, supported capture routing, and whether global presets recall one chain or a whole mixer scene. Do not silently decide these policies. Explain what future input/instrument/loop/drone/sampler paths require without claiming they already exist. Establish stable routing identities and saved compatibility before building dependent recording/export features.

Next planning order: inspect existing routing, propose this mixer/tap contract for owner review, then assign the smallest agreed implementation slice feeding RECORD MASTER and exports. Continue unrelated accepted work normally, but do not implement unresolved routing semantics merely to keep automation busy.
