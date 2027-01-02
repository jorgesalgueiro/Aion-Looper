# Editable loop effect chain

## External effect roadmap — Inputs & Plugins

The owner approved bracketed VST3 and LV2 references on 28 December 2026.
For example, `Q[C1]T[C1]DB` runs the native EQ, compressor instance one,
distortion, compressor instance two, delay and reverb in that order. Both
compressors use the same library entry and have independent state.

### Library and navigation

Use one **Inputs & Plugins** workspace with **Inputs** and **Plugins** tabs.
Inputs retains the source strips, metering, routing, monitor, capture tap and
regular FX workflow. Plugins manages discovery, format, type, user reference,
availability and editor access. Keep instruments selectable as input sources
and effects selectable for insert chains. Never load a plugin during a UI poll.
Use the normal colored links, per-track Effects Controls, return navigation
and LIVE bypass. Preserve track names and the existing input restrictions.

### Delivery sequence

1. **Foundation candidate.** Parse the new syntax on the control thread and
   resolve library IDs before changing a track. The proposed editor limits are
   256 ASCII bytes, 16 native/custom letters and 16 plugin occurrences.
   References are case-insensitive, start with a letter and allow letters,
   digits, underscores and hyphens, up to 16 characters. Report errors at the
   offending position. Keep the prior chain on failure. Keep the legacy reader
   for existing saved chains. Never send bracketed input to the legacy letter
   normalizer, which could misread a plugin name as native effects.
2. **Library.** Validate aliases and prevent collisions. Persist the stable
   library key and verified plugin identity independently of the display alias.
   A rename changes display text while preserving existing bindings. Resolve a
   bounded registry snapshot without loading binaries. Scan on the message
   thread outside the audio callback; JUCE VST3/LV2 discovery is in-process and
   only C++ exception-isolated (a VST3 bundle without moduleinfo.json may load
   its module and call its factory; not crash-isolated). Distinguish missing,
   failed and ready.
3. **Runtime.** Assign durable per-placement IDs for each track. Reordering
   preserves each instance, bypass keeps state and deletion retires it safely.
   Never use the alias or transient slot index as a saved instance ID.
   Prepare off audio, hand off at a block boundary and reclaim off audio.
   Support click-free bypass, latency compensation and aligned dry/wet recording.
   Preserve the direct path for tracks without external effects.
4. **Presets and recovery.** Chain presets recall order and bindings. Full
   presets and projects also restore each instance's opaque state and controls.
   Retain missing-plugin slots and blobs on restore with visible status.
   Never substitute a different effect or reinterpret a missing plugin as a
   letter. Provide the original editor where supported and a parameter fallback.
5. **Acceptance.** Exercise real VST3 and LV2 hosts, duplicate placements,
   renames, missing plugins, reload, latency changes, bypass, MIDI, crash
   recovery, export alignment and rapid tab changes. Require Windows/Linux
   64/128 checks and independent audio, state and concurrency review before
   guarded publication. Parsing alone does not establish hosted effect support.

Current delivered slice (28 December 2026): InputId 0 supports ordered
multi-placement hosted chains through the shared pluginLibrary/hostedEffect owner
and the existing regular input FX chain field/preset path. Bracketed library
references such as `Q[C1]TP[C1]` interleave native and hosted placements in
exact order; repeated references allocate independent durable placement IDs and
opaque state. Messages resolve aliases on the message thread with
`core/PluginChain.h`, reject malformed/expired/stale edits atomically, and never
load plugins during snapshots or polls. Off-audio create/prepare/retire hands off
each bounded host slot at the mixer chain epoch; duplicate reorder, bypass and
removal preserve retained state/IDs, bypass is click-free, DRY remains raw, WET
runs through the complete ordered chain before fader/pan/meter/master, and the
direct path is unchanged for empty hosted chains. Input chain/full presets,
projects and host state persist order, placement bindings and opaque state with
v1/v2/v3 input-library and legacy HostedEffectState compatibility. Missing
plugins retain identity/opaque state and the WET path passes through transparently.
Bounded owner-approved D6 latency compensation now uses the prepared hosted
runtime latency for the InputId 0 hosted instrument/effect path: DRY and native
buses/stems/click shift onto the hosted timeline, bypass keeps the reported
latency on its dry path, and missing/failed/over-bound latency is quarantined
with honest snapshot reporting. Armed-loop capture is placed on the transport/
grid timeline during off-audio finalization and plays back single-delayed with
click/native loops; the no-metadata decision is reconciled in
`docs/INPUT_MIXER_ROUTER_DECISIONS.md`. External VST3/LV2 binaries and physical
audio remain honest separate validation work (in-process fixtures cover
deterministic 64/128 checks).

