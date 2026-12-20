# Migration status

Active delivery: Windows and Linux Standalone. VST3 (REAPER), LV2 (Ardour) and
CLAP are opt-in/deferred; historical format results retain their recorded scope.
See [DEVELOPMENT_WORKFLOW.md](DEVELOPMENT_WORKFLOW.md) for focused iteration and
feature-completion/release gates. No status below implies unavailable hardware
or Apple acceptance.

| Capability | Foundation status | Release acceptance |
| --- | --- | --- |
| K / Dusk | Native tank/grains/Haunt/shimmer/panner; shared GUI/CLI commands, main/LIVE toggles, eight controls/presets/Reset, exact LoopDusks v1 and coordinated restore, MIDI v11 append 159–166 | Windows/Linux core/production/CLI and ownership checks, Windows real WebView2 at 64/128, core ASan/UBSan/leak checks. Native quality repairs and exact evidence: [DUSK.md](DUSK.md). Linux WebKit interaction, listening/hardware and release checks remain separate |
| B / unified Reverb (convolution side) | Internal settings/17 presets, scalar-compatible stereo wet DSP and bounded 20-track ownership pool with off-audio preparation/reclamation; shared GUI B panel (original controls/presets/Reset) and CLI command layer, main/LIVE `revB` toggles, exact receipts and versioned state | Machine engine, B MIDI learn and coordinated effects restore remain pending. Windows real WebView2 panel/state/PCM checks pass at 64/128; Linux frontend/command/state and core reverb/reference checks pass; Linux WebKit/GUI, listening, physical devices/DAW and release acceptance remain open. Native scalar/block audio/ownership checks and original settings comparisons: [REVERB.md](REVERB.md) |
| Concurrent MIDI controllers | Independent Standalone input selection; GUI/CLI Learn supports any channel or exact 1–16, allowing overlapping CC/note/PC numbers on distinct channels with saved bindings | Interleaved synthetic streams and exact stereo PCM are covered at 64/128; same-channel device identity, physical FCB1010 + Oxygen 49 coexistence, saved device routing and hotplug acceptance remain pending. See [MIGRATION_CURRENT.md](MIGRATION_CURRENT.md) |
| D / Delay | Development shared GUI/CLI preview: original controls/presets, Feedback/exact 1–10, reset/bypass; six original CC slider Learn targets 147–152, exact bounded receipts, transition readiness, versioned settings and joint restore/lifecycle | Discrete selectors remain unmapped; physical-controller and listening/device/release acceptance pending. Native command/MIDI/state/lifecycle/race, PCM evidence and limits: [DELAY.md](DELAY.md). Broad CPU tuning deferred until remaining features implemented |
| Original runtime assets | 16 files preserved with SHA256 | Automated byte identity checks |
| Running-Standalone CLI | Development Python client routes existing native operations to the same session/processor using bounded private local mailboxes; exact-ID outcomes and instance selection | Native 64/128 external-process and real Standalone/WebView checks are recorded in VALIDATION.md; unported engines, remaining session/device setup commands, compiled/bundled CLI and Apple remain separate |
| Native build formats | CMake targets/platform guards configured | Compile/load/validate each OS+format |
| Windows VST3 host interface | Actual compiled VST3 passes pinned pluginval 1.0.4 level 9: scan/load, GUI, parameter/state/thread/fuzz and rate/block matrix; opt-in reproducible CTest gate | Vendor build omits allocation tests; external Steinberg validator, active recorded-loop/MIDI workflows, actual DAWs/hardware and other formats/OS remain separate |
| Windows CLAP host interface | Actual module passes all supported official validator 0.4.1 tests after state-restore host-rescan repair: 33 passes, 10 explicit skips, one retained JUCE void-load warning; opt-in CTest gate | GUI/allocation, actual DAW/MIDI/recorded-loop sessions, other OSes and unsupported extensions remain separate |
| Linux production MIDI/audio processor | Same production JUCE processor test as Windows passes in Debug at 64/128 with no ALSA sequencer device; strict assertion/leak gate; host/synthetic instances skip OS MIDI watching, actual Standalone retains it | Tracked callback new/delete and synthetic routing only; physical controllers/hotplug, GTK UI and driver latency remain separate |
| Linux VST3 host interface | Actual Debug VST3 passes pinned official pluginval 1.0.4 level 9, including editor lifecycle, automation, state, thread/fuzz and 15 rate/buffer combinations; optional reproducible CTest | HTML interaction, actual DAW/device/recorded-loop sessions, Release latency/CPU, omitted allocation and external Steinberg validator remain separate |
| Linux LV2 host/audio interface | Actual Debug bundle passes official pluginval 1.0.4 level 9 editor/automation/state/thread/fuzz matrix; public LV2 ABI patch master/monitor stereo probe at 44.1/48/96 kHz and 64/128, with module/RDF identity checks | Settled monitor PCM only; full HTML/loop/MIDI/project DAW workflows, physical drivers, gain-ramp waveform, allocation and Release latency remain separate |
| Linux native build and CLAP interface | Ubuntu 24.04.3 x86_64 Debug Standalone/VST3/CLAP/LV2 rebuilt at 0.4.3; actual CLAP validator: 34 passes, nine unsupported-extension skips, one retained JUCE void-load warning; Unix RTLD_NOW and all three state restores pass | GTK/WebKit UI, real JACK/ALSA/controllers/DAWs, LV2/VST3 host workflows and Release latency/CPU acceptance remain separate |
| Original UI runtime | Original loop cards, module placement, tabs and keyboard gestures; legacy audio JS blocked | Full view adapter and original interaction tests |
| IPC/APVTS | Coherent snapshots, generation/expiry validation, per-document reply correlation, loop commands, master/monitor/auto-play APVTS and persisted MIDI bindings | Reused-ID/obsolete-reply, native echo and real WebView2 reload gates; broader automation/state stress remains |
| Audio owner | 20-slot native looper, bounded pool, smoothed gain/mute, finite protection | Hardware/DAW audio, 64/128 stress and allocation instrumentation |
| Host transport | Audio-owned, block-stamped BPM/PPQ/sample/seconds, meter/bar/cycle and play/record observations; validated optional fields and coherent native IPC | Fake-host/portable 64/128 and nonzero PCM-isolation gates; actual DAW/wrapper validation, arbitration and sample-accurate host sync scheduling remain pending |
| Loop recording/play/stop/overdub/substitute | Single capture owner and worker finalization; manual and static/dynamic zero-latency committed PCM comparisons pass | Hardware capture, latency compensation and long-session tests |
| Internal static/dynamic sync and main gestures | Sample-clock arm/cancel, fixed capture, dynamic bar/second-tap finish, queued play/stop, visual count-in, original grid controls; unified mouse/keyboard | Native WebView2 input, reference timing/PCM and 64/128 gates; loop-source/DAW/MIDI clock and physical latency pending |
| Loop pan/varispeed | Native reference pan law, manual 0.25x-2x and reference sync-ratio rates with smoothing; original synchronized Speed thresholds and focused thumb snapping; half/reset | Antialiasing, browser-rendered audio and live/hardware tempo changes |
| Loop reverse | Original Rvers toggle; requested direction latches on play/retrigger; independent reversed source retained across NORM | Reference source PCM and state tests; hardware/browser rendering remain separate |
| Loop normalization | Immutable worker NORM with shared stereo peak; playing/queued Apply/RTRG and original play receipts survive before/after graph creation; forward PCM updates and reversed snapshots preserved | Committed source/threshold, 96 new pre-birth ordering/cancel/OOM/overflow/cleanup cases, existing ownership gates, Windows/Linux references and GUI/CLI checks; async action latency, renderer, hardware/listening and long-session acceptance remain open |
| Loop Undo/Redo | Original local/global five-snapshot history and controls/shortcuts; queued restore before birth preserves PLAY receipt/grid; after birth and while playing, original 5ms replacement retains independent source PCM/lengths/stops and grid gate; versioned forward NORM identities | Windows/Linux 960 unchanged-JS/native source cases (max error 8.32e-8, tolerance 1e-6), 124 post-birth +64 pre-birth native lifecycle/capacity cases, shared GUI/CLI production; Windows actual 64/128 pointers and Linux focused sanitizers. Pending-stop queued restore unavailable; capture/finalizing restore, browser envelopes/resampling, Linux WebKit, listening/devices and long-session acceptance remain pending |
| Loop Multiply | Original capture append/stopped doubling; pre-birth queued doubling preserves PLAY receipt/grid; constructed queued and playing **no-input** doubling reserve original 5ms replacement with independent source buffers/lengths/stops, local history and shared GUI/CLI | Windows/Linux 288 worker-time Reverse/Start +384 post-commit control +384 constructed-source JS/native cases, unchanged 1e-6 tolerance; 240 native lifecycle/control/capacity cases (48 new held-worker), prior 192/108 pre-birth evidence, paired production GUI/CLI, Windows actual 64/128 pointers and Linux sanitizers. Worker-time Apply/Speed and tempo ordering, queued input capture/pending stops, renderer, latency, listening/devices, Linux WebKit and long sessions remain separate |
| Loop names | Original name fields, C++ message-thread session labels on all 20 tracks; Unicode, Enter-to-blur, editor reload and acknowledged deletion | Temporary session metadata; project persistence/export remains unported; 4096 UTF-8 byte IPC limit |
| Continuous metronome | Native port of original worklet, sample-grid accents/decay, existing button/N/volume/flash, independent monitor output excluded from loop capture and MASTER meter | Unchanged-worklet and connected Engine PCM, 64/128 and native UI gates; DAW/MIDI clock remains separate |
| Static SOUND / VISUAL count-in | Original checkboxes; audio-owned 440/880 Hz triangle cues, 100ms sound/150ms flash, independent MASTER bypass and capture exclusion; cancellation and latched timing | Unchanged scheduler + original arm/grid, analytical waveform and actual WebView2 WebAudio PCM gates; physical listening/driver latency remains separate |
| Loop Start slider | Original slider/Q/nudge control/display; audio-owned sixteenth rounding, full-precision phase metadata, release schedules source at +50ms, reverse/phase latches and bounded FIFO; OFF/static/dynamic source offsets | Unchanged setter/Q/restart/AudioGraph + committed PCM, 64/128 and native slider drag/Q/nudge gates; multi-cycle tiny-clip wrapping repaired; exact browser transition envelopes remain separate |
| Loop RTRG / `/` | Original user-level Start reset/sixteenth snap, effective-rate master phase, reverse/solo source rules, playing +5ms versus immediate stopped play; bounded cancellation/ordering | Unchanged Loop.retrigger and committed source PCM, exact 64/128 and native mouse checks; browser transition envelopes and DAW/physical timing remain separate |
| Loop STUT | Original hold-to-fragment/release-to-full-loop button and independent original playhead clock; native phase/BPM region, fractional/reverse interpolation, queue-independent cancellation and editor lifecycle cleanup | Unchanged JS source PCM/state, actual WebAudio 1x ordinary/tail fragments at zero/nonzero clock origins, native 64/128 mouse gates; full resampling/envelopes and driver latency remain separate |
| Recorded-loop waveform | Worker-cached original 720-bin stereo peaks; bounded generation-tagged delivery, identity-aware UI cache; original colors/bars/playhead/HiDPI | Unchanged JS peak and canvas comparisons, native pixel/PCM, history/reset/backpressure gates; DYNAMIC live trace covered separately; additional interactions remain separate |
| DYNAMIC recording live trace | Native 512-sample input window; capture/generation tags, bounded queue, original red trace/fill, four-bar markers and sync-aware playhead | Actual WebAudio downmix, chronological Engine windows, original canvas/progress and native 64/128 gates; browser scheduling/physical latency and other live visualizers remain separate |
| Loop WAV export | Original waveform click, raw stored stereo PCM16, original filename; bounded worker snapshot and native save picker | Exact original encoder/conditioned-PCM bytes, pin/DEL/reset/OOM, host-picker mouse/file checks at 64/128; OS picker and Apple/Linux UI validation tracked separately |
| Loop Merge | Original MERGE selector/GO, stopped clone into empty destination or circular raw-PCM mix at feedback 1; preserved destination phase/length, local/global Undo/Redo and original optional source-clear confirmation | Unchanged user-level JS, exact stereo WAV and <=1e-6 playback; worker pins/OOM/DEL/full-pool, dynamic metadata, native 64/128 PCM/mouse/confirmation and stale-source guards; full browser transition envelopes/physical drivers remain separate |
| Other loop editing/import/export | Remaining editing, import and wet/mixed exports not ported | Reference PCM/state/UI fixtures |
| Loop ten-band Q/eQ | Native stereo SVF, 24 original controls/10 presets, shared GUI/CLI/versioned state, approved point/bandwidth graph, persistent per-track ownership and selected-tab EQ CC Learn | Windows/Linux reference, processor/CLI, ownership and sanitizer evidence in [EQ_MIGRATION.md](EQ_MIGRATION.md); actual Windows 64/128 pointers/learn/clear/conflict/reload/focused updates, all original CC ranges and browser toggle-gain proof. Linux WebKit interaction, physical expression/listening/drivers, full-chain/wet SAVE and release remain pending |
| Loop C compressor | Seven original controls/eleven calculated presets, shared GUI/CLI/MIDI/versioned state; owner-approved persistent envelope and live OD/SUB/MULT/STOP controls | Windows/Linux 64/128 reference/audio/processor/CLI, Windows actual UI, Linux sanitizers and twenty-track EQ+C callback observations in [COMPRESSOR_MIGRATION.md](COMPRESSOR_MIGRATION.md). Linux WebKit, physical controllers/listening/drivers, full browser transitions and release stress remain separate |
| Loop A Arp Delay | Native connected render, original controls/eight presets, shared GUI/CLI/MIDI/state, live settings and user-ordered routing | [ARP_DELAY_MIGRATION.md](ARP_DELAY_MIGRATION.md) and [current handoff](MIGRATION_CURRENT.md) record control/PCM/ownership, BPM, voicing and actual UI acceptance separately from release/device validation |
| Loop T/O/F distortion, overdrive and fuzz | Three native antialiased models, original controls/17 presets, shared GUI/CLI/MIDI, persistent processors, editable chain order and versioned state; owner-approved quality-first sound | [DRIVE.md](DRIVE.md), [current evidence](MIGRATION_CURRENT.md): Windows/Linux DSP, connected stereo PCM and processor/CLI/state at 64/128; actual Windows UI/MIDI/reload. Listening, physical devices and full-workspace CPU acceptance remain pending |
| Loop D / Delay | Native quality-first stereo delay, Feedback and exact 1–10 repeats, Sync, original controls/presets, shared GUI/CLI/MIDI/native state and bounded prepared ownership | [DELAY.md](DELAY.md) records Windows/Linux timing, audio, ownership, processor/state/commands and actual Windows UI evidence; historical browser comparisons are optional diagnostics. Physical listening/devices, Linux WebKit and release checks retain their documented limits |
| Loop B / Reverb | Unified Convolution/Machine plate panel, separate engine controls/preset identities, six selected-loop MIDI CC targets, shared GUI/CLI, user-ordered B routing, native state v3 with v1/v2 migration; bounded prepared ownership and smoothed live edits | [REVERB.md](REVERB.md) and [current handoff](MIGRATION_CURRENT.md): Windows/Linux audio/state/commands/MIDI, actual Windows UI and recorded Oxygen/E2x2 evidence for their stated scope. Legacy browser B/V import and independently ordered B+V conversion are not implemented; Linux WebKit, broader devices and release acceptance remain separate |
| Editable loop chain | Q/C/A/T/O/F/D/B software preview: shared GUI/CLI/versioned order/omission, 27 native order-only factory chain presets for main/LIVE rows, and owner-approved live OD/SUB/MULT/scheduled-STOP changes; original built-in codes/toggle order preserved | [SIGNAL_CHAIN_MIGRATION.md](SIGNAL_CHAIN_MIGRATION.md), [DELAY.md](DELAY.md) and [REVERB.md](REVERB.md) retain their Windows/Linux audio/state/CLI/ownership and Windows UI evidence. No fixed Q -> C -> A assumption; other effects, Linux WebKit and physical/release validation remain separate |
| Drone voices/sampler/tracker/remaining FX | Not ported; implemented native loop effects are listed separately above | Algorithm/timing/CPU and saved-state fixtures |
| Direct loop-action MIDI Learn | Requested native right-click learn/Shift-right-click clear on original twenty primary loop buttons, main header/state surfaces and LIVE headers; shares existing mapping fields/targets | Actual context-menu/status matrices and 64/128 synthetic MidiBuffer stop/play audio, handoff/cancellation/persistence/clip gates; other buttons and physical direct-learn acceptance remain separate |
| MIDI looper control/learn | Native Note/CC/Program Change actions and independent per-loop MUTE; malformed CC rejected before panic, original mapping focus/blur/Tab, active loop-note lost-release recovery after >10s, immediate cancelled-Note/full-pool recovery, OD/SUB/SUS, standalone routing and persisted bindings; works without editor | Original default-note oracle, processor/allocation and native 64/128 tests pass; physical AudioBox USB PC 0 learn/record/play/stop confirmed after triple-PC burst repair; broader hardware/reconnect tests pending |
| Independent loop MUTE MIDI Learn | Original main MUTE/UNM and LIVE M share discrete Note/CC/PC targets 73..92; latched action independent of OD/SUB/SUS, original UI retained; version 3 loads legacy 33-/73-slot mappings | 240 real-PCM/immutable-WAV cases, offset/capture/held-owner checks, unchanged toggleMute action oracle, native saved-state/no-editor and actual 64/128 pointer/save/muted-reload checks; REAPER 1x VST3/CLAP Note/CC plus per-channel PC0/PC127 record/MUTE/recall pass after bounded wrapper repair; supplied-offset portable tests pass, but REAPER PC timing is quantized; full-speed offline finalization passes the documented REAPER VST3/CLAP gate; physical controllers remain pending |
| INPUT mixer strip MIDI Learn | Existing trim/fader/pan/mute/solo controls share right-click learn, Shift-right-click clear, Escape/10 s cancel and continuous-CC rules; targets 179..183, version 14 saves 184 slots and loads v1..v13 prefixes | Native 64/128 learn/clear/cancel/save-reload and legacy-state processor checks, frontend target/status and focused-slider ownership; actual WebView2 pointer and physical-controller checks remain separate |
| MIDI loop volume/pan expression | Original slider right-click learn, zero/repeated CC values, native sample timing, pan integer steps, saved mappings and legacy state migration | Original handler/setter and exact connected stereo PCM, no-editor processor and 64/128 mouse gates; physical AudioBox USB channel-1 CC27 volume learn/response/display confirmed; calibration/listening/other hardware remain separate |
| LIVE loop mixer controls | Twenty original loop volume/M/S strips share native gain, mute and solo; no new DSP or parameters | Original complete-renderer and wheel oracles plus native 64/128 audio/UI checks; LIVE faders share main-view native CC learn/clear/save bindings; RMS/held-peak metering and master/input/drone/sampler strips remain pending |
| LIVE performance loop cards | Twenty original loop cards, native header short actions and shared Rvers/state/name display; original panel state priority and tab-entry layout | 400 unchanged markup / 1,600 updater / 121 panel-state cases plus real native 64/128 audio/UI gate; live master mix, drones/samplers and other effects remain unported |
| Global performance status | Original master-header SUB > SUS > OD precedence, independent active capture colours, queued flag and YES (Loop N)/NO recording label; initial master label retained | Full unchanged updateStatus oracle across 7,920 combinations; native MIDI mode-off-during-overdub/header/PCM/history gate at 64/128; unported master recorder, keyboard SUS and other engines remain separate |
| Loop status presentation | Original pending STOP `[.]`, stopped `[S]`, state labels and mute/duration spacing; native asynchronous `[..]` / SAVING retained | Complete unchanged display-updater oracle: 6,400 state/mute/duration/speed cases; actual 64/128 queued-stop/audio preservation gate; no DSP or transport change |
| Focused loop slider resets | Original Speed/Feedback double-click moves the focused range to 1.0x/80% while the existing handler dispatches its native command | Unchanged original reset methods across 560 cases/all 20 loops; trusted WebView2 DOM/native/recorded-PCM checks at 64/128; Apple/Linux physical browser interaction remains separate |
| Slider/number wheel protection | Original capture-phase non-passive wheel guard: non-Shift scrolling prevents changes and blurs range/number inputs; Shift and text/other targets pass through | Unchanged original listener matrix and trusted WebView2 64/128 focus/value/native-parameter checks; Apple/Linux browser/device behavior remains separate |
| Numeric keypad loop keys | Original numeric character mapping to loops 1-10 with or without Shift; NumLock navigation ignored, physical-key release ownership | Unchanged original dispatcher matrix and native 64/128 audio/gesture gates; physical OS/layout matrix remains separate |
| Keyboard missed-release recovery | Original fresh-key recovery strictly after ten seconds, no automatic expiry; stale per-key callbacks/queued cuts invalidated | Unchanged original dispatcher/press boundaries for all 20 loops, scope/repeat/focus guards and real native 64/128 recording/playback; custom mappings/SUS remain separate |
| Keyboard DEL ALL / `X` | Original default physical-key fallback, confirmation and shared native button command; accepted clear cancels held/queued performance work | Unchanged original keyboard oracle and real WebView2 dialog/PCM/gesture checks at 64/128; custom key mappings and master recording remain separate |
| Keyboard STOP ALL / Space repeat | Original default Space/Shift-Space fallback handles every keydown, including OS repeats; modifiers and text-editing guards retained | 130 unchanged original dispatcher cases; trusted WebView2 repeat interleaved with synthetic MIDI playback at 64/128, silence/nonzero PCM and clip/history preservation; physical keyboard/OS and DAW shortcut-focus routing remain separate |
| Keyboard SUS / custom keyboard mappings | Original `*` SUS shortcut and editable/persisted keyboard mappings remain unported; native MIDI SUS is implemented separately | Original keyboard/held-gesture/audio parity required before enabling this increment |
| Other MIDI expression/synth/HID | Other continuous targets, remaining button Learn targets, synth keyboard/pitch/modulation and gamepad not ported | Controller matrix, voice/parameter behavior and original reference fixtures |
| Zero-sample MIDI callbacks | Offset-zero control events execute at the unchanged audio frame; held capture/learn preserved, NoteOff/PC/CC/Stop dispatched | Core exact stereo WAV and production zero-/two-channel MidiBuffer checks between 64/128 blocks; specific DAW/wrapper delivery remains unverified |
| MIDI clock I/O | Designed, not implemented | PLL jitter/timeout/start/stop/SPP/host-loop tests |
| `.alp` / native projects | Not ported | Existing project fixtures, no missing features/data |
| Windows ASIO | Windows binaries compile with bundled SDK; not hardware-tested | TOPPING/other driver duplex at 64/128 |
| macOS/iOS/AU/AUv3 | Conditional targets/presets only | Xcode, devices, permissions, host lifecycle and signing |
| Commercial distribution | Not ready | Licensing, signing, installers, validation and complete parity |

