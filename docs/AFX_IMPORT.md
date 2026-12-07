# File-defined effects (.afx)

Owner requirement reiterated 30 November 2026: the program must load an `.afx`
effect definition, associate its chain letter with that effect, and generate
its control UI from the file's parameter definitions. This is required product
functionality, not a permanently closed catalog of compiled-in panels.

## Native D1.1: sample-accurate control edits

Registry/schema install and control edits are two different time domains and
must not be conflated:

| | registry install | control edit |
|---|---|---|
| when | `beginBlock`, before any sample of the callback renders | an exact sample offset inside a rendered callback |
| transport | `Engine::enqueueAfxInstall` -> `serviceAfxInstall` | `Engine::enqueueAfxValueEdit` -> per-sample `serviceAfxValues` |
| payload | whole prepared snapshot (bounded, POD) | `{frame, letter, instance, values, enabled}` |
| receipt | `AfxInstallResult` (request/generation/transaction/revision) | `AfxValueResult` (request/generation/transaction/applied frame) |
| rejection | stale generation, cancelled, invalid snapshot | past deadline, stale identity, invalid value, cancelled, stale generation |

**Time domain.** An AFX value edit names an absolute engine sample frame in the
same `Engine::clock()` domain the existing command scheduler uses. The message
owner computes it as `anchor + offset`, where `anchor` is `EngineView.frame` (the
first sample of the next callback, as published by the last completed callback)
and `offset` is `0 ... maxScheduleOffset` samples. `offset == 0` means the first
sample of the next callback; `offset == block - 1` means its last sample. The
offset is rejected, never clamped, when it is negative, non-integral, larger than
`maxScheduleOffset`, or the resulting frame is older than the audio frame when it
is serviced (`past_deadline`). An edit whose frame is in the past is *not* applied
late.

**Admission.** Edits are bounded: a fixed SPSC queue of
`afxValueQueueCapacity` entries, frames must be non-decreasing per producer, and
the audio services at most `afxValuePerSample` edits per sample. A full queue or
a non-monotonic/ill-formed request is refused at the Engine boundary. The message
owner allows one outstanding edit at a time (imports/restores are `busy` until its
receipt), so owner-submitted edits are also ordered and bounded.

**Application.** At the accepted sample, before the loop bank renders that
sample, `LoopBank::setAfxDspValues` checks that the letter still names the same
instance (a replacement bumps the instance), validates both values against the
installed declared range, retargets that effect's kernel for every track and
advances the same kernel ramp contract as `AfxKernel.h`: the first sample that
processed after the edit already carries one ramp step. A disabled effect stays
an exact bypass (the kernel is not advanced); re-enabling continues from the last
rendered value. Each track keeps its own ramp, advancing only on samples where
its chain actually processes that letter.

**Receipt and publication.** The audio owner publishes one `AfxValueResult` per
edit in application order. The message owner keeps `committed` values unchanged
until the receipt for its exact request/transaction arrives ready; a rejected or
cancelled edit rolls the pending value back (the previous value stays audible and
saved). Cancellation bumps a serial and keeps ownership until the terminal
receipt, exactly like the install transaction: a receipt observed after a cancel
still commits an already audible edit, and an unprocessed cancelled edit is never
republished. `prepare` retires unprocessed edit requests while a completed,
unread receipt is retained so the owner can reconcile the value that is already
in the prepared registry (the registry and its values survive prepare).

**State.** Saved values remain the committed ones; a pending edit is not written
to host state before its receipt. `afxv`/revision diagnostics are published for
tests and the later UI, but no presentation timer, AudioContext or direct DSP
setter is involved: the GUI and the external CLI send the same `afx` operation,
which reaches the same owner and the same Engine queue.

### D1.1 verification (this session, 3 December 2026)

Windows, Release (`build/windows`): the focused AFX/chain/restore selection
(`afx_dsp_contract_64/128`, `afx_definition_contract`,
`original_afx_schema_contract`, `native_afx_processor_64/128`, signal chain,
effects restore, loop-FX transaction) is 13/13 PASS, and the broader affected set
(including full-preset processor/CLI/audio at 64/128 and 44.1/48 kHz, Arp
bank/connected and Delay/Reverb connected) is 48/48 PASS. The engine-level PCM
contract proves, per sample and against the independent scalar oracle at `1e-6`:

- scheduled edits at offsets `0`, `1`, `block/2` and `block-1` at 64 and 128, at
  44.1/48/96 kHz, with the receipt naming the accepted absolute sample;
- a 20 ms ramp crossing several blocks and a second retarget inside the ramp;
- identical output for the same absolute schedule at 64 and 128 (the fixture
  plays at a common absolute engine frame and compares every sample);
- rejection of past-deadline, cancelled, invalid-value, stale-instance,
  stale-generation and over-capacity edits, with the previous value and PCM
  unchanged, and an exact stateless bypass while disabled;
- a bundle whose second member cannot be prepared leaves the previous complete
  registry, routing, values and audible PCM unchanged.

The processor fixture proves the shared `afx` operation with `offset` queues the
edit, keeps the saved value at the committed one until the receipt, applies it at
the named sample, refuses inadmissible offsets, and that the external CLI (real
`LocalCommandServer` mailbox and `tools/aion.py request`) performs the same
scheduled edit. Allocation watching around `processBlock`/`LoopBank::tick`
remains at zero.

Native WSL Linux, committed snapshot `2d26abc`: 6/6 AFX (definition, DSP 64/128,
original schema reference, processor 64/128 including the CLI scheduled edit).
Linux Debug sanitizers on the new scheduling storage: address+undefined with leak
detection 2/2 PASS, thread sanitizer 2/2 PASS with `setarch -R` (WSL address
randomization aborts TSan before `main`); no report in either run.

## Status (D1, 3 December 2026)

D0's bounded reader/planner is now connected to a real native DSP path. One
compiled backend, `aion.afx.stereo-gain.v1` / `AfxStereoGainProcessor`, proves
file descriptor -> prepared kernel -> Engine audio -> acknowledgement -> host
state. There is still no generated panel, import picker, CLI subcommand of its
own, preset-library merge or legacy JavaScript execution. An imported effect is
audible only through an ordinary per-loop signal chain that names its letter.

## Status (D0, 3 December 2026)

A bounded, off-audio `.afx` definition reader and a read-only registration
planner now exist in the JUCE-free DSP core:

- `source/core/AfxDefinition.h` / `AfxDefinition.cpp`
- `tests/AfxDefinitionTests.cpp` (native contracts plus a `plan` oracle)
- `tests/AfxSchemaReference.cjs` (unchanged-JS loader/panel evidence)

That is a prerequisite, not `.afx` support. There is no product import button,
file watcher, CLI import, generated live panel, letter routing, preset merge or
state-schema change in this slice, and nothing in the parser is reachable from
the audio callback. Do not represent a metadata-only panel or an unavailable DSP
as a working imported effect. Harmony remains owner-deferred; the reference
Harmony bundle is format evidence only, not an instruction to resume H, and it
was not imported or executed by these fixtures.

## Native D1: seam, capacities and transaction

Chosen seam (audited before coding, as assigned):

```
.afx text ──parse(D0)──> candidate ──plan(D0)──> letter/identity
                                   └─resolve──> EffectSpec (message thread)
AfxRegistryOwner ──Engine::enqueueAfxInstall(fixed snapshot)──>
    Engine SPSC queue ──serviceAfxInstall(beginBlock)──> LoopBank::setAfxRegistry
        └─ all-or-nothing install ──> per-track StereoGainKernel in chain order
    result queue ──popAfxInstallResult──> owner commit / whole-document rollback
AionProcessor owns the RPC + ValueTree state; nothing parses or allocates on audio.
```

Fixed capacities and storage:

| Item | Bound | Where |
|---|---|---|
| registered file-defined effects | 8 | `afx::effectCapacity` |
| controls per backend (stereo gain) | 2 (`gain`, `pan`) | `afx::parameterCapacity` |
| identity / label / backend id | 64 bytes each | D0 limits table |
| chain letters | 16 per chain (13 built-in + custom) | `SignalChain::capacity` |
| install request/result queues | 2 entries each, POD | Engine construction heap |
| per-track kernels | 20 tracks x 8 slots, construction heap | `LoopBank::afxKernels` |
| smoothing ramp | 20 ms, clamped to 1..384000 samples | `StereoGainKernel::prepare` |

Entry points:

- `LoopBank::setAfxRegistry(const afx::RegistrySnapshot&)` - audio owner (or
  stopped prepare). Validates the whole snapshot, then applies. Never a prefix.
- `Engine::enqueueAfxInstall` / `popAfxInstallResult` / `cancelAfxInstall` /
  `admitAfxLetters` - sole message owner; one outstanding transaction.
- `AfxRegistryOwner` - message-thread import/edit/restore plus commit/rollback.
- `AionProcessor::request({operation:"afx", ...})` - the same operation the GUI
  and the external CLI (`tools/aion.py request`) already use. No second DSP path.

### Descriptor contract (enforced before prepare/publication)

`gain`: admissible domain `[0, 2]`, default `1`, backend step `0.01`, linear
amplitude on both channels. `pan`: domain `[-1, 1]`, default `0`, backend step
`0.01`, stereo balance (see arithmetic below). A file may narrow a control's
range/label/default/step inside that domain; it can never widen it.

A document is `ready` only if: a compiled `nativeBackend` id matches exactly, the
declared `nativeBackendVersion` (when present) equals the compiled version, the
`processorName` identifies that kernel, and exactly the two named controls are
declared with finite `min`/`max`/`defaultValue`, `min < max`, default inside the
range, and an optional `step` that is finite, positive and not larger than the
range. Missing controls, substituted controls, extra controls, conflicting
`min`/`minValue` spellings, absent defaults/ranges and out-of-domain values are
rejected with a stable status (`missing_parameter`, `unexpected_parameter`,
`ambiguous_schema`, `missing_default`, `missing_range`, `empty_range`,
`default_out_of_range`, `outside_backend_range`, `invalid_step`,
`unknown_backend`, `unsupported_version`, `processor_mismatch`, `legacy_only`,
`no_payload`). A file whose only payload is JavaScript stays `legacy_only` and is
never executed natively.

### Arithmetic and smoothing contract

```
left'  = left  * gain * (pan <= 0 ? 1 : 1 - pan)
right' = right * gain * (pan >= 0 ? 1 : 1 + pan)
```

Stereo balance, unity at centre, no crossfeed or channel mixing; `pan = -1`
leaves only the left channel and `+1` only the right. Gain and pan ramp on one
linear 20 ms schedule per sample; a retarget continues from the value in force,
the first sample after the change already carries one step, and the ramp lands
exactly on the target after `round(rate * 0.02)` samples. The output is therefore
independent of block partition (verified at 64 and 128 and at 44.1/48/96 kHz
against an independent scalar oracle at `1e-6`). `enabled = false` is an exact,
stateless bypass (bit-identical to the un-effected signal). The letter occupies
its chain position: `QE` is EQ (default disabled) then the imported gain. The
chain RPC normalizes with the committed letter mask, so an unregistered letter is
dropped exactly like the original ignored non-catalog characters, and a chain
enqueued directly with such a letter is refused by the mask check; a failed
import can never leave a dangling route, and the built-in alphabet is unchanged.

### Transaction, ownership and state

- A prepared set is published atomically. `setAfxRegistry` validates the entire
  snapshot (letters may not be built-in or duplicated, ranges/values must be in
  domain) before touching routing, kernels or PCM; a rejected request leaves the
  previous registry, values and audio untouched, and the revision unchanged.
- `Engine::enqueueAfxInstall` captures the cancellation serial and requires the
  live generation. `serviceAfxInstall` rejects a stale generation (after host
  reconfigure) or a cancelled request and reports `stale`/`cancelled`; the owner
  rolls its intent back to the last audible registry on any non-ready receipt and
  keeps the intent for one republish after a generation change.
- The acknowledgement names the request, generation and the owner's transaction
  revision; only an exact match commits. The audio registry revision is reported
  separately. Value edits keep the kernel instance and ramp; a changed
  identity/schema bumps the instance and resets that kernel, so a replacement
  never inherits another effect's smoothed state.
- Persisted state is a versioned `AfxRegistry` child of the existing host state:
  per effect `{id, name, letter, backend, processor, version, instance, enabled}`
  and per control `{name, label, min, max, default, step, value, fromFile,
  stepFromFile}`. Reading is strict (exact property sets, canonical control
  order, finite/ordered values, unique free letters, `validEffectSpec`), and a
  malformed or unavailable registry rejects the whole host load before any state
  is mutated. Chain state is validated against the *restored* registry mask, and
  the chain bank waits for the registry's audio acknowledgement, so a restored
  chain can never name a letter that is not installed.
- A session without the child restores no file-defined effects and its chains
  use the built-in alphabet only.

The persisted and published control names are always the backend's canonical
`gain`/`pan`, never a file-supplied string: a parameter declared as `__proto__`
or `toString` is an unexpected control and is rejected, so no file identifier can
reach a JavaScript object key through this path (D0 keeps prototype-like names as
opaque strings; the DSP adapter refuses them instead of mapping them).

### D1-explicit limits
- No unregister/remove command and no re-lettering of a live effect: a chain
  letter, once assigned, is stable routing for the session (replacement keeps
  it). Dropping an effect is done by loading a state without it, which restores
  registry and chains together. The generated-controls slice owns removal UX.
