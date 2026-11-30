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