This phase makes no production-readiness or completed feature-parity claim.

See `REFERENCE_AUDIT.md`: the latest worker integration passes the committed-PCM diagnostic; historical direct-write failures are retained for context. These are separate acceptance gates.

Real DAW baseline (23 October 2026): REAPER 7.82 loads the actual Windows VST3
and CLAP builds in isolated profiles; seven target stereo renders per format
match the settled reference PCM, including deliberate parameter mutation/restore
and RPP reopen. Ardour 8.4's libardour/Lua session engine loads LV2 with all twelve
APVTS numeric property-automation controls, stereo gain/mute/recovery and saved
session recall at 48kHz/64/128. Ardour checks peaks/ratios, not per-sample PCM or
GTK editor interaction. Both retain synthetic devices/audio and module identity/
hash evidence. This adds no synth/FX feature and does not establish host-follow
scheduling, MIDI clock, recorded-loop persistence, physical drivers or Apple
acceptance. Linux CLAP DAW validation remains separate because Ardour 8.4 does
not host CLAP. See VALIDATION.md for exact evidence.


Offline-only completion follows the explicit user-approved exception on
24 October 2026. It synchronizes the native worker with offline virtual time;
this is native host behavior rather than unchanged browser scheduling parity.
The original UI/assets and DSP kernels remain unchanged. Complete offline PCM
must be identical across 1/64/128 block partitions, including simultaneous
capture handoffs and existing immutable editing/history operations. Keep live
unchanged-JS and real-PCM gates independent. REAPER's VST3 PC timestamp
quantization, other hosts/Apple platforms and recorded-loop project persistence
remain separate limits; a passing offline render is not physical audio evidence.