- No generated panel, import picker, file watcher, preset-library merge, MIDI
  mapping, Harmony support or legacy worklet execution. `request({operation:
  "afx"})` is the shared GUI/CLI command; the picker is a later slice.
- No physical-driver, DAW, browser-rendered or listening acceptance follows from
  the native tests.

### D1 verification (this session, 3 December 2026)

Windows, Release, Visual Studio 17 2022 (`build/windows`):

| Check | Result |
|---|---|
| `aion_afx_definition_tests` (D0 retained), `aion_afx_dsp_tests 64`, `aion_afx_dsp_tests 128` | PASS |
| `original_afx_schema_contract` (unchanged-JS loader/panel oracle) | PASS |
| affected set: `afx`, signal chain (+CLI/reference), Arp bank/connected, effects restore, loop-FX transaction, Delay/Reverb connected, full presets (processor/CLI/audio 64/128, 44.1/48 kHz) | 31/31 PASS |
| AFX DSP contract numbers (both block sizes) | pre-install alignment `0`; oracle error `2.98023e-08` (limit `1e-6`); peak `0.240978`; stereo separation `0.319813` |
| callback allocation | zero `operator new/delete` observed around `processBlock` and `LoopBank::tick` |
| processor RPC/state/legacy/CLI (`native_afx_processor_64/128`) | PASS |

Native WSL Linux, committed snapshot `1a9540d` (`/home/jorge/projects/Aion-Looper`):

- 6/6 AFX: definition, DSP 64/128, original schema reference, processor 64/128
  (including the external CLI import/refusal/routing test).
- 7/7 chain (connected + processor/CLI + preset reference), 2/2 effects restore.
- Sanitizers, GNU 13.3 Debug: address+undefined with leak detection 2/2 PASS;
  thread sanitizer 2/2 PASS (run with `setarch -R` because WSL's default address
  randomization makes TSan abort with "unexpected memory mapping" before any
  code runs). No sanitizer report was produced.

Not run here (explicit): REAPER/Ardour, LV2/VST3 validators, Standalone UI /
WebView2, physical audio/MIDI devices, listening, packaging and any
browser-rendered audio comparison. This slice is native software evidence.

## Observed reference contract

Unchanged `.reference/Ascii-Looper/Modules/effects.js`, exercised directly by
small synthetic documents in `tests/AfxSchemaReference.cjs`:

- `loadCustomEffect(fileInput)` reads each selected file, `JSON.parse`s it, and
  routes `ascii_looper_bundle` / `ascii_looper_fx_bundle` to `loadBundle`, a
  single object with `name` + `code` + `processorName` to
  `registerCustomEffect`, and anything else to `Unrecognized .afx format`.
  Failures are caught per file and logged; later files still load.
- `registerCustomEffect` validates before touching the worklet realm, in this
  order: `name`/`code`/`processorName`/`workletCode` must be truthy; a name is
  rejected when it is a factory name and is not already a custom effect;
  `parameters == null` becomes `[]`, any other non-array is rejected, and each
  parameter must have a unique non-empty string `name`; a same-name overwrite
  asks for confirmation unless the bundle path passes `skipPrompt`. JavaScript
  property semantics leak into this validation: the `in` checks reject inherited
  names such as `toString`/`__proto__` as duplicate parameters, and an effect
  named `toString` is rejected as reserved.
- Registration computes `code = fxData.code.toUpperCase().charAt(0)`. A single
  conflict prompts for a replacement letter; a bundle conflict silently takes
  the first free letter of `A..Z` or throws `No free effect codes available`.
  The chosen code is written back into the supplied definition, so replacement
  mutates the caller's object. Stable identity is the effect `name`; the chain
  letter is assignable and is not the identity.
- After the AudioWorklet module resolves, the effect is stored in
  `state.customEffects[name]`, its defaults are copied into `effects[name]`,
  `FACTORY_EFFECTS[name]`, every loop's params/off state, `InputManager`'s
  master params/state and each `DroneSynth` instance. A worklet failure throws
  and leaves all of that unchanged.
- The custom panel is generated from `fx.parameters`: `paramDef.label ||
  paramDef.name`, `paramDef.min`, `paramDef.max`, `paramDef.step`, the current
  value `p[paramDef.name]`, the module title `NAME (code)` and `fx.color ||
  '#fff'`. It does **not** read `minValue`/`maxValue`, and an absent range or
  step is interpolated literally as `undefined` in the range input.
- `loadBundle` processes `customEffects` one by one, then merges
  `fxChainPresets` (string-to-non-empty-string only), `globalPresets` (object
  with `chain` string, `active` object, `params` object), and `effectPresets`
  into `FXNAME_PRESETS` when that library exists (`machineReverb` maps to
  `MACHINE_PRESETS`). Invalid records are silently filtered/dropped, unknown
  effect libraries are ignored, and a throwing member stops the loop with the
  earlier members already registered: the observed behaviour is sequential and
  partial, not atomic.

Observed sample evidence: `.reference/Ascii-Looper/harmony-effect.afx` (read as
JSON only, never registered) is an `ascii_looper_bundle` v0.76.13 with a top-level
`nativeWorkletCode`, one `customEffects.harmony` record
(`name`/`code`/`processorName`/`workletCode`/`parameters`) whose parameter
records use `name`/`defaultValue`/`minValue`/`maxValue` and no `min`/`max`/`step`,
plus an `effectPresets.harmony` library. Its parameter schema therefore does not
match the custom-panel renderer. One sample is not a format specification and
it is not modified or imported; the native parser accepts both range spellings
with explicit provenance instead of assuming either sample is canonical.

## Native D0: bounded parsing

`parseDefinition(text, limits)` is a strict, allocation-bounded JSON reader that
decodes directly into the declaration model. It never executes JavaScript, never
opens a URL/device, and is only called off the audio thread.

Predeclared limits (all checked; tests exercise exact boundaries):

| Limit | Default |
|---|---|
| whole document bytes | 65,536 |
| one JSON string (parse bound) | 65,536 |
| retained worklet source | 32,768 (recorded as size + FNV-1a reference only) |
| effect name / label / library key | 64 / 64 / 64 bytes |
| raw code text | 8 bytes |
| processorName / backend id | 128 / 64 bytes |
| nesting depth / JSON nodes | 24 / 4,096 |
| effects per document / parameters per effect | 16 / 64 |
| entries per library object | 256 |
| custom effects in a supplied registry view | 64 (view field) |

A rejected document exposes no partial candidate set: a bundle is decoded into a
fresh definition and cleared on any malformed/unsupported member. Unknown JSON
keys are ignored for forward compatibility; duplicate JSON keys, duplicate
parameter names and duplicate effect identities are rejected. UTF-8 BOM is
accepted, lone UTF-16 surrogates and raw control characters are rejected, and
numbers must be finite JSON numbers (`1e999` is rejected).

Each candidate carries a stable `id` and a display `name`. A file may declare
`id` (native extension); without it, the parser derives identity from the legacy
`name` and records `identity_derived_from_name` instead of implying that a
rename is impossible. A declared id lets a display rename replace the same
effect instead of creating a duplicate.

Parse validity is separate from native DSP compatibility. `compatibilityOf`
classifies each candidate as `available` (a caller-supplied backend catalog
marks the declared backend implemented and its processor identity matches),
`unavailable`, `processor_mismatch`, `legacy_worklet` or `no_payload`. Legacy
`workletCode`/`nativeWorkletCode` is retained only as opaque source evidence:
size and hash, never executed and never mapped to a vaguely similar built-in.

## Native D0: registration planning

`planRegistration(definition, registryView, backendCatalog)` is pure and
read-only. The supplied view owns built-in/reserved letters, factory names,
existing custom id/letter pairs, the free-letter domain and capacity. Planning:

- keeps the stable id separate from the assignable letter; a new display `name`
  under an existing id is a replacement, and a display name equal to a factory
  identity is rejected as `reserved_display_name`;
- rejects reserved factory identities unless they replace an existing same-id
  custom;
- resolves a single-effect conflict as `needs_decision` with a suggested free
  letter (the reference would prompt; a plan cannot) and a bundle conflict as the
  first free letter, exactly like the `skipPrompt` path;
- reports capacity and free-letter exhaustion, and validates the view itself;
- treats one bundle as one verdict: any rejected member rejects the document, an
  unsupported member keeps the whole bundle unpublishable, and library payloads
  are reported as `library_payload_not_imported` rather than merged;
- never mutates the view, the backend catalog or the built-in catalog, and
  exposes no apply/publish entry point. `publishable` is a planning verdict only.

A letter outside the built-in `signalChainCodes` catalog survives parsing and
planning (the tests use `E`); `SignalChain`'s current list is a default view, not
a permanent file-format whitelist. No live routing, APVTS, preset or audio state
is touched by any D0 entry point.

## Documented native strictness (differences from the reference)

These are intentional, labelled differences with replacement evidence in
`tests/AfxDefinitionTests.cpp` and `tests/AfxSchemaReference.cjs`, not claimed
unchanged parity:

| Case | Reference | Native D0 |
|---|---|---|
| Duplicate JSON key | last value wins | rejected (`duplicate_key`) |
| Duplicate effect identity in one bundle | later record overwrites earlier state | whole document rejected |
| Missing worklet/backend | rejected as invalid format | parses as `no_payload`, plan reports unsupported (kept for diagnostics) |
| `minValue`/`maxValue` | ignored by the panel (`undefined` attributes) | alias-resolved with provenance; conflicting aliases are a decision |
| Missing default/range/step | `undefined` values in the UI | retained as absent; decisions, never invented |
| Prototype-like names (`toString`, `__proto__`) | rejected by JavaScript `in`/property semantics | ordinary opaque strings; generated controls must use `Map`/own-property access |
| Rename | `name` is the only key | stable `id` (declared, else the name fallback) survives display renames |
| Non-letter code | accepted, first character used | rejected by planning (`invalid_letter`) |
| Invalid preset/library record | silently filtered/dropped | whole bundle rejected (or reported, for unknown libraries) |
| Malformed bundle member | earlier members stay registered | no partial candidate/publication |
| Single letter conflict | interactive prompt | `needs_decision` + suggested letter |
| Processor identity | passed to the worklet | compared with the backend identity; mismatch is a decision |
| Worklet source | registered as AudioWorklet JS | never executed; opaque evidence only |

## Not implemented (explicit)

- No native DSP backend, so every real file is `unsupported`/`needs_decision`;
  no imported effect is playable.
- No generated controls, import UI, CLI command, chain-letter routing, registry
  owner, persistence or state-schema bump.
- No preset-library import, no bundle merge, no Harmony support.
- No physical-driver, DAW, browser-rendered or listening acceptance; D0 evidence
  is native software contracts plus unchanged-JS source execution with stubs.

## D1 execution contract proposal

Approaches compared:

1. **Fixed native kernel catalog + file-defined descriptor mapping
   (recommended).** The file selects a `nativeBackend` id and supplies its
   parameter descriptors; a small native kernel implements the DSP. Bounded,
   dependency-free, deterministic, and the existing native owner/transaction
   model applies directly. It cannot execute arbitrary legacy JS, so those files
   stay explicitly unsupported instead of pretending.
2. **Restricted expression VM / JS-to-C++ translation.** Closer to arbitrary
   file DSP, but adds a compiler/VM, new numeric semantics, and its own bounds,
   verification and performance slice. It is a later, separate decision, not a
   prerequisite for useful file-defined effects.
3. **Embedded JS engine (QuickJS et al.).** Rejected: new runtime/dependency,
   real-time-safety and ownership burden, for no D1 product requirement.
4. **Product `AudioContext`/AudioWorklet execution.** Rejected by the project
   policy: native C++ owns audio, no product AudioContext.

Recommended D1 contract (one concrete shape, to be audited before coding):

- Backend payload/identity: the file keeps `name`, `code`, `processorName` and
  `parameters`, and adds `nativeBackend` (id) plus an optional backend version.
  A compiled backend entry carries `{id, processorName, parameter strategy,
  prepare/process/reset functions}`. The id and processor name must match, or
  the plan is `needs_decision`; an unknown id is `unsupported`.
- Parameter descriptors: the resolved `Parameter` records in this slice already
  carry the values both sides need: stable name, label, finite default, min, max,
  step and range provenance. The same descriptors feed the DSP mapping and the
  later generated controls; no second schema and no duplicate authority.
- Prepare-time validation/storage: parse → plan → prepare on the message thread.
  Preparation validates the descriptor, allocates immutable DSP state and smooth
  coefficients up front, and publishes through the existing native owner pattern
  (message-thread command, audio-owned prepared snapshot, generation/epoch
  guards). No reading, parsing or allocation in `process`.
- Bounded callback work: one prepared instance per track/slot, fixed maximum
  block, no locks, no dynamic storage, no device/file/string access; parameter
  smoothing uses the existing native controls.
- Ownership/cancel/replacement/state: a prepared set is published atomically.
  Replacement publishes the new set and retires the old one only after the audio
  acknowledgement; cancel before commit leaves the previous set and PCM intact;
  failure rolls the whole bundle back. Persisted state is
  `{stable id, letter, parameter values}` after commit; changing the letter does
  not change the identity.