Software-preview acceptance complete for ported Q/C, 10 November 2026.
`QCATFODBVKZG` is a default, never a fixed path. Product A stays disabled;
full-chain/release acceptance and the separate platform/device limits below remain.

Reference: unchanged `Loop.setSignalChain`, `AudioGraph.buildEffectsChain` and
`UIManager.generateEffectsControlsHTML` in `.reference/Ascii-Looper/Modules/loopTracks.js`.
The requested sibling reference is absent. No reference or preserved UI edits.

Acceptance defined before implementation:

- Retain built-in codes; uppercase/filter/deduplicate preserving first occurrence;
  default on empty valid input. Omitted effects bypass even when enabled.
- One GUI/CLI/state model for twenty runtime tracks, legacy defaults and atomic
  malformed-state rejection. Preserve old action/parameter/MIDI IDs.
- Connected nonzero QC/CQ PCM against independent persistent stage owners at
  <=1e-6, audible order difference, 64/128 and callback allocation/free watches.
- Included effects retain state on reorder. Reinserting an omitted effect starts
  a fresh instance at current controls, matching original node removal.
- Original field, toggle order/omission, text shortcut isolation, editor reopen,
  send-failure recovery and DEL checked with actual Windows pointers/keys.

`SignalChain` stores thirteen built-in codes in fixed storage. The appended
`LoopAction::signalChain` uses the existing bounded FIFO, generation and clear
epoch. Message operation `signalChain` supports `get`, `set` (`order`) and
`reset`, with expiration and strict payload bounds. Accepted intent can be saved
before audio resumes. Version-1 `LoopSignalChains` stores twenty canonical entries;
missing legacy data defaults; malformed entries reject before APVTS mutation.
Restore publishes all sixty EQ/compressor/chain commands or retries without
publishing a prefix. This is atomic admission, not a new bank transaction system.

Native rendering follows user order for Q/eQ and C/compressor. Other codes retain
positions only; their controls stay disabled. Original toggle nodes/listeners
survive reorder/omission/reinsertion; Reverse stays outside the chain. No custom
effect, chain/full preset, wet export or A enablement is claimed. The original
chain field has no new invented MIDI target; existing Q/C MIDI controls use the
same active routing. PLAY/RTRG/history keep the approved persistent FX behavior.

Owner approved live chain reordering during OD/SUB/MULT and scheduled STOP on
10 November 2026, consistent with the approved live FX controls. Original chain
edits store then defer rebuild in those states. This is an intentional native
extension, separately tested rather than claimed as unchanged-JS behavior.
The existing runtime already applies that policy; this follow-up adds focused
live-state audio/interaction acceptance without changing product DSP or IDs.

Approval follow-up, regression source `097c1cd`:

- Eight actual Engine cases (OD/SUB/MULT/scheduled STOP at 64/128) reorder at
  sample 17, omit and reinsert Q/C, and compare persistent stage owners against
  nonzero callback PCM. Peak error on Windows and Linux is **3.57628e-7**, within
  the unchanged **1e-6** limit; audible reorder differs from fixed QC by >0.72.
- Capture length, source/history ownership and STOP deadline match the paired
  unprocessed engine. STOP completes without tail revival. Stereo captured WAV
  bytes remain exactly identical, including OD/SUB/MULT feedback/finalization.