Default keyboard RTRG repeat parity (24 October 2026): '/' and NumpadDivide now
retain original repeat dispatch before loop-key debounce. The 1,300 unchanged
original-dispatcher cases retain modifier/text/control/Shift guards; actual
WebView2 key repeat checks cover playing/stopped loops, Start reset, nonzero PCM
and clip/history at 64/128. Existing native selected-loop routing is retained;
custom keymaps, keyboard SUS, broader FX-tab selection and physical OS/layout
acceptance are not established by this increment.


Default keyboard Multiply repeats (24 October 2026): original backslash repeat
dispatch now precedes ordinary loop-key debounce. Complete original-dispatcher
comparisons retain text/modifier/character/Shift guards. Native 64/128 trusted
repeat checks require real appended stereo audio, unchanged prefix, exact stopped
doubling and Undo/Redo WAV bytes. This retains existing native Multiply DSP and
input fallback; it does not establish custom mapping, keyboard SUS, broader
selected-FX, physical keyboard or DAW shortcut-focus parity.


WAV lifecycle repair (24 October 2026): native navigation/destruction cancellation
replaces redundant frontend bootstrap/pagehide RPCs. A real-controller delayed-
cleanup regression reproduces cancellation of a newer NORM picker before the
repair and passes at 64/128 afterwards, retaining original WAV/transport gates.
This repairs native IPC ownership without changing original export semantics,
audio, UI or explicit Cancel. OS picker interaction and Apple/Linux native UI
acceptance remain separate from the synthetic Windows picker test.