- Failure rollback: all-or-nothing bundle preparation, matching D0's verdict.
- Smallest real stereo-DSP proof (D1): one new backend
  `aion.afx.stereo-gain.v1` (`AfxStereoGainProcessor`) with `gain` and `pan`
  descriptors, a file-defined name/letter, a prepared stereo gain/pan kernel and
  exact nonzero stereo PCM at 64/128 blocks and 44.1/48/96 kHz against an
  independent scalar oracle, including prepare/replace/rollback and state/reload.
  That proves the file→descriptor→DSP→owner path; generated controls follow in
  the UI slice built from the same descriptors. The backend decision and actual
  DSP validation must be explicit in the next audit/assignment; D0 selects no
  runtime, compiler or dependency and advertises no execution.

## Consequences for current full-preset work

`LoopTrackMask` masks tracks, not effect letters. D0 storage selection and D1's
cross-effect commit machinery must not redefine the existing built-in letter
list as a permanent file-format whitelist. Preserve built-in IDs; the bounded
registry/descriptor/prepared-owner seam above is the extension point for
file-defined effects and descriptor-driven controls, without duplicating DSP in
JavaScript.

Keep D1 focused on the existing native transaction. Factory mapping/product
integration and the `.afx` registry/loader/DSP backend remain subsequent explicit
slices. Future import acceptance must include actual native audio, file-defined
UI controls, GUI/CLI parity, letter collisions, malformed/failed-load rollback,
state/reload identity, bounded storage/work and callback ownership.


## Codex D1 audit corrections — 3 December 2026

Implementation checkpoint: `050a608`.

- Cancellation retains ownership of a pending request until its terminal audio
  receipt. A cancellation observed before installation rolls back; a ready
  receipt records the already audible commit even if cancellation arrives before
  message service. The owner remains busy until that receipt is consumed.
  Reconfiguration retains a completed receipt because its installed registry
  survives prepare. An unprocessed cancelled request is not republished.
- A bundle containing preset-library payloads is rejected as unsupported with
  `library_payload_not_imported`; D1 cannot silently import only its effects
  while reporting complete-bundle success.
- Restored/prepared specs validate canonical controls, finite in-range defaults,
  usable positive steps, bounded nonempty identities/display names, factory-name
  reservations and unique effect identities as well as letters. An omitted step
  uses the backend step capped to the declared range width.
- Saved descriptor numbers and current controls use enough significant digits to
  round-trip every finite float, including values below 1e-9; fixed decimal
  places were insufficient. The processor regression saves directly after an
  audio commit with its receipt deliberately unread.
- Native import catches preparation allocation failures at the owner boundary.
  The new regression injects allocation failure at successive preparation
  points, requires complete rollback, then proves a fresh transaction succeeds.
- Windows Release: all 15 affected AFX, chain/reference and effects-transaction
  tests passed at this checkpoint. Linux and sanitizer results are recorded in
  the final corresponding `deepchat.txt` audit entry.

Acceptance still open: Engine AFX requests install at callback start and have no
sample-offset field or scheduled value-edit path. Existing scalar/sample-loop
kernel tests do not establish sample-offset command acceptance through Engine.
Complete that D1 timing requirement before advancing to generated product controls.


## Release audit correction — 3 December 2026

This supersedes D1.1's earlier use of EngineView.frame as the RPC scheduling
anchor. The actual Standalone bridge/CLI smoke reproduced past_deadline for a
valid future edit after a slow editor had saturated lossy telemetry.

Engine now publishes the next sample frame independently through the lock-free
afxScheduleAnchor() value at callback completion (and resets it at prepare).
The afx set request uses that fresh audio-owned anchor plus the validated offset.
A callback can still advance after this read: such deadline races remain explicit
failures, without late application or silent clamping. Processor regressions
cover saturated telemetry at 64/128, and the rebuilt actual Windows Standalone
passes WebView/CLI import, scheduled edit and shared receipt checks.

Cancellation now retires a peeked future edit without waiting for its deadline;
the shared cancel/host-restore/destruction paths cancel scheduled values as well
as installs. New cancellation epochs reset producer schedule ordering so a fresh
earlier edit can be admitted. Fixed outstanding credits cover queued edits,
the audio-owned peeked head and unread terminal receipts; capacity cannot be
refilled at the expense of losing receipts. Pending identity storage is fixed
before publication and cannot allocate afterward.

D1.1's native timing path is verified for the documented compiled backend.
Imported values are still session-wide while chain routing is per loop.
Generated controls, file-picker loading and per-loop control ownership remain
the next product slice; arbitrary legacy worklet execution remains unsupported.


## D2: file-driven product workflow — 4 December 2026

D2 connects the accepted descriptor/registry model to the product surface. It is
still one compiled backend (`aion.afx.stereo-gain.v1`); the file chooses the
backend and supplies descriptors, and the same prepared kernel serves every
track. No JavaScript DSP, second engine, preset merge, MIDI learn or Harmony work
was added.

### Per-track model

`afx::EffectSpec` now owns `tracks[20]` (values + enable), not one session-wide
value. `AudioEffect`/`RegistrySnapshot` carry the same 20 value slots and enable
flags, so install and edit payloads remain fixed-size POD with no strings or
allocation. `LoopBank` still has one prepared kernel per effect per track; a
per-track edit retargets only that track's kernel, and an unscoped legacy edit
writes every track's state (the documented pre-D2 meaning of "session value").

Saved state is version 2:

```
AfxRegistry version="2"
  Effect id,name,color,letter,backend,processor,version,instance
    Parameter name,label,min,max,default,step,fromFile,stepFromFile     (xN)
    Tracks
      Track index,enabled
        Value name,value                                               (xN)
```

Reading is strict: exact property sets, canonical control order, exactly 20
`Track` nodes in index order, exactly the descriptor's `Value` nodes with
canonical names, finite in-range values and the existing identity/letter/schema
checks. Version 1 (D1) sessions are read compatibly: the single stored
`Parameter.value` and `Effect.enabled` seed every track, and the next save writes
version 2. A malformed or unavailable registry still rejects the whole host load
before any state is mutated. `color`, labels and the display name round-trip as
bounded presentation text; only a strictly validated `#hex` value is applied as
CSS, so a hostile color survives as data but is never executable style.

### Per-loop edit ownership

`AfxValueEdit` names `track` (`0..19`, or `afx::allTracks` for the legacy
broadcast) and carries the audio-owned take epoch captured at admission. `Engine`
publishes each track's epoch at every completed callback; `LoopBank` bumps it
when the recorded take is replaced (`acceptResult`) and on clear/DEL, but not for
stop/play or an ordinary NORM edit of the same take. A queued per-track edit whose
epoch no longer matches is retired immediately with `stale_track` (rather than
waiting for its deadline) and never rewrites the new take. The existing
`past_deadline`, `stale_identity`, `invalid_value`, `cancelled` and
`stale_generation` outcomes are unchanged. Imports/restores remain one
outstanding transaction; a per-track value edit remains one outstanding edit.

### Import routes

Both product routes end in exactly one owner path:
`parse -> plan -> resolve/prepare -> admit -> audio receipt -> commit`.

- GUI: the original `.AFX` import button now requests a native `choose` action.
  The JUCE file chooser, file read, byte/UTF-8 validation and ownership lifetime
  live on the message thread. The GUI import explicitly requests the original
  disabled/off default; the raw legacy `import` action keeps its enabled default.
- CLI: `tools/aion.py afx import <path>` sends the path, not the document, so a
  legal 64 KiB document does not have to fit the bounded RPC envelope. The native
  reader enforces nonempty, `documentBytes` (65,536) and UTF-8 validity. A raw
  `request {operation:"afx",action:"import",document:"..."}` remains available
  and is still bounded by the same document limit; the command server's 32 KiB
  envelope refuses larger raw requests without truncation.

`choose`/`importFile`/`import` never leave a partial registry, routing, value or
audio change on cancellation, malformed input, unsupported legacy worklet,
unsupported bundle member, capacity exhaustion or prepare failure.

### Generated controls and chain routing

`resources/native/afx.js` builds one panel from the accepted snapshot:

- an effect selector (the registry is the only catalog), the file display name
  and letter, a loop selector 0..19 and the per-track enable checkbox;
- exactly one control per accepted descriptor with the file's label, min, max,
  step and default. Labels/names reach the DOM through `textContent`; no file
  text is interpolated as HTML, CSS or an object key. Double-click resets to the
  file's accepted default;
- each edit is one `afx set` request for the exact selected track. Requests are
  coalesced (one outstanding edit) and the control is not overwritten from the
  committed snapshot while its receipt is pending;
- the chain legend and every loop's effect-toggle row are generated from the
  accepted registry, so a file-defined letter routes like a built-in one and
  remains visible/toggleable before it is added to a chain. The built-in
  alphabet, IDs and markup are unchanged.

### D2 verification (this session, 4 December 2026)

Windows Release, Visual Studio 17 2022 (`build/windows`):

| Check | Result |
|---|---|
| `aion_afx_dsp_tests 64` / `128` (kernel, descriptors, Engine PCM, per-track contract at 44.1/48/96 kHz) | PASS |
| `aion_afx_processor_tests 64` / `128` (RPC, state v1/v2, per-track edits, `stale_track`, file CLI, raw CLI) | PASS |
| focused ctest AFX/chain/restore/loop-FX selection (`afx*`, `original_afx*`, `original_signal_chain`, `signal_chain_connected`, `native_afx_processor_*`, `native_signal_chain_processor_*`, `native_effects_restore_processor_*`, `loop_fx_transaction_*`, `loop_fx_audit_pcm_*`) | 16/16 PASS |
| actual Windows Standalone + WebView2: CLI file import, generated panel, hostile text/color escaping, per-loop keyboard edits, enable toggle, host reload, CLI/DOM parity, scheduled receipt, empty transport, muted output (`tools/TestAfxStandalone.ps1`) | PASS |
| `NativeUiSmoke` (20 original cards, pointer/key acknowledgements, no legacy AudioContext) | PASS |
| actual chain UI at 64/128 (`tools/TestSignalChainUi.ps1`) | PASS |

The per-track PCM contract proves, with the production `Engine` and 64/128
blocks at 44.1/48/96 kHz: track 0 and track 19 render distinct file-defined
stereo values against the scalar oracle (`1e-6`); a scheduled track-0 edit
leaves track 19's samples unchanged; disabling track 0 is an exact bypass while
track 19 stays enabled; DEL retires a queued take-scoped edit without rewriting
the value. Callback allocation watching remains at zero.

Native WSL Linux, committed snapshot `f357088` (implementation `43a982e`), fresh Release build
(`build/afx-d2-linux`, Ninja): 6/6 AFX PASS — `afx_definition_contract`,
`afx_dsp_contract_64/128`, `original_afx_schema_contract`,
`native_afx_processor_64/128` including the external `afx import`/per-track CLI.
Debug AddressSanitizer+UBSan on the core targets (`build/afx-d1-asan`):
`afx_definition_contract` and `afx_dsp_contract_64` PASS with leak detection and
halt-on-error; the 128-block sanitizer run was not completed in this session
(Release 128 passed). Exact sanitizer state is recorded in the corresponding
`deepchat.txt` handoff entry.

Explicitly not verified here: driving the OS file-chooser dialog (the native
`choose` action is exercised only by code path, not an automated dialog), Linux
desktop UI/WebKit, physical devices, DAW hosts, listening and packaging. The
panel is presentation only; no product `AudioContext` and no reference
JavaScript was modified.

## D2.1: import/edit failure atomicity and lifecycle — 4 December 2026

D2.1 audits the existing D2 workflow; it adds no backend, feature, preset merge,
MIDI learn or Harmony work. The starting checkpoint was published source
`5176717`. Two product defects were found and repaired, and the remaining
covered behavior is now pinned by regressions that did not exist before.

### Host load vs a pending value receipt (fixed)

A scheduled value/toggle edit owns its exact audio receipt until the callback
retires it. `setStateInformation` cancels in-flight work and publishes the
restored registry, but its first service point can run before that callback.
`AfxRegistryOwner::replaceAll` then correctly reported `busy`, and the processor
treated that transient owner state as a failed restore and silently dropped the
host state. The new regression reproduced it exactly before the repair
(`FAIL: a pending value receipt is not a failed registry restore`). `serviceAfx`
now treats `busy` as "retry on the next service point" and keeps the validated
intent pending; `queued` still marks the submission, `noChange` completes, and
`invalid`/`unsupported` remain terminal failures. Registry, routing, per-track
values and audio stay consistent while it waits.

### Exact capacity refusal

A rejected registration plan now appends each rejected member's reasons to the
stable `plan_rejected` machine detail. A full registry therefore reports
`plan_rejected;capacity` (with the effect identity) instead of a bare verdict.
The outcome is unchanged: nothing is admitted and no partial registry is
published.

### Regressions added

Production `Engine` PCM (`AfxDspTests`, 64/128 blocks):
- a failed replacement of the working identity (out-of-domain declared schema)
  leaves its values, letter, instance, routing and one clip of exact rendered
  samples unchanged;
- a prepared replacement cancelled before its callback reports `cancelled`,
  never enters the audible registry, and leaves one clip bit-identical;
- filling the registry to `effectCapacity` leaves the routed effect and its PCM
  untouched; a ninth document is refused with `plan_rejected;capacity`.

Shared product operation (`AfxProcessorTests`, 64/128 samples):
- failed replacement, cancelled install and full-registry refusal leave the
  committed registry, revision, per-track values, routing mask and audio owner
  unchanged; a later normal edit still commits;
- a host load that arrives while a scheduled edit still owns its receipt stays
  pending, then restores (the reproduced defect above);
- a reconfigure retires an unserviced scheduled edit with `stale_generation`
  without rewriting the committed or audible value, and the new generation
  accepts a fresh edit.

