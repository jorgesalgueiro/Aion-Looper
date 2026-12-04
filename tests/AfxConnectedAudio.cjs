// SPDX-License-Identifier: AGPL-3.0-only
// D2.6 WIP: the connected PCM gate is NOT accepted.
// The production static recorder folds a 20 ms tail into the head and removes
// DC before publishing an immutable clip. Its PCM16 export therefore cannot be
// compared directly with a transparent constant input, nor can a quantized WAV
// establish a 1e-6 float reference. Codex reproduced all 96,000 stereo PCM16
// frames of the reported DC-step artifact exactly from that intended pipeline.
// Keep the full gain/pan/rapid/scheduled gate under repair: replace the invalid
// constant/fitted source assumption with an independently conditioned or exact
// immutable float reference, without loosening the existing PCM assertions.
const assert = require('node:assert/strict'), fs = require('node:fs'), os = require('node:os'), path = require('node:path');
const { execFileSync } = require('node:child_process');
const wait = ms => new Promise(r => setTimeout(r, ms));
const block = Number(process.argv[2] || 64);
const repo = path.resolve(__dirname, '..');
const runDir = path.join(repo, 'build/windows/Release', `wav-export-${block}`);
const testRun = process.env.AION_MOUSE_TEST_RUN;
assert(testRun, 'Use tools/TestAfxConnectedAudio.ps1 with its owned host');
const sampleRate = 48000;
const captureFile = path.join(runDir, 'output-capture.json');
const captureBin = path.join(runDir, 'output-capture.bin');
let socket;
let polling = false;
const stage = (label) => console.log(`[d26 ${new Date().toISOString()}] ${label}`);
const fixtures = [];
const writeFixture = (name, body) => {
    const file = path.join(os.tmpdir(), `aion-afx-d26-${process.pid}-${name}-${Date.now()}.afx`);
    fs.writeFileSync(file, typeof body === 'string' ? body : JSON.stringify(body), 'utf8');
    fixtures.push(file);
    return file;
};
// One supported single-effect file. It narrows the compiled stereo-gain domain,
// so the generated controls and the DSP both have to honour the file's ranges.
const effectDoc = (overrides = {}) => ({
    name: 'ConnectedGain', code: 'Q',
    nativeBackend: 'aion.afx.stereo-gain.v1', processorName: 'AfxStereoGainProcessor',
    parameters: [
        { name: 'gain', label: 'Level', defaultValue: 0.75, min: 0.10, max: 1.60, step: 0.01 },
        { name: 'pan', label: 'Balance', defaultValue: 0.0, min: -0.80, max: 0.80, step: 0.01 }
    ],
    ...overrides
});
// The hardware-free host feeds this exact input into the production capture path.
const f32 = Math.fround;
const FREQ_L = f32(0.057595865), FREQ_R = f32(0.079848813);
const inputL = new Float32Array(48000), inputR = new Float32Array(48000);
for (let k = 0; k < 48000; ++k) {
    inputL[k] = f32(0.25 * f32(Math.sin(f32(f32(k) * FREQ_L))));
    inputR[k] = f32(0.17 * f32(Math.sin(f32(f32(k) * FREQ_R))));
}
const monoAt = i => f32(f32(inputL[i % 48000] + inputR[i % 48000]) * 0.5);
// Kernel contract (source/core/AfxKernel.h): one linear 20 ms ramp, first sample
// after the edit already carries one step, exact snap at the end, mid-ramp
// retarget continues from the value in force.
const rampLength = Math.round(48000 * 0.02);
const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
function applyEdit(edit, state) {
    state.enabled = !!edit.enabled;
    const gain = clamp(f32(edit.values.gain), f32(0.10), f32(1.60));
    const pan = clamp(f32(edit.values.pan), f32(-0.80), f32(0.80));
    if (gain === state.gainTarget && pan === state.panTarget) return;
    state.gainTarget = gain;
    state.panTarget = pan;
    state.remaining = rampLength;
    const count = f32(rampLength);
    state.gainStep = f32(f32(state.gainTarget - state.gainCurrent) / count);
    state.panStep = f32(f32(state.panTarget - state.panCurrent) / count);
}
const lerpAt = (samples, index, fraction) => {
    const a = samples[index % 48000], b = samples[(index + 1) % 48000];
    return f32(a + f32(f32(b - a) * fraction));
};
function oracleSample(n, context) {
    const { startFrame, U, K, fraction, edits, state, editIndex } = context;
    const frame = startFrame + n;
    while (editIndex.next < edits.length && edits[editIndex.next].frame <= frame) {
        const edit = edits[editIndex.next++];
        assert.equal(edit.frame, frame, 'an edit receipt frame is inside the rendered capture');
        applyEdit(edit, state);
    }
    const L = lerpAt(inputL, U + n, fraction), R = lerpAt(inputR, U + n, fraction);
    let outL = L, outR = R;
    if (state.enabled) {
        if (state.remaining) {
            state.gainCurrent = f32(state.gainCurrent + state.gainStep);
            state.panCurrent = f32(state.panCurrent + state.panStep);
            if (--state.remaining === 0) { state.gainCurrent = state.gainTarget; state.panCurrent = state.panTarget; }
        }
        const balL = state.panCurrent <= 0 ? 1 : f32(1 - state.panCurrent);
        const balR = state.panCurrent >= 0 ? 1 : f32(1 + state.panCurrent);
        outL = f32(f32(L * state.gainCurrent) * balL);
        outR = f32(f32(R * state.gainCurrent) * balR);
    }
    return K * 0.5 * (outL + outR);
}
// Find the absolute input frame and the fixed post-pan/master scale from the dry
// rendered prefix. The search domain is bounded by the capture start (recording
// and playback both happened before it) plus one clip length.
// The clip is played at rate 1, but a fresh source may start at a fractional
// phase (the recorded grid offset), so the engine linearly interpolates between
// neighbouring stored samples. Solve the integer input frame, the constant
// fraction and the fixed post-pan/master scale together from the dry prefix.
function fitDry(samples, startFrame, clipLength) {
    const limit = Math.min(4000000, startFrame + clipLength + 512);
    const shape = new Float64Array(48);
    let best = null, bestScore = Infinity, bestU = -1;
    for (let U = 0; U <= limit; ++U) {
        for (let i = 0; i < 48; ++i) shape[i] = monoAt(U + i);
        let Saa = 0, Sbb = 0, Sab = 0, Say = 0, Sby = 0;
        for (let i = 0; i < 24; ++i) {
            const a = shape[i], b = shape[i + 1] - a, y = samples[i * 2];
            Saa += a * a; Sbb += b * b; Sab += a * b; Say += a * y; Sby += b * y;
        }
        const det = Saa * Sbb - Sab * Sab;
        if (Math.abs(det) < 1e-12) continue;
        const K = (Say * Sbb - Sby * Sab) / det;
        const c1 = (Sby * Saa - Say * Sab) / det;
        if (!(K > 0.3 && K < 1.2)) continue;
        const fraction = c1 / K;
        if (!(fraction > -0.05 && fraction < 1.05)) continue;
        let max = 0;
        for (let i = 0; i < 24; ++i) max = Math.max(max, Math.abs(samples[i * 2] - K * (shape[i] + fraction * (shape[i + 1] - shape[i]))));
        if (max < bestScore) { bestScore = max; bestU = U; }
        if (max > 1e-5) continue;
        best = { U, K, fraction };
        break;
    }
    if (!best) {
        console.error('dry fit failed', { startFrame, limit, bestScore, bestU, first: Array.from(samples.slice(0, 8)), min: Math.min(...samples.slice(0, 2048)), max: Math.max(...samples.slice(0, 2048)) });
    }
    assert(best, 'the dry rendered prefix matches the known synthetic clip');
    let maximum = 0;
    for (let n = 0; n < Math.min(Math.floor(samples.length / 2), 4096); ++n) {
        const a = monoAt(best.U + n), b = monoAt(best.U + n + 1);
        maximum = Math.max(maximum, Math.abs(samples[n * 2] - best.K * (a + best.fraction * (b - a))));
    }
    if (maximum > 1e-6) {
        const interp = phase => { const i = Math.floor(phase), f = phase - i; return monoAt(i) + f * (monoAt(i + 1) - monoAt(i)); };
        let bestRate = 1, bestResidual = Infinity;
        for (let k = -40; k <= 40; ++k) {
            const r = 1 + k * 1e-7;
            let max = 0;
            for (let n = 0; n < Math.min(Math.floor(samples.length / 2), 4096); n += 1)
                max = Math.max(max, Math.abs(samples[n * 2] - best.K * interp(best.U + best.fraction + n * r)));
            if (max < bestResidual) { bestResidual = max; bestRate = r; }
        }
        console.error('dry rate scan', { fraction: best.fraction, bestRate, bestResidual });
        const interp2 = phase => { const i = Math.floor(phase), f = phase - i; return monoAt(i) + f * (monoAt(i + 1) - monoAt(i)); };
        let maxN = 0, maxV = 0; const probe = {};
        for (let n = 0; n < Math.min(Math.floor(samples.length / 2), 4096); ++n) {
            const e = samples[n * 2] - best.K * interp2(best.U + best.fraction + n);
            if (n < 8 || n === 10 || n === 100 || n === 1000 || n === 4000) probe[n] = e;
            if (Math.abs(e) > maxV) { maxV = Math.abs(e); maxN = n; }
        }
        console.error('dry residual', { K: best.K, U: best.U, fraction: best.fraction, maxN, maxV, probe });
        const localPhase = (n0, count) => {
            let bestPhase = 0, bestErr = Infinity;
            for (let d = -4; d <= 4; d += 0.01) {
                const phase = best.U + best.fraction + n0 + d;
                const i0 = Math.floor(phase), f = phase - i0;
                let max = 0;
                for (let i = 0; i < count; ++i) {
                    const a = monoAt(i0 + i), b = monoAt(i0 + i + 1);
                    max = Math.max(max, Math.abs(samples[(n0 + i) * 2] - best.K * (a + f * (b - a))));
                }
                if (max < bestErr) { bestErr = max; bestPhase = phase; }
            }
            return { n0, drift: bestPhase - (best.U + best.fraction + n0), bestErr };
        };
        console.error('phase drift', [0, 500, 1000, 2000, 3000, 3800].map(n0 => localPhase(n0, 16)));
    }
    assert(maximum <= 1e-6, `dry bypass must be the unaltered clip at 1e-6: ${maximum}`);
    assert(Math.abs(best.K - 0.7071067811865476) < 0.005, 'unity loop volume/centre pan/master yields the fixed dry scale');
    return best;
}
// Constant-target wet fit (no ramp in the window) for the other-track, reload
// and replacement persistence checks; same fractional-phase model.
function fitWet(samples, startFrame, clipLength, gain, pan) {
    const g = f32(gain), p = f32(pan);
    const balL = p <= 0 ? 1 : f32(1 - p), balR = p >= 0 ? 1 : f32(1 + p);
    const shape = new Float64Array(48);
    const frameShape = (U, i) => {
        const L = inputL[(U + i) % 48000], R = inputR[(U + i) % 48000];
        return 0.5 * (f32(f32(L * g) * balL) + f32(f32(R * g) * balR));
    };
    let best = null;
    const limit = Math.min(4000000, startFrame + clipLength + 512);
    for (let U = 0; U <= limit; ++U) {
        for (let i = 0; i < 48; ++i) shape[i] = frameShape(U, i);
        let Saa = 0, Sbb = 0, Sab = 0, Say = 0, Sby = 0;
        for (let i = 0; i < 24; ++i) {
            const a = shape[i], b = shape[i + 1] - a, y = samples[i * 2];
            Saa += a * a; Sbb += b * b; Sab += a * b; Say += a * y; Sby += b * y;
        }
        const det = Saa * Sbb - Sab * Sab;
        if (Math.abs(det) < 1e-12) continue;
        const K = (Say * Sbb - Sby * Sab) / det;
        const c1 = (Sby * Saa - Say * Sab) / det;
        if (!(K > 0.3 && K < 1.2)) continue;
        const fraction = c1 / K;
        if (!(fraction > -0.05 && fraction < 1.05)) continue;
        let max = 0;
        for (let i = 0; i < 24; ++i) max = Math.max(max, Math.abs(samples[i * 2] - K * (shape[i] + fraction * (shape[i + 1] - shape[i]))));
        if (max > 1e-5) continue;
        best = { U, K, fraction };
        break;
    }
    assert(best, 'the settled wet output matches the effective imported values');
    let maximum = 0;
    for (let n = 0; n < Math.min(Math.floor(samples.length / 2), 4096); ++n) {
        const a = frameShape(best.U, n), b = frameShape(best.U, n + 1);
        maximum = Math.max(maximum, Math.abs(samples[n * 2] - best.K * (a + best.fraction * (b - a))));
    }
    assert(maximum <= 1e-6, `settled imported DSP must match its contract at 1e-6: ${maximum}`);
    return best;
}
function readCapture() {
    const meta = JSON.parse(fs.readFileSync(captureFile, 'utf8'));
    assert.equal(meta.testRun, testRun, 'rendered-output evidence belongs to this test host');
    assert.equal(meta.serial, readCapture.serial, 'rendered-output evidence belongs to this capture');
    assert.equal(meta.blockSize, block, 'capture used the requested block size');
    assert.equal(meta.truncated, false, 'capture was not truncated');
    assert.equal(meta.discontinuous, false, 'capture uses one continuous native clock generation');
    assert.equal(meta.generation, readCapture.generation, 'capture and receipts use the same native generation');
    assert.equal(meta.sampleRate, sampleRate);
    assert.equal(meta.channels, 2);
    assert(meta.wrote && meta.frames > 0, 'capture file written');
    const buffer = fs.readFileSync(captureBin);
    assert.equal(buffer.length, meta.frames * 2 * 4, 'exact stereo float32 capture size');
    const all = new Float32Array(buffer.buffer, buffer.byteOffset, buffer.length / 4);
    return { meta, samples: all };
}
(async () => {
    let target;
    for (let n = 0; n < 100; ++n) {
        try { target = (await (await fetch('http://127.0.0.1:9235/json')).json()).find(t => t.url.includes('juce.backend')); } catch {}
        if (target) break;
        await wait(100);
    }
    assert(target, 'owned editor WebView');
    socket = new WebSocket(target.webSocketDebuggerUrl);
    await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
    let serial = 0; const replies = new Map(), pageErrors = [];
    socket.addEventListener('message', event => {
        const reply = JSON.parse(event.data);
        if (reply.method === 'Runtime.exceptionThrown') pageErrors.push(reply.params.exceptionDetails);
        replies.get(reply.id)?.(reply);
    });
    const call = (method, params = {}) => new Promise((resolve, reject) => {
        const id = ++serial, timer = setTimeout(() => { replies.delete(id); reject(Error(method + ' timeout')); }, 20000);
        replies.set(id, result => { clearTimeout(timer); replies.delete(id); result.error ? reject(Error(JSON.stringify(result.error))) : resolve(result.result); });
        socket.send(JSON.stringify({ id, method, params }));
    });
    const evaluate = async expression => {
        const value = await call('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
        assert(!value.exceptionDetails, JSON.stringify(value.exceptionDetails));
        return value.result.value;
    };
    const rpc = request => evaluate(`AionNative.request(${JSON.stringify(request)})`);
    const snapshot = async () => { try { return await rpc({ operation: 'snapshot' }); } catch { return null; } };
    const untilSnapshot = async (predicate, label, timeout = 20000) => {
        const end = Date.now() + timeout; let state;
        while (Date.now() < end) { state = await snapshot(); if (state && predicate(state)) return state; await wait(20); }
        assert.fail(label + ': ' + JSON.stringify({ frame: state?.frame, stage: state?.afxImportStage, afx: state?.afx?.map(e => e.id), tracks: state?.tracks?.map(t => t.state) }));
    };
    const fx = s => s.afx.find(e => e.id === 'ConnectedGain');
    const untilDom = async (predicate, label, timeout = 20000) => {
        const end = Date.now() + timeout;
        while (Date.now() < end) { try { if (await predicate()) return; } catch {} await wait(30); }
        assert.fail(label);
    };
    const rect = async selector => {
        await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing '+${JSON.stringify(selector)});e.scrollIntoView({block:'center',inline:'center',behavior:'instant'});})()`);
        await wait(120);
        return evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)}),r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,left:r.x,top:r.y,width:r.width,height:r.height,disabled:!!e.disabled,hit:e.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)),value:e.value,checked:!!e.checked};})()`);
    };
    const click = async selector => {
        const r = await rect(selector);
        assert(!r.disabled && r.hit, selector + ' blocked ' + JSON.stringify(r));
        await call('Input.dispatchMouseEvent', { type: 'mouseMoved', x: r.x, y: r.y });
        await call('Input.dispatchMouseEvent', { type: 'mousePressed', x: r.x, y: r.y, button: 'left', clickCount: 1 });
        await wait(20);
        await call('Input.dispatchMouseEvent', { type: 'mouseReleased', x: r.x, y: r.y, button: 'left', clickCount: 1 });
    };
    const doubleClick = async selector => {
        const r = await rect(selector);
        assert(!r.disabled && r.hit, selector + ' blocked ' + JSON.stringify(r));
        await call('Input.dispatchMouseEvent', { type: 'mousePressed', x: r.x, y: r.y, button: 'left', clickCount: 1 });
        await call('Input.dispatchMouseEvent', { type: 'mouseReleased', x: r.x, y: r.y, button: 'left', clickCount: 1 });
        await call('Input.dispatchMouseEvent', { type: 'mousePressed', x: r.x, y: r.y, button: 'left', clickCount: 2 });
        await call('Input.dispatchMouseEvent', { type: 'mouseReleased', x: r.x, y: r.y, button: 'left', clickCount: 2 });
    };
    const dragRange = async (selector, fraction) => {
        const r = await rect(selector);
        assert(!r.disabled && r.hit, selector + ' blocked ' + JSON.stringify(r));
        const targetX = r.left + 4 + (r.width - 8) * fraction;
        await call('Input.dispatchMouseEvent', { type: 'mouseMoved', x: r.x, y: r.y });
        await call('Input.dispatchMouseEvent', { type: 'mousePressed', x: r.x, y: r.y, button: 'left', clickCount: 1 });
        await call('Input.dispatchMouseEvent', { type: 'mouseMoved', x: targetX, y: r.y, button: 'left', buttons: 1 });
        await call('Input.dispatchMouseEvent', { type: 'mouseReleased', x: targetX, y: r.y, button: 'left', clickCount: 1 });
        await wait(30);
        return Number(await evaluate(`document.querySelector(${JSON.stringify(selector)}).value`));
    };
    const key = async (keyName, code, vk) => {
        await call('Input.dispatchKeyEvent', { type: 'keyDown', key: keyName, code, windowsVirtualKeyCode: vk });
        await call('Input.dispatchKeyEvent', { type: 'keyUp', key: keyName, code, windowsVirtualKeyCode: vk });
    };
    await call('Runtime.enable'); await call('Page.enable'); await call('Emulation.setFocusEmulationEnabled', { enabled: true }); await call('Page.bringToFront');
    let endpoint;
    const cliFile = path.join(runDir, 'cli-endpoint.json');
    for (let n = 0; n < 100 && !endpoint; ++n) { try { endpoint = JSON.parse(fs.readFileSync(cliFile, 'utf8')); } catch {} if (!endpoint) await wait(100); }
    assert(endpoint && endpoint.root && endpoint.instance, 'test host published its CLI endpoint');
    const python = process.env.AION_CLI_PYTHON;
    assert(python, 'AION_CLI_PYTHON is required');
    const cli = (...args) => JSON.parse(execFileSync(python,
        [path.join(repo, 'tools/aion.py'), '--root', endpoint.root, '--instance', endpoint.instance, ...args],
        { encoding: 'utf8', timeout: 40000 }));
    const raw = request => cli('request', JSON.stringify(request));
    const rawOutcome = request => {
        try { return raw(request); } catch (error) {
            const stdout = error && error.stdout ? String(error.stdout) : '';
            try { return JSON.parse(stdout); } catch {}
            return { ok: false, error: String(error && error.message || error) };
        }
    };
    for (let n = 0; n < 150; ++n) {
        try { if (await evaluate(`typeof window.AionNative?.request==='function'`)) break; } catch {}
        await wait(100);
    }
    await wait(2500);
    const initial = await untilSnapshot(s => s.audioReady, 'host audio ready');
    assert((await rpc({ operation: 'setParameter', id: 'masterGain', value: 0 })).ok, 'start muted');
    for (const [id, value] of [['inputMonitor', 0], ['autoPlayAfterRecord', 1], ['metronomeEnabled', 0],
        ['metronomeVolume', 0], ['countInAudio', 0], ['countInVisual', 0],
        ['syncBpm', 120], ['syncBars', 4], ['syncNum', 4], ['syncDen', 4]]) {
        assert((await rpc({ operation: 'setParameter', id, value })).ok, 'parameter ' + id);
    }
    const syncRequest = await rpc({ operation: 'setParameter', id: 'syncMode', value: 1 });
    assert(syncRequest.ok, JSON.stringify(syncRequest));
    const configured = await untilSnapshot(s => s.syncMode === 1 && s.syncBpm === 120 && s.syncBars === 4 && s.syncNum === 4 && s.syncDen === 4,
        'exact static two-second grid');
    stage('audio ready and static grid configured');

    // 1. Two known nonzero stereo clips through the real capture/playback path.
    const state = (wanted, id = 0, timeout = 25000) => untilSnapshot(s => s.tracks[id].state === wanted, `Loop ${id + 1} -> ${wanted}`, timeout);
    const record = async id => {
        await click(`#loop-action-${id}`);
        await state('recording', id);
        await untilSnapshot(s => s.tracks[id].state === 'recording' && s.tracks[id].length > 0, `Loop ${id + 1} capturing`, 5000);
        await wait(8300);
        await click(`#loop-action-${id}`);
        return untilSnapshot(s => (s.tracks[id].state === 'playing' || s.tracks[id].state === 'stopped') && s.tracks[id].length === 384000,
            `Loop ${id + 1} committed exact eight-second clip`, 30000);
    };
    const take0 = await record(0);
    const take1 = await record(1);
    assert.equal(take0.tracks[0].length, 384000);
    assert.equal(take1.tracks[1].length, 384000);
    await click('#native-stop-all');
    const stopped = await untilSnapshot(s => s.tracks[0].state === 'stopped' && s.tracks[1].state === 'stopped', 'both clips stopped', 15000);
    // Record on the static grid, then play in sync-off mode: a fresh play starts
    // at integer phase 0 with rate 1, so the rendered comparison is exact rather
    // than depending on the grid's fractional source phase.
    assert((await rpc({ operation: 'setParameter', id: 'syncMode', value: 0 })).ok, 'sync off for playback');
    const syncoff = await untilSnapshot(s => s.syncMode === 0, 'sync-off playback');
    stage('two recorded clips committed');
    // Exact committed float PCM through the test-only pinned-worker export. This
    // is the source reference for the rendered oracle (never a fitted effect
    // output and never a quantized WAV).
    const fetchClip = async (track, label) => {
        const serial = Date.now() % 900000 + 1000;
        for (const name of ['clip-float.json', 'clip-float.bin']) { try { fs.unlinkSync(path.join(runDir, name)); } catch {} }
        fs.writeFileSync(path.join(runDir, 'clip-float-request'), JSON.stringify({ track, serial }), 'utf8');
        let meta;
        for (let n = 0; n < 600 && !meta; ++n) {
            try { const candidate = JSON.parse(fs.readFileSync(path.join(runDir, 'clip-float.json'), 'utf8')); if (candidate.serial === serial) meta = candidate; } catch {}
            if (!meta) await wait(20);
        }
        assert(meta, label + ': exact float clip published');
        assert(!meta.rejected, label + ': float clip request refused: ' + JSON.stringify(meta));
        assert(meta.wrote, label + ': float clip file written');
        const buffer = fs.readFileSync(path.join(runDir, 'clip-float.bin'));
        assert.equal(buffer.length, meta.frames * 2 * 4, label + ': exact stereo float size');
        const all = new Float32Array(buffer.buffer, buffer.byteOffset, buffer.length / 4);
        const left = all.slice(0, meta.frames), right = all.slice(meta.frames, meta.frames * 2);
        const state = await snapshot();
        assert.equal(meta.track, track, label + ': requested track');
        assert.equal(meta.waveformId, state.tracks[track].waveformId, label + ': committed identity');
        assert.equal(meta.generation, state.generation, label + ': audio generation');
        assert.equal(meta.frames, 384000, label + ': exact clip length');
        assert.equal(meta.sampleRate, 48000, label + ': clip sample rate');
        return { left, right, length: meta.frames, waveformId: meta.waveformId, generation: meta.generation };
    };
    const clip0 = await fetchClip(0, 'loop1');
    const clip1 = await fetchClip(1, 'loop2');
    stage('exact float clips committed');
    const beforeControls = { tracks: stopped.tracks.map(t => ({ ...t })), lastRequestId: stopped.lastRequestId };

    // 2. Import through the real picker hook; resolve the occupied built-in Q
    //    letter with a real keyboard choice and a real pointer confirmation.
    const seedDecision = async file => fs.writeFileSync(path.join(runDir, 'afx-decision-command.json'), JSON.stringify({ path: file }), 'utf8');
    await seedDecision(writeFixture('connected', effectDoc()));
    await untilDom(async () => await evaluate(`(()=>{const b=document.getElementById('native-afx-decision');return !!b&&!b.hidden&&b.textContent.includes('ConnectedGain');})()`), 'letter decision rendered');
    assert((await evaluate(`document.getElementById('native-afx-import').textContent`)).includes('LETTER IN USE: Q'), 'the built-in letter conflict is explicit');
    const suggested = await evaluate(`document.getElementById('native-afx-letter').value`);
    assert(/^[A-Z]$/.test(suggested) && suggested !== 'Q', 'a free custom letter is suggested');
    await evaluate(`document.getElementById('native-afx-letter').focus()`);
    await key('ArrowDown', 'ArrowDown', 40);
    let letter = await evaluate(`document.getElementById('native-afx-letter').value`);
    if (letter === suggested) { await key('ArrowUp', 'ArrowUp', 38); letter = await evaluate(`document.getElementById('native-afx-letter').value`); }
    assert(letter !== suggested && letter !== 'Q' && /^[A-Z]$/.test(letter), 'a different free letter chosen with a real key');
    await click('#native-afx-confirm-letter');
    const committed = await untilSnapshot(s => s.afx.some(e => e.id === 'ConnectedGain' && e.letter === letter), 'confirmed import committed');
    const effect = committed.afx.find(e => e.id === 'ConnectedGain');
    assert.equal(effect.tracks[0].enabled, false, 'the original disabled/off default is kept');
    assert.equal(committed.afxDecisionActive, false, 'confirmation retires the decision');
    await untilDom(async () => await evaluate(`!!document.getElementById('native-afx-module')`), 'generated panel');
    // File-defined defaults/ranges drive the actual controls.
    const panel = await evaluate(`(()=>{const g=document.getElementById('native-afx-gain'),p=document.getElementById('native-afx-pan');
        return {gain:{min:Number(g.min),max:Number(g.max),step:Number(g.step),value:Number(g.value)},
                pan:{min:Number(p.min),max:Number(p.max),step:Number(p.step),value:Number(p.value)},
                selected:document.getElementById('native-afx-track').value,
                enabled:document.getElementById('native-afx-enabled').checked};})()`);
    assert.deepEqual(panel.gain, { min: 0.1, max: 1.6, step: 0.01, value: 0.75 }, 'file-defined gain range/default');
    assert.deepEqual(panel.pan, { min: -0.8, max: 0.8, step: 0.01, value: 0 }, 'file-defined pan range/default');
    assert.equal(panel.selected, '0', 'the generated panel starts on loop 1');
    assert.equal(panel.enabled, false, 'generated enable starts off');
    await doubleClick('#native-afx-gain');
    assert.equal(Number(await evaluate(`document.getElementById('native-afx-gain').value`)), 0.75, 'double-click restores the file default');
    await wait(300);
    const settledDefault = await untilSnapshot(s => !s.afxPendingValue, 'default reset settled');
    assert.equal(settledDefault.afx.find(e => e.id === 'ConnectedGain').tracks[0].values.gain, 0.75, 'the reset edit did not drift the committed value');

    // 3. Route the file-defined letter on both loops with the generated registry
    //    checkboxes (real pointer), leaving the per-track enable state off.
    const route = async track => {
        const selector = `#loop-${track}-afx-${letter}`;
        await click(selector);
        return untilSnapshot(s => s.tracks[track].signalChain.includes(letter), `loop ${track + 1} routed to ${letter}`);
    };
    await route(0); await route(1);
    const routed = await snapshot();
    assert(routed.tracks[0].signalChain.includes(letter) && routed.tracks[1].signalChain.includes(letter), 'both chains name the file-defined letter');
    assert.equal(routed.afx.find(e => e.id === 'ConnectedGain').tracks[1].enabled, false, 'routing did not enable the second track');
    const unchangedIdentity = (s, ids = [0, 1]) => {
        for (const id of ids) {
            assert.equal(s.tracks[id].length, 384000, 'clip length unchanged by effect controls');
            assert.equal(s.tracks[id].waveformId, beforeControls.tracks[id].waveformId, 'clip identity unchanged by effect controls');
            assert.equal(s.tracks[id].undoCount, beforeControls.tracks[id].undoCount, 'history unchanged by effect controls');
        }
    };
    stage('routed on both loops');
    unchangedIdentity(await snapshot());

    // 4. Real rendered PCM through the imported effect. Capture starts with the
    //    effect bypassed, then the enable/gain/pan controls are used while the
    //    loop plays. The host owns all file work; the audio callback only copies.
    await rpc({ operation: 'setParameter', id: 'masterGain', value: 1 });
    await untilSnapshot(s => s.masterGain === 1, 'unmuted master');
    // Passive wire/DOM evidence: every generated-control request and gesture is
    // recorded; only delivery is observed, never altered (except the explicit
    // held-invoke case below, which is a test-only view-layer queue).
    const installEvidence = async () => evaluate(`(()=>{
        window.__afxWire=[];window.__afxGestures=[];
        const b=__JUCE__.backend,send=b.emitEvent;
        b.emitEvent=function(type,value){
            try{if(type==='__juce__invoke'&&value&&value.params&&value.params[0]&&value.params[0].operation==='afx'&&value.params[0].action==='set'){
                const r=value.params[0];
                window.__afxWire.push({at:Date.now(),capture:window.__afxWireCapture||'',id:r.id,track:r.track,values:r.values,enabled:r.enabled,offset:r.offset});
            }}catch(e){}
            return send.call(this,type,value);
        };
        const log=(el,kind)=>window.__afxGestures.push({at:Date.now(),kind,target:el.id,value:el.value,checked:!!el.checked,
            status:(document.getElementById('native-afx-status')||{}).textContent||''});
        for(const id of ['native-afx-gain','native-afx-pan']){const el=document.getElementById(id);
            if(el){el.addEventListener('input',()=>log(el,'input'));el.addEventListener('change',()=>log(el,'change'));}}
        const box=document.getElementById('native-afx-enabled');
        if(box)box.addEventListener('change',()=>log(box,'change'));
        return true;})()`);
    await installEvidence();
    const readWire = () => evaluate('window.__afxWire');
    const readGestures = () => evaluate('window.__afxGestures');
    // Start playback only after the passive evidence is installed, so the
    // captured window begins near the committed clip's first sample (no loop
    // wrap or crossfade inside the compared range).
    await click('#loop-action-0');
    await untilSnapshot(s => s.tracks[0].state === 'playing' && s.tracks[1].state === 'stopped', 'loop 1 playing, loop 2 untouched', 20000);
    await untilSnapshot(s => s.outputPeak > 0.00005, 'dry playback is nonzero', 10000);
    await wait(300);
    let captureCounter = Date.now() % 900000 + 1000;
    let activeCapture = null;
    let seenRequest = 0;
    const receiptsByCapture = { A: [], B: [] };
    const trackReceipts = async () => {
        const s = await snapshot();
        if (s && s.afxLastValueRequest > seenRequest && !s.afxPendingValue) {
            const bucket = activeCapture ? receiptsByCapture[activeCapture] : null;
            if (bucket) bucket.push({ id: s.afxLastValueRequest, frame: s.afxLastValueFrame, status: s.afxValueStatus });
            seenRequest = s.afxLastValueRequest;
        }
        return s;
    };
    polling = true;
    const poller = (async () => { while (polling) { try { await trackReceipts(); } catch {} await wait(6); } })();
    const waitReceiptAfter = async (after, label) => {
        const end = Date.now() + 15000;
        while (Date.now() < end) {
            const s = await trackReceipts();
            if (s && s.afxLastValueRequest > after && !s.afxPendingValue) return s;
            await wait(10);
        }
        assert.fail(label);
    };
    const startCapture = async label => {
        const captureSerial = ++captureCounter;
        readCapture.serial = captureSerial;
        const owner = await snapshot();
        readCapture.generation = owner.generation;
        seenRequest = owner.afxLastValueRequest;
        activeCapture = label;
        receiptsByCapture[label] = [];
        await evaluate(`window.__afxWireCapture=${JSON.stringify(label)}`);
        fs.writeFileSync(path.join(runDir, 'output-capture-start'), String(captureSerial), 'utf8');
        let started;
        for (let n = 0; n < 300 && !started; ++n) {
            let rejected;
            try { rejected = JSON.parse(fs.readFileSync(path.join(runDir, 'output-capture-rejected.json'), 'utf8')); } catch {}
            assert(rejected?.serial !== captureSerial, 'capture request refused: ' + JSON.stringify(rejected));
            try {
                const candidate = fs.readFileSync(path.join(runDir, 'output-capture-started'), 'utf8').trim().split(/\s+/).map(Number);
                if (candidate[1] === captureSerial) started = candidate;
            } catch {}
            if (!started) await wait(20);
        }
        assert(started && started[1] === captureSerial, 'the audio thread started the ' + label + ' rendered-output capture');
        stage(label + ' capture started at ' + started[0] + ' after request ' + seenRequest);
        return { serial: captureSerial, startFrame: started[0] };
    };
    const stopCapture = async label => {
        fs.writeFileSync(path.join(runDir, 'output-capture-stop'), '1', 'utf8');
        let meta;
        for (let n = 0; n < 500 && !meta; ++n) {
            try { const candidate = JSON.parse(fs.readFileSync(captureFile, 'utf8')); if (candidate.serial === readCapture.serial) meta = candidate; } catch {}
            if (!meta) await wait(20);
        }
        assert(meta, label + ' rendered-output capture published');
        const data = readCapture();
        activeCapture = null;
        return data;
    };
    const wireFor = async label => (await readWire()).filter(entry => entry.capture === label);
    const editsFor = async (label, wire, excludeId = 0) => {
        const receipts = receiptsByCapture[label].filter(receipt => receipt.id !== excludeId);
        assert.equal(wire.length, receipts.length, label + ': every generated-control request has one exact receipt: ' +
            JSON.stringify({ wire: wire.map(w => [w.track, w.values.gain, w.values.pan, w.enabled]), receipts }));
        for (let i = 0; i < wire.length; ++i) assert.equal(wire[i].track, 0, 'generated edits targeted loop 1 only');
        const edits = wire.map((request, index) => ({
            frame: receipts[index].frame,
            values: { gain: f32(request.values.gain), pan: f32(request.values.pan) },
            enabled: !!request.enabled
        }));
        edits.sort((a, b) => a.frame - b.frame);
        for (let i = 1; i < edits.length; ++i) assert(edits[i].frame > edits[i - 1].frame, 'each edit names a distinct applied frame');
        return edits;
    };
    // Exact committed float references for both loops, taken through the
    // test-only pinned-worker export (identity/generation validated). The oracle
    // uses those samples directly: never a fitted effect output, a quantized
    // WAV, or an assumed capture conditioning.
    const clipMonoAt = (clip, index) => f32(0.5 * f32(clip.left[index] + clip.right[index]));
    const clipLerp = (samples, index, fraction) => f32(samples[index] + f32(f32(samples[index + 1] - samples[index]) * fraction));
    const fitPlayback = (label, data, clip, frameLimit) => {
        const length = clip.length;
        const probe = 64;
        const prefix = Math.min(frameLimit, data.meta.frames, 4096);
        assert(prefix > probe * 2, label + ': enough dry prefix for a playback fit');
        let best = null, bestScore = Infinity;
        const shape = new Float64Array(probe + 1);
        for (let o = 0; o + prefix + 1 < length; ++o) {
            for (let i = 0; i <= probe; ++i) shape[i] = clipMonoAt(clip, o + i);
            let Saa = 0, Sbb = 0, Sab = 0, Say = 0, Sby = 0;
            for (let i = 0; i < probe; ++i) {
                const a = shape[i], b = shape[i + 1] - a, y = data.samples[i * 2];
                Saa += a * a; Sbb += b * b; Sab += a * b; Say += a * y; Sby += b * y;
            }
            const det = Saa * Sbb - Sab * Sab;
            if (Math.abs(det) < 1e-12) continue;
            const scale = (Say * Sbb - Sby * Sab) / det;
            const c1 = (Sby * Saa - Say * Sab) / det;
            if (!(scale > 0.3 && scale < 1.2)) continue;
            const fraction = c1 / scale;
            if (!(fraction > -0.1 && fraction < 1.1)) continue;
            let max = 0;
            for (let i = 0; i < probe; ++i) max = Math.max(max, Math.abs(data.samples[i * 2] - scale * (shape[i] + fraction * (shape[i + 1] - shape[i]))));
            if (max < bestScore) { bestScore = max; best = { o, fraction, scale }; }
            if (max <= 1e-8) break;
        }
        assert(best && bestScore <= 1e-7, label + ': dry rendered prefix matches the exact committed float clip (best ' + bestScore + ')');
        let maximum = 0;
        for (let n = 0; n < prefix; ++n) {
            const index = best.o + n;
            assert(index + 1 < length, label + ': capture stays inside one clip pass');
            const expected = best.scale * clipLerpFloat(clip, index, best.fraction);
            maximum = Math.max(maximum, Math.abs(data.samples[n * 2] - expected));
        }
        assert(maximum <= 1e-6, `${label} dry playback must match the exact float clip at 1e-6: ${maximum}`);
        stage(label + ' playback fit o=' + best.o + ' fraction=' + best.fraction + ' scale=' + best.scale + ' max=' + maximum);
        return { ...best, max: maximum };
    };
    const clipLerpFloat = (clip, index, fraction) =>
        f32(0.5 * (clipLerp(clip.left, index, fraction) + clipLerp(clip.right, index, fraction)));
    const clipSource = (clip, index, fraction) => ({
        left: clipLerp(clip.left, index, fraction),
        right: clipLerp(clip.right, index, fraction)
    });
    const kernelState = (enabled, gain, pan) => ({
        enabled: !!enabled, gainCurrent: f32(gain), panCurrent: f32(pan),
        gainTarget: f32(gain), panTarget: f32(pan), gainStep: 0, panStep: 0, remaining: 0
    });
    const applyReceiptEdit = (state, edit, frame) => {
        assert.equal(edit.frame, frame, 'an exact receipt frame is inside the rendered capture');
        applyEdit(edit, state);
    };
    const advanceKernel = state => {
        if (!state.enabled || !state.remaining) return;
        state.gainCurrent = f32(state.gainCurrent + state.gainStep);
        state.panCurrent = f32(state.panCurrent + state.panStep);
        if (--state.remaining === 0) { state.gainCurrent = state.gainTarget; state.panCurrent = state.panTarget; }
    };
    const gainOracle = (label, data, clip, edits, initial) => {
        assert(edits.every(edit => f32(edit.values.pan) === 0), label + ': this window exercises the gain path at centre pan');
        const firstEdit = edits[0].frame - data.meta.startFrame;
        assert(firstEdit > 0, label + ': the first edit is inside the capture');
        const fit = fitPlayback(label, data, clip, firstEdit);
        const state = kernelState(initial.enabled, initial.gain, initial.pan);
        let next = 0, maximum = 0, changed = 0;
        for (let n = 0; n < data.meta.frames; ++n) {
            const frame = data.meta.startFrame + n;
            while (next < edits.length && edits[next].frame === frame) applyReceiptEdit(state, edits[next++], frame);
            advanceKernel(state);
            const index = fit.o + n;
            assert(index + 1 < clip.length, label + ': capture stays inside one clip pass');
            const source = clipSource(clip, index, fit.fraction);
            let outL = source.left, outR = source.right;
            if (state.enabled) {
                const balL = state.panCurrent <= 0 ? 1 : f32(1 - state.panCurrent);
                const balR = state.panCurrent >= 0 ? 1 : f32(1 + state.panCurrent);
                outL = f32(f32(source.left * state.gainCurrent) * balL);
                outR = f32(f32(source.right * state.gainCurrent) * balR);
            }
            const expected = fit.scale * f32(0.5 * f32(outL + outR));
            const dryExpected = fit.scale * f32(0.5 * f32(source.left + source.right));
            const actual = data.samples[n * 2];
            maximum = Math.max(maximum, Math.abs(actual - expected));
            changed = Math.max(changed, Math.abs(actual - dryExpected));
        }
        assert.equal(next, edits.length, label + ': every exact receipt frame was reached');
        assert(changed > 0.001, label + ': the imported effect is audible');
        assert(maximum <= 1e-6, `${label} connected imported-effect PCM must match the exact float-clip kernel contract at 1e-6: ${maximum}`);
        stage(label + ' gain oracle max=' + maximum + ' edits=' + edits.length + ' frames=' + data.meta.frames);
        return { maximum, edits: edits.length, frames: data.meta.frames, scale: fit.scale };
    };
    // Window A: enable then gain through the generated controls, a rapid slider
    // -> checkbox off/on while the slider request is unacknowledged, and one
    // scheduled CLI edit with its own exact admitted frame.
    const captureA = await startCapture('A');
    await wait(450);
    let before = (await snapshot()).afxLastValueRequest;
    await click('#native-afx-enabled');
    const afterEnable = await waitReceiptAfter(before, 'enable edit receipt');
    assert.equal(fx(afterEnable).tracks[0].enabled, true, 'the generated checkbox enabled loop 1');
    stage('enable receipt ' + afterEnable.afxLastValueRequest + ' @ ' + afterEnable.afxLastValueFrame);
    await wait(80);
    before = afterEnable.afxLastValueRequest;
    const gainTarget = await dragRange('#native-afx-gain', 0.72);
    const afterGain = await waitReceiptAfter(before, 'gain edit receipt');
    assert(fx(afterGain).tracks[0].enabled, 'a value edit keeps the track enabled');
    stage('gain receipt ' + afterGain.afxLastValueRequest + ' @ ' + afterGain.afxLastValueFrame + ' target ' + gainTarget);
    await wait(80);
    before = afterGain.afxLastValueRequest;
    // Hold the next generated-control invoke (the rapid slider) at the view
    // layer. The real bridge/RPC/native path is unchanged; the checkbox gestures
    // therefore run while the earlier request is still unacknowledged.
    await evaluate(`(()=>{const b=__JUCE__.backend,send=b.emitEvent;window.__heldAfx=null;
        b.emitEvent=function(type,value){
            if(type==='__juce__invoke'&&value&&value.params&&value.params[0]&&
               value.params[0].operation==='afx'&&value.params[0].action==='set'&&!window.__heldAfx){
                window.__heldAfx=value;b.emitEvent=send;return;
            }
            return send.call(this,type,value);
        };return true;})()`);
    const rapidGain = await dragRange('#native-afx-gain', 0.9);
    await click('#native-afx-enabled'); // off while APPLYING
    await click('#native-afx-enabled'); // on while APPLYING
    let held = false;
    for (let n = 0; n < 60 && !held; ++n) { held = await evaluate('!!window.__heldAfx'); if (!held) await wait(10); }
    assert(held, 'the rapid slider invoke was held while the checkbox gestures ran');
    const heldRequest = await evaluate(`(()=>{const h=window.__heldAfx;window.__heldAfx=null;return h;})()`);
    await evaluate(`__JUCE__.backend.emitEvent('__juce__invoke',${JSON.stringify(heldRequest)})`);
    await waitReceiptAfter(before, 'held slider receipt');
    const rapidSettled = await untilSnapshot(s => !s.afxPendingValue && fx(s).tracks[0].enabled === true &&
        Math.abs(fx(s).tracks[0].values.gain - rapidGain) < 0.011, 'rapid final ON state kept', 15000);
    stage('rapid settled enable=' + fx(rapidSettled).tracks[0].enabled + ' gain=' + fx(rapidSettled).tracks[0].values.gain);
    const gestures = await readGestures();
    const checkboxGestures = gestures.filter(g => g.target === 'native-afx-enabled' && g.kind === 'change');
    assert(checkboxGestures.length >= 2, 'both rapid checkbox gestures were observed');
    assert(checkboxGestures.some(g => g.status.replace(/\s/g, '').includes('APPLYING')), 'a checkbox gesture ran while the earlier edit was still pending: ' + JSON.stringify(checkboxGestures));
    await wait(80);
    const finalBeforeCli = await untilSnapshot(s => !s.afxPendingValue, 'GUI edits idle before CLI');
    const cliValues = { gain: 1.28, pan: 0.0 };
    const cliReply = raw({ operation: 'afx', action: 'set', id: 'ConnectedGain', track: 0,
        values: cliValues, enabled: true, offset: 2048, generation: finalBeforeCli.generation });
    assert(cliReply.ok && cliReply.afxStatus === 'queued', 'scheduled CLI edit admitted: ' + JSON.stringify(cliReply));
    assert(Number.isSafeInteger(cliReply.requestId) && cliReply.frame > finalBeforeCli.frame, 'CLI names its admitted frame');
    const cliSettled = await waitReceiptAfter(cliReply.requestId - 1, 'scheduled CLI receipt');
    assert.equal(cliSettled.afxLastValueRequest, cliReply.requestId, 'the scheduled CLI receipt is its own request');
    assert.equal(cliSettled.afxLastValueFrame, cliReply.frame, 'CLI receipt applied at the exact admitted frame');
    assert.equal(cliSettled.afxValueStatus, 'ready', 'scheduled CLI edit applied');
    assert(Math.abs(fx(cliSettled).tracks[0].values.gain - 1.28) < 1e-6 &&
        Math.abs(fx(cliSettled).tracks[0].values.pan) < 1e-6, 'CLI values committed');
    stage('CLI receipt ' + cliSettled.afxLastValueRequest + ' @ ' + cliSettled.afxLastValueFrame);
    await wait(120);
    const dataA = await stopCapture('A');
    const wireA = await wireFor('A');
    const editsA = await editsFor('A', wireA, cliReply.requestId);
    editsA.push({ frame: cliReply.frame, values: { gain: f32(cliValues.gain), pan: f32(cliValues.pan) }, enabled: true });
    editsA.sort((a, b) => a.frame - b.frame);
    for (let i = 1; i < editsA.length; ++i) assert(editsA[i].frame > editsA[i - 1].frame, 'A: distinct applied frames');
    stage('A edits ' + JSON.stringify(editsA));
    const resultA = gainOracle('A', dataA, clip0, editsA, { enabled: false, gain: 0.75, pan: 0.0 });

    // Pan: two settled rendered windows, each target set through the real
    // generated control while stopped, then played and compared against the exact
    // float clip. The gain window above already covers ramps, rapid gestures and
    // the scheduled CLI edit.
    const fitShape = (label, data, clip, shapeAt, frameLimit) => {
        const probe = 64;
        const prefix = Math.min(frameLimit, data.meta.frames, 4096);
        assert(prefix > probe * 2, label + ': enough prefix for a shape fit');
        const shape = new Float64Array(probe + 1);
        let best = null, bestScore = Infinity;
        for (let o = 0; o + prefix + 1 < clip.length; ++o) {
            for (let i = 0; i <= probe; ++i) shape[i] = shapeAt(o + i, 0);
            // Integer-phase playback is the normal sync-off case; try it first so
            // a fractional basis cannot choose an ill-conditioned local optimum.
            let num = 0, den = 0;
            for (let i = 0; i < probe; ++i) { num += data.samples[i * 2] * shape[i]; den += shape[i] * shape[i]; }
            if (den > 1e-12) {
                const scale0 = num / den;
                if (scale0 > 0.3 && scale0 < 1.2) {
                    let max0 = 0;
                    for (let i = 0; i < probe; ++i) max0 = Math.max(max0, Math.abs(data.samples[i * 2] - scale0 * shape[i]));
                    if (max0 <= 1e-7) { best = { o, fraction: 0, scale: scale0 }; break; }
                }
            }
            let Saa = 0, Sbb = 0, Sab = 0, Say = 0, Sby = 0;
            for (let i = 0; i < probe; ++i) {
                const a = shape[i], b = shape[i + 1] - a, y = data.samples[i * 2];
                Saa += a * a; Sbb += b * b; Sab += a * b; Say += a * y; Sby += b * y;
            }
            const det = Saa * Sbb - Sab * Sab;
            if (Math.abs(det) < 1e-12) continue;
            const scale = (Say * Sbb - Sby * Sab) / det;
            const c1 = (Sby * Saa - Say * Sab) / det;
            if (!(scale > 0.3 && scale < 1.2)) continue;
            const fraction = c1 / scale;
            if (!(fraction > -0.1 && fraction < 1.1)) continue;
            let max = 0;
            for (let i = 0; i < probe; ++i) max = Math.max(max, Math.abs(data.samples[i * 2] - scale * (shape[i] + fraction * (shape[i + 1] - shape[i]))));
            if (max < bestScore) { bestScore = max; best = { o, fraction, scale }; }
            if (max <= 1e-8) break;
        }
        assert(best && bestScore <= 1e-7, label + ': rendered prefix matches the exact clip shape (best ' + bestScore + ')');
        let maximum = 0;
        for (let n = 0; n < prefix; ++n) {
            const index = best.o + n;
            assert(index + 1 < clip.length, label + ': capture stays inside one clip pass');
            maximum = Math.max(maximum, Math.abs(data.samples[n * 2] - best.scale * shapeAt(index, best.fraction)));
        }
        assert(maximum <= 1e-6, `${label} prefix must match the exact clip shape at 1e-6: ${maximum}`);
        return best;
    };
    const panRuns = [];
    let panFrames = 0;
    for (const [label, fraction] of [['P+', 0.78], ['P-', 0.22]]) {
        await click('#native-stop-all');
        await untilSnapshot(s => s.tracks[0].state === 'stopped', 'stop for ' + label);
        const beforePanState = await snapshot();
        const panGain = fx(beforePanState).tracks[0].values.gain;
        const beforePan = beforePanState.afxLastValueRequest;
        const panTarget = await dragRange('#native-afx-pan', fraction);
        assert(label === 'P+' ? panTarget > 0.05 : panTarget < -0.05, label + ' produced the expected pan side: ' + panTarget);
        await waitReceiptAfter(beforePan, label + ' pan receipt');
        await untilSnapshot(s => !s.afxPendingValue && Math.abs(fx(s).tracks[0].values.pan - panTarget) < 1e-6,
            label + ' pan settled', 15000);
        const settled = await snapshot();
        assert(Math.abs(fx(settled).tracks[0].values.gain - panGain) < 1e-6,
            label + ' keeps its gain: ' + JSON.stringify(fx(settled).tracks[0].values));
        await wait(100);
        await click('#loop-action-0');
        await untilSnapshot(s => s.tracks[0].state === 'playing' && s.outputPeak > 0.00005, label + ' playback', 20000);
        await wait(300);
        await startCapture(label);
        await wait(500);
        const data = await stopCapture(label);
        panFrames += data.meta.frames;
        const signedPan = f32(panTarget);
        const balL = signedPan <= 0 ? 1 : f32(1 - signedPan);
        const balR = signedPan >= 0 ? 1 : f32(1 + signedPan);
        const g = f32(panGain);
        const shape = (index, fraction) => {
            const L = clipLerp(clip0.left, index, fraction), R = clipLerp(clip0.right, index, fraction);
            return f32(0.5 * f32(f32(f32(L * g) * balL) + f32(f32(R * g) * balR)));
        };
        const fit = fitShape(label, data, clip0, shape, Math.min(data.meta.frames, 4096));
        let maximum = 0;
        for (let n = 0; n < data.meta.frames; ++n) {
            const index = fit.o + n;
            assert(index + 1 < clip0.length, label + ': capture stays inside one clip pass');
            maximum = Math.max(maximum, Math.abs(data.samples[n * 2] - fit.scale * shape(index, fit.fraction)));
        }
        assert(maximum <= 1e-6, `${label} pan PCM must match the exact float-clip kernel contract at 1e-6: ${maximum}`);
        stage(label + ' pan oracle max=' + maximum + ' pan=' + panTarget + ' gain=' + panGain);
        panRuns.push({ maximum, panTarget });
    }
    const panMax = Math.max(...panRuns.map(run => run.maximum));
    const maximum = Math.max(resultA.maximum, panMax);
    const captureFrames = resultA.frames + panFrames;
    stage('oracle max=' + maximum);
    // 6. The other track's controls and audio are unchanged.
    unchangedIdentity(await snapshot());
    const afterCapture = await snapshot();
    const other = afterCapture.afx.find(e => e.id === 'ConnectedGain').tracks[1];
    assert.equal(other.enabled, false, 'the other track was never enabled');
    assert(Math.abs(other.values.gain - 0.75) < 1e-6 && Math.abs(other.values.pan) < 1e-6, 'the other track keeps its file defaults');
    // Fit its rendered audio (routed but disabled = exact bypass) against the
    // other committed float clip.
    await click('#native-stop-all');
    await untilSnapshot(s => s.tracks[0].state === 'stopped', 'stop loop 1');
    await click('#loop-action-1');
    await untilSnapshot(s => s.tracks[1].state === 'playing' && s.outputPeak > 0.00005, 'loop 2 dry playback', 20000);
    await wait(300);
    const captureC = await startCapture('C');
    await wait(500);
    const otherData = await stopCapture('C');
    const otherFit = fitPlayback('C', otherData, clip1, Math.min(otherData.meta.frames, 4096));
    let otherMaximum = 0, otherPeak = 0;
    for (let n = 0; n < otherData.meta.frames; ++n) {
        const index = otherFit.o + n;
        assert(index + 1 < clip1.length, 'other-track window stays inside one clip pass');
        const source = clipSource(clip1, index, otherFit.fraction);
        const expected = otherFit.scale * f32(0.5 * f32(source.left + source.right));
        const actual = otherData.samples[n * 2];
        otherMaximum = Math.max(otherMaximum, Math.abs(actual - expected));
        otherPeak = Math.max(otherPeak, Math.abs(actual));
    }
    assert(otherPeak > 0.01, 'the routed-but-disabled other track renders its nonzero clip');
    assert(otherMaximum <= 1e-6, 'the unchanged other track is an exact bypass against its float clip: ' + otherMaximum);
    stage('other track exact bypass max=' + otherMaximum);
    // 7. A default zero-offset CLI edit is either its OWN exact applied receipt
    //    or an explicit unapplied past-deadline refusal. A queued admission is
    //    not success: validate the terminal request/frame before claiming it.
    const beforeZero = await snapshot();
    const zeroValues = { ...fx(beforeZero).tracks[0].values };
    const zeroReply = rawOutcome({ operation: 'afx', action: 'set', id: 'ConnectedGain', track: 0,
        values: { gain: 1.05, pan: 0.3 }, enabled: true, offset: 0, generation: beforeZero.generation });
    if (zeroReply.ok && zeroReply.afxStatus === 'queued') {
        assert(Number.isSafeInteger(zeroReply.requestId), 'zero-offset queued reply names its request');
        let zeroSettled;
        for (let n = 0; n < 1500 && !zeroSettled; ++n) {
            const s = await snapshot();
            if (s && !s.afxPendingValue && s.afxLastValueRequest >= zeroReply.requestId) zeroSettled = s;
            else await wait(10);
        }
        assert(zeroSettled, 'zero-offset request reaches its terminal state');
        assert.equal(zeroSettled.afxLastValueRequest, zeroReply.requestId, 'zero-offset terminal request is its own');
        if (zeroSettled.afxValueStatus === 'ready') {
            assert.equal(zeroSettled.afxLastValueFrame, zeroReply.frame,
                'zero-offset edit applied at its admitted frame: ' + JSON.stringify({ admitted: zeroReply.frame, applied: zeroSettled.afxLastValueFrame }));
            assert(Math.abs(fx(zeroSettled).tracks[0].values.gain - 1.05) < 1e-6 &&
                Math.abs(fx(zeroSettled).tracks[0].values.pan - 0.3) < 1e-6, 'zero-offset values committed');
        } else {
            assert.equal(zeroSettled.afxValueStatus, 'past_deadline',
                'a queued zero-offset edit terminates ready or explicitly past-deadline: ' + zeroSettled.afxValueStatus);
            assert(Math.abs(fx(zeroSettled).tracks[0].values.gain - zeroValues.gain) < 1e-6 &&
                Math.abs(fx(zeroSettled).tracks[0].values.pan - zeroValues.pan) < 1e-6,
                'an unapplied zero-offset edit leaves the committed values');
        }
    } else {
        assert.match(String(zeroReply.error || ''), /past_deadline|deadline/i,
            'a refused zero-offset edit is an explicit past-deadline refusal: ' + JSON.stringify(zeroReply));
        const unchanged = await snapshot();
        assert.equal(unchanged.afxLastValueRequest, beforeZero.afxLastValueRequest, 'a refused edit is not applied late');
        assert(Math.abs(fx(unchanged).tracks[0].values.gain - zeroValues.gain) < 1e-6 &&
            Math.abs(fx(unchanged).tracks[0].values.pan - zeroValues.pan) < 1e-6, 'a refused edit leaves the committed values');
    }
    // Immediate refusals: negative, fractional, over-range and stale-generation
    // offsets are refused before any audio schedule.
    const immediate = await snapshot();
    for (const offset of [-1, 0.5, 32769]) {
        const reply = rawOutcome({ operation: 'afx', action: 'set', id: 'ConnectedGain', track: 0,
            values: { gain: 1.1, pan: 0.1 }, enabled: true, offset, generation: immediate.generation });
        assert(!reply.ok, 'an inadmissible offset is refused immediately: ' + offset);
        assert.match(String(reply.error || ''), /offset|range|integral|deadline/i, 'refusal reason names the offset: ' + offset);
        const after = await snapshot();
        assert.equal(after.afxLastValueRequest, immediate.afxLastValueRequest, 'inadmissible offset is not scheduled');
    }
    const staleGeneration = rawOutcome({ operation: 'afx', action: 'set', id: 'ConnectedGain', track: 0,
        values: { gain: 1.1, pan: 0.1 }, enabled: true, offset: 64, generation: immediate.generation > 0 ? immediate.generation - 1 : 0 });
    assert(!staleGeneration.ok, 'a stale-generation offset edit is refused');
    assert.equal((await snapshot()).afxLastValueRequest, immediate.afxLastValueRequest, 'stale generation is not scheduled');
    // 8. Cancel/refusal leaves the audible effect alone and a later import works.
    const countBefore = (await snapshot()).afxCount;
    const cancelFile = writeFixture('cancel', effectDoc({ name: 'CancelledGain', code: 'Q' }));
    await seedDecision(cancelFile);
    await untilDom(async () => await evaluate(`(()=>{const b=document.getElementById('native-afx-decision');return !!b&&!b.hidden&&b.textContent.includes('CancelledGain');})()`), 'cancel decision rendered');
    await click('#native-afx-cancel-letter');
    await untilDom(async () => (await evaluate(`document.getElementById('native-afx-import').textContent`)).includes('IMPORT CANCELLED'), 'cancel caption');
    assert.equal((await snapshot()).afxCount, countBefore, 'cancel imported nothing');
    const badFile = writeFixture('malformed', '{not json');
    await seedDecision(badFile);
    await untilDom(async () => (await evaluate(`document.getElementById('native-afx-import').textContent`)).startsWith('IMPORT REFUSED'), 'malformed refusal caption');
    assert.equal((await snapshot()).afxCount, countBefore, 'a malformed document imported nothing');
    unchangedIdentity(await snapshot());
    // 9. DEL of the other loop and editor reload keep the imported effect and its
    //    audible control state; recovery after reload is a real wet render.
    assert(cli('loop', 'clear', '2').ok, 'clear loop 2 through the production CLI');
    await untilSnapshot(s => s.tracks[1].state === 'empty' && s.tracks[1].length === 0, 'loop 2 cleared');
    const afterClear = await snapshot();
    assert.equal(afterClear.afxCount, countBefore, 'clearing an unrelated loop keeps the registry');
    assert(afterClear.afx.find(e => e.id === 'ConnectedGain').tracks[0].enabled, 'the enabled track keeps its effect after DEL');
    unchangedIdentity(afterClear, [0]);
    const savedState = afterClear;
    await call('Page.reload');
    await wait(500);
    for (let n = 0; n < 150; ++n) { if (await evaluate(`typeof window.AionNative?.request==='function' && !!document.getElementById('native-afx-import')`)) break; await wait(100); }
    const reloaded = await untilSnapshot(s => s.audioReady, 'reloaded editor ready');
    assert.equal(reloaded.afxCount, countBefore, 'registry survives an editor reload');
    const reloadedEffect = reloaded.afx.find(e => e.id === 'ConnectedGain');
    assert.equal(reloadedEffect.instance, savedState.afx.find(e => e.id === 'ConnectedGain').instance, 'reload keeps the accepted instance');
    assert.equal(reloadedEffect.tracks[0].enabled, true, 'reload keeps the per-track enable state');
    stage('reload preserved the imported effect');
    assert(Math.abs(reloadedEffect.tracks[0].values.gain - 1.05) < 1e-6 || Math.abs(reloadedEffect.tracks[0].values.gain - 1.28) < 1e-6,
        'reload keeps the committed control value');
    // 10. Same-identity replacement bumps the instance, resets the kernel and
    //     keeps the stable letter; fresh recovery renders the new defaults.
    const replacement = writeFixture('replacement', effectDoc({ code: letter, parameters: [
        { name: 'gain', label: 'Level', defaultValue: 1.2, min: 0.10, max: 1.60, step: 0.01 },
        { name: 'pan', label: 'Balance', defaultValue: 0.0, min: -0.80, max: 0.80, step: 0.01 }] }));
    await seedDecision(replacement);
    const replaced = await untilSnapshot(s => s.afx.some(e => e.id === 'ConnectedGain' && e.instance > reloadedEffect.instance), 'replacement committed');
    const replacementEffect = replaced.afx.find(e => e.id === 'ConnectedGain');
    assert.equal(replacementEffect.letter, letter, 'same-identity replacement keeps its stable letter');
    assert.equal(replacementEffect.tracks[0].enabled, false, 'replacement starts disabled');
    assert.equal(replacementEffect.tracks[0].values.gain, f32(1.2), 'replacement file default committed at native float precision');
    unchangedIdentity(replaced, [0]);
    assert.deepEqual(pageErrors, [], 'no page exceptions during the connected flow');
    console.log(`PASS connected imported-effect DSP at ${block}: two real clips, picker decision, generated controls, routed ${letter}, ` +
        `${editsA.length} exact receipts (${wireA.length} GUI + 1 CLI), ${captureFrames} stereo frames, rendered-source error ${maximum}, ` +
        `ramp ${rampLength}, other track unchanged, cancel/refusal/DEL/reload/replacement preserved`);
})().catch(error => { polling = false; console.error(error); process.exitCode = 1; }).finally(() => {
    polling = false;
    for (const file of fixtures) { try { fs.unlinkSync(file); } catch {} }
    for (const name of ['afx-decision-command.json', 'afx-decision-ack', 'output-capture-start', 'output-capture-stop', 'output-capture-started']) {
        try { fs.unlinkSync(path.join(runDir, name)); } catch {}
    }
    socket?.close();
});
