# Factory loop chain presets

Baseline `fb6d147` (uncommitted Harmony research preserved). This feature exposes
the unchanged reference `DEFAULT_FX_PRESETS` as **order-only** loop chain
shortcuts. It does not implement FULL PRESET, preset libraries, effect-state
presets or custom effects.

## Reference contract

Source: unchanged `.reference/Ascii-Looper/Modules/effects.js`
`DEFAULT_FX_PRESETS`, `EffectManager.applyPresetToLoop`; `loopTracks.js`
chain dropdown/selected-value logic and `main.js` factory copy. effects.js
SHA256: `45f136f3…`.

27 names in reference order, with exact canonical orders:

Vocal Air CQATFODBVKZG; Vocal Crunch CQOTFADBVKZG; Vocal Space KCQATFODBVGZ;
Guitar Clean CQATFODBVKZG; Guitar Crunch OCQATFDBVKZG; Guitar Lead OCQDATFBVKZG;
Shoegaze FDBKQCATVOZG; Metal Lead OTDQCAFBVKZG; Bass Heavy CQOATFDBVKZG;
Bass Fuzz FCQOATDBVKZG; Dub Echo DQCATFBVKZG; Slapback DCQATFOBVKZG;
Arp Cascade AKDQCTFOBVGZ; Ethereal KBAQCTFODVZG; Drone Void KVDQCATFOBZG;
Drone Grit FTVQCAODBKZG; Deep Space KVDBQCATFOZG; Lo-Fi Tape ZGCQDATFOVBK;
Lo-Fi Vinyl GZVQCATFODBK; Tape Sludge FOCQATDBVKZG; Exp Granular AKZQCTFODBVG;
Glitch Storm ZAFQCTODBVGK; Broken Radio QTCAFODBVKZG; Width ZKQCATFODBVG;
Crystal Pluck ACQKFTODBVZG; Techno Kick TQCAFODBVKZG; Master Glue QCG.

Duplicate orders exist (for example Vocal Air and Guitar Clean). Applying either
name produces the same canonical order; the selector displays the **first**
catalog name whose order matches the current chain, matching the reference
`Object.keys(...).find(...)`. Names are not persisted as independent state.

## Native behavior

- Catalog is owned natively in `SignalChain.h`; GUI and CLI consume it.
- Processor `signalChain` actions add `presets` (list) and `preset` (exact
  name → canonical order). Existing `get/set/reset` remain unchanged.
- Applying a preset queues one ordinary fixed chain command through the existing
  owner/generation/expiry/clear-epoch/FIFO path. It does **not** open an effects
  bank, enable effects, load parameters, change mix/pan/volume, edit PCM or
  trigger transport.
- Unknown names/types reject before mutation. Old state `LoopSignalChains`
  v1 compatibility is retained; no APVTS/MIDI/state version change.
- The snapshot carries `chainPresets` (name/order) for presentation.
- GUI adds a `[CHAIN]` dropdown to main and LIVE rows, preserves the original
  manual field, synchronizes selection/visible toggles after GUI/CLI/reload/DEL,
  and does not bubble into transport. LIVE rows without a manual field get the
  dropdown in their FX group.
- CLI: `chain <track> presets` and `chain <track> preset --name "..."`.

## Evidence

- `signal_chain_connected_contract`: exact engine chain/order/PCM, zero callback
  allocation.
- `js_chain_presets_reference`: native catalog vs unchanged JS names/orders,
  duplicate and Master Glue.
- `native_signal_chain_processor_64/128`: list/apply/unknown/duplicate,
  pending save/restore, legacy/malformed, rates, DEL, queue/CLI.
- `SignalChainUi.cjs` real WebView2 at 64/128: main/LIVE dropdowns, 27 options,
  pointer/keyboard selection, duplicate first-name display, field/toggle sync,
  no transport, reload, LIVE reinsertion, existing OD/SUB/MULT/STOP edits, and
  all 27 presets applied during real playing PCM with nonzero output.
- Windows focused chain set passes 5/5 (15.37 s); native WSL Linux passes 5/5
  (8.21 s) and the Linux Standalone links. A focused ASan/UBSan/leak build of
  `aion_signal_chain_tests` passes with no reported errors.
- Processor 64/128 applies every preset and the matching manual order through the
  same chain path; CLI `presets`/`preset` list and apply exact names.

Limits: no physical hardware, listening, Linux WebKit or release claim. The
existing native B/V simultaneous-ownership limitation is unchanged.

## Independent audit — 30 November 2026

Incoming checkpoint: `ddc8526`. The catalog and command mapping are retained.
The audit reproduced a real WebView2 defect: two CHAIN PRESET controls in each
main row, with the original disabled. Bind the original in place under its
`Apply FX Preset` accessible label. Clicking it now selects that loop's FX tab,
as in the reference. The LIVE counterpart belongs inside `.loop-controls`,
rather than preceding the entire card. Detached row bindings are retired.