Generated control (real `resources/native/afx.js`, no product change needed):
- a generation change settles the pending edit without an RPC and is never
  revived; the next edit targets the new generation;
- `stale_track` is terminal (no retry), returns the control to the committed
  value and stays visible;
- a later external receipt supersedes an unread id without replaying it;
- pagehide/reload sends no coalesced edit and ignores late receipts; a reload
  renders the committed value and sends nothing;
- a busy owner retries at most twice and remains visible without being reported
  as a transport failure;
- a coalesced edit keeps its own loop target; a newer value replaces an older
  rejected retry; focused controls are not overwritten; hostile/Unicode
  name/label/color text stays text and is never applied as CSS.

### D2.1 verification (this session)

Windows Release, Visual Studio 17 2022 (`build/windows`):

| Check | Result |
|---|---|
| focused ctest (`afx*`, `original_afx*`, `original_signal_chain`, `loop_fx_*`, `native_afx_processor_*`, `native_signal_chain_processor_*`, `native_effects_restore_processor_*`, `native_bridge_lifecycle`) | 35/35 PASS |
| `aion_afx_dsp_tests 64` / `128` (including the new replacement/cancel/capacity PCM cases) | PASS |
| `aion_afx_processor_tests 64` / `128` (including the restore-busy and `stale_generation` cases) | PASS |
| actual Windows Standalone + WebView2 `TestAfxStandalone.ps1 -IncludeNativeUi` (muted output) | PASS |
| zero callback allocation, zero repeated-snapshot live-allocation growth | PASS |

Linux WSL Ubuntu, committed mirror `c347016` (Release, `build/afx-d2-linux`):
7/7 PASS — `afx_definition_contract`, `afx_dsp_contract_64/128`,
`original_afx_schema_contract`, `native_bridge_lifecycle` (the expanded frontend
suite), `native_afx_processor_64/128`.

Linux ASan+UBSan Debug (`build/afx-d1-asan`, `detect_leaks=1`,
`halt_on_error=1`): `afx_definition_contract` PASS; `afx_dsp_contract_64` PASS
(7m28s wall); `afx_dsp_contract_128` PASS (23m23s wall, 418,852 KiB peak RSS).
No AddressSanitizer, LeakSanitizer, UBSan or runtime-error marker appears in
these logs. This closes the outstanding D2 core sanitizer gate at 128 samples.

Linux TSan Debug (`build/afx-d1-tsan`): the default run refuses to start in this
WSL environment with `FATAL: ThreadSanitizer: unexpected memory mapping` (the
ASLR entropy parameter is not readable here), so the gate was run with
`setarch --addr-no-randomize`. `afx_dsp_contract_64` and `afx_dsp_contract_128`
both PASS with no race warning (the 128-block run took about 38 minutes under
TSan). This is an environment workaround, not a product change.

### D2.1 explicit limits

Driving the OS file-chooser dialog is still exercised only by code path, not by
an automated dialog. Linux desktop/WebKit interaction, physical audio/MIDI,
DAW hosts, listening and packaging were not revalidated here. The panel remains
presentation only; no product `AudioContext` and no reference JavaScript was
modified. The TSan ASLR workaround does not change the shipped binaries.

## D2.2: native picker cancellation and lifetime ownership — 4 December 2026

The `.afx` chooser is now one owned asynchronous intent instead of an open/closed
flag plus a path. It adds no backend, DSP, schema or UI-markup change.

### Ownership model

`beginAfxChooser(enabled)` captures three authorities in the intent:

- a non-zero **token**, bumped whenever an intent opens or retires;
- the current **audio generation**;
- the current **host-restore epoch**, incremented by an accepted
  `setStateInformation`.

The completion callback carries its token into `completeAfxChooser`. A completion
whose token no longer matches returns before touching any state. The service
consumes a published path only after re-checking the token-era generation and
restore epoch, and only while the committed owner is idle. Cancellation and
supersession bump the token and retire the path, so neither a queued completion
nor an unconsumed selection can import later.

### Boundaries

- `afx cancel` retires the chooser with the registry transaction; an abandoned
  dialog cannot import, publish status or leave its busy state behind.
- Editor destruction, `pageAboutToLoad` and the Windows hide-to-`about:blank`
  path call `cancelAfxChooser`, matching the WAV-export navigation lifetime.
- A newer chooser supersedes a completed-but-unserviced earlier selection.
- A host state load retires an open chooser and any unconsumed selection during
  its next message service point; its late completion cannot overwrite the
  restored registry.
- An audio reconfigure retires the intent through its captured generation; a
  chooser opened afterwards imports into the new generation normally.
- Processor destruction sets the existing lifetime flag, retires the token/path
  and then destroys the dialog.
- A completed selection that arrives while an install/value receipt or a host
  restore still owns the transaction now waits for that exact receipt instead of
  being consumed and dropped as a transient `busy` refusal. The regression suite
  exposed that ordering: the picker was serviced before the owner receipt and
  the selected file was lost after a reconfigure or host load.
- The native dialog is destroyed only on the message thread. A host prepare
  thread retires the intent and leaves the dialog for the next message service
  point; no chooser/filesystem work runs on the audio callback.

### Regressions added

`AfxProcessorTests` drives the production owner path through
`beginAfxChooserForTest`/`completeAfxChooserForTest` (the same functions the real
`FileChooser` callback uses; only the OS dialog is skipped):

- open A, cancel, open B, deliver A's valid path while B waits: A never imports,
  publishes no status, cannot release B, and B imports exactly once with its
  descriptors, disabled default and audible values;
- OS Cancel completes with no file and releases ownership without a mutation;
- a completed-but-unserviced selection is superseded by the next chooser and by
  `afx cancel`;
- a completed selection waits for an outstanding value receipt and then imports;
- empty-document and malformed-document refusals publish their exact status and
  leave the committed and audible effect unchanged, followed by fresh recovery;
- a host load and a reconfigure each retire an open/completed intent; a late
  selection cannot overwrite the restored/previous effect or publish status;
- after every refusal, ownership returns to zero and a new chooser imports.

### D2.2 verification (this session)

Windows Release, Visual Studio 17 2022 (`build/windows`):

| Check | Result |
|---|---|
| focused ctest (`afx*`, `original_afx*`, `signal_chain*`, `effects_restore*`, `loop_fx_*`, `native_bridge_lifecycle`) | 35/35 PASS |
| `aion_afx_processor_tests 64` / `128` (including every D2.2 chooser case) | PASS |
| actual Windows Standalone + WebView2 `TestAfxStandalone.ps1 -IncludeNativeUi` (reload, generated controls, muted output) | PASS |
| zero callback allocation, zero repeated-snapshot live-allocation growth | PASS |

Linux WSL Ubuntu, committed mirror `353d9b9` (Release,
`build/afx-d2-linux`): 7/7 PASS — `afx_definition_contract`,
`afx_dsp_contract_64/128`, `original_afx_schema_contract`,
`native_bridge_lifecycle`, `native_afx_processor_64/128`.

### D2.2 explicit limits

The real OS file dialog is not driven by automation; the injection exercises the
same owner entry points the dialog callback uses, not the operating system's
Cancel/OK buttons. Editor close/reload/navigation are wired to the same tested
native cancellation method, but the dialog itself was not clicked in this
session. Physical audio/MIDI, listening, packaging and non-Windows desktop UI
remain separate checks. No product `AudioContext` was added and the committed
registry/routing/value semantics are unchanged.

### Codex D2.2 audit, 4 December 2026

The audit reproduced a completed-selection cancellation ordering defect: the
ordinary request service read/imported a selection before handling `afx cancel`.
Cancellation now retires the picker after envelope/session validation and before
that service pass. A regression uses an empty selected file so an obsolete
read/status publication cannot be hidden behind an unchanged `queued` caption.
Completions are one-shot, including after OS Cancel; duplicate valid paths cannot
replace the accepted path. Processor destruction now obtains message-manager
ownership before changing chooser lifetime state or destroying the dialog.

Clean Windows and Linux Standalone builds and targeted bridge/AFX/coordinated
restore tests (5/5 per platform, including processor 64/128) pass. This does not
add OS dialog interaction, physical device, or chooser sanitizer evidence.

## D2.3: exact file-import outcome feedback — 4 December 2026

D2.3 makes the native `.afx` file route understandable in the existing ASCII
workflow, including the first import before any generated panel exists. It adds
no backend, DSP, schema, MIDI target or letter-conflict resolver. The published
effect and the editor-free CLI `importFile` route are unchanged.

### One sequence-owned feedback record

The message owner now keeps one bounded import record next to the picker. It is
the single presentation authority for a picker import and is published in every
snapshot as:

| Key | Meaning |
|---|---|
| `afxImportSerial` | Monotonic serial; changes exactly when a stage changes. |
| `afxImportStage` | `none`, `choosing`, `queued`, `ready`, `refused` or `cancelled`. |
| `afxImportGeneration` | Audio generation the intent was opened/admitted under. |
| `afxImportRequest` | The install request this import owns (0 before admission). |
| `afxImportReason` | Bounded machine reason (`empty_document`, `no_effects`, `plan_rejected;capacity`, `member_unsupported;no_executable_payload`, ...). |
| `afxImportEffect` | Bounded accepted effect identity (never a path or file text). |
| `afxImportLetter` | Accepted chain letter once the effect is committed. |

`afxPickerMessage` remains the raw last picker/file-route admission token for
compatibility; a presenter uses the sequence-owned record above. No path, file
label, CSS or HTML ever enters the record.

### Fencing rules

- `choose` publishes `choosing` with the generation captured for the intent.
- A selection is admitted as `queued` only; admission is not success. The exact
  install receipt for `afxImportRequest` resolves it to `ready`, or to `refused`
  with the owner's native failure reason. `afxImportLetter` is filled from the
  committed spec at that point.
- A busy/deferred owner (a value/install receipt or host restore) leaves the
  completed selection pending: the stage stays `choosing`/`queued` and no busy
  refusal is published.
- `busy`/`failed` install receipts publish `refused` with their reason; `stale`
  installs retire the record instead of claiming failure for an effect that is
  no longer owned by that request.
- A newer unrelated receipt (external CLI import, host restore, superseding
  chooser) retires the pending claim instead of borrowing the receipt.
- OS Cancel (`completeAfxChooser` with no file) publishes `cancelled`; an
  explicit `afx cancel` retires an unadmitted picker immediately. For an admitted
  install, feedback waits for its exact receipt: cancelled if audio rejected it,
  ready if audio already installed it before cancellation. A terminal caption
  is never rewritten by a later cancel gesture.
- Host state load retires the record immediately. A reconfigure retires the
  pending-generation record; the owner's documented republish of an accepted
  registry intent into the new generation never revives that retired caption.
- Editor close/reload/navigation uses the lifecycle cancellation, which retires
  any caption (including a terminal one) so a new document cannot inherit it.
- A closed document renders nothing: the pagehide listener stops the module and
  a late snapshot cannot update the DOM.

### Presentation

`resources/native/afx.js` creates one `#native-afx-import` line in the existing
`.fx-bundle-section` (falling back to `#mod-chain`) at construction, independent
of any generated effect panel. It renders the native stage with `textContent`
only, bounds file-provided reason/identity text to 160 characters, neutralises
control characters and never interpolates file data into CSS. `choosing` and
`queued` from a different audio generation are hidden. Messages are:

- `CHOOSING .AFX FILE...`
- `IMPORT QUEUED: <identity>` / `IMPORTED <identity> (<letter>)`
- `IMPORT REFUSED: <reason>`
- `IMPORT CANCELLED`

The original imported effects still start disabled/off (`choose` sends
`enabled:false`), and the generated panel remains the only control surface.

### Regressions added

`AfxProcessorTests` (production owner path through the existing test chooser
hooks; no production bypass RPC):

- choosing + OS Cancel publish their stages and import nothing;
- empty, unsupported and malformed documents publish exact native reasons and
  leave the committed registry and audible owner unchanged;
- a valid import publishes `queued` (not ready) and only its own install receipt
  turns it `ready`, with matching request, identity and letter;
- a value receipt defers the completed selection as `choosing`, never as a busy
  refusal, and the import settles after its exact receipt;
- A's pending caption is replaced by B, and A's own receipt never turns B's
  caption ready; B settles under its own request;
- host load and reconfigure retire pending captions, and a late or republished
  install cannot revive them;
- lifecycle cancellation retires a queued caption; explicit cancel publishes
  `cancelled` with the cancelled request and leaves the committed effect;
- an import at the documented capacity bound is refused with the native
  `capacity` reason and publishes no partial registry.

`AfxFrontendTests.cjs` exercises the real `afx.js` against a DOM shim:

- a first-import refusal is visible while no generated panel exists;
- queued is rendered as pending and the exact ready caption follows;
- choosing/cancelled and the old-generation pending suppression are visible;
- hostile/Unicode/oversized reason text stays bounded plain text with no markup
  or CSS interpolation;
- a closed document ignores a late result and a later retirement.

`AfxStandaloneSmoke.cjs` checks the real Standalone WebView2 page: the import
line exists empty before any import, and an editor-free CLI `importFile` neither
fabricates picker feedback nor fills the line. The Codex audit extends this to
nonempty choosing/cancelled captions through the real native snapshot fields,
opening the actual chooser and cancelling it through the production API. It
does not click OS buttons or select a file through the OS dialog.

### D2.3 reported verification (DeepSeek, before Codex audit)

