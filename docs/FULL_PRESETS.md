# Factory loop FULL PRESET implementation

Started 30 November 2026 from `3a05ae9`. Product FULL PRESET remains disabled.
The owner also requires file-defined `.afx` effects: chain letter plus generated
control UI. See `AFX_IMPORT.md`; built-in factory mapping must not close that
future registry/descriptor extension seam. This reminder does not replace D0/D1.
Harmony remains owner-deferred; do not touch its research/private recordings.
The umbrella scope is `DEEPSEEK_FULL_PRESETS_PROMPT.txt`; implementation is split
into independently reviewable prerequisites within this one feature.

## D0: selected-track prepared storage

The existing Arp, Delay and Reverb bank APIs prepare and commit all twenty
tracks. A single-track preset must not rebuild other tracks or reset their
tails, phase, state, settings, ownership or installations. D0 adds an optional
`LoopTrackMask` to these existing storage APIs; omitted means all twenty, keeping
existing restore callers' behavior. No factory catalog/data is interpreted in
this prerequisite, and no Engine/Processor/GUI command can apply a full preset.

Predeclared D0 contract:

- Reject empty or out-of-range masks before publishing work. Validate selected
  settings only; unselected entries are neither inputs nor reset-to-default
  requests. Reserve selected candidates within the existing global slot/byte
  budgets, with no callback new/delete/locks or pool/budget increase.
- Prepare selected candidates on the sole existing worker. Disabled selected
  tracks stage retirement-to-dry without allocating dummy graphs. Commit only
  selected owners after successful preflight; preserve all old owners on failure.
- Pending views apply only to selected members and ordinary per-track work.
  Unselected ordinary requests can proceed; an unselected cancellation/clear
  must not cancel the masked bank. Cancelling any member cancels the whole mask.
  One masked bank per storage remains the admission limit.
- Deferred poll + prepare/commit seams remain available for a future coordinator
  to preflight all three storages, then commit at one audio boundary. D0 alone
  does not make independently called storages atomic across effects.
- Preserve all existing full-bank regressions and numeric limits. Add exact
  stereo PCM/owner/installation isolation at 64/128, sparse and disabled masks,
  individual requests, cancellation, worker OOM, invalid masks and recovery.

No new UI/CLI,
state version, MIDI target, dependency or sound-parity claim belongs to D0.

### D0 verified checkpoint — `fd507e8`

Windows storage/coordinated-bank selection passes 26/26 (102.16 s), including
all retained full-bank cases. Production coordinated restore passes at 64/128,
2/2 (1.51 s). Native Linux runs the combined selection, 28/28 (26.39 s).
Both Standalones link. A fresh Linux Debug ASan/UBSan/leak build runs the new
masked-storage contract 1/1 (6.00 s), with no reported diagnostics.

The new contract executes 48 cases: 64/128 blocks, six scenarios, Arp, Delay,
convolution and Machine storage. It checks exact stereo output for nonmembers
and failed/cancelled targets against separately initialized reference storage,
owner identity/installation, sparse readiness, disabled adoption, independent
nonmember preparations, nonmember cancel/clear, late member cancellation,
injected worker OOM and fresh recovery. Callback new/delete watches pass.
Legacy budget, full-pool and joint-owner tests are retained unchanged.

Windows logs: `build/full-preset-d0-affected-test.log`,
`full-preset-d0-processor-test.log`, `full-preset-d0-standalone-build.log`.
Linux logs: `build/full-preset-d0-build.log`, `full-preset-d0-test.log`,
`full-preset-d0-asan-{configure,build,test}.log`. Native Linux tests use committed
source `fd507e8`; uncommitted Harmony research/private audio was not copied.
No DSP algorithms/reference assets were changed. No real UI, physical device,
listening, wrapper or release acceptance is implied by this core prerequisite.

## D1: Engine/LoopBank transaction (next DeepSeek task)

Use the D0 primitives to stage one target track's complete native settings,
preflight Arp/Delay/Reverb and scalar-effect adoption, then commit once. Own exact
terminal receipts, cancellation, revisions/generation/clear fencing and rollback.
Unrelated tracks must continue unchanged even while their ordinary controls or
preparations run. Existing all-track session restore must remain compatible.
Product FULL PRESET stays disabled until this coordinator passes its gates.
See `DEEPSEEK_FULL_PRESET_TRANSACTION_PROMPT.txt` for the bounded assignment.

## D2: reference mapping and connected product (subsequent work)

The unchanged `DEFAULT_GLOBAL_PRESETS` has 21 entries. Extract full effective
defaults/overrides with an independent unchanged-JS fixture before implementing
any mapping. No factory enables H or both B/V simultaneously; reverify this.
Map controls by identity/unit, retain both native Reverb banks, and preserve the
reference default/custom-name rule. Browser IR objects are not serialized DSP.

Native type seams to audit (not a completed mapping table): EQ `EqSettings`,
compressor `CompressorSettings`, T/O/F `DriveBank`, A `ArpSettings` compiled into
`ArpRenderSettings`, D `DelaySettings`, B/V `ReverbSettings` including independent
engine banks, K `DuskSettings`, Z `ZigZSettings`, G `GrizSettings`, order
`SignalChain`, and existing native loop-name metadata. Verify current exact
types and stored/effective ranges before mapping; do not guess coefficients,
units, reverb aliases or unsupported browser fields.

Only after D1 and that field-by-field fixture: one native catalog/command owner,
original FULL PRESET control in place, running-Standalone CLI, pending intent
save/restore, coherent metadata and exact receipts. Retain existing IDs/state
compatibility, chain-only presets, GUI intent and all accepted native DSP. Full
Windows/Linux affected and real WebView2 64/128 acceptance remains required.
