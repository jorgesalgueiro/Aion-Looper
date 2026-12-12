# CI and delegated audit automation

Updated 11 December 2026. This document covers the GitHub Actions recovery and
the staged local delegated-audit supervisor. It does not claim a green CI run,
musical acceptance, device coverage or release readiness.

## GitHub workflows

`.github/workflows/core.yml` is the single full core contract job:

- `actions/checkout@v6` and `actions/setup-node@v6` with Node 24 (no Node 16/20
  opt-out). Each workflow has a `concurrency` group that cancels superseded runs.
- Checks out the pinned independent reference repository at
  `e18749258a504b209b734b41d0dea3db36f1b266` into `.reference/Ascii-Looper`,
  then verifies every `resources/reference-manifest.json` SHA-256 with
  `python3 tools/verify_reference.py --expect-commit ...`.
- Configures the `ci` preset (Release, `AION_BUILD_PLUGIN=OFF`, `build/ci`) and
  passes `-DAION_NODE_EXECUTABLE="$(command -v node)"`. The committed
  `CMakeLists.txt` registers several JS-oracle tests before its own
  `find_program(node)` call; without the cache override those tests resolve to
  an empty command and CTest reports them as "Not Run". The override is not a
  test skip. A focused CMake change that moves discovery earlier is kept out of
  the protected `CMakeLists.txt` working copy; owner/Codex can review
  `build/agent-automation/patches/d2b36-cmake-node-discovery.patch`.
- Builds and runs with bounded parallelism (`--parallel 2`). On failure it
  writes a short failed-test summary and uploads `LastTest.log` /
  `LastTestsFailed.log` as the `core-failed-test-log` artifact.

`.github/workflows/capture-quality.yml` no longer runs the whole core suite a
second time. It configures the same `ci` preset, builds only
`aion_reference_probe`, and runs `tests/AudioParityAudit.cjs` against it. The
full native matrix, reference contracts and frontend tests stay in `core.yml`.

The `ci` preset is Release because the previous Debug build made several
existing parity tests take minutes and `core_realtime_contract` reached its
1500-second CTest timeout. Release is the configuration already used by the
local acceptance gate; it does not change product code.

## Former failures repaired in the current candidate

Commit `d23e4df` still exposed real exact-PCM failures; the working candidate
repairs the affected product paths. This document does not claim a green CI run
or a full Windows/Linux matrix.

- `arp_connected_contract` and `arp_owner_contract` pass in the current
  Release build (2/2) with unchanged thresholds (`error <= 1e-6`,
  `nonzero > .001`, exact stereo equality). The connected test's current
  user-ordered Q/C/A chains are `QCA/AQC/QAC/CQA/CAQ/A/QC/QCA`. The earlier
  `QCATFODBVKZG` chain, block `10304` and `0.00114473` tail note described a
  superseded run; it is not retained as current evidence.
- The owner fixture also verifies the full-bank restore's bounded anti-click
  crossfade with an independent formula oracle: the previous tail, all 160
  faded frames at 8 kHz and sample 0 are compared exactly before the settled
  loose/original exact-PCM sequence.
- `js_native_metronome` passes in the current candidate. Its JS oracle models
  the production `Engine::softLimit` knee/ceiling instead of the retired hard
  clamp; the exact `1e-6` comparison is unchanged. The hard-clamp path remains
  covered by `FullPresetAudioTests`.

Full deterministic validation, the Windows/Linux 64/128 matrices and
device/listening checks are separate coordinator work. No Linux
Arp/metronome pass is claimed here.

The local acceptance gate (`build/agent-automation/config.json`) still maps an
Arp or `Processor.cpp` change to the
`arp_connected_contract`/`arp_owner_contract` CTest subset and a
Metronome/Engine/oracle change to `js_native_metronome`: a green
project-persistence profile cannot hide these paths. The separate
`linux-isolated-project-contracts` step does not cover Arp/metronome parity.

The trusted WebView2 project flow (`tools/TestProjectSaveUi.ps1` with a freshly
built `aion_mouse_host`) covers SAVE/LOAD/REPLACE/CANCEL and REOPEN LAST at
64/128. It is not registered in CTest and the protected `CMakeLists.txt` is
unchanged, so the deterministic profiles do not run it; its retained logs are
manual evidence, not measured CTest coverage.