- Zero watched callback new/delete. Extended CTest passes Windows **1/1 (2.88s)**,
  Linux **1/1 (0.94s)**, ASan/UBSan/leaks **1/1 (18.45s)** and TSAN **1/1
  (30.18s)** with the documented process-only workaround; no diagnostics.
- Actual original-field edits pass at 64/128 during all four states, through the
  production editor/command layer; scheduled STOP retains its original deadline.
- The first MULT fixture accidentally selected instant doubling (value 0);
  corrected it to the existing capture command (value 1). No product code or
  tolerance changed. Logs remain under `build/chain-live-policy-*` on each OS.

The policy prerequisite is closed for Q/C. Reuse the prior full-suite, processor,
state/CLI, reference and timing evidence below: their runtime is unchanged.
Next: Arp product settings committed with graph adoption, then connected A at
its user-selected chain position and shared GUI/CLI/MIDI/state acceptance.

Executed software evidence:

- Unchanged setter 310 built-in ASCII cases; enabled-order/omission builder 24 cases.
- Connected 32/48/96 kHz at 64/128, reorder at sample 17, omission/reinsertion,
  source/history preservation, overflow/recovery, panic/DEL/arm cancel/prepare,
  invalid epochs/generations, sixty-command bank overflow and clear-all pass.
  Zero watched callback new/delete. Focused final selection: 2/2, 1.07s.
- Production chain/EQ/compressor processor plus external CLI: 6/6, 45.91s at
  64/128; queued-save, malformed/legacy restore, rate changes and DEL covered.
- Actual WebView2 64/128 fields, toggle order/omission/reinsertion, typing,
  send failure/recovery, reload/DEL and nonzero synthetic callback PCM pass.
- Existing EQ/compressor connected, Arp preparation and original asset checks
  pass. Windows retained core passes (804.84s); frontend passes after the LF
  adapter repair (5.33s), with CLI finalization admission also passing.
- Linux Standalone builds; all six chain/EQ/compressor processor plus external
  CLI cases pass at 64/128 using WSL display `:0`, without opening an editor.
  ASan/UBSan/leaks pass 1/1 (5.42s); TSAN passes 1/1 (8.47s) with process-only
  `setarch x86_64 -R`; no diagnostics. Linux core passes (268.18s), frontend
  passes (9.45s). Its nine-case selection initially passed 8/9; the new reference
  script required Node 18-compatible copy-and-reverse instead of `toReversed`.
  The affected reference rerun passes 1/1 (0.55s), with identical assertions.
  All cases pass across these runs; the whole suite was not repeated after a
  test-only compatibility fix.

Fixture failures were fixed without changing DSP/tolerances: the arm test exceeded
its 32768-frame pool; restore rendered before message-side admission; UI queried
before bootstrap. Review found missing visible toggle order and added a regression
before fixing that presentation defect. The unchanged frontend source comparison
then caught CRLF endings introduced by the edit script in the native adapter.
Restored LF, keeping the original comparison and preserved assets unchanged.
Expanded actual UI checks additionally pass LIVE PERFORMANCE order/omission and
the listener on a reinserted compressor toggle at both block sizes.
Runtime source is `6d731ac`; Node 18/LIVE regression extension is `963722b`.
Later changes record evidence only. No original-JS audio kernel or tolerance changed.

Exact commands (use configured CMake/CTest executables on Windows):

```sh
cmake --build build/windows-core --config Release --parallel 2 --target aion_signal_chain_tests aion_core_tests aion_eq_connected_tests aion_compressor_connected_tests aion_arp_preparation_tests
ctest --test-dir build/windows-core -C Release --no-tests=error --output-on-failure -R '^(signal_chain_connected_contract|original_signal_chain_contract|core_realtime_contract|eq_connected_contract|compressor_connected_contract|arp_preparation_contract|native_frontend_commands|original_ui_bytes|cli_finalization_admission)$'
cmake --build build/windows --config Release --parallel 2 --target AionLooper_Standalone aion_mouse_host aion_signal_chain_processor_tests aion_eq_processor_tests aion_compressor_processor_tests
ctest --test-dir build/windows -C Release --no-tests=error --output-on-failure -R '^native_(signal_chain|eq|compressor)_processor_(64|128)$'
powershell -NoProfile -ExecutionPolicy Bypass -File tools/TestSignalChainUi.ps1
```