These historical passes did not establish nonempty native-to-DOM feedback: the
frontend fixture incorrectly used a nested object instead of the native flat
fields, and the original Standalone smoke only checked an empty caption. The
Codex audit corrects those fixtures while retaining their existing assertions.

Windows Release, Visual Studio 17 2022 (`build/windows`, incremental):

| Check | Result |
|---|---|
| `aion_afx_processor_tests 64` / `128` (all D2.1/D2.2 plus the new D2.3 cases) | PASS |
| focused ctest (`afx*`, `native_bridge_lifecycle`, `native_effects_restore*`, `signal_chain*`, `loop_fx_*`) | 35/35 PASS |
| `tests/BridgeTests.cjs` (real `afx.js` + bridge frontend contracts) | PASS |
| actual muted Standalone + WebView2 `TestAfxStandalone.ps1 -IncludeNativeUi` (import line, CLI negative control, panel, escaping, reload, scheduled edit) | PASS |
| zero processor callback allocation and zero repeated-snapshot live-allocation growth | PASS |

Linux WSL Ubuntu (`build/afx-d2-linux`, Ninja):

| Check | Result |
|---|---|
| targeted build `aion_afx_processor_tests` and `aion_signal_chain_processor_tests` | PASS |
| `aion_afx_processor_tests 64` / `128` | PASS |
| focused ctest (`afx*`, `native_bridge_lifecycle`, `native_effects_restore*`, `signal_chain*`) | 13/13 PASS |
| `tests/BridgeTests.cjs` | PASS |
| Standalone target (`AionLooper_Standalone`) link/build | PASS |

No tolerance was changed and the original JS/assets were not modified.

### D2.3 explicit limits

The real OS chooser buttons are still not driven by automation. This slice adds
no Linux desktop/WebKit interaction, physical device/listening, chooser
sanitizer/concurrency, DAW or packaging evidence. No product `AudioContext` or
arbitrary worklet execution was added; the native stereo-gain/pan backend
remains the only supported imported backend.

### Codex D2.3 audit

The audit reproduced two defects missed by the original fixtures: the UI read a
nested feedback object while native snapshots expose flat `afxImport*` fields,
and explicit cancellation could report cancelled after audio had already
installed the import but before its ready receipt was consumed. The UI now reads
the public wire fields. Admitted cancellation remains pending until its exact
receipt establishes ready or cancelled; cancelled intent is not proof of rollback.
Frontend fixtures now use the actual wire shape and retain their existing
caption, escaping and lifecycle assertions.

A strengthened real-chooser smoke also reproduced a cancellation stall. Moving
native dialog destruction outside the picker mutex resolved that observed stall:
the actual dialog now opens and is programmatically cancelled through production
RPC, nonempty choosing/cancelled captions reach the DOM, navigation retires the
caption, and the original CLI/panel/escaping/reload/scheduled-edit smoke passes.
No OS-button clicking or OS file selection is claimed.

Final clean Windows/Linux Standalone builds pass targeted bridge/AFX processor
and coordinated restore checks, 5/5 per platform at 64/128 samples. The general
NativeUiSmoke passed before the final dialog-lock cleanup; the strengthened AFX
Standalone smoke passed after it. Sanitizers were not rerun for these UI/message
owner changes. Source checkpoints: `dd75b40`, `3e50cc1`.

## D2.4: explicit single-effect chain-letter conflict resolution — 4 December 2026

D2.4 lets a GUI file import of ONE supported effect whose requested chain letter is
occupied become an explicit user decision instead of a dead-end refusal. It reuses
the planner's `needs_decision`/`suggestedLetter` result and the existing
explicit-letter admission rules. It adds no backend, DSP, schema, MIDI target,
bundle-resolution behavior or arbitrary worklet execution.

### Native decision ownership

`AfxRegistryOwner::availableLetters()` publishes the A-Z availability projection:
the built-in chain alphabet and every committed custom letter are removed with the
same conflict rule the planner uses. `AfxImportOutcome` also names the occupied
`requestedLetter`. This is a projection, not a resolver: `import(document,
explicitLetter, ...)` remains the sole admission authority and is re-run on
confirmation.

The message owner keeps one `AfxLetterDecision` for a picker file that parses as a
single supported effect and reports `needs_decision`:

- the exact validated document bytes (never the path), so a file edit after
  selection can never change what the user confirms;
- the identity, occupied `requestedLetter`, planner `suggestedLetter` and current
  free-letter set;
- the original disabled/off default;
- the picker token, audio generation and host-restore epoch captured when the
  selection was consumed.

It is bounded message-thread state under `midiSettingsMutex`; the document is never
published. Snapshot fields are `afxDecisionSerial`, `afxDecisionActive`,
`afxDecisionGeneration`, `afxDecisionEffect`, `afxDecisionRequested`,
`afxDecisionSuggested`, `afxDecisionLetters` and `afxDecisionReason`. The import
stage gains `needs_decision`.

### Confirmation

`{operation:"afx", action:"confirmLetter", letter, decision}` carries the decision
serial and the current generation. Under the one owner lock it revalidates the
serial, picker token, generation and host epoch, then:

- refuses stale/superseded confirmations (`The letter decision is no longer
  current`) without touching anything;
- keeps the decision and reports `busy` while another install/value transaction
  owns the owner;
- retires the decision with `identity_exists` if the same identity appeared while
  it waited (the user can then start a normal stable-letter replacement);
- retires it with `capacity` if the registry filled up meanwhile;
- refreshes `afxDecisionLetters`/serial and reports `letter_unavailable` if another
  import took the chosen letter (the GUI must select again);
- otherwise calls the ordinary `import()` with the retained document, the chosen
  letter and the original disabled default. Admission publishes `queued`; the
  decision is retired, and only the exact install receipt publishes `ready` (or
  the owner's exact refusal). No audio mutation or success claim happens before
  that receipt.

While idle, the service also refreshes the availability/caption when another import
changes the free-letter set, so the GUI cannot keep offering a taken letter.

### Presentation

`resources/native/afx.js` renders, inside the existing FX-bundle import area, the
`LETTER IN USE: <letter> - CHOOSE A FREE LETTER` caption plus one
`#native-afx-decision` row: a plain `<select>` of the validated A-Z free letters
(the suggested letter preselected), `CONFIRM` and `CANCEL`. Confirmation sends the
fenced serial; cancel uses the existing explicit `afx cancel`. All text is
`textContent`-only and bounded; no file text becomes markup or CSS. The controls are
independent of a generated panel (a first-import decision is visible with an empty
registry), and they are hidden/retired on a refreshed decision, a new chooser,
confirmation, cancel, host load, reconfigure, editor reload/navigation or close.
A closed document ignores late decision snapshots.

### Preserved behavior

- Same-identity replacement keeps its stable letter and creates no decision.
- Multi-effect bundles never open a letter decision. Their existing planner rule is
  unchanged; an unresolvable bundle (for example insufficient remaining capacity)
  remains an explicit atomic refusal with no partial registry and no decision.
- Unsupported backend files remain refused and create no decision.
- `import`/`importFile` and the editor-free CLI keep their existing responses and
  explicit-letter compatibility.

### Regressions added

`AfxProcessorTests`:

- occupied letter creates a live serial/token/generation-owned decision with the
  exact free-letter set, no install and no committed/audible mutation;
- explicit non-suggested free-letter confirmation queues exactly one disabled
  effect, publishes its generated controls and routing, and commits only after its
  own audio receipt;
- editing the selected file after the picker completed cannot change the confirmed
  import: the retained validated bytes are authoritative, never a reread file;
- same-identity replacement keeps E and adds no effect/decision;
- cancel retires the decision without importing; a new chooser retires it and its
  old serial is rejected;
- another import taking a letter refreshes the decision; the old serial and the
  taken letter are refused, a still-free letter then confirms;
- the identity appearing while waiting retires the decision with `identity_exists`;
- host load, reconfigure and lifecycle cancellation each retire it and reject the
  old confirmation;
- a decision that loses the last capacity slot is retired with `capacity`;
- an unresolvable bundle is refused atomically with no decision.

`AfxFrontendTests.cjs`:

- decision rendering before a generated panel, option construction from the flat
  wire fields, suggested default and explicit confirm/cancel requests;
- availability refresh/serial fencing, busy double-click suppression, hostile/
  Unicode text staying bounded plain text and only A-Z options;
- closed-document late-decision suppression.

`tests/AfxDecisionUi.cjs` with `tools/TestAfxDecisionUi.ps1` drives the real
production `AionProcessor` + `AionWebEditor`/WebView2 in the existing
`aion_mouse_host` test fixture. `MouseWorkflowHost --afx-decision` adds a test-host
only file hook that seeds a completed picker selection (the OS dialog itself is not
automated); no production RPC or product surface is added. The smoke proves the
occupied-letter UI, a real pointer/keyboard letter choice and confirm, the disabled
import and routed panel, cancel, a letter taken while waiting, same-identity
replacement, unsupported refusal and reload retirement at 64/128.

### D2.4 reported verification (DeepSeek, before Codex audit)

Windows Release, Visual Studio 17 2022 (`build/windows`, incremental):

| Check | Result |
|---|---|
| `aion_afx_processor_tests 64` / `128` (D1/D2.1/D2.2/D2.3 plus every D2.4 case) | PASS |
| focused ctest (`afx*`, `native_bridge_lifecycle`, `native_effects_restore*`, `signal_chain*`, `loop_fx_*`) | 35/35 PASS |
| `tests/BridgeTests.cjs` (real `afx.js` + bridge contracts) | PASS |
| `tools/TestAfxDecisionUi.ps1` real WebView2 decision flow at 64 / 128 | PASS |
| actual muted Standalone `TestAfxStandalone.ps1 -IncludeNativeUi` | PASS |
| zero processor callback allocation and zero repeated-snapshot live-allocation growth | PASS |

Linux WSL Ubuntu (`build/afx-d2-linux`, Ninja):

| Check | Result |
|---|---|
| targeted builds (`aion_afx_processor_tests`, `aion_signal_chain_processor_tests`, AFX/DSP/loop-FX/restore targets) | PASS |
| `aion_afx_processor_tests 64` / `128` | PASS |
| focused ctest (`afx*`, `native_bridge_lifecycle`, `native_effects_restore*`, `signal_chain*`, `loop_fx_*`) | 35/35 PASS |
| `tests/BridgeTests.cjs` | PASS |
| `AionLooper_Standalone` link/build | PASS |

No tolerance was changed and the original JS/assets were not modified. The Linux
checkout is left with the changed files uncommitted for this test run (no push,
package or release).

### D2.4 explicit limits

The real OS chooser buttons are still not automated; the decision flow is fed
through the test-host picker hook, not by clicking the OS dialog. Linux
desktop/WebKit, physical devices/listening, chooser sanitizer/concurrency, DAW hosts
and packaging were not revalidated here. No product `AudioContext`, arbitrary
worklet execution or bundle letter-resolution broadening was added.

### Codex D2.4 audit, 4 December 2026

The audit reproduced inactive decision controls occupying rendered space:
inline `display:flex` overrode the browser's default `hidden` styling. Visibility
now sets both `hidden` and an explicit display value. The real UI gate checks
`getClientRects()` before a decision and after confirmation, retaining all prior
state, pointer, keyboard, routing and ownership assertions.

A native regression also reproduced non-ASCII confirmation text aliasing a
free ASCII letter when narrowed to `char`. Validation now checks the full code
point before narrowing. Rejection preserves the pending decision and registry;
normal ASCII lower/upper-case handling remains. Frontend lifecycle regressions
reproduced late confirm/cancel failures notifying a closed document. Both async
handlers now suppress late notifications and new RPCs after pagehide. Pending
decision UI from another generation is also hidden.

Independent final checks at `8f4603c`: clean Windows/Linux Standalone builds;
bridge/AFX/chain/coordinated restore processor tests, 7/7 per platform at 64/128;
actual decision pointer/keyboard flow and rendered visibility at 64/128; actual
clean Windows NativeUiSmoke and Standalone AFX smoke, including real chooser
open/programmatic cancel. Output muted and original settings restored. No OS
button clicking, Linux desktop, physical-device or sanitizer evidence is added.
DeepSeek's dirty Linux copies were preserved on `codex/d24-linux-preserved`
before syncing clean committed sources; no dirty checkout was reset.

## D2.5: decision-action ownership under delayed requests — 4 December 2026

D2.5 hardens one supported single-effect letter decision when decision A is
replaced by decision B while A's confirm/cancel request or reply is still in
flight. The audit reproduced the defect before repairing it: `confirmDecision`
read `current()` at dispatch, so a B snapshot appearing after A had rendered sent
B's serial together with A's rendered letter; `cancelDecision` sent an unscoped
global `afx cancel`; and one global busy flag plus unowned catch/finally allowed A's
late reply to clear, hide, notify about or replay against B. The new frontend
regression failed with `9 !== 4` (B's serial instead of A's) before the repair.

### Rendering ownership

`renderDecision` records the exact decision it rendered: serial, audio generation
and the stable native chooser token (`afxDecisionToken`). Confirm and cancel act on
that rendered record, never on a newer `current()` snapshot substituted at
dispatch. If B becomes current before the next poll, a click on A's still-rendered
controls remains an A gesture and is refused natively instead of silently acting
on B.

In-flight decision requests are tracked per rendered key, not in one global flag.
A's pending confirm/cancel cannot disable B's controls; B can confirm or cancel
while A is still delayed. A reply, error or finally deletes only its own pending
key and only notifies or updates when its key is still the rendered decision. A
delayed A success cannot hide B, and a delayed A failure cannot notify about or
clear B. A failure for the same decision re-enables its controls for one fresh
explicit retry; there is no automatic confirmation or retry loop. A closed page
still suppresses every late notification/action (D2.4 audit).

### Scoped cancellation

A decision cancel is now
`{operation:"afx", action:"cancel", decision, token, generation}`.
`Processor.cpp` validates and services this scoped form BEFORE ordinary service can
consume a newer selected path. Under the owner lock it requires an active decision
with the exact serial, the exact stable token, the exact rendered audio generation
and current host-restore epoch. A mismatch is refused without touching the picker,
the registry, a restore or a newer decision. A matching cancel retires only that
decision and publishes its cancelled stage; it does not cancel an unrelated owned
transaction or reset host-restore state.

The legacy no-serial `afx cancel` remains a global operation for CLI callers that
intentionally cancel current work. A malformed scoped cancel (missing/wrong token,
zero serial, wrong generation) is an error and never falls back to the global
operation. `confirmLetter` accepts the stable token when present and rejects a
mismatch; existing callers that omit it keep the serial/generation/epoch fencing.

### Regressions added

Frontend (`AfxFrontendTests.cjs`): a rendered A confirm/cancel uses A's serial and
token when B is already current; A's in-flight request does not block B; A's late
failure is not reported against B and does not clear B's busy state; A's late
success does not hide B; a same-decision failure permits one fresh explicit retry.
The pre-existing pagehide late-reply suppression is retained.

Native (`AfxProcessorTests.cpp`): delayed A confirm and scoped cancel after B
replaces A; malformed/missing-token/zero-serial/wrong-generation scoped cancels;
token-mismatched confirm; B's own fresh confirm; a matching scoped cancel retires
only its decision; legacy global cancel still cancels the current decision; a stale
scoped cancel is validated before service while a newer selection path waits (the
newer decision is then created normally); host load and reconfigure retire the
decision and make its scoped cancel stale; the exact rendered generation is
required.

Real UI (`tests/AfxDecisionUi.cjs` / `tools/TestAfxDecisionUi.ps1`): a view-layer
test-only hold queues A's actual confirm/cancel invoke (the real bridge/native
paths are unchanged), B is created through the test-host picker injection, the
held A invoke is released, and B must remain active; B's fresh confirm/cancel then
succeeds. The same flow covers a host state load, an audio reconfigure (test-host
audio-pause handshake around the production `prepareToPlay`) and editor reload,
including a confirm captured before reload and released after it. All
choice/confirm/cancel input is real CDP pointer/keyboard; no product bypass RPC
exists.