Meter calculation component (24 October 2026): native MeterFollower matches
the complete unchanged readMeter method on 1,000 supplied-window observations,
including RMS release, peak/clip holds, clock/history/source resets and nonfinite
input. Fixed storage and no tracked new/delete are tested. It is not connected
to Engine/IPC/UI: original meter rendering, real native analyser windows/downmix
and audible latency remain pending. Existing product meter placeholders and
the LIVE RMS/held-peak migration status above remain unchanged.


Raw native meter PCM subset (24 October 2026): actual native post-loop-gain/pan
collection now runs in Engine with 2048-frame chronological windows. Browser
OfflineAudioContext comparisons pass 40 cases/81,920 samples with zero error,
including mono, signed stereo/antiphase, prefix and wrap. Core fixtures cover
actual pan/gain audio and MASTER/monitor/click isolation at 64/128. This closes
the raw collection/downmix subset only. MeterFollower is still exercised with
collected windows in tests, not production; source/analyser lifecycle identities,
audible-time transfer, IPC and original visible rendering remain pending. Raw
native fade tails are not a claim of original disconnected-analyser behavior.
Original UI, bindings and product meter placeholders remain unchanged.


Raw PCM transfer subset (25 October 2026): Engine can now pass requested windows
to one message owner with bounded SPSC copies, end-frame/rate/reset/clear/clip
metadata, queue-full recovery and generation filtering. Actual nonzero Engine
PCM/tap comparisons cover 8/48 kHz and 64/128 blocks, with exact stereo output
unchanged by transfer. Thread tests check 4000 complete packets. Same-generation
clear/clip staleness is exposed by metadata and must be rejected using a current
view before future rendering. Raw fade tails are retained, then become silent.
This is native thread-ownership acceptance, not original JS bridge behavior.
The original meter math/window gates still pass, but playback source/analyser
lifecycle, audible-time scheduling, IPC and renderer integration remain pending.
No production follower or frontend meter consumer is connected in this increment.