Linux, after committing in Windows and using `tools/SetupWslWorkspace.sh`:

```sh
cd /home/jorge/projects/Aion-Looper
cmake --build build/linux --parallel 2 --target aion_core
cmake --build build/linux --parallel 2 --target AionLooper_Standalone aion_signal_chain_tests aion_signal_chain_processor_tests aion_core_tests aion_eq_connected_tests aion_compressor_connected_tests aion_eq_processor_tests aion_compressor_processor_tests aion_arp_preparation_tests aion_effects_engine_benchmark
ctest --test-dir build/linux --no-tests=error --output-on-failure -R '^(signal_chain_connected_contract|original_signal_chain_contract|core_realtime_contract|eq_connected_contract|compressor_connected_contract|arp_preparation_contract|native_frontend_commands|original_ui_bytes|cli_finalization_admission)$'
for program in aion_signal_chain_processor_tests aion_compressor_processor_tests aion_eq_processor_tests; do for block in 64 128; do build/linux/$program $block || exit; done; done
cmake --build build/overlap-asan --parallel 2 --target aion_core
cmake --build build/overlap-asan --parallel 2 --target aion_signal_chain_tests
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ctest --test-dir build/overlap-asan --no-tests=error --output-on-failure -R '^signal_chain_connected_contract$'
cmake --build build/arp-storage-tsan --parallel 2 --target aion_core
cmake --build build/arp-storage-tsan --parallel 2 --target aion_signal_chain_tests
TSAN_OPTIONS=halt_on_error=1 setarch x86_64 -R ctest --test-dir build/arp-storage-tsan --no-tests=error --output-on-failure -R '^signal_chain_connected_contract$'
```

The existing Linux cache leaves optional processor CTest registration off; its
six native cases were invoked directly. This is not an empty-selection pass.
Linux WebKit interaction, physical drivers/controllers/listening and original
browser rebuild transition envelopes remain unvalidated for this feature.

Timing observations use `aion_effects_engine_benchmark`: 48 kHz, twenty playing
stereo loops, Q/C and bounded telemetry, 512 warm callbacks then 2048 measured
per configuration, fixed and automated controls. They measure wall callback time,
not thread CPU or device round-trip latency. With builds/tests finished:

| OS | Block | Mean range (us) | Largest callback (us) | Deadline (us) | Observed overruns |
| --- | --- | --- | --- | --- | --- |
| Windows | 64 | 414.949–432.525 | 604.1 | 1333.33 | 0 |
| Windows | 128 | 836.186–854.070 | 1302.1 | 2666.67 | 0 |
| Linux/WSL | 64 | 389.513–403.685 | 820.987 | 1333.33 | 0 |
| Linux/WSL | 128 | 718.146–819.314 | 1560.06 | 2666.67 | 0 |

Initial Windows benchmark concurrent with validation observed one 2819.8us wall
callback at 128; its log is retained. Neither the later observations nor any buffer
size proves physical latency, sustained driver performance or full FX headroom.
No speedup against a comparable old binary is claimed.

Logs: ignored `build/chain-*` in each OS build workspace. Windows core details
are in `chain-regression-details-windows.log`; repaired frontend result is
`chain-frontend-ctest-windows.log`. Linux selection and fixed reference results
are `chain-ctest-linux.log` and `chain-reference-fixed-linux.log`; sanitizer and
processor logs use their explicit names. UI including LIVE is
`chain-ui-live-windows.log`. Both initial loaded and later isolated benchmark
logs remain. The approved live-policy follow-up above closes this software slice;
unported effects and the documented platform/device/release gaps remain. No package/push.