### D2.5 reported verification (DeepSeek, before Codex audit)

Windows Release, Visual Studio 17 2022 (`build/windows`, incremental):

| Check | Result |
|---|---|
| `aion_afx_processor_tests 64` / `128` (all D2.4 plus D2.5 ownership cases) | PASS |
| focused ctest (`afx*`, `native_bridge_lifecycle`, `native_effects_restore*`, `signal_chain*`, `loop_fx_*`) | 35/35 PASS |
| `tests/BridgeTests.cjs` (real `afx.js` + bridge contracts, including the D2.5 frontend cases) | PASS |
| `tools/TestAfxDecisionUi.ps1` real WebView2 delayed-ownership flow at 64 / 128 | PASS |
| actual muted Standalone `TestAfxStandalone.ps1 -IncludeNativeUi` | PASS |
| zero processor callback allocation and zero repeated-snapshot live-allocation growth | PASS |

Linux WSL Ubuntu (`build/afx-d2-linux`, scoped commits 499c0b7/1995965; the
build/test run used the product/test sources of 499c0b7, and the later commits add
the reload-held UI case and this documentation):

| Check | Result |
|---|---|
| targeted builds (`aion_afx_processor_tests`, `aion_signal_chain_processor_tests`, AFX/DSP/loop-FX/restore targets) | PASS |
| `aion_afx_processor_tests 64` / `128` (all D2.4 plus D2.5 ownership cases) | PASS |
| focused ctest (`afx*`, `native_bridge_lifecycle`, `native_effects_restore*`, `signal_chain*`, `loop_fx_*`) | 35/35 PASS |
| `tests/BridgeTests.cjs` (including the D2.5 frontend cases) | PASS |
| `AionLooper_Standalone` link/build | PASS |

The Linux mirror is clean (scoped commits only; no copied uncommitted sources). No
tolerance was changed and the original JS/assets were not modified.

### D2.5 explicit limits

The real OS chooser buttons are still not automated; decision creation uses the
test-host picker injection and the held-action cases queue the real view-layer
invoke, not an OS button. Linux desktop/WebKit, physical devices/listening, chooser
sanitizer/concurrency, DAW hosts and packaging were not revalidated here.
Sanitizers were not rerun for this slice. No product `AudioContext`, new backend,
MIDI target or bundle-resolution broadening was added.

### Codex D2.5 audit, 4 December 2026

The audit reproduced accepted confirm/cancel controls reappearing when polling
replayed the last active decision snapshot after the RPC succeeded. A single
bounded accepted-owner record now suppresses that stale row and prompt until
the native projection catches up. A fresh decision remains usable, and late
replies for another owner do not replace the record.

A production processor regression also reproduced a malformed token-only
cancel falling back to global cancellation and retiring a newer decision. Any
cancel carrying either decision or token metadata now enters scoped validation;
missing fields are refused before service. Legacy cancels without either field
retain their global CLI behavior.

The audit also encountered a Standalone checkbox assertion failure and an
explicit zero-offset CLI `past_deadline` refusal. The stronger pointer fixture
observed the checkbox moving offscreen after scrolling, before input dispatch.
It now measures a visible, stable rendered target before sending one ordered
move/press/release sequence. Passive wire/DOM diagnostics remain available for
failures. The final real-app smoke and six rapid gain/checkbox cycles pass.
The CLI smoke retries at most twice, solely for an explicit unapplied terminal
deadline rejection; unknown outcomes are never retried. Original state/PCM
assertions and native zero-offset deadline-rejection coverage remain unchanged.

Independent clean Windows/Linux Standalone builds and targeted bridge/AFX/chain/
coordinated restore processor tests pass 7/7 per platform at 64/128. Actual
WebView held-action decision ownership flows pass at both block sizes. The audit
does not add OS-button clicking/file selection, Linux desktop, physical device
or sanitizer evidence. Product checkpoint: `87562be`.


## D2.6: DeepSeek connected PCM report - 4 December 2026 (audit below)

The connected gate is now closed at 64 and 128 samples with an exact immutable
float reference. The previous constant/residue and PCM16-fitting oracle was
invalid: the production static recorder folds up to 20 ms of tail into the clip
head and subtracts the clip mean, and WAV adds PCM16 quantization. That
conditioning is intended and unchanged.

### Exact reference seam

A test-only, bounded worker path supplies the committed clip's exact float
channels without touching the audio callback:

- LoopBank::requestExport(track, waveformId, floatPcm) reuses the existing
  pinned-export ownership and single-outstanding bound. The worker copies
  channels[0]/channels[1] into WavExport::floatLeft/floatRight, with
  sampleRate, waveformId and the admitted generation. The product WAV route
  remains loatPcm=false and unchanged.
- AionProcessor::exportClipFloatForTest(track) /
  	akeClipFloatForTest(track, WavExport&) are message-thread test methods only.
  They validate the live waveform identity and generation, refuse busy/stale
  requests, and are not exposed through RPC/UI/CLI. The mouse host writes the
  arrays as clip-float.bin / clip-float.json for the fixture.
- No allocation, free or lock was added to the callback: the request admission
  is a bounded POD queue push; the copy happens on the existing export worker.
  ExportTests also exercises the same float path at Engine and LoopBank level,
  consecutive exports, stale identity and the single-outstanding bound.

### Oracle and coverage

	ests/AfxConnectedAudio.cjs now:

- records two real eight-second stereo clips through the GUI, then fetches both
  exact committed float clips (identity/generation checked against the snapshot);
- imports a supported file through the picker hook, resolves the occupied Q
  letter with real key/pointer input, routes the file letter with the generated
  per-loop checkboxes, and keeps the original disabled default;
- fits the playback phase once against the exact clip, then predicts every
  rendered sample as the documented stereo-gain kernel applied to those exact
  samples and the fitted centre-pan/master scale;
- Window A covers bypass, enable, two generated gain-drag requests, the rapid
  slider while the checkbox off/on runs on the held unacknowledged invoke, and
  one scheduled CLI edit whose receipt is the exact admitted frame;
- Windows P+/P- set the generated pan control to both sides, play, and compare
  every rendered sample against the exact clip with the signed balance;
- runs the other track against its own exact float clip as an exact bypass.
  The previous undefined period/500 ms other-track branch is removed.
- zero-offset CLI handling now validates its OWN terminal request: `ready` must
  equal the admitted frame and values; past_deadline must leave the committed
  values. Negative, fractional, over-range and stale-generation offsets are
  checked as immediate refusals. Cancel, malformed import, DEL, reload and
  same-identity replacement cases are reached by both block sizes.

Maximum absolute rendered error (limit 1e-6) at the exact float reference:

| Window | 64 samples | 128 samples |
|---|---|---|
| A gain/enable/rapid/CLI | 1.85e-8 | 2.52e-8 |
| P+ pan | 1.83e-8 | 2.01e-8 |
| P- pan | 1.74e-8 | 1.88e-8 |
| other-track exact bypass | 1.44e-8 | 1.44e-8 |

Real Windows Standalone/WebView2, production processor/editor, 64 and 128:
both runs PASS with the real picker hook, generated controls, routing, CLI
mailbox and rendered-output capture. `rendered_output_capture_contract` (the
c6d4ca7 ownership/native-clock/conditioning regression) also passes.

### Explicit limits

The OS file-chooser buttons are still not automated (the picker hook seeds a
completed selection). Linux desktop/WebKit, physical devices/listening, DAW
hosts, sanitizer/concurrency and packaging were not revalidated in this
continuation. The float export is a test-only seam; the shipped product WAV/CLI
and DSP paths are unchanged. No push, package or release was performed for this
assignment.

### Codex D2.6 audit - 4 December 2026

Audited `dee2174` / handoff `952ef5e`; fixes `52613a3`, fixture correction
`e71d984`. The original phase/scale fit in each effected pan window could absorb
an incorrect pan gain, and only the left output channel entered the PCM maximum.
The active oracle now uses the fixed float centre-pan gain (`cos(pi/4)`), sync-off
integer source-offset alignment without amplitude/fraction fitting, and BOTH
rendered output channels. Each pan window also rejects the bypassed-pan model
at the same fixed calibration. Unused abandoned fitted-source helpers were
removed; the 1e-6 threshold and real GUI/CLI flow are unchanged.

The float-export message helper incorrectly called the explicitly audio-only
inspection method, racing mutable clip state. It now consumes coherent published
snapshots under the existing non-audio owner mutex and leaves identity validation
to audio. Generation changes previously cleared its busy flag before consuming
the outstanding export, permanently occupying Engine export capacity; empty or
failed results also left the host polling forever. Completion now drains the
owned result and returns a terminal empty payload on stale/failure; the host
publishes a rejection. An active product WAV owner excludes float admission.

New processor regressions exercise generation change before dispatch, single
ownership, terminal rejection, fresh float recovery and subsequent product WAV
admission at 64/128, retaining callback allocation/free checks. The regression
initially assumed auto-play after finish; it now accepts either committed playing
or stopped clips while requiring nonempty PCM. Windows processor tests 2/2 PASS;
Linux processor plus recorder tests 3/3 PASS, with native core `--export` PASS.

Independent Windows WebView2 connected 64/128 gates PASS under the stricter
oracle: maximum 1.793733e-8 at both sizes (limit 1e-6), 214,016 and 224,000 rendered
frames respectively. Dry prefixes match the fixed-gain model exactly; the other
track maxima are below 7.45e-9. D2.6 is accepted for these windows and their exact
receipts. Logs: `build/afx-d26-owner-connected.log`, `build/afx-d26-owner-processor.log`
and native Linux `build/afx-d26-owner-tests.log`. Build/core-export final status is
recorded in the compact owner handoff.

This does NOT establish post-reload/replacement audio: the end-of-fixture lifecycle
checks are metadata only. D2.7 must prove wet PCM after editor reload and supported
same-identity replacement, plus audible rollback after refusal/cancel, using the
same exact float clips and fixed-gain stereo oracle. Broader legacy backends,
OS-picker buttons, Linux desktop/WebKit, physical devices/listening, sanitizer and
release acceptance remain separately scoped. No push/package/release this audit.
## D2.7: audible imported-effect lifecycle after reload/replacement/refusal - 5 December 2026

D2.7 closes the D2.6 gap that only checked lifecycle metadata after an editor
reload and same-identity replacement. The connected tests/AfxConnectedAudio.cjs
fixture now proves, with the same exact immutable float clips and fixed-gain
stereo oracle, that the imported effect remains audibly active after an editor
reload, that a replacement's declared disabled defaults are an exact bypass, that
enabling and editing the replacement runs its own kernel from its declared
defaults, and that malformed/unsupported imports and a cancelled letter decision
leave the playing effected clip unchanged. No product source, DSP, schema or
backend was changed: no defect was reproduced in these windows.

### Added rendered windows

