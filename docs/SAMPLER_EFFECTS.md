# Native sampler regular FX chain (25 December 2026)

Each of the ten stable samplers now owns an isolated regular FX chain in
`SamplerBank.h` / `SamplerFxSettings.h`, published to the audio owner through a
wait-free snapshot. The chain reuses the append-only `SignalChain` ordering and
the shared loop effect kernels:

- `Q` Equalizer, `C` Compressor, `T` Distortion, `F` Fuzz, `O` Overdrive,
  `D` Delay, `B` Reverb (convolution engine), `K` Dusk, `Z` ZigZ, `G` Griz.
- Chain Reverse is a separate non-destructive pre-FX playback mirror. It leaves
  the immutable adopted clip untouched and matches the destructive sample
  `reverse` transform PCM; the existing destructive `reverse` action remains
  available and unchanged.
- Known but unsupported chain positions `A`, `V`, `H` are preserved as canonical
  metadata in saved chains and shown as disabled/unavailable links; no fake
  control claims they process audio. Full presets whose active settings need
  Arp Delay, Machine Reverb or Harmony are rejected atomically.

## State and commands

The shared `sampler` request accepts `chainGet`, `chainSet`, `chainPreset`,
`chainPresetById`, `chainReset` and `fullPreset` under the existing command
generation/expiry envelope. `chainSet` edits order and/or one effect with the
same fields as the shared regular panels (including EQ `width` and Delay exact
repeat mode/count). Invalid/unknown/duplicate requests and stale
`expectedRevision` values reject without mutating the previous chain, clip or
mixer state. Delay repeat-mode/storage changes and Reverb preset/shape changes
prepare bounded replacement storage off the audio callback and commit only after
the audio owner adopts it; ordinary live edits publish a fresh coherent snapshot.
Replacement preparation is two-phase (message-only staging, then explicit
activation), so a request rejected by a later Delay/Reverb preparation failure
discards its staged candidate without exposing it to the audio boundary or
changing the previously accepted chain/audio. Live restores that cannot prepare
a required replacement disable that effect in the restored snapshot instead of
reporting an enabled effect this generation cannot render.

Reverb disable, removal of `B` from the chain and `chainReset` reset the native
convolution kernel on the audio owner, clearing impulse/predelay history. Bypass
is exact dry output and a later enable starts a fresh tail. Sampler EQ and
Compressor panels use the shared native `equalizer`/`compressor` `curve` read
actions with an explicit `samplerId`; invalid targets and write actions reject
atomically. The editor's WebView2 offline switches are scoped to the synchronous
WebView2 environment construction and restore the caller's
`WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS` value afterwards rather than leaving a
process-wide environment mutation.

New samplers and legacy state whose sampler chain data is missing receive the
regular loop default chain restricted to the sampler-supported effects:
`QCTFODBKZG` (derived from the shared loop default order). Every effect starts
disabled, so initial playback remains exact neutral bypass while all matching
links are shown immediately. Explicitly empty chains (`order=""`, including
`chainReset`) and custom saved chains remain unchanged.

`SamplerState` version 2 persists each sampler's `Chain` child. Version-1
projects and older host state without sampler FX load with that neutral default
chain; explicit empty saved chains stay empty. Malformed version/fields reject
whole-state atomically. Snapshot `samplerFullPresets` marks factory full presets
unavailable when they require unsupported active effects, matching native
rejection.

## GUI and presets

Sampler cards retain all reference controls and IDs and add the regular loop
toolbar: FX button, FULL PRESET selector (factory full preset catalog), CHAIN
PRESET selector (shared factory/user order-only chain preset library), editable
chain field with colored hyperlinks/checkboxes per chain letter, and the
non-destructive chain Reverse `Rvers` toggle. The shared regular panels are
provisioned under named per-sampler Effects Controls tabs (`sampler-<id>`) with
a BACK TO TRACK return control; no sampler-only panel catalog or browser DSP is
introduced. Sampler targets are isolated from loop, input and drone chains.
Sampler user chain presets can be saved/recalled through the shared
`mixer`/`chainpreset` library and by stable ID.

## EXP ALL stems and real-time bounds

Sampler stems now tap the existing single `SamplerBank` voice pass per callback:
DRY is the pre-FX source bus after interpolation/rate/loop/start and chain
Reverse; WET is the actual post-FX chain output. Both remain before the existing
volume/pan/mute/solo stage, so muted/solo-excluded active samplers still write
aligned source/wet stems. Empty chains remain byte-identical DRY/WET pairs;
present effects produce distinct aligned pairs. No second render pass, graph or
recorder is added. Audio callbacks allocate/free/lock nothing; prepared Delay
rings and Reverb convolution state are created only on prepare or worker
adoption boundaries. Hosted instruments, physical device/timing and listening
checks remain separate acceptance work.