Native meter source metadata (25 October 2026): snapshots now distinguish applied
source transitions within the same clip/clear/reset generation. Native tests
cover exact RTRG deadline stamps, cancellation, queued grid stop/play and raw
history preservation; stale same-clip packets can be identified with a coherent
view. The unchanged reference oracle verifies 136 object-lifecycle/input-gating
cases, including stable analyser/data objects through healthy retriggers and
fresh objects after teardown/play. These are complementary contracts, not a
claim that native sourceRevision equals a JS analyser ID or graph state.
Native sound/fade behavior and the original UI remain unchanged. Complete
graph lifetime/teardown, audible-time scheduling, follower/IPC and original
renderer integration remain pending; no visible meter or package is enabled.

Meter graph/read composition (25 October 2026): LoopMeterGraph now matches the
unchanged Loop/AudioGraph methods, exact main.js input gate and complete
AudioEngine.readMeter across 377 trace observations at 1e-12 relative tolerance.
These cover retained retrigger identities, stop/explicit late timer delivery,
fresh play, attached versus detached clear, destroyed graphs, all twelve states,
suspended/replaced contexts, held/backwards audible clocks and history wrap.
The queued-during-stop timer case first failed and was corrected in the native
model without changing the reference behavior. Audio nodes/timer IO are stubbed;
supplied Float32 windows are compared numerically, not browser-generated audio.
Separate native guards reject stale/short required windows atomically, preserve
64/128 supplied-PCM invariance and report zero tracked new/delete. This does not
certify native graph-event binding or live audible-time/renderer integration.
No product UI, audio processing or original assets change in this increment.

Audible-clock policy subset (25 October 2026): the complete original playbackTime
getter and complete readMeter match a native PlaybackClock/LoopMeterGraph
composition across 616 snapshots (maximum error 1.4210854715202004e-14 at 1e-12
relative tolerance). Cases retain original timestamp precedence, startup zero
handling, exception/missing API fallbacks, invalid/overflow/subnormal values,
base/output latency, context loss/suspension, backwards jitter and history wrap.
Delayed clipping selects earlier audible PCM rather than the newest silent
window; native tests repeat that behavior at 64/128 and retain stale-window
atomic rejection with zero tracked new/delete. Snapshot clock/analyser IO is
stubbed, not hardware evidence. Native device/host timestamp acquisition and
transport, graph-tagged PCM binding, IPC and original renderer remain pending.
No DSP, UI, reference assets or package changes accompany this policy port.

Native callback-clock transport (25 October 2026) now carries actual optional
JUCE callback timestamps with local sample intervals in coherent EngineView and
meter packets. This is a native metadata contract, not a JS audible-clock parity
claim. Tests retain exact uint64 and engaged-zero/missing semantics, zero-frame
serial changes, generation/reset and queue-full recovery. All fields and PCM
remain coherent across 4000 concurrent packets; 64/128 Engine tests compare real
monitored output bit-for-bit against an engine without host timestamps. Actual
JUCE processor tests exercise optional capture, DAW seeks, loss, reset, zero frames
and offline mode. The unchanged original getter/meter/graph oracles remain gates.
No conversion of raw host timestamps to audible time, device latency measurement,
frontend JSON, graph binding, renderer or package is enabled in this increment.

Prepared device-output latency (25 October 2026) adds the owning Standalone
device's reported output sample latency to the coherent native callback/PCM
metadata. Native tests distinguish known zero from unavailable, negative,
throwing and rate-mismatched reports; preparation refreshes rate/generation.
Controlled-device tests through the actual JUCE processor prove that queries
occur during preparation and do not recur in processing. Engine output remains
bit-identical at 64/128, and saved parameter/MIDI state remains unchanged.
Every-field concurrent packet tests now include latency availability/sample count.
The original UI/JS clock, graph and meter oracles are retained. This is native
metadata acceptance, not measured device latency or audible-time parity; clock
origin/block-edge alignment, graph/renderer integration and packaging remain pending.

Callback audible-time model (25 October 2026): a controlled delayed-output FIFO
timeline checks 19,200 observations at 8/44.1/48/96 kHz with 64/128 blocks and
0/1/32/256/4096 reported latency samples. It independently derives emitted
frames from the simulated hardware position, including startup and observations
beyond the last rendered block. Tests detect a full-block lead from using the
rendered end at entry and premature startup from unsigned/clamped subtraction.
Wrong origin, stale generation, mismatched callback, offline/zero-size callback,
missing latency and nonfinite inputs reject atomically. Raw host nanoseconds
cannot affect an otherwise paired estimate. These are model tests, not physical
DAC measurements or original-browser device equivalence. Existing complete JS
getter/graph/meter and actual PCM gates remain separate. No IO acquisition,
renderer, IPC, saved state, interface or production audio behavior changes.

Processor-entry clock capture (25 October 2026): core tests carry normalized
processor observations through coherent views/PCM at 64/128 and zero frames,
including queue saturation, recovery, reset, missing/invalid/known-zero input
and every-field 4000-packet concurrent transfer. Actual monitored Engine output
is bit-identical with and without these observations. Native JUCE processor
tests count one clock read per callback, preparation warm-up, no message/state
reads through this reader and exact saved parameter/MIDI bytes. Default native readings are
bracketed by two observations of the same JUCE counter, independently of
optional/raw host time and seeks. This is processor-entry capture acceptance,
not a device-delivery or acoustic timing measurement. No audible correlation,
visible meter, UI/JSON or audio scheduling change is enabled.