- **R - reference wet set.** With loop 1 stopped, the generated gain and pan
  controls are used to set a clear nondefault enabled state (observed 1.3 and
  +0.38), the exact values are asserted against the native snapshot, playback
  starts on the sync-off integer phase and the full rendered window matches the
  exact float clip through the stereo-gain kernel. The dry-bypass model is
  rejected at the same fixed scale.
- **L - after a real editor reload.** Page.reload rebuilds the WebView while
  playback continues; the native generation is unchanged. The fixture asserts
  the registry count, stable letter, accepted instance, per-track enabled state,
  committed gain/pan, per-loop route and clip identity independently of the DOM,
  then the regenerated panel's file-defined min/max/step/value, selected effect,
  target loop, enable checkbox and route checkbox. Fresh output matches the same
  wet kernel at 1e-6; the committed float clip is re-fetched and compared
  byte-for-byte; history is unchanged.
- **F / K - refusal and cancelled decision while wet.** A malformed document and
  a cancelled letter decision (requested built-in Q) are injected through the
  real picker hook while the nonzero effected clip plays. Each rendered window
  spans the attempt and matches the unchanged committed kernel; count, instance,
  values, clip identity and history are unchanged.
- **X / Y / Z - same-identity replacement recovery.** The replacement is imported
  after the refusals. It proves one instance bump, the stable letter, the kept
  route and the declared disabled defaults (gain 1.2, pan 0) in the native
  snapshot and the regenerated panel; the disabled replacement is an exact
  audible bypass and rejects the old wet instance. Enabling it renders the
  declared default exactly (rejecting both dry and the old instance). The
  generated replacement gain/pan edits (the range press and its drag are separate
  receipts) then render through the replacement kernel from those declared
  defaults at their exact receipt frames; a model that starts from the replaced
  instance's old state/ramp is rejected.

The test still records two real eight-second clips, uses the real picker hook,
generated controls, P+/P-, shared CLI routes, the exact float-clip export, and
keeps the D2.6 window A, pan, other-track bypass, zero-offset and offset refusal
checks. Bounded callback work, recorder ownership and the float terminal/recovery
contract are untouched; their processor/export regressions still pass.

### Reported verification (DeepSeek, this session)

Windows Release, Visual Studio 17 2022 (build/windows, incremental; only the test
fixture and documentation changed):

| Check | Result |
|---|---|
| tools/TestAfxConnectedAudio.ps1 -Blocks 64 | PASS |
| tools/TestAfxConnectedAudio.ps1 -Blocks 128 | PASS |
| native_afx_processor_64 / native_afx_processor_128 | PASS |
| rendered_output_capture_contract | PASS |
| aion_core_tests --export | PASS |

Rendered maxima (limit 1e-6): 64 samples 1.7956705455901556e-8 over 433,472
stereo frames; 128 samples 1.7978275757002393e-8 over 449,920 frames. The
replacement-kernel windows include three real generated-edit receipts (the range
press and its drag each produce one) and maximum errors of 1.7287488773831683e-8
(64) and 1.5560684296644922e-8 (128); the replaced instance's old state/ramp model
differs by 0.0408.

Linux WSL Ubuntu, existing clean mirror at e71d984 (product sources identical to
this checkout for AFX; the new fixture/docs are not part of the Linux build):
aion_afx_processor_tests 64 and 128 PASS (including the float terminal/fresh
stereo/product WAV recovery cases) and aion_core_tests --export PASS.

### D2.7 explicit limits

The editor reload is a real WebView page reload of the same processor, not host
state serialization, DAW session reopen or a physical OS file-picker button. The
picker hook seeds a completed selection; OS chooser buttons remain unautomated.
Linux desktop/WebKit, physical devices/listening, DAW hosts, sanitizers and
packaging were not revalidated. These windows prove the supported stereo-gain
backend only, at 48 kHz and 64/128-sample blocks; no broader backend, timing,
hardware or release acceptance follows.
### Codex D2.7 audit - 5 December 2026

Audited `06bd885` / handoff `74e7e5e`; fixture fixes `b32936d`. No product defect
was reproduced, and no product source/DSP/schema/backend was changed.

The reported unsupported-import coverage originally exercised only malformed
JSON. A new well-formed file with an unavailable native backend is now refused
while wet playback continues, and its own native reason, complete control state,
instance, route, generation, clip/history and rendered PCM are checked. Picker
injection now waits for a freshly cleared acknowledgement plus a newer native
import serial/outcome, so an earlier refusal caption cannot stand in for the
current selection. Frame bounds explicitly prove that refusal and cancel captures
span their acknowledged attempts.

The cancel window was asserted but omitted from the final lifecycle maximum;
it is now included with all refusal windows. The stale-instance negative control
previously measured the already-wrong pre-edit prefix. It now must disagree during
the replacement edit's first 960-sample ramp, independently of that prefix. This
rejects retention of the old settled state into the new ramp; it does not simulate
an old in-flight command completing after replacement.

Independent Windows WebView2 runs before and after the fixes PASS at 64/128.
The strengthened run compares 510,912 / 529,792 rendered stereo frames; lifecycle
maximum is 1.795670546e-8 at both sizes (unchanged 1e-6 limit). Stale-model ramp
errors are 0.03427 / 0.03616. All original D2.6 checks remain. D2.7 is accepted
for these specified lifecycle windows.

Unchanged Windows processor 64/128 plus recorder contracts pass 3/3; core
`--export` passes. Independent native Linux mirror `e71d984` (clean) passes the
same 3/3 and core export gate; its product sources and native gate files are
identical to this checkpoint, so no rebuild was needed. Windows logs:
`build/afx-d27-owner-{baseline,fixed,native,export}.log`. Linux results were
observed directly in this audit, not inferred from DeepSeek's report.

The oracle deliberately requires a single clip pass: native loop-boundary fades
are not modeled. It must fail explicitly on a crossing, not silently wrap or
relax tolerance. Editor reload remains distinct from host-state serialization.
No Linux GUI, OS-picker buttons, physical devices/listening, DAW, sanitizer or
release evidence is added. The next assigned slice returns to FULL PRESET's
connected GUI/CLI rendered-audio gate; see the compact `deepchat.txt` handoff.

## D3: second native file-defined backend (stereo low-pass) - 7 December 2026

D3 adds one bounded compiled backend through the existing `.afx` parse ->
descriptor -> prepared registry -> shared native GUI/CLI/audio path. It is a real
backend dispatch, not a fifth descriptor for the stereo-gain kernel. The accepted
stereo-gain backend, its IDs, state schema and exact arithmetic are unchanged.

### Backend contract

| Item | Value |
|---|---|
| id | `aion.afx.stereo-lowpass.v1` |
| processorName | `AfxStereoLowpassProcessor` |
| backend version | `1` |
| controls | `cutoff` (Hz), `resonance` (Q), canonical order |
| cutoff domain | `[20, 20000]`, default `1200`, file default step `1` |
| resonance domain | `[0.5, 10]`, default `0.707`, file default step `0.01` |

A file may narrow either range or supply labels/steps; it can never widen the
compiled domain. Exactly the two named controls are required, in any source
order; a substituted control (`gain`, `tone`, ...), a missing control or a third
control is refused with the same stable descriptor statuses the gain backend
uses. `backendCatalog()` advertises both kernels, so a low-pass file is
`available` to the planner rather than `unsupported`.

**Sample-rate / Nyquist policy.** The saved and published control value is the
file/user value in Hz. The DSP's *effective* cutoff is clamped to
`min(20000, 0.45 * sampleRate)` at coefficient preparation; at 8 kHz a 20 kHz
target is therefore processed as 3.6 kHz while the control and saved state still
read 20 kHz. This is an explicit stored-control versus rate-clamped-DSP
distinction, not a silent rewrite of the file or session value. Q is clamped to
`[0.5, 10]` in the same last-defence layer.

**Coefficient and smoothing method.** Per channel, a topology-preserving-transform
(TPT) state-variable low-pass is used. Its steady-state low-pass response is the
same bilinear filter as the RBJ biquad, but the integrator state remains
meaningful while the filter is modulated. `g = tan(pi*cutoff/rate)` and
`k = 1/Q` are computed once when a target changes (install, value edit) and
cached; no coefficient calculation, trig or allocation happens per sample. A
target change starts one linear 20 ms ramp of `g` and `k` from the values
currently in force, with the first processed sample already carrying one step
and an exact snap at the end. The previous D3 implementation linearly
interpolated RBJ biquad coefficients while carrying transposed-direct-form
history; Codex's audit showed that this can transiently amplify a quiet source
by more than 100x. The convex-triangle argument only covered each frozen
coefficient set, not the time-varying filter. D3.1 replaced it (see below).
Ramp length uses the existing 20 ms contract (`round(rate * 0.02)`, clamped to
1..384000 samples). Subnormal integrator history is flushed to zero. Stereo
channels never crossfeed.

**Bypass/re-enable/reset.** `enabled = false` is an exact, stateless bypass: the
kernel is not advanced, so enabling starts from the filter history last rendered
(the same rule the gain kernel uses). `STOP ALL`, `DEL`/clear, a host
reconfigure, and a same-identity replacement with a changed instance reset the
slot: coefficients snap to the committed target and both channel histories are
cleared. A value edit keeps the instance and both channels' continuous state.

### Dispatch and state

`afx::AfxKernel` is now a fixed-size tagged slot holding both compiled kernels;
`afx::kernelKind(Backend)` selects the arithmetic and `LoopBank` installs,
retargets, resets and processes by that tag. An imported slot is therefore not
silently a `StereoGainKernel`. `backendParameterCount`/`backendParameterName`
are the single canonical schema authority used by descriptor validation, state
reading and the generated controls.

Host state stays version 2 and its text layout is unchanged. A low-pass effect
persists its backend/processor/version and its canonical `cutoff`/`resonance`
descriptors plus per-track values, exactly like a gain effect. Reading is strict
per backend: the parameter count and names come from the compiled backend, so a
gain-shaped `Parameter` list cannot be loaded as a low-pass (or vice versa).
Saved sessions without a low-pass effect are unaffected.

The CLI gained `afx set ... --cutoff <Hz> --resonance <Q>` on the existing shared
`afx set` operation; it refuses a control the target effect does not have instead
of silently dropping it. The GUI panel is generated from the published
descriptor list, so it shows one `cutoff` and one `resonance` control, with the
file's labels/ranges/steps, and no fabricated `gain`/`pan` controls.

Public example: `resources/native/stereo-lowpass.afx` (code `X`, `id`
`aion.example.stereo-lowpass`, cutoff `20..20000`, resonance `0.5..10`).

### D3 verification (this session, 7 December 2026)

Windows Release, Visual Studio 17 2022 (`build/windows`):

| Check | Result |
|---|---|
| focused ctest (`afx*`, `signal_chain*`, `effects_restore*`, `loop_fx*`, `native_bridge_lifecycle`) | 35/35 PASS |
| `afx_dsp_contract_64` / `128` (gain contracts retained; low-pass kernel, descriptors, mixed registry, Engine PCM at 8k/44.1k/48k/96k) | PASS |
| `native_afx_processor_64` / `128` (low-pass import, generated state, route, per-track values, reconfigure + saved-state reload, refusal, same-identity replacement, CLI file import and `--cutoff/--resonance`) | PASS |
| `original_afx_schema_contract`, `original_signal_chain_contract`, `native_bridge_lifecycle`, `loop_fx_*`, `native_effects_restore_*` | PASS |
| actual Windows Standalone + WebView2 `TestAfxStandalone.ps1` (public example via CLI, generated cutoff/resonance panel, shared edit, muted output) | PASS |
| actual connected audio `TestAfxConnectedAudio.ps1 -Blocks 64` / `128` (real picker hook, generated controls, routed playback, exact float clip) | PASS both |
| zero callback allocation/free and zero repeated-snapshot live-allocation growth | PASS |

Kernel checks at 64/128 include: 1 kHz passband versus 8 kHz attenuation
(measured passband RMS 0.353268, stopband 0.00455614 at Q 0.707); stereo
independence; finite/bounded output at 8k/44.1k/48k/96k/384k for cutoff/Q
extremes; the 8 kHz effective-cutoff clamp; smooth edits with a mid-ramp
retarget; exact reset; and bit-identical rendering through arbitrary 1..610
sample callback partitions, including a coefficient edit inside a partial block.
Engine PCM error limits are unchanged at `1e-6`; observed
errors were `5.96e-8` (8 kHz), `2.98e-8` (44.1/48) and `5.96e-8` (96 kHz) at 64,
and `5.96e-8`/`2.98e-8`/`5.96e-8`/`5.96e-8` at 128. The 384 kHz edge is
kernel-level only.

The connected low-pass window used a real picker import of a file-defined
`cutoff 20..8000`, `resonance 0.5..6` effect on loop 1 (the gain effect disabled
as an exact bypass). The steady window matched the independent scalar biquad
oracle at **0** maximum error at both block sizes; the dry/bypassed model differs
by `0.008236` at the fixed output scale. The second window spanned a generated
cutoff drag (target `288 Hz`) and a scheduled CLI edit (`cutoff 700`,
`resonance 1.1`, offset 2048) and also matched at **0**; the old-state model
differences by `0.343444` (64) and `0.345678` (128). Clip identity/length/history
and the other track were unchanged. That dynamic LP2 window used the superseded
RBJ coefficient ramp and its implementation-coupled oracle; it is historical
diagnostic evidence, not the D3.1 acceptance (see below).