A second real WebView2 regression holds an actual preset bridge send while
snapshots continue. Before repair, the selected Master Glue reverted to an
empty selection. The repaired harness first closes the native popup and verifies
actual request capture; its earlier capture failure did not establish a product
bug. `AionChainPresetIntent` retains the latest choice until completion/rejection,
with identity-safe retirement, unsent expiry and generation/clear-epoch fencing.
Manual chain editing releases only that track's preset shadow; old completions
cannot erase a newer choice. No native DSP or persisted preset identity is added.

Untouched manual fields follow native changes while focused; edited drafts stay
protected. The original uncommitted-typing regression remains. DOM convergence
is awaited independently of native acknowledgement: the test's direct snapshot
and the GUI's 66ms poll are separate consumers. The scheduled-STOP fixture now
starts with verified time remaining in its unchanged 32-second grid, preventing
a legitimate deadline from expiring during CDP typing. All exact value, state,
deadline, duplicate-name and PCM assertions remain.

Additional production cases cover missing/non-string/non-exact names, a full
real FIFO, rejection rollback, immediately saved pending intent, and the last
accepted audio order at both block sizes. Frontend ownership cases cover old
completions, rejection, expiry, manual edits, track isolation and generation/
clear invalidation. Code checkpoints: `bbea73c` and `8959323`.

Verified results:

- Windows chain/reference/frontend/processor selection: 6/6 (28.46 s).
- Windows adjacent G/Z/coordinated restore: 6/6 (28.04 s).
- Native Linux combined selection: 12/12 (28.45 s), source `8959323`.
- Real WebView2 complete workflow: PASS at 64 and 128 samples, including the
  new original-control/FX-tab/delayed-choice cases, exact DOM synchronization,
  all 27 presets during playback, and retained LIVE/OD/SUB/MULT/STOP/DEL checks.
- Windows and Linux Standalone targets link. Existing scoped DSP sanitizer
  evidence is reused; this audit changes GUI ownership/tests, not DSP/routing.

Windows logs: `build/chain-preset-audit-final-tests.log`,
`chain-preset-audit-adjacent.log`, `chain-preset-audit-ui-final.log`.
Failing-before evidence: `chain-preset-audit-before-ui.log` (duplicate control),
`chain-preset-audit-pending-repaired.log` (captured delayed-send reset).
Linux: `build/chain-preset-audit-build.log`, `chain-preset-audit-tests.log`.
The deferred Harmony candidate's known pitch-test failure remains unchanged;
its research/private recordings were not staged or included in the Linux sync.
No physical/listening/Linux WebKit/wrapper/release claim or package/push.

## User chain presets (shared order-only library)

The native preset library now also stores named user chain presets. They are
order-only: recall reorders a loop or InputId 0 FX chain and keeps each matching
placement's current settings. They never enable/disable effects, load parameters,
edit PCM/transport/mix, and are not FULL PRESET entries.

- Stored beside the complete input FX presets in the versioned `InputFxLibrary`
  (`version` 2, `nextChainPresetId`, `ChainPreset` children with stable `id`,
  UTF-8 `name` and canonical `order`). Version-1 libraries load with the chain
  slots empty. Capacity is 32 entries; IDs are monotonic and never reused.
- `saveChainPreset` captures the current order of InputId 0 or a loop track.
  `renameChainPreset`, `duplicateChainPreset`, `moveChainPreset` and
  `deleteChainPreset` share the same message-owned library. `chainPresets` is a
  read-only list; `applyUserChainPreset` recalls on InputId 0 and the
  `signalChain` action `presetById` recalls on a loop.
- Recall is exact: a target that cannot represent every letter (unsupported
  loop-only letter, repeated letter on a loop, more than four input placements)
  rejects atomically. Existing input `applyChainPreset` order-only semantics and
  factory normalization are unchanged.
- The existing loop and input CHAIN PRESET dropdowns list user entries after the
  factory ones (`user:<id>` / `chain:<id>` option values). No new visible control
  is added. CLI: `chainpreset list|save|apply|rename|duplicate|move|delete`, with
  `--track N` selecting a loop instead of InputId 0 for save/apply.

Evidence: `aion_dusk_processor_tests --master-record 64/128` covers shared
ordering, exact versioned roundtrip, version-1 loading, malformed/duplicate-ID/
future-anchor/oversized-entry rejection with the previous library preserved,
CRUD, order-only settings preservation, loop/input isolation, unsupported-order
rejection and actual PCM equality to the intended order (and difference from the
opposite order). `aion_signal_chain_processor_tests 64/128` runs the external
`InputCliTests.py` chain-preset CLI workflow.

FULL PRESET: the native 21-entry factory catalog is implemented through the
shared GUI/CLI path. Eighteen entries are available; `Guitar (Noise)`,
`Ambient Wash` and `Drone (Deep Space)` stay explicitly unavailable because
the reference Machine reverb's feedback/warp/highCut controls have no approved
native plate mapping (see `REVERB.md`). That is an owner DSP decision, not an
unstarted catalog. Details and evidence are in `FULL_PRESETS.md`.