Standalone IO dispatch (26 October 2026) adds raw holder-entry capture with a
single-use owner/block/thread scope. Portable tests exercise wrong owner,
wrong frame count, known zero, invalid/nonfinite clocks, nesting/restoration,
cross-thread rejection, duplicate processing, reset and 64/128/zero/offline
callback/PCM pairing. Actual monitored Engine PCM remains bit-identical with and
without the observation; 4000 concurrent packets vary the new fields too.
Actual JUCE processor tests cover the owned scope, one-use rule, missing/error/
stop/reprepare paths and byte-identical saved parameter/MIDI state. The original
JS clock/graph/meter policies remain unchanged and separate acceptance gates.
Generator tests prove that removing the scoped insertion and lifecycle member restores the
exact pinned holder bytes and reverting one include restores the original
Standalone application source; unexpected upstream layouts fail closed.
These tests do not measure physical output latency or validate visible meters.
The holder edge follows device-manager work and is not automatically fed into
the audible-time model. No plugin UI, MIDI assignment, JSON or audio scheduling
behavior changes; no physical controller/driver or DAW timing claim is made.

Lifecycle review added a native regression for reprepare inside an unconsumed
IO scope. It failed before the binding-token fix. Atomic token validation now
rejects both a scope waiting across prepare and an epoch snapshot taken before
prepare but followed by a later clock read. The clock read stays sequenced after
the token snapshot. Initial full gates are retained; only changed core/generator
gates and native wrapper/processor checks need rerunning after this correction.

Split-buffer timing (26 October 2026): the existing whole-callback FIFO oracle is
retained. A separate independent timeline covers enclosing device buffers split
into 64/128-sample blocks with one-sample/short/partial tails, startup, known-zero
and long latency, delayed consumers and malformed/overflow-prone ranges. The
offset correction is internal to the pure model and changes no JS behavior.
Native tests use JUCE's actual extracted splitter with production processors,
nonzero monitored PCM and saved parameter/MIDI byte comparisons. They cover
empty buffers, repeated preparation, exact split ranges, original optional raw
context forwarding, and the zero-maximum guard that silences output without
calling the processor. Both paths retain zero tracked callback new/delete.
This is controlled splitter/model acceptance, not physical delivery correlation.
The holder scope still describes only its own dispatch edge; production meter
selection, graph binding, IPC and visible-meter acceptance remain unfinished.

Enclosing IO acquisition (26 October 2026) keeps the synthetic FIFO oracle and
original splitter control, then checks the same scopes added to the generated
production module. All sub-blocks must share one original callback serial/time,
carry the exact total/offset, and precede holder/processor entry on the JUCE
counter. PCM, raw optional context and saved state stay unchanged. Portable
tests cover owner/range/thread/nesting, empty/invalid clocks, expired and changed
lifecycle, prepare between token/clock reads and invalidation during holder wait.
The 4000-packet test varies every enclosing field alongside the existing tuple.
No JS clock policy, MIDI assignment, transport, UI, timing tolerance or audio
command changes. Raw callback capture is not an acoustic timing measurement;
audible selection, drift/xruns and visible-meter graph/renderer remain pending.

The linked real-manager fixture additionally passes synthetic IO on Windows.
Steady callback allocation acceptance follows the stock manager's scratch-buffer
warm-up and does not cover existing first-callback allocation or locks. The same
fixture remains enabled on Linux hosts with /dev/snd/seq; WSL without it reports
unavailable because the stock constructor starts a MIDI observer. Its failed
attempt is retained. This is a documented acceptance gap, not a Linux manager or
physical MIDI pass; the instrumented splitter/production-processor cases remain
mandatory on both systems. Follow-up on 26 October enabled the real WSL ALSA
sequencer: the 18 linked-manager blocks now pass on Linux too, without a skip or
MIDI assertion. See docs/VALIDATION.md for the retained before/after evidence.

Captured-device audible adapter (26 October 2026): retain the original 19,200
unsplit and 13,824 split FIFO observations plus 12,288 independent captured-edge
adapter observations at four rates, 64/128, known-zero/long latency, partial
tails and delayed reads. Missing enclosing/holder/processor capture, wrong
generation/origin, backwards edges, offline callbacks and malformed ranges must
reject without changing the result. The original/instrumented splitter and real
linked manager now exercise this adapter with JUCE's actual high-resolution
counter as well as the unchanged synthetic FIFO test. This establishes adapter
arithmetic and clock ordering under controlled IO, not a physical DAC clock,
xrun recovery or visible-meter parity. UI/IPC and original JS remain unchanged.

Owned message clock boundary (26 October 2026): the production processor reader
must use only its own coherent view and current prepared lifecycle/generation.
Keep bounded view draining, actual native-counter bracketing, unavailable owner,
stop/reprepare with old cached views, release inside the wall read and fresh
recovery at 64/128. Retain the historical pure-model acceptance after release:
an old numeric stamp can remain mathematically valid while the production
reader must reject it. This distinction prevents historical availability being
used as a live-device flag. Physical output continuity and xrun handling remain
separate; no inferred dropout threshold or new JS/UI policy is introduced.

Graph request provenance (26 October 2026): sourceRevision, waveformId and an
exact callback match can all remain valid for an old graph's queued response.
Retain that counterexample: only a new graph ticket distinguishes it. Bind each
reply to the explicit current graph receipt and coherent source/view/clock tuple
before invoking unchanged LoopMeterGraph/MeterFollower code. Do not reset
analyser history for healthy retrigger source revisions. A zero graph ticket is
the legacy diagnostic path and cannot satisfy a bound graph observation.
Retain atomic generation/ticket coalescing, request-during-fill, seven-packet
saturation/recapture, reset, full-width words, 4000 real-owner exchanges with
bound/unbound requests and exact passive Engine PCM at 8/48 kHz and 64/128.
Observation tests use actual Engine packets with supplied clock results and 23
malformed/stale cases; they do not certify new graph window reset timing or a
physical/native audible clock. Keep all unchanged-JS graph/window/meter/clock
oracles and their original tolerances. No UI/IPC binding or package is enabled.

### Sample-timed graph window starts (26 October 2026)

The meter prerequisite now includes an explicit ordered audio-owner reset. Tests
reconstruct the 2048 samples independently from a second Engine's actual rendered
PCM, with reset 17 samples inside 64/128 callbacks, then compare every sample
through multiple wraps. A future request cannot trigger the reset early; full
uint32 tickets survive intact; duplicate starts preserve history. Clear and prepare
invalidate ownership, and clear cannot reissue an old ticket. Thirty-six additional
raw-ring prefix/reset/wrap combinations exercise old storage hiding without a
bulk clear. Paired stereo outputs and existing UI action acknowledgements remain unchanged,
including after rejected duplicate starts, with tracked callback
new/delete at zero. Bound graph tests retain healthy RTRG history and extend atomic
rejection coverage from 23 to 25 fields with missing window ownership/future reset.

These deterministic core tests supplement the unchanged original JS meter/window/
lifecycle comparisons. They do not establish the correct production notification
schedule, original wall-timer delivery, physical playback clock continuity, visible
meter rendering, DAW or Apple acceptance. The meter feature remains incomplete.