Native WSL Ubuntu, fresh clean source tree at `HEAD 0f37ce3` plus the D3 patch
(`/home/jorge/projects/Aion-afx-d3-linux`, Release Ninja):

| Check | Result |
|---|---|
| `afx_dsp_contract_64` / `128`, `afx_definition_contract`, `original_afx_schema_contract` | 4/4 PASS |
| `aion_afx_processor_tests 64` / `128` (including the low-pass and external CLI coverage) | PASS |

### D3 explicit limits

- The real OS file-chooser buttons are still not automated. The connected test
  seeds a completed picker selection through the existing test-host hook; the
  Standalone smoke uses the editor-free CLI file route. The OS dialog itself was
  not clicked or used to select the example.
- The low-pass musical quality was not listening-tested. Frequency response,
  exact rendered PCM, continuity and stability are software evidence, not a
  claim of subjective sound quality.
- 384 kHz was exercised at the kernel/descriptor level; the production Engine
  PCM windows are 8k/44.1k/48k/96k. The connected rendered windows are 48 kHz.
- No Linux desktop/WebKit interaction, physical audio/MIDI device, DAW host,
  wrapper validator, sanitizer re-run, packaging or release was performed in
  this slice. Linux evidence is the identical-source native kernel/processor
  regressions above.
- No Harmony/Machine work, general worklet runtime, broad effect migration,
  MIDI target, factory preset or package/version bump was added.


## Codex independent D3 audit - 7 December 2026: NOT ACCEPTED

Audited implementation `e2eaaf9`, partition test `c745161` and handoff checkpoint
`2d577f3`. The import/descriptor/dispatch/state integration passes its current
software gates, but live low-pass edits reproduce a blocking sound-quality
failure. No product DSP was repaired in this audit; the next assignment is D3.1.

At 48 kHz, Q=0.707, input `0.1*sin(n*0.31)+0.03*cos(n*0.11)` for 24,000
samples followed by silence, input peak is 0.129963. A static 20 kHz cutoff
outputs peak 0.129963. Alternating valid cutoff targets 20/20,000 Hz every
1,920 samples (40 ms) outputs peak 15.8186 and adjacent-sample step 1.33532.
One downward edit from 20 kHz to 20 Hz at frame 4,800 produces peak 11.9937.
Both Windows/MSVC and Linux/GCC reproduce these figures at ordinary Q=0.707;
this is not limited to high resonance or a numerical comparison mismatch.

The retained diagnostic `tests/AfxLowpassAutomationAudit.cpp` exits 1 on this
implementation, with static controls alongside the failed live edits. Compile
as C++20 with `source` on the include path. It is an explicit standalone audit,
not yet registered in CTest because the local CMakeLists.txt contains unrelated
owner research. Windows build/run commands and evidence are retained in
`build/codex-d3-probe-src/CMakeLists.txt`, `build/codex-d3-automation.log` and
`build/codex-d3-linux-automation.log`. The broader rate/hold/Q sweep is retained
in `build/codex-d3-probe.log`; its 48 kHz Q=10 peak reaches 35.4137.

A separate production Engine reproduction (`build/codex-d3-probe-src/engine.cpp`,
`build/codex-d3-engine.log`) uses the existing recorded-clip fixture, normal
registry install/routing and sample-scheduled AFX value commands. All 25 edits
receive ready results with zero callback heap activity. At 64/128 samples,
10,477 / 10,233 rendered frames hit the Engine full-scale clamp; the static-high
control peaks at 0.452616 with zero clipped frames. The Engine probe exits 2.
The output clamp hides the raw filter overshoot by hard clipping it.

The earlier convex-triangle argument establishes stability of each frozen
coefficient set. It does not establish smooth/bounded behavior of the
coefficient-varying filter with carried transposed-direct-form state. The earlier
claim that the ramp therefore cannot click or blow up is not supported. The
observed defect concerns transient amplification and clipping; the probes do not
establish mathematical divergence or an infinite-value failure.

Independent passing evidence: Windows focused native/processor/schema 6/6
(`build/codex-d3-tests.log`); native Linux kernel/definition/schema 4/4 plus
processor 64/128 including external CLI (`build/codex-d3-linux-*.log`); actual
Windows picker-hook/generated-control/GUI/CLI connected audio at 64/128
(`build/codex-d3-connected.log`). Existing gain lifecycle checks remain passing;
low-pass steady/edit PCM matches its existing oracle at 0 error for those narrow
windows. Exact agreement with that oracle did not detect the new automation
quality failure. The connected reload/refusal/replacement windows exercise the
gain backend; they must not be cited as low-pass-specific coverage.

All six changed product sources, native DSP/processor/CLI tests, CLI tool and
example have matching normalized hashes in the Linux source-only snapshot.
Its two Windows UI fixtures differ and were not used for Linux validation
(`build/codex-d3-linux-source.log`). No Linux GUI or all-file identity is claimed.
DeepSeek's earlier Standalone smoke remains reported evidence, not independently
rerun in this audit. Listening, devices, wrappers and sanitizers remain unverified.
No commit, push, packaging or release was performed for this audit. The December 6
public preview predates D3. Do not advance to FULL PRESET or another feature
until D3.1 repairs the reproduced burst with meaningful replacement evidence.

## D3.1: bounded live low-pass edits - 7 December 2026

The audit's blocking failure was reproduced before any DSP change. With input
`0.1*sin(n*0.31)+0.03*cos(n*0.11)` (peak 0.129963), 48 kHz, Q 0.707:

| Case | Pre-repair peak | Repaired peak | Pre max step | Repaired max step |
|---|---|---|---|---|
| static 20 kHz | 0.129963 | 0.129963 | 0.0358 | 0.0358 |
| alternating 20/20000 Hz every 1920 samples | **15.8186** | **0.129962** | 1.33532 | 0.03429 |
| one 20 kHz -> 20 Hz edit at frame 4800 | **11.9937** | **0.129961** | 0.11284 | 0.03580 |

The production Engine probe reported 10,477 / 10,233 full-scale frames with 25
accepted edits at 64 / 128; the repaired Engine reports peak 0.452636 / 0.460581,
zero clipped frames, 25 ready receipts and zero callback heap. The old argument
that the convex frozen-coefficient triangle makes the ramp safe was wrong: it
covers each frozen filter, not a time-varying filter carrying transposed
direct-form history.

### Repair

The low-pass is now a **TPT state-variable filter per channel**. `g =
tan(pi*cutoff/rate)` and `k = 1/Q` are computed once per target change and cached;
the 20 ms ramp advances `g`/`k` per sample without per-sample trig. The
integrator state remains meaningful during the ramp, so large downward/upward
edits, repeated automation and mid-ramp retargets stay bounded without a limiter,
changed control ranges, output clipping or a different product topology. The
steady-state low-pass response is the same bilinear filter as the RBJ biquad,
which is why the retained static frequency/response vectors still apply.
`enabled = false`, re-enable, STOP/DEL/reset/prepare and same-identity replacement
semantics are unchanged; the backend ID, processor, version, descriptor domains,
state schema, rate clamp and GUI/CLI ownership are unchanged. Fixed storage is
still prepared up front; the callback has no allocation, free or lock.

`tests/AfxLowpassAutomationAudit.cpp` is retained as the independent standalone
audit (C++20, `-I source`; it exits 0 on the repaired kernel). The same modes are
retained in `AfxDspTests`' `aion_afx_dsp_tests` automation contract, together with a
production Engine 25-edit case. The old RBJ `OracleLowpass` remains in the native
tests as a historical steady-state diagnostic; dynamic-edit comparisons now use
the independent TPT SVF oracle. D3's old dynamic LP2 windows matched the
implementation-coupled RBJ ramp and are retained only as historical evidence.

### D3.1 verification

Windows Release (`build/windows`):

| Check | Result |
|---|---|
| retained `AfxLowpassAutomationAudit.cpp` | exit 0 (was exit 1) |
| `afx_dsp_contract_64` / `128` (automation at 8k/44.1/48/96/384k, ordinary and high Q, single/alternating edits, impulse, silence, unequal stereo, arbitrary partitions) | PASS |
| production Engine automation 64 / 128 (25 edits, ready receipts, zero heap) | PASS; 0 clipped frames |
| focused ctest (`afx*`, `signal_chain*`, `effects_restore*`, `loop_fx*`, `native_bridge_lifecycle`) | 35/35 PASS (`build/afx-d31-windows-tests.log`) |
| actual connected audio 64 / 128 (`build/afx-d31-connected-{64,128}.log`) | PASS both |

The extended connected windows use quiet nonzero loop playback, real shared CLI
receipts and the fixed output scale. A 8000 -> 20 -> 8000 Hz edit pair produced
peak 0.148479 with zero full-scale frames, exact SVF maximum error 0 (both block
sizes) and a no-edit model difference of 0.179244 / 0.174152. A low-pass editor
reload preserved instance/route/values and matched the SVF oracle; a malformed
import while wet preserved complete state and matched the SVF oracle; a
same-identity replacement bumped the instance, kept the letter/route and was an
exact disabled dry bypass (error 0, old wet state difference 0.012134). Clip
identity, length and history were unchanged throughout.

Native WSL Ubuntu, fresh source tree at `/home/jorge/projects/Aion-afx-d3-linux`:
`aion_afx_dsp_tests 64/128` and `aion_afx_processor_tests 64/128` PASS; the
standalone audit exits 0 with the same post-repair figures. Normalized SHA256 of
the changed source/test/tool files matched Windows at the checkpoint.

### D3.1 explicit limits

High-Q resonance can legitimately approach or exceed full scale for material
near the cutoff: with Q=10 the audit input reaches 0.436 at 48 kHz and 1.011 in
one 384 kHz mode, versus 0.104 for static-high at ordinary Q. That is filter
resonance, not the repaired transition burst; no limiter or range change hides
it. Listening, physical devices, DAW/wrappers, Linux desktop/WebKit, OS chooser
buttons, sanitizers, packaging and release remain unverified. No new backend,
Harmony/Machine work, factory preset, MIDI feature, wrapper, profiling campaign
or release was added.


## Codex independent D3.1 audit - 7 December 2026: software repair accepted

Audited repair `6894e00` and handoff `1a00073`. No additional product DSP defect
was reproduced in this audit. Acceptance covers the documented software, native
ownership and connected behavior; it does not certify listening/device quality.

The retained standalone automation test is independently sensitive: compiled
against the old `2d577f3` header in an isolated include tree, it exits 1 with
15.8186 alternating and 11.9937 single-downward peaks. The same test body against
the repaired header exits 0: 0.129962 / 0.129961 peaks, without relaxed thresholds
or narrowed ranges. Windows and native Linux reproduce the repaired figures.
See `build/codex-d31-{oldAutomation,automation,linux-automation}.log`.

The retained production Engine probe now exits 0 at 64/128: all 25 scheduled
edits receive ready receipts, peaks 0.452636 / 0.460581, zero clipped frames and
zero callback heap (`build/codex-d31-engine.log`). An independent 50-case sweep
uses random log-frequency cutoff targets, ordinary/high and changing Q, unequal
stereo followed by silence, five rates 8k/44.1k/48k/96k/384k and hold intervals
1/17/127/479/1920 samples. All cases remain finite within their documented
headroom bounds; worst peak 0.534464 (`build/codex-d31-stress.log`). This finite
sweep is evidence, not a proof over all possible automation or listening quality.

The connected fixture had an acceptance gap: `lpFitPrefix` aligned a complete
capture but validated only its first 512 samples. It now checks every sample of
the base, post-reload and refusal captures, retaining the 1e-6 threshold and
one-clip-pass bounds. The refusal capture must also span its own native refusal
snapshot frame. A helper-level fault injection proves sensitivity: the old
helper accepts corruption at frame 2047, whereas the new helper rejects it;
both accept the clean fixture (`build/codex-d31-window-sensitivity.cjs`). No
product source changed for this coverage repair.

Independent actual WebView2 GUI/external CLI connected 64/128 runs pass with
these strengthened checks (`build/codex-d31-connected.log`). Large cutoff edit
pair peak is 0.148479 at both sizes, clipped frames 0, independent SVF error 0
and stale/no-edit differences 0.173906 / 0.159552. Complete post-reload captures
(15,872 / 15,488 frames) and complete refusal captures (31,296 / 27,776 frames)
match at zero maximum error. Low-pass replacement is exact disabled bypass,
rejecting old wet output by 0.012134; identity/history and final float PCM checks
remain. Existing gain contracts/negative controls and truncation checks remain.

Independent Windows native/schema/processor selection passes 6/6 (131.63 s).
Native Linux kernel/definition/schema passes 4/4 (65.19 s), plus production
processor/CLI 64/128. Eleven relevant native source/test/tool/example inputs
match after newline normalization. Logs: `build/codex-d31-windows-tests.log`,
`build/codex-d31-linux-{tests,processor}.log`. The source-only Linux snapshot was
not reset, and Windows-only UI fixture edits were not described as Linux GUI
coverage. Standalone smoke remains DeepSeek-reported evidence for this slice.

No listening, physical-device, Linux desktop/WebKit, wrapper, OS chooser-button,
sanitizer, packaging, commit, push or release was performed by this audit.
High-Q resonance may legitimately exceed ordinary-Q levels; that remains distinct
from the repaired huge non-resonant transition burst. Earlier failures and the
RBJ model remain historical diagnostics. The next focused assignment returns to
FULL PRESET connected acceptance with the supported Style: Dub preset; see
`deepchat.txt`.