## Local reproduction

```bash
cmake --preset ci -DAION_NODE_EXECUTABLE="$(command -v node)"
cmake --build --preset ci --parallel 2
ctest --preset ci --parallel 2
node tests/AudioParityAudit.cjs build/ci/aion_reference_probe
```

Run `ctest --test-dir build/ci -N -V -R <name>` to confirm the resolved command
before blaming a test body. The reference checkout is local-only (ignored):
`.reference/Ascii-Looper` must be at the pinned commit for the `original_*` and
`js_native_delay_midi` contracts.

## Delegated independent audit (staged, activation after supervisor review)

After terminal validation, a fresh full-access DeepSeek LOW session reviews the
actual diff, evidence and risks. It is instructed to be read-only for product
source, tests, resources, docs, policy, handoffs, the Git index/history and build
outputs; its only write is `audit-report.json` in the audit folder. The adapter
is `build/agent-automation/audit_supervisor.py` with deterministic helpers in
`audit_contract.py`.

The coordinator records an input snapshot before the audit: tracked and
untracked hashes, exact Git status, HEAD/index digest, handoff and archive bytes,
`AGENTS.md` and protected owner/private files. After the auditor exits it
recomputes the snapshot and rejects the receipt on any drift. It also requires
the exact audit run id/token/head/comparison base, the unchanged validation
receipt, an exact `reviewedFiles` set, protected-file acknowledgement, and a
bounded next assignment. `accept` and `complete` both reject blocker findings,
unresolved coverage gaps, and a failed/stale/drifting receipt; a `repair` report
may carry those blockers and gaps because they are what the HIGH repair must
resolve. Selecting another terminal decision cannot bypass those obligations.

A fresh failed deterministic gate is not a dead end and never causes a bare
owner notification. The same LOW, read-only reviewer is claimed in repair-only
mode: it must return `repair` or a real owner `blocked`, and `accept`/`complete`
are rejected deterministically before any commit. The failed evidence must still
match the exact report hash, key, HEAD and drift flags recomputed from the
current sources; missing, stale or drifting evidence is refused so the gate can
be rerun. A repair route queues no completion event.

On a valid `accept`/`complete` receipt the deterministic adapter archives the
old handoff raw bytes to `deepchatlog.txt`, writes the reviewed next assignment,
stages exactly the reviewed task files plus the handoff, commits, and uses the
existing guarded `publish` (branch/remote/HEAD/fingerprint/handoff/protected/
pending checks and origin hash verification). On `repair` it writes the focused
HIGH repair assignment and leaves the commit publication to the normal guarded
path. On `blocked`, malformed/drifted receipts, failed/stale validation, an
incomplete auditor process or a publish failure it stops without accepting;
publish failures retain the commit in `ready_publish` for a guarded retry.

`pause` prevents future dispatch; `stop-now` also cancels the managed audit
subprocess (same owned-process rules as a worker). Audits are never deferred by
the worker UTC cost window; a repair worker launch still is. Routine accepted or
repair audits queue no chat completion event. Only blocked/error/publish
exceptions queue one fixed owner-authorized message; successful runs stay as
compact local state and logs.

Activation is deliberately not part of this worker:

```bash
python build/agent-automation/activate-delegated-audit.py   # supervisor only
# then restart the watcher so watchdog.py/coordinator.py are reloaded
python build/agent-automation/coordinator.py status
```

The first post-activation audit must independently review the parked D2b35
candidate together with the CI/orchestration changes before anything is
published. The auditor must review every changed task file; a partial review is
a repair, not an acceptance.

Recovery: read `coordinator.py status` and the audit folder first. A blocked
audit keeps its report, receipt and evidence; fix the concrete finding, rerun
the deterministic validation, `resume`, then `audit-auto`. A `ready_publish`
state after a failed push means the commit was accepted but not published; fix
the remote/network and run `publish`. Never stage protected owner files or
publish from an audit/worker process directly.
