# Z / zigZ PAN contract

Baseline: `c1e5057`. Z is a triangle-LFO stereo panner inserted at the user's
chosen SignalChain position, not a tremolo or a mono pan replacement.

## Controls and presets

`rate` (beats per cycle, 0.05–32, default 4), `depth` (0–1, default 0.7),
`phase` (0–1, default 0). Seven exact presets: default (4,.7,0), slow-pan
(.5,.8,0), fast-chop (.25,1,0), offset-mid (2,1,.5), subtle-sway (8,.3,0),
tremolo-pulse (6,.9,0), wide-drift (.2,.6,.25).

Frequency is `bpm / (60 * rate)`; a non-positive BPM uses the original 0.5 s
beat fallback. Initial Phase positions the LFO; a **live Phase edit restarts the
LFO at the current sample** and does not apply the numeric offset until a later
graph, matching the reference replace-at-now behavior.

## Routing

- Z panner processes the complete chain signal at its actual chain position.
- The original bypasses the loop's final manual pan while the Z **enabled flag**
  is true, including when Z is omitted from the chain; the stored manual pan
  resumes when Z is disabled. Z-audio therefore keeps its stereo channels.
- The native final route applies per-channel gain/volume when Z is enabled and
  the historical mono manual-pan path otherwise.

## Native choices and tolerances

- The panner uses equal-power gains with the mono normalization (center unity),
  applied per stereo channel. This is a declared native choice; it is not a
  claim of bit-identical WebAudio StereoPanner behavior.
- Live rate/depth/enable are 20 ms ramps; Phase edits restart at now. Reset is
  fixed-work and returns to the stored Phase.
- Block-partition equality target is 1e-6; analytic first-sample pan check is
  2e-6; depth zero is unity; bypass is exact dry; non-finite input is sanitized.
- No callback heap/locks/I/O; three scalar controls need no worker/storage pool.

## Evidence

Windows `zigz_dsp_contract` passes at 8/48/96/384 kHz, 64/128 and arbitrary
partitions (analytic pan, 2 s period at 120 BPM/4 beats, phase restart, depth
zero, bypass, finite extremes). `zigz_engine_contract` passes: through the real
Engine final route, Z enabled produces max |L-R| 0.2713 while Z disabled retains
max |L-R| 0. Linux passes the DSP, Engine and reference cases 3/3 (0.57 s).

## Not connected yet

Z3 Processor commands/snapshot/`LoopZigZs` v1/joint restore/CLI, Z4 panel and
main/LIVE toggles, and Z5 MIDI targets 167–169/v12 are **not implemented** in this
checkpoint. No user-visible Z control exists yet.