MIDI Stop also drains pending and queued internal graph starts without changing
UI acknowledgement/rejection fields; the next ordinary UI command must apply
immediately. Retain the explicit zero-sample Stop regression at 64/128 and the
pre-fix failure in build/graph-reset-panic-before.txt.

### Lifecycle coordinator and future-start interference (26 October 2026)

The existing unchanged Loop/AudioGraph trace now also drives LoopMeterLifecycle
through the real Engine command producer. All 377 state/analyser/data/cleanup-delay
observations match. The original 14-field graph/follower comparison remains;
the new seven-field owner trace intentionally excludes native PCM/ballistics,
which are exercised separately with paired actual Engines at 64/128 samples.
It preserves stopping->play cancellation, queued->play retaining a cleanup timer,
repeated stop replacement, detached data/hold retention and attached clear reset.

Real-engine cases cover receipt gating before a sample-17 reset, healthy RTRG,
queue saturation without owner mutation/ticket consumption, buffer removal,
invalid track/generation, old coherent packets after prepare and nonrecycled timer
serials. The volume-delay regression is retained in
build/lifecycle-owner-future-before.txt. The fix is checked against immediate UI
volume/acknowledgement and exact stereo output, plus full deferred storage,
frame/FIFO ordering, full integer precision and clear compaction. DEL followed by
a newly committed clip, UI Stop All and zero-sample MIDI Stop cannot inherit an
old deferred reset. Tracked callback new/delete remain zero.

No comparison tolerance or original frontend source changed. IO stubs in the JS
trace and supplied audible time in the paired-engine tests are not browser audio,
a physical clock or a production graph-notification source. The meter feature
remains incomplete; visible controls and packages stay deferred.

### Runtime raw-window receipt boundary (26 October 2026)

The new native receipt stream covers explicit accepted meter-window starts and
clear mutations only. Actual paired Engines at 64/128 check sample-17 execution,
no receipt for duplicate/no-clip reset, healthy RTRG retention, exact DEL frame and
clear epoch, ordered per-track Clear All, saturation without performance-command
starvation, generation invalidation/recovery and bit-identical stereo PCM. Direct
stream tests preserve full-width integer fields and reject retained events after
any overflow without modifying the caller's destination.

The unchanged original JS lifecycle oracle remains separate: its 377 observations
check the supplied-event owner, not automatic native graph-lifetime equivalence.
In particular, raw-window reset events cannot stand in for JS graph creation,
stop timers, per-graph overlap PCM or a working visible meter. No parity tolerance,
reference source, renderer or UI was changed.

### Lifecycle-owner unavailable observations (26 October 2026)

The owner now has an explicit no-window observation path for the preserved JS
main-loop gate. Actual Engine PCM seeds clipped/held peaks at 64/128. Subsequent
supplied audible silence observations compare all seven fields exactly with the
existing unchanged-JS-tested LoopMeterGraph and assert hold/decay/expiry behavior.
Additional cases cover all twelve states, active/stopping rejection, missing
buffer, frozen suspension, missing context, destroyed graph, invalid clocks and
stale prepare generation. Paired Engine stereo PCM remains bit-identical with
zero tracked callback new/delete. The existing 377-observation JS graph oracle
and seven-field owner lifecycle comparison remain unchanged; this increment does
not claim 377 full-field owner observations or native backend suspension proof.

### Lost lifecycle stream counterexample (26 October 2026)

The new regression retains an actual clipped PCM window, matching source view and
exact callback clock. At both 64/128 it saturates the 255-slot notification queue
then loses a real DEL event while a subsequent volume command still succeeds.
Before the fix, owner.observe accepted the old coherent tuple. It now rejects
without changing all seven follower readings, rejects requests/start candidates/
silence fallback through queue drain, preserves explicit cleanup and original
detached-clear history, and recovers only after prepare plus owner reset. Paired
Engine stereo PCM remains bit-identical with zero tracked callback new/delete.
No original JS, parity tolerance, renderer or production audio code changed.

### Normal DEL before event consumption (26 October 2026)

A new actual Engine counterexample rejects an old internally coherent PCM/view/
callback tuple immediately after a normal DEL, with no stream overflow and before
the message consumer receives the clear event. Rejection preserves all seven
follower fields. The same generation then records a fresh clip, advances to ticket
two, accepts its actual reset acknowledgement and confirms unrelated-track clear
isolation at 64/128 with bit-identical paired stereo PCM. Transport tests exercise
full-width generation/tickets, unconsumed replacement/clear invalidation, invalid
queries, prepare and 4000 concurrent producer/consumer start/clear exchanges.
Existing raw-window, source/RTRG, loss-latch, original-JS lifecycle and PCM parity
gates remain required. No original JS, tolerance or UI change is part of this fix.

### Observation rollback before clear-event consumption (26 October 2026)

A retained owner now rejects a suspended-context observation after normal DEL
before event consumption, preserving all seven follower readings. Both observation
paths calculate into a candidate and revalidate before commit. The 64/128 fixture
uses actual recorded clipped PCM and drives actual paired Engine DEL at the final
guard query. Rejection preserves subsequent hidden-history, peak-hold, clip-expiry
and decay behavior against an untouched reference trajectory. Additional cases
reject before calculation, reject failed calculation and accept healthy commit.
The unchanged original-JS lifecycle oracle remains at 377 supplied observations;
no new full-field 377-observation owner claim or physical timing claim is made.

### Native cleanup-timer component (26 October 2026)

The fixed deadline policy retains exact 25ms / scheduled delta +50ms semantics,
duplicate/no-postpone behavior, replacement, cancellation and full-width receipt
identity. The native fixture runs JUCE's actual desktop message loop at 64/128,
including a deliberately blocked message thread, stopping-to-play cancellation,
repeated stops, queued-to-play retaining the old cleanup, prepare-stale callbacks,
fresh recovery and message-thread destruction. It seeds the owner from actual
recorded Engine PCM, compares paired stereo output exactly and retains data/all
seven readings after teardown while the sample clock is frozen. These are
controlled explicit lifecycle notifications, not automatic production wiring or
hardware/output-timestamp evidence. The unchanged-JS graph oracle remains the
377-observation reference; no original JS or numeric tolerance is changed.

### Actual clear receipt to owner/timer (26 October 2026)

Native clear publication now identifies the removed raw window without changing
its existing zero current-ticket meaning. The owner consumes only matching,
nonduplicate current-generation receipts from a healthy stream. Attached clear
resets history while clear delivered after timer teardown preserves data/holds,
matching the existing original-JS graph oracle. Tests use actual Engine DEL at
sample 17 and actual recorded clipped PCM at 64/128, including a previously
unconsumed clear delivered after a new same-generation graph, hostile fields,
duplicate delivery, event loss and prepare. Stereo PCM remains exactly paired.
The native message-loop fixture routes actual DEL while cleanup is pending,
cancels the JUCE timer and verifies the same-generation re-recorded graph survives.
Production shared-stream dispatch/playback mapping and visible meters remain
unfinished. No UI, DSP tolerance or original-JS behavior change is accepted here.

