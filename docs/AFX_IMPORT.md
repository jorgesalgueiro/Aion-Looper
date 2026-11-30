# File-defined effects (.afx)

Owner requirement reiterated 30 November 2026: the program must load an `.afx`
effect definition, associate its chain letter with that effect, and generate
its control UI from the file's parameter definitions. This is required product
functionality, not a permanently closed catalog of compiled-in panels.

Native `.afx` import is not implemented. Do not represent a metadata-only panel
or an unavailable DSP as a working imported effect. Harmony remains deferred;
the reference Harmony bundle is format evidence, not an instruction to resume H.

## Observed reference contract

Unchanged `.reference/Ascii-Looper/Modules/effects.js`:

- `loadCustomEffect` parses JSON, accepting a single effect or bundles tagged
  `ascii_looper_bundle` / `ascii_looper_fx_bundle`.
- Single-effect metadata includes `name`, `code`, `processorName`, `workletCode`
  and a parameter list; missing parameters normalize to an empty list. Duplicate
  or invalid parameter names reject before worklet registration/state mutation.
- Registration normalizes the chain code to its uppercase first character,
  checks built-in/custom code collisions, supports replacement by name and
  resolves bundle collisions with a free letter. Preserve stable effect identity
  separately from its assignable chain letter in native state.
- Custom panels are generated from parameter name/label, range, step and current
  value. Controls feed the same effect state that drives processing. Optional
  color/name supply the original module presentation; imports default off.
- Bundles may also contain custom effects, chain/full/effect preset libraries.
  Their compatibility and atomic loading need explicit acceptance, not silent
  partial publication or a rewrite of the source files.

The original audio payload is JavaScript AudioWorklet code. Native Aion keeps
C++ audio ownership and no product AudioContext: a future import slice must
define and verify an actual native DSP execution/translation path. UI generation
alone cannot provide legacy worklet execution. No backend or new dependency is
selected by this requirement reminder.

The supplied reference `harmony-effect.afx` is a bundle with `nativeWorkletCode`,
custom effects and preset libraries. Its parameter records use `minValue` and
`maxValue`, whereas the custom-panel renderer reads `min`/`max`/`step`. Preserve
and test actual schema variants/default behavior with an unchanged-JS fixture;
do not assume one sample is a consistent format specification or alter it to
make the loader pass. Likewise verify processor identifiers against the actual
registered DSP name. Do not run/import this deferred Harmony sample now.

## Consequences for current full-preset work

`LoopTrackMask` masks tracks, not effect letters. D0 storage selection and D1's
cross-effect commit machinery must not redefine the existing built-in letter
list as a permanent file-format whitelist. Preserve built-in IDs; provide a
future bounded registry/descriptor/prepared-owner extension seam for file-defined
effects and descriptor-driven controls, without duplicating DSP in JavaScript.

Keep D1 focused on the existing native transaction. Factory mapping/product
integration and the `.afx` registry/loader/DSP backend are subsequent explicit
slices. Future import acceptance must include actual native audio, file-defined
UI controls, GUI/CLI parity, letter collisions, malformed/failed-load rollback,
state/reload identity, bounded storage/work and callback ownership.