Also retain the stopped-buffer ordering regression: after an old clear, record a
new clip and report its buffer before starting a graph. The old receipt must not
clear that buffer or mutate retained data/readings. Because a boolean buffer
notification has no identity proof, receipt consumption rejects after any buffer
notice following graph start until fresh graph ownership is established.

### Shared clear routing and generation retention (27 October 2026)

Original-JS graph/owner comparisons remain unchanged. Native tests record/observe
all twenty tracks, deliver seven Clear All receipts, verify thirteen owners/timers
remain unchanged, then deliver the remainder. Missing/duplicate/foreign route
tables consume nothing. Prepare requires owner/dispatcher reset; lost generations
drain without applying clear or repairing health. Actual paired stereo PCM and
callback new/delete checks remain required at 64/128.
An old-header negative fixture reproduces stale-generation pop erasing a newer
receipt. Conditional dequeue now guards ownership before advancing the head.
Budget tests retain newer generations and preserve output on zero/failed work,
including stale/lost discard and SPSC index recovery. This is controlled routing,
not production processor/renderer or physical-device acceptance.

### Processor readiness lifecycle (27 October 2026)

The native snapshot must report audioReady=false after host release even though
the Engine retains its generation and latest callback view. A regression against
the preceding processor reproduced the incorrect true value. At 64/128, the
native processor fixture checks initial/unobserved prepare, release/repeated
release, prepare-time snapshot reentry, direct reprepare and fresh callback
recovery without an owned device. Parameter/MIDI serialization stays unchanged.
The guard adds no DSP work and does not change the original web assets. It is
not a browser sound comparison or complete meter lifecycle/renderer acceptance.

### Processor meter ownership and clear servicing (27 October 2026)

The existing production processor now owns all twenty meter graphs across editor
lifetimes. Real message-loop tests queue twelve Clear All commands (240 raw
receipts) in one callback, verify one request consumes only 32, then leave the
rest to the existing processor timer with MIDI/export disabled and no editor.
The fixture compares nonzero stereo PCM against a separately driven processor
at 64/128 and checks unchanged saved parameter/MIDI state.

Host-thread release freezes counts and owner updates despite pending receipts. Reprepare
recovers using only the timer and discards forty old-generation facts. Thirteen
Clear All commands overflow the stream; all 255 retained facts drain without
being applied or restoring health. A separate all-track Engine fixture covers
first route capture after new-generation loss. Existing timer-backed clear,
cleanup and unchanged-JS graph tests remain in place.

The fixture also keeps an unprepared, MIDI-disabled processor alive through real
timer delivery. It must retain the shared scheduler while leaving all meter
counts/generation/health inactive; the former idle-stop condition fails this
case. Prepare/release are invoked from a separate host thread. Core owner tests
reject explicitly pinned stale/zero/future resets without any metadata changes.

These tests establish bounded raw-clear service and stable owner storage. They
do not establish the missing playback/buffer/stop producer, visible level updates,
backend continuity, DAW/hardware/Apple behavior or arbitrary concurrent processor
destruction. The original web interface remains byte-identical.

### Processor shutdown lifecycle (27 October 2026)

An actual native worker-destruction test fails on 8543d6b: the native dependency
member destructor runs without message ownership. The fixture observes both that
member and a parameter owned/deleted by the AudioProcessor base. The new first-base
guard must retain ownership through both, without moving destruction to a different
host thread. Cases cover prepared/released/unprepared worker destruction, a worker
already holding ownership, and message-thread destruction at 64/128.

No audio calls overlap deletion. Prepared cases first render actual nonzero PCM
and wait for real processor timer servicing. Existing all-track meter, cleanup,
exact PCM and saved-state tests remain intact. The message test polls worker
completion and joins only completed workers; it never blocks the dispatcher on a
worker that is awaiting message ownership. The negative-run dependency gate also
keeps parameter cleanup serialized while reporting the old failure.

This establishes the tested running-dispatch shutdown boundary. It does not prove
arbitrary destruction concurrent with audio, reentrant destruction or teardown
after global message shutdown. Full meter playback/buffer/stop mapping, overlap
PCM, backend continuity and rendering remain unfinished; no package is enabled.
### Processor cleanup route integration (27 October 2026)

Twenty retained native cleanup adapters now sit between the processor's sole
bounded clear dispatcher and its message-owned loop meter lifecycle objects.
They are constructed by message service after completed host prepare, not on
the host construction/prepare thread or audio callback. Clear receipt ownership,
the raw 32-work drain budget, stream-loss latch and original absolute stop wall
deadlines are unchanged. No new UI or original-JS asset change is involved.

The adapter can bind processor prepared-generation readiness. Release or a
generation mismatch cancels its pending wall deadline without mutating the
surviving owner/history. Readiness recovery does not resurrect that deadline;
a fresh explicit stop is required. Host-held MessageManager ownership permits
adapter destruction while preserving its still-live owner, with audio already
stopped and a running dispatcher. The retained native fixture checks these
contracts alongside exact paired 64/128 stereo PCM and serialized state.

This is cleanup ownership/service integration only. Production playback/buffer/
stop notification origins, queued pre-grid graph creation, overlapping graph PCM,
device continuity and visible meter rendering remain unaccepted. Production
tests observe twenty constructed but unarmed routes; active stop/release cases
exercise the same adapter with an explicit controlled completed-generation
atomic. They do not claim that production play/stop notifications are connected.
No new DAW/physical-device/Apple or native sanitizer acceptance, package or push.

### Accepted committed-buffer ownership (27 October 2026)

The processor's fixed committed-buffer subscription now transfers successful
capture/edit/restore results and retained prepare clips to the twenty lifecycle
owners through the existing bounded stream/cleanup routes. Clear carries the
removed buffer's waveform ID. An owner with an accepted matching buffer can
apply clear even when no raw graph ticket exists. Ordered serials reject older
buffer/clear receipts, and boolean-only notices keep their existing fence.

Actual paired Engine tests compare every stereo callback at 64/128 while
exercising capture, OD/SUB, MULT/MERGE/NORM, Undo/Redo, worker failure/cancellation,
retained prepare, zero-ticket clear and loss recovery. Concurrent tests retain
full-width metadata without changing raw-window ownership. Native bridge tests
enforce the same subscription with actual processor capture/clear/reprepare.
Raw-window component tests retain their narrower stream and prior coverage.

This accepts buffer ownership handoff only. Buffer notices preserve analyser
identity/history; complete JS edit graph timing is outside this component claim.
Graph creation, accepted stop origins, overlapping graph PCM, device continuity
and visible rendering remain pending. Original assets and tolerances are
unchanged. No package or new DAW/hardware/Apple acceptance is implied.
