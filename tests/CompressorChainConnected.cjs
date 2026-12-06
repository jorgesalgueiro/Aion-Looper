// SPDX-License-Identifier: AGPL-3.0-only
// D2b5.3 connected acceptance: live compressor chain removal/reinsertion through
// the real editor GUI and the real external tools/aion.py chain command, on the
// hardware-free production host. Measures the actual rendered PCM for a lookahead
// silence gap and verifies source identity. Stale-history content is covered by
// the native compressor provenance test; this connected fixture keeps its clip
// stationary, so the mute-run check is the meaningful connected criterion here.
const assert = require('node:assert/strict'), fs = require('node:fs'), path = require('node:path');
const { execFileSync } = require('node:child_process');
const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
const block = Number(process.argv[2] || 64);
assert(block === 64 || block === 128, 'Use 64/128 samples.');
const repo = path.resolve(__dirname, '..');
const runDir = path.join(repo, 'build/windows/Release', `wav-export-${block}`);
const testRun = process.env.AION_MOUSE_TEST_RUN;
assert(testRun, 'Use tools/TestCompressorChainConnected.ps1 with its owned host');
const sampleRate = 48000, muteFloor = 1e-4, maxMuteRunFrames = 8;
const stage = label => console.log(`[d2b53 ${new Date().toISOString()}] ${label}`);
let socket;

(async () => {
    let target;
    for (let n = 0; n < 300 && !target; ++n) {
        try {
            const list = await (await fetch('http://127.0.0.1:9235/json')).json();
            target = list.find(t => t.url.includes('juce.backend')) || list.find(t => t.url === 'about:blank');
        } catch {}
        if (!target) await wait(100);
    }
    assert(target, 'owned editor WebView');
    socket = new WebSocket(target.webSocketDebuggerUrl);
    await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
    let serial = 0; const replies = new Map(), pageErrors = [];
    const call = (method, params = {}) => new Promise((resolve, reject) => {
        const id = ++serial, timer = setTimeout(() => { replies.delete(id); reject(Error(method + ' timeout')); }, 30000);
        replies.set(id, result => { clearTimeout(timer); replies.delete(id); result.error ? reject(Error(JSON.stringify(result.error))) : resolve(result.result); });
        socket.send(JSON.stringify({ id, method, params }));
    });
    socket.addEventListener('message', event => {
        const reply = JSON.parse(event.data);
        if (reply.method === 'Runtime.exceptionThrown') pageErrors.push(reply.params.exceptionDetails);
        if (reply.method === 'Page.javascriptDialogOpening') call('Page.handleJavaScriptDialog', { accept: false }).catch(() => {});
        replies.get(reply.id)?.(reply);
    });
    const evaluate = async expression => {
        const value = await call('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
        assert(!value.exceptionDetails, JSON.stringify(value.exceptionDetails));
        return value.result.value;
    };
    const rpc = request => evaluate(`AionNative.request(${JSON.stringify(request)})`);
    const snapshot = async () => { try { return await rpc({ operation: 'snapshot' }); } catch { return null; } };
    const until = async (predicate, label, timeout = 30000) => {
        const end = Date.now() + timeout; let state;
        while (Date.now() < end) { state = await snapshot(); if (state && predicate(state)) return state; await wait(20); }
        assert.fail(label + ': ' + JSON.stringify({ frame: state?.frame, track: state?.tracks?.[0] && { state: state.tracks[0].state, chain: state.tracks[0].signalChain, compressor: state.tracks[0].compressor?.enabled }, errors: pageErrors }));
    };
    const rect = async selector => {
        let result = null;
        for (let n = 0; n < 200 && !result; ++n) {
            result = await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)return null;e.scrollIntoView({block:'center',behavior:'instant'});const r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,disabled:!!e.disabled,hit:e.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))};})()`);
            if (!result) await wait(20);
        }
        assert(result, 'Missing ' + selector);
        await wait(60);
        return result;
    };
    const waitSelector = async (selector, label) => {
        for (let n = 0; n < 200; ++n) { if (await evaluate(`!!document.querySelector(${JSON.stringify(selector)})`)) return; await wait(20); }
        assert.fail(label + ': missing ' + selector);
    };
    const click = async selector => {
        const r = await rect(selector);
        assert(!r.disabled && r.hit, selector + ' blocked ' + JSON.stringify(r));
        await call('Input.dispatchMouseEvent', { type: 'mouseMoved', x: r.x, y: r.y });
        await call('Input.dispatchMouseEvent', { type: 'mousePressed', x: r.x, y: r.y, button: 'left', clickCount: 1 });
        await wait(20);
        await call('Input.dispatchMouseEvent', { type: 'mouseReleased', x: r.x, y: r.y, button: 'left', clickCount: 1 });
    };
    const key = async (keyName, code, vk, modifiers = 0) => {
        await call('Input.dispatchKeyEvent', { type: 'keyDown', key: keyName, code, windowsVirtualKeyCode: vk, modifiers });
        await call('Input.dispatchKeyEvent', { type: 'keyUp', key: keyName, code, windowsVirtualKeyCode: vk, modifiers });
    };
    await call('Runtime.enable'); await call('Page.enable'); await call('Emulation.setFocusEmulationEnabled', { enabled: true }); await call('Page.bringToFront');
    let documentReady = false;
    for (let n = 0; n < 160 && !documentReady; ++n) {
        let state;
        try { state = await evaluate(`({href:location.href,native:typeof window.AionNative?.request})`); } catch {}
        if (state && String(state.href).startsWith('https://juce.backend') && state.native === 'function') { documentReady = true; break; }
        if (!state || !String(state.href).startsWith('https://juce.backend')) { try { await call('Page.navigate', { url: 'https://juce.backend/' }); } catch {} }
        await wait(250);
    }
    assert(documentReady, 'owned editor document reached the native resource root');
    await wait(1000);
    await until(s => s.audioReady && s.inputAvailable, 'host audio ready');
    for (const [id, value] of [['masterGain', 1], ['inputMonitor', 0], ['autoPlayAfterRecord', 0],
        ['metronomeEnabled', 0], ['metronomeVolume', 0], ['countInAudio', 0], ['countInVisual', 0],
        ['syncMode', 0]]) {
        assert((await rpc({ operation: 'setParameter', id, value })).ok, 'parameter ' + id);
    }
    await until(s => s.masterGain === 1 && s.syncMode === 0, 'static unity master, sync off');
    stage('host ready');

    const field = '#loop-0 [aria-label="Loop FX Chain"]';
    const enter = async (selector, text) => { await click(selector); await key('a', 'KeyA', 65, 2); await call('Input.insertText', { text }); await key('Tab', 'Tab', 9); };
    // Real GUI record of the host's fixed synthetic stereo program.
    await click('#loop-action-0');
    await until(s => s.tracks[0].state === 'recording', 'loop recording');
    await wait(3200);
    await click('#loop-action-0');
    let live = await until(s => (s.tracks[0].state === 'playing' || s.tracks[0].state === 'stopped') && s.tracks[0].length > 96000, 'clip committed');
    if (live.tracks[0].state !== 'playing') { await click('#loop-action-0'); live = await until(s => s.tracks[0].state === 'playing', 'clip playing'); }
    await until(s => s.outputPeak > 0.001, 'nonzero playback');
    const identity = { length: live.tracks[0].length, waveformId: live.tracks[0].waveformId, undoCount: live.tracks[0].undoCount };
    await enter(field, 'QC');
    let chain = await until(s => s.tracks[0].signalChain === 'QC', 'QC chain');
    if (!chain.tracks[0].compressor.enabled) { await click('#loop-0-compressor'); await until(s => s.tracks[0].compressor.enabled, 'compressor enabled'); }
    if (!chain.tracks[0].equalizer.enabled) { await click('#loop-0-eq'); await until(s => s.tracks[0].equalizer.enabled, 'EQ enabled'); }
    await wait(500);
    stage(`recorded ${identity.length} frames, chain QC with C/Q enabled`);

    // Owned CLI endpoint for the actual tools/aion.py path.
    let endpoint;
    const cliFile = path.join(runDir, 'cli-endpoint.json');
    for (let n = 0; n < 100 && !endpoint; ++n) { try { endpoint = JSON.parse(fs.readFileSync(cliFile, 'utf8')); } catch {} if (!endpoint) await wait(100); }
    assert(endpoint && endpoint.root && endpoint.instance, 'test host published its CLI endpoint');
    const python = process.env.AION_CLI_PYTHON;
    assert(python, 'AION_CLI_PYTHON is required');
    const cli = (...args) => JSON.parse(execFileSync(python,
        [path.join(repo, 'tools/aion.py'), '--root', endpoint.root, '--instance', endpoint.instance, ...args],
        { encoding: 'utf8', timeout: 40000 }));
    const cliOutcome = (...args) => {
        try { return cli(...args); } catch (error) {
            const stdout = error && error.stdout ? String(error.stdout) : '';
            try { return JSON.parse(stdout); } catch {}
            return { ok: false, error: String(error && error.message || error) };
        }
    };

    const captureFile = path.join(runDir, 'output-capture.json'), captureBin = path.join(runDir, 'output-capture.bin');
    let captureCounter = Date.now() % 900000 + 1000;
    const readCapture = expected => {
        const meta = JSON.parse(fs.readFileSync(captureFile, 'utf8'));
        assert.equal(meta.testRun, testRun, 'capture belongs to this host');
        assert.equal(meta.serial, expected.serial, 'capture belongs to this request');
        assert.equal(meta.generation, expected.generation, 'capture generation');
        assert.equal(meta.startFrame, expected.startFrame, 'capture exact start frame');
        assert.equal(meta.blockSize, block, 'capture block size');
        assert.equal(meta.truncated, false, 'capture not truncated');
        assert.equal(meta.discontinuous, false, 'capture uses one clock generation');
        assert.equal(meta.sampleRate, sampleRate);
        assert.equal(meta.channels, 2);
        assert(meta.wrote && meta.frames > 0, 'capture written');
        const buffer = fs.readFileSync(captureBin);
        assert.equal(buffer.length, meta.frames * 2 * 4, 'exact stereo float capture size');
        const all = new Float32Array(buffer.buffer, buffer.byteOffset, buffer.length / 4);
        const left = new Float32Array(meta.frames), right = new Float32Array(meta.frames);
        for (let n = 0; n < meta.frames; ++n) { left[n] = all[n * 2]; right[n] = all[n * 2 + 1]; }
        return { meta, left, right };
    };
    const startCapture = async label => {
        const captureSerial = ++captureCounter;
        const owner = await snapshot();
        for (const name of ['output-capture.json', 'output-capture.bin', 'output-capture-started', 'output-capture-rejected.json']) {
            try { fs.unlinkSync(path.join(runDir, name)); } catch {}
        }
        fs.writeFileSync(path.join(runDir, 'output-capture-start'), String(captureSerial), 'utf8');
        let started;
        for (let n = 0; n < 300 && !started; ++n) {
            let rejected;
            try { rejected = JSON.parse(fs.readFileSync(path.join(runDir, 'output-capture-rejected.json'), 'utf8')); } catch {}
            assert(rejected?.serial !== captureSerial, label + ': capture refused: ' + JSON.stringify(rejected));
            try {
                const candidate = fs.readFileSync(path.join(runDir, 'output-capture-started'), 'utf8').trim().split(/\s+/).map(Number);
                if (candidate[1] === captureSerial) started = candidate;
            } catch {}
            if (!started) await wait(20);
        }
        assert(started && started[1] === captureSerial && Number.isSafeInteger(started[0]) && Number.isSafeInteger(started[2]),
            label + ': audio thread started capture');
        return { serial: captureSerial, generation: owner.generation, startFrame: started[0], startCallbackSerial: started[2] };
    };
    const stopCapture = async (label, expected) => {
        fs.writeFileSync(path.join(runDir, 'output-capture-stop'), '1', 'utf8');
        let meta;
        for (let n = 0; n < 500 && !meta; ++n) {
            try { const candidate = JSON.parse(fs.readFileSync(captureFile, 'utf8')); if (candidate.serial === expected.serial) meta = candidate; } catch {}
            if (!meta) await wait(20);
        }
        assert(meta, label + ': rendered capture published');
        return readCapture(expected);
    };
    const writeWav = (file, capture) => {
        const channels = 2, sampleBytes = 2, frames = capture.left.length, dataBytes = frames * channels * sampleBytes;
        const buffer = Buffer.alloc(44 + dataBytes);
        buffer.write('RIFF', 0); buffer.writeUInt32LE(36 + dataBytes, 4); buffer.write('WAVE', 8);
        buffer.write('fmt ', 12); buffer.writeUInt32LE(16, 16); buffer.writeUInt16LE(1, 20);
        buffer.writeUInt16LE(channels, 22); buffer.writeUInt32LE(sampleRate, 24);
        buffer.writeUInt32LE(sampleRate * channels * sampleBytes, 28);
        buffer.writeUInt16LE(channels * sampleBytes, 32); buffer.writeUInt16LE(16, 34);
        buffer.write('data', 36); buffer.writeUInt32LE(dataBytes, 40);
        let offset = 44;
        for (let n = 0; n < frames; ++n) {
            for (const channel of [capture.left, capture.right]) {
                const value = Math.max(-1, Math.min(1, channel[n]));
                buffer.writeInt16LE(Math.round(value * 32767), offset); offset += 2;
            }
        }
        fs.writeFileSync(file, buffer);
    };
    // Audio-owned transition receipt polling: the audio thread stamps the exact
    // first transition frame, request and direction, so the rendered capture can
    // be analysed from the real boundary rather than a later UI snapshot.
    // Audio-owned transition receipts: the array entry describes the actual
    // accepted transition (start/end and actual duration, including a partial
    // reversal or cancellation). The current/last entry is [0], the transition it
    // interrupted or replaced is [1].
    const waitReceipt = async (direction, request, label) => {
        let receipt;
        for (let n = 0; n < 400 && !receipt; ++n) {
            const s = await snapshot();
            const current = s?.tracks?.[0]?.compressorTransitions?.[0];
            if (s && current && current.direction === direction && current.total > 0 &&
                current.startFrame > 0 && current.startFrame >= request.startFrame) {
                receipt = { ...current, generation: s.generation, lastRequestId: s.lastRequestId,
                    captureSerial: request.serial, captureGeneration: request.generation };
            }
            if (!receipt) await wait(20);
        }
        assert(receipt, label + ': audio-owned transition receipt ' + direction);
        assert(receipt.request > 0, label + ': audio-owned transition request');
        assert.equal(receipt.captureGeneration, receipt.generation, label + ': transition generation equals capture generation');
        return receipt;
    };
    const analyzeWindow = (label, capture, receipt, negative = false) => {
        assert(receipt && receipt.total > 0 && receipt.endFrame > receipt.startFrame, label + ': actual transition receipt');
        assert.equal(receipt.captureSerial, capture.meta.serial, label + ': receipt belongs to this capture');
        const frames = capture.left.length, startFrame = capture.meta.startFrame;
        const local = receipt.startFrame - startFrame, endLocal = receipt.endFrame - startFrame;
        assert(local >= 480 && local < frames, label + ': audio-owned transition start inside capture: ' + local);
        assert(endLocal > local && endLocal + 2400 <= frames, label + ': actual transition end and settle inside capture: ' + endLocal + ' of ' + frames);
        let finite = true, peak = 0, maxMuteRun = 0, run = 0, maxStep = 0, maxStepAt = -1;
        for (let n = 0; n < frames; ++n) {
            const left = capture.left[n], right = capture.right[n];
            if (!Number.isFinite(left) || !Number.isFinite(right)) finite = false;
            peak = Math.max(peak, Math.abs(left), Math.abs(right));
        }
        for (let n = Math.max(1, local - 1); n < Math.min(frames, endLocal + 2400); ++n) {
            const left = capture.left[n], right = capture.right[n];
            if (n >= local) {
                run = Math.min(Math.abs(left), Math.abs(right)) < muteFloor ? run + 1 : 0;
                maxMuteRun = Math.max(maxMuteRun, run);
                const delta = Math.max(Math.abs(left - capture.left[n - 1]), Math.abs(right - capture.right[n - 1]));
                if (delta > maxStep) { maxStep = delta; maxStepAt = n; }
            }
        }
        const rms = (a, b) => { let sum = 0; for (let n = a; n < b; ++n) sum += capture.left[n] * capture.left[n] + capture.right[n] * capture.right[n]; return Math.sqrt(sum / (2 * (b - a))); };
        const before = rms(Math.max(0, local - 4800), local);
        const after = rms(endLocal, Math.min(frames, endLocal + 4800));
        const floor = 0.35 * Math.min(before, after);
        let minWindow = Infinity, minAt = -1;
        for (let n = local; n + 240 <= Math.min(frames, endLocal + 2400); ++n) {
            const value = rms(n, n + 240);
            if (value < minWindow) { minWindow = value; minAt = n; }
        }
        const failures = [];
        // A cancelled disable is a bypass: the dry match is the acceptance and a
        // bounded bypass step is allowed. A normal glide keeps the 0.25 bound.
        const stepLimit = receipt.cancelled ? 0.6 : 0.25;
        if (!finite) failures.push('nonfinite');
        if (peak <= 0.01) failures.push('silent');
        if (maxMuteRun > maxMuteRunFrames) failures.push('muteGap');
        if (maxStep > stepLimit) failures.push('step');
        if (minWindow < floor) failures.push('envelope');
        const metrics = { label, frames, startFrame, local, endLocal, total: receipt.endFrame - receipt.startFrame,
            nominalTotal: receipt.nominalTotal, cancelled: !!receipt.cancelled, completed: !!receipt.completed,
            active: !!receipt.active, direction: receipt.direction, before, after, floor, minWindow, minAt,
            maxMuteRun, maxStep, maxStepAt, maxStepSeconds: maxStepAt / sampleRate, peak, finite,
            request: receipt.request, generation: receipt.generation, captureSerial: receipt.captureSerial, failures };
        stage(`${label} metrics ${JSON.stringify(metrics)}`);
        if (!negative) {
            assert(finite, label + ': finite stereo PCM');
            assert(peak > 0.01, label + ': nonzero rendered output');
            assert(maxMuteRun <= maxMuteRunFrames, label + ': transition silence gap ' + maxMuteRun + ' > ' + maxMuteRunFrames);
            assert(maxStep <= stepLimit, label + ': transition latency/level step ' + maxStep + ' > ' + stepLimit);
            assert(minWindow >= floor, label + ': transition envelope ' + minWindow + ' below ' + floor);
            assert(metrics.total <= metrics.nominalTotal, label + ': actual duration cannot exceed the nominal glide');
        }
        return { ok: failures.length === 0, failures, metrics };
    };
    const chainIs = async (order, label) => until(s => s.tracks[0].signalChain === order, label);

    const route = async (kind, label) => {
        const before = await snapshot();
        assert.equal(before.tracks[0].state, 'playing', label + ': source playing before edit');
        assert.equal(before.tracks[0].compressor.enabled, true, label + ': compressor enabled before edit');
        assert.equal(before.tracks[0].signalChain, 'QC', label + ': starting chain');
        const request = await startCapture(label);
        await wait(300);
        let removalCommandId = null, insertionCommandId = null;
        if (kind === 'gui') {
            await enter(field, 'Q');
        } else {
            const removed = cliOutcome('chain', '1', 'set', 'Q');
            assert.equal(removed.ok, true, label + ': CLI removes C ' + JSON.stringify(removed));
            removalCommandId = removed.requestId;
        }
        // Capture the live removal receipt, then reinsert immediately. The short
        // remove/reinsert pair is the partial-reversal path; its actual end is the
        // insertion start recorded in the previous receipt.
        const removalState = await until(s => {
            const tr = s.tracks[0].compressorTransitions?.[0];
            return tr && tr.direction === -1 && tr.total > 0;
        }, label + ': removal receipt');
        const removalReceipt = removalState.tracks[0].compressorTransitions[0];
        if (kind === 'cli') assert.equal(removalReceipt.request, removalCommandId, label + ': exact CLI removal request');
        if (kind === 'gui') {
            await enter(field, 'QC');
        } else {
            const restored = cliOutcome('chain', '1', 'set', 'QC');
            assert.equal(restored.ok, true, label + ': CLI reinserts C ' + JSON.stringify(restored));
            insertionCommandId = restored.requestId;
        }
        await chainIs('QC', label + ': chain restored');
        const insertionReceipt = await waitReceipt(1, request, label + ' insertion');
        if (kind === 'cli') assert.equal(insertionReceipt.request, insertionCommandId, label + ': exact CLI insertion request');
        await wait(900);
        const capture = await stopCapture(label, request);
        const after = await snapshot();
        assert.equal(after.tracks[0].state, 'playing', label + ': still playing after edit');
        assert.equal(after.tracks[0].signalChain, 'QC', label + ': final chain');
        assert.equal(after.tracks[0].compressor.enabled, true, label + ': compressor still enabled');
        assert.equal(after.tracks[0].length, identity.length, label + ': clip length unchanged');
        assert.equal(after.tracks[0].waveformId, identity.waveformId, label + ': clip identity unchanged');
        assert.equal(after.tracks[0].undoCount, identity.undoCount, label + ': history unchanged');
        // Use retained audio-owned terminal evidence, never fabricate completion
        // from the duration that was predicted when the edit started.
        const previous = after.tracks[0].compressorTransitions?.[1];
        assert(previous, label + ': previous removal receipt retained');
        assert.equal(previous.direction, -1, label + ': retained removal direction');
        assert.equal(previous.request, removalReceipt.request, label + ': retained exact removal request');
        assert.equal(previous.startFrame, removalReceipt.startFrame, label + ': retained removal frame');
        assert.equal(previous.active, false, label + ': removal is terminal');
        if (kind === 'gui') {
            assert.equal(previous.cancelled, true, label + ': GUI removal genuinely interrupted');
            assert.equal(previous.endFrame, insertionReceipt.startFrame, label + ': reversal closes removal exactly');
        } else {
            assert.equal(previous.completed, true, label + ': CLI removal completed');
            assert.equal(previous.cancelled, false, label + ': completed removal is not a cancellation');
            assert.equal(previous.endFrame, previous.startFrame + previous.total, label + ': completed removal exact endpoint');
        }
        const current = after.tracks[0].compressorTransitions?.[0];
        assert.equal(current?.request, insertionReceipt.request, label + ': exact insertion completion');
        assert.equal(current.completed, true, label + ': insertion actually completed');
        assert.equal(current.endFrame, current.startFrame + current.total, label + ': insertion exact endpoint');
        const correlate = receipt => ({ ...receipt, generation: after.generation,
            captureSerial: request.serial, captureGeneration: request.generation });
        const removal = analyzeWindow(label + ' removal', capture, correlate(previous));
        const insertion = analyzeWindow(label + ' insertion', capture, correlate(current));
        assert(insertion.metrics.total <= insertion.metrics.nominalTotal, label + ': insertion actual duration');
        // Analyzer negative controls: the measured windows must reject a synthetic
        // cancellation dip and a removal latency spike. These do not modify product
        // output; they prove the retained checks are sensitive to the old failure.
        const clone = data => ({ meta: { ...data.meta }, left: data.left.slice(), right: data.right.slice() });
        const dip = clone(capture);
        const dipStart = Math.min(dip.left.length - 240, insertionReceipt.startFrame - capture.meta.startFrame +
            Math.floor(insertionReceipt.total / 2));
        for (let n = dipStart; n < dipStart + 240; ++n) { dip.left[n] *= 0.05; dip.right[n] *= 0.05; }
        const dipResult = analyzeWindow(label + ' negative cancellation', dip, insertionReceipt, true);
        assert(!dipResult.ok && dipResult.failures.includes('envelope'),
            label + ': synthetic cancellation must fail the envelope check: ' + JSON.stringify(dipResult.failures));
        const spike = clone(capture);
        const spikeAt = Math.min(spike.left.length - 1, removalReceipt.startFrame - capture.meta.startFrame + 120);
        spike.left[spikeAt] += 0.6;
        const spikeResult = analyzeWindow(label + ' negative removal spike', spike, correlate(previous), true);
        assert(!spikeResult.ok && spikeResult.failures.includes('step'),
            label + ': synthetic removal spike must fail the step check: ' + JSON.stringify(spikeResult.failures));
        const name = `d2b53-chain-${block}-${kind}`;
        writeWav(path.join(repo, 'build', name + '.wav'), capture);
        fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify({
            block, route: kind, fromChain: 'QC', removed: 'Q', restored: 'QC', identity,
            captureSerial: request.serial, captureStartFrame: capture.meta.startFrame,
            removalReceipt, retainedRemoval: previous, interruptedRemoval: previous.cancelled ? previous : null, insertionReceipt: current, removal, insertion,
            negativeControls: { cancellation: dipResult, removalSpike: spikeResult },
            generatedAt: new Date().toISOString(), listening: 'not performed'
        }, null, 2));
        stage(`${label} evidence build/${name}.wav`);
        return { removal, insertion, dryRms: insertion.metrics.before };
    };
    // One cancellation path: remove C, then disable the compressor during the
    // removal glide. The receipt must be cancelled with its actual end, the
    // retained wet tail must stop, and the program must settle at the dry level.
    const routeCancel = async (kind, label, dryRms) => {
        const before = await snapshot();
        assert.equal(before.tracks[0].state, 'playing', label + ': source playing');
        assert.equal(before.tracks[0].compressor.enabled, true, label + ': compressor enabled');
        assert.equal(before.tracks[0].signalChain, 'QC', label + ': starting chain');
        const request = await startCapture(label);
        await wait(300);
        if (kind === 'gui') {
            await enter(field, 'Q');
            await chainIs('Q', label + ': GUI removes C');
        } else {
            const removed = cliOutcome('chain', '1', 'set', 'Q');
            assert.equal(removed.ok, true, label + ': CLI removes C ' + JSON.stringify(removed));
            await chainIs('Q', label + ': CLI chain Q');
        }
        const removal = await waitReceipt(-1, request, label + ' removal');
        await waitSelector('#native-compressor-enabled', label + ': compressor enable');
        const panelTitle = await evaluate(`document.querySelector('#native-compressor-title')?.textContent || ''`);
        assert(panelTitle.includes('Loop 1'), label + ': compressor panel targets loop 1: ' + panelTitle);
        await click('#native-compressor-enabled');
        await until(s => s.tracks[0].compressor.enabled === false, label + ': compressor disabled during removal');
        await wait(900);
        const capture = await stopCapture(label, request);
        const state = await snapshot();
        const current = state.tracks[0].compressorTransitions?.[0];
        assert(current, label + ': manual glide receipt');
        assert.equal(current.direction, -1, label + ': manual glide direction');
        assert(current.request > 0, label + ': manual receipt request identity');
        assert.equal(current.nominalTotal, 480, label + ': manual nominal dezipper');
        assert(current.total > 0 && current.total <= 480, label + ': manual actual duration inside nominal');
        assert.equal(current.completed, true, label + ': manual glide completes');
        assert.equal(current.cancelled, false, label + ': manual glide is not an abrupt cancellation');
        assert.equal(current.active, false, label + ': manual glide inactive after the tail');
        assert.equal(current.endFrame, current.startFrame + current.total, label + ': manual glide end equals start+actual');
        const prior = state.tracks[0].compressorTransitions?.[1];
        assert(prior && prior.direction === -1 && prior.request === removal.request, label + ': interrupted removal receipt retained');
        assert.equal(prior.cancelled, true, label + ': interrupted removal is marked cancelled');
        assert(prior.endFrame > prior.startFrame, label + ': interrupted removal has actual end');
        assert.equal(state.tracks[0].signalChain, 'Q', label + ': removed chain');
        assert.equal(state.tracks[0].compressor.enabled, false, label + ': disabled state');
        const receipt = { ...current, captureSerial: request.serial, captureGeneration: request.generation, generation: state.generation };
        const window = analyzeWindow(label + ' manual glide', capture, receipt);
        assert(Math.abs(window.metrics.after - dryRms) <= 0.25 * Math.max(dryRms, 1e-9),
            label + ': manual glide settles at the dry level ' + window.metrics.after + ' vs ' + dryRms);
        const name = `d2b53-chain-cancel-${block}-${kind}`;
        writeWav(path.join(repo, 'build', name + '.wav'), capture);
        fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify({
            block, route: kind, fromChain: 'QC', removed: 'Q', dezipperEnd: receipt.endFrame, interruptedRemoval: prior,
            identity, captureSerial: request.serial, captureStartFrame: capture.meta.startFrame,
            removalReceipt: removal, manualGlideReceipt: receipt, manualGlide: window,
            dryRms, generatedAt: new Date().toISOString(), listening: 'not performed'
        }, null, 2));
        stage(`${label} evidence build/${name}.wav`);
        // Restore the settled QC state for the next route.
        await waitSelector('#native-compressor-enabled', label + ': compressor toggle restore');
        await click('#native-compressor-enabled');
        await until(s => s.tracks[0].compressor.enabled === true, label + ': compressor restored');
        if (kind === 'gui') {
            await enter(field, 'QC');
            await chainIs('QC', label + ': GUI restores C');
        } else {
            const restored = cliOutcome('chain', '1', 'set', 'QC');
            assert.equal(restored.ok, true, label + ': CLI restores C ' + JSON.stringify(restored));
            await chainIs('QC', label + ': CLI restores QC');
        }
        await wait(800);
        return window;
    };
    if (process.env.AION_FULL_PRESET_INSERTION === '1') {
        await require('./FullPresetInsertion.cjs')({ block, repo, sampleRate, identity, field, socket,
            wait, stage, assert, fs, path, evaluate, call, key, click, enter, rpc, snapshot, until,
            cliOutcome, endpoint, python, startCapture, stopCapture, writeWav, pageErrors });
        socket.close();
        return;
    }
    // Selected actual GUI/CLI manual C checkbox: settled enable and disable use the
    // short dezipper, with their own compressor request receipts and a bounded
    // boundary/envelope relative to the settled dry and wet levels. D2b5.11: each
    // measured window is captured separately, so slow CLI transport cannot overrun
    // the bounded 8 s capture capacity; each window keeps its own request identity.
    const routeManual = async (kind, label, dryRms) => {
        const before = await snapshot();
        assert.equal(before.tracks[0].state, 'playing', label + ': source playing');
        assert.equal(before.tracks[0].compressor.enabled, true, label + ': compressor enabled');
        assert.equal(before.tracks[0].signalChain, 'QC', label + ': starting chain');
        const offRequest = await startCapture(label + ' disable');
        await wait(300);
        if (kind === 'gui') {
            await waitSelector('#native-compressor-enabled', label + ': compressor enable');
            const title = await evaluate(`document.querySelector('#native-compressor-title')?.textContent || ''`);
            assert(title.includes('Loop 1'), label + ': compressor panel targets loop 1: ' + title);
            await click('#native-compressor-enabled');
        } else {
            const off = cliOutcome('comp', '1', 'off');
            assert.equal(off.ok, true, label + ': CLI disables C ' + JSON.stringify(off));
        }
        await until(s => s.tracks[0].compressor.enabled === false, label + ': compressor disabled');
        await wait(900);
        const offCapture = await stopCapture(label + ' disable', offRequest);
        const offState = await snapshot();
        const offReceipt = offState.tracks[0].compressorTransitions?.[0];
        assert(offReceipt, label + ': manual disable receipt');
        assert.equal(offReceipt.direction, -1, label + ': manual disable direction');
        assert(offReceipt.request > 0, label + ': manual disable request identity');
        assert.equal(offReceipt.nominalTotal, 480, label + ': manual disable nominal');
        assert.equal(offReceipt.completed, true, label + ': manual disable completes');
        assert.equal(offReceipt.active, false, label + ': manual disable inactive');
        assert.equal(offReceipt.endFrame, offReceipt.startFrame + offReceipt.total, label + ': manual disable end');
        const offRec = { ...offReceipt, captureSerial: offRequest.serial, captureGeneration: offRequest.generation, generation: offState.generation };
        const offWindow = analyzeWindow(label + ' disable', offCapture, offRec);
        assert(Math.abs(offWindow.metrics.after - dryRms) <= 0.25 * Math.max(dryRms, 1e-9),
            label + ': manual disable settles at the dry level ' + offWindow.metrics.after + ' vs ' + dryRms);
        const onRequest = await startCapture(label + ' enable');
        await wait(100);
        if (kind === 'gui') {
            await waitSelector('#native-compressor-enabled', label + ': compressor re-enable');
            await click('#native-compressor-enabled');
        } else {
            const on = cliOutcome('comp', '1', 'on');
            assert.equal(on.ok, true, label + ': CLI re-enables C ' + JSON.stringify(on));
        }
        await until(s => s.tracks[0].compressor.enabled === true, label + ': compressor re-enabled');
        await wait(1200);
        const onCapture = await stopCapture(label + ' enable', onRequest);
        const state = await snapshot();
        const onReceipt = state.tracks[0].compressorTransitions?.[0];
        const offPrior = state.tracks[0].compressorTransitions?.[1];
        assert(onReceipt && onReceipt.direction === 1, label + ': manual enable receipt');
        assert(onReceipt.request > 0, label + ': manual enable request identity');
        assert.equal(onReceipt.nominalTotal, 480, label + ': manual enable nominal');
        assert.equal(onReceipt.completed, true, label + ': manual enable completes');
        assert.equal(onReceipt.active, false, label + ': manual enable inactive');
        assert.equal(onReceipt.endFrame, onReceipt.startFrame + onReceipt.total, label + ': manual enable end');
        assert(offPrior && offPrior.direction === -1 && offPrior.request === offReceipt.request && offPrior.completed,
            label + ': completed manual disable retained as previous receipt');
        const onRec = { ...onReceipt, captureSerial: onRequest.serial, captureGeneration: onRequest.generation, generation: state.generation };
        const onWindow = analyzeWindow(label + ' enable', onCapture, onRec);
        assert(onWindow.metrics.after > 0.15, label + ': manual enable returns to the wet level');
        const name = `d2b59-manual-${block}-${kind}`;
        writeWav(path.join(repo, 'build', name + '-disable.wav'), offCapture);
        writeWav(path.join(repo, 'build', name + '-enable.wav'), onCapture);
        fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify({
            block, route: kind, identity, disableCaptureSerial: offRequest.serial,
            disableCaptureStartFrame: offCapture.meta.startFrame,
            enableCaptureSerial: onRequest.serial, enableCaptureStartFrame: onCapture.meta.startFrame,
            disableReceipt: offReceipt, enableReceipt: onReceipt, previousDisable: offPrior,
            disable: offWindow, enable: onWindow, dryRms,
            windows: 'disable and enable measured in separate bounded captures (D2b5.11)',
            generatedAt: new Date().toISOString(), listening: 'not performed'
        }, null, 2));
        stage(`${label} evidence build/${name}-{disable,enable}.wav`);
        return { off: offWindow, on: onWindow };
    };
    // D2b5.11 public disabled-intent route: a real disable, then a repeated off
    // (CLI) or a disabled parameter edit (GUI slider), then C omitted and the off
    // command repeated while C is absent, then C reinserted while still disabled.
    // Stored intent must change without any invented/resurrected wet audio.
    const routeDisabledIntent = async (kind, label, dryRms) => {
        const before = await snapshot();
        assert.equal(before.tracks[0].state, 'playing', label + ': source playing');
        assert.equal(before.tracks[0].compressor.enabled, true, label + ': compressor enabled');
        assert.equal(before.tracks[0].signalChain, 'QC', label + ': starting chain');
        const offRequest = await startCapture(label + ' off-intent');
        await wait(300);
        if (kind === 'gui') {
            await waitSelector('#native-compressor-enabled', label + ': compressor enable');
            await click('#native-compressor-enabled');
        } else {
            const off = cliOutcome('comp', '1', 'off');
            assert.equal(off.ok, true, label + ': CLI disables C ' + JSON.stringify(off));
        }
        await until(s => s.tracks[0].compressor.enabled === false, label + ': compressor disabled');
        await wait(700);
        const offState = await snapshot();
        const offReceipt = offState.tracks[0].compressorTransitions?.[0];
        assert(offReceipt && offReceipt.direction === -1 && offReceipt.completed && offReceipt.active === false,
            label + ': initial disable completed its bounded tail');
        const intentBefore = offState.tracks[0].compressor;
        // Repeated off intent while already disabled: CLI explicit off and, on both
        // routes, a real parameter edit through the same setter a CC uses.
        if (kind === 'cli') {
            const repeat = cliOutcome('comp', '1', 'off');
            assert.equal(repeat.ok, true, label + ': repeated CLI off accepted ' + JSON.stringify(repeat));
        }
        if (kind === 'gui') {
            await waitSelector('#compressorThreshold', label + ': compressor threshold slider');
            await click('#compressorThreshold');
        } else {
            const edit = cliOutcome('comp', '1', 'set', '--values', '{"threshold":-26}');
            assert.equal(edit.ok, true, label + ': disabled CLI threshold edit ' + JSON.stringify(edit));
        }
        const editState = await until(s => s.tracks[0].compressor.values.threshold !== intentBefore.values.threshold,
            label + ': disabled edit reached stored intent', 15000);
        assert.equal(editState.tracks[0].compressor.enabled, false, label + ': disabled edit cannot enable C');
        await wait(600);
        const offCapture = await stopCapture(label + ' off-intent', offRequest);
        const settledState = await snapshot();
        const settledReceipt = settledState.tracks[0].compressorTransitions?.[0];
        assert.equal(settledReceipt.request, offReceipt.request, label + ': disabled intent keeps the disable receipt identity');
        assert.equal(settledReceipt.completed, true, label + ': disabled intent does not fabricate a transition');
        assert.equal(settledReceipt.active, false, label + ': disabled intent reports no active transition');
        assert.equal(settledReceipt.remaining, 0, label + ': disabled intent reports no remaining tail');
        const tailEnd = Math.max(0, settledReceipt.endFrame - offCapture.meta.startFrame);
        const frames = offCapture.left.length;
        assert(frames > tailEnd + 4800, label + ': disabled intent capture covers the settled tail');
        const settleStart = Math.min(frames, tailEnd + 240);
        let intentRms = 0;
        for (let n = settleStart; n < frames; ++n) intentRms += offCapture.left[n] * offCapture.left[n] + offCapture.right[n] * offCapture.right[n];
        intentRms = Math.sqrt(intentRms / (2 * Math.max(1, frames - settleStart)));
        assert(Math.abs(intentRms - dryRms) <= 0.25 * Math.max(dryRms, 1e-9),
            label + ': disabled off/edit stays at the dry level ' + intentRms + ' vs ' + dryRms);
        assert(tailEnd > 480, label + ': disabled-intent capture contains the pre-disable program');
        // Same route order as the public absent-C failure: omit C, repeat off.
        const absentRequest = await startCapture(label + ' absent-c');
        await wait(200);
        if (kind === 'gui') {
            await enter(field, 'Q');
        } else {
            const removed = cliOutcome('chain', '1', 'set', 'Q');
            assert.equal(removed.ok, true, label + ': CLI omits C ' + JSON.stringify(removed));
        }
        await chainIs('Q', label + ': C omitted');
        await wait(400);
        if (kind === 'cli') {
            const repeat = cliOutcome('comp', '1', 'off');
            assert.equal(repeat.ok, true, label + ': repeated CLI off with C absent ' + JSON.stringify(repeat));
        } else {
            await click('#compressorThreshold');
        }
        await wait(700);
        const absentState = await snapshot();
        const absentReceipt = absentState.tracks[0].compressorTransitions?.[0];
        assert.equal(absentState.tracks[0].compressor.enabled, false, label + ': absent-C route stays disabled');
        assert.equal(absentReceipt.active, false, label + ': disabled omitted C must not strand a transition');
        assert.equal(absentReceipt.remaining, 0, label + ': disabled omitted C reports no remaining tail');
        assert.equal(absentReceipt.request, settledReceipt.request, label + ': absent-C repeated off keeps its real owner receipt');
        if (kind === 'gui') {
            await enter(field, 'QC');
        } else {
            const restored = cliOutcome('chain', '1', 'set', 'QC');
            assert.equal(restored.ok, true, label + ': CLI reinserts C ' + JSON.stringify(restored));
        }
        await chainIs('QC', label + ': C reinserted while disabled');
        await wait(700);
        const reinsert = await snapshot();
        assert.equal(reinsert.tracks[0].compressor.enabled, false, label + ': reinsert while disabled stays disabled');
        const reinsertReceipt = reinsert.tracks[0].compressorTransitions?.[0];
        assert.equal(reinsertReceipt.active, false, label + ': reinsert while disabled invents no transition');
        assert.equal(reinsertReceipt.remaining, 0, label + ': reinsert while disabled reports no tail');
        const absentCapture = await stopCapture(label + ' absent-c', absentRequest);
        const absentFrames = absentCapture.left.length;
        const absentStart = Math.max(0, absentFrames - 4800);
        let absentRms = 0;
        for (let n = absentStart; n < absentFrames; ++n) absentRms += absentCapture.left[n] * absentCapture.left[n] + absentCapture.right[n] * absentCapture.right[n];
        absentRms = Math.sqrt(absentRms / (2 * Math.max(1, absentFrames - absentStart)));
        assert(Math.abs(absentRms - dryRms) <= 0.25 * Math.max(dryRms, 1e-9),
            label + ': absent-C/reinsert stays at the dry level ' + absentRms + ' vs ' + dryRms);
        const name = `d2b511-disabled-${block}-${kind}`;
        writeWav(path.join(repo, 'build', name + '-off.wav'), offCapture);
        writeWav(path.join(repo, 'build', name + '-absent.wav'), absentCapture);
        fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify({
            block, route: kind, identity, dryRms,
            disableReceipt: offReceipt, settledReceipt, absentReceipt, reinsertReceipt,
            intentBefore: intentBefore.values.threshold, intentAfter: settledState.tracks[0].compressor.values.threshold,
            finalValues: reinsert.tracks[0].compressor.values, intentRms, absentRms,
            offCaptureSerial: offRequest.serial, absentCaptureSerial: absentRequest.serial,
            generatedAt: new Date().toISOString(), listening: 'not performed'
        }, null, 2));
        stage(`${label} evidence build/${name}-{off,absent}.wav`);
        // Restore the settled enabled QC state for the next route.
        if (kind === 'gui') {
            await waitSelector('#native-compressor-enabled', label + ': compressor restore');
            await click('#native-compressor-enabled');
        } else {
            const on = cliOutcome('comp', '1', 'on');
            assert.equal(on.ok, true, label + ': CLI restores C ' + JSON.stringify(on));
        }
        await until(s => s.tracks[0].compressor.enabled === true, label + ': compressor restored');
        await wait(800);
        return { intentRms, absentRms, intentBefore: intentBefore.values.threshold, intentAfter: settledState.tracks[0].compressor.values.threshold };
    };
    const guiMetrics = await route('gui', 'GUI live C removal/reinsertion');
    const cliMetrics = await route('cli', 'CLI live C removal/reinsertion');
    const guiCancel = await routeCancel('gui', 'GUI live C disable cancellation', cliMetrics.dryRms);
    const guiManual = await routeManual('gui', 'GUI live C manual toggle', cliMetrics.dryRms);
    const cliManual = await routeManual('cli', 'CLI live C manual toggle', cliMetrics.dryRms);
    const guiIntent = await routeDisabledIntent('gui', 'GUI disabled C intent', cliMetrics.dryRms);
    const cliIntent = await routeDisabledIntent('cli', 'CLI disabled C intent', cliMetrics.dryRms);
    const witness = await snapshot();
    assert.equal(witness.tracks[0].state, 'playing', 'source still playing after both routes');
    assert.equal(witness.tracks[0].compressor.enabled, true, 'compressor restored after cancellations');
    assert.equal(witness.tracks[0].signalChain, 'QC', 'chain restored after cancellations');
    assert.deepEqual(pageErrors, [], 'no page exceptions');
    console.log(`PASS connected compressor chain provenance ${block}: audio-owned GUI removal/insertion steps ` +
        `${guiMetrics.removal.metrics.maxStep}/${guiMetrics.insertion.metrics.maxStep}, ` +
        `CLI ${cliMetrics.removal.metrics.maxStep}/${cliMetrics.insertion.metrics.maxStep}, ` +
        `mute runs ${guiMetrics.removal.metrics.maxMuteRun}/${guiMetrics.insertion.metrics.maxMuteRun}/` +
        `${cliMetrics.removal.metrics.maxMuteRun}/${cliMetrics.insertion.metrics.maxMuteRun}, ` +
        `interrupted-removal ends ${guiMetrics.removal.metrics.cancelled}/${cliMetrics.removal.metrics.cancelled}, ` +
        `reversal durations ${guiMetrics.insertion.metrics.total}/${cliMetrics.insertion.metrics.total} of ` +
        `${guiMetrics.insertion.metrics.nominalTotal}, ` +
        `manual disable steps ${guiManual.off.metrics.maxStep.toFixed(5)}/${cliManual.off.metrics.maxStep.toFixed(5)}, ` +
        `manual enable steps ${guiManual.on.metrics.maxStep.toFixed(5)}/${cliManual.on.metrics.maxStep.toFixed(5)}, ` +
        `manual disable dry levels ${guiManual.off.metrics.after.toFixed(5)}/${cliManual.off.metrics.after.toFixed(5)}, ` +
        `disabled-intent dry levels ${guiIntent.intentRms.toFixed(5)}/${cliIntent.intentRms.toFixed(5)} and ` +
        `absent-C levels ${guiIntent.absentRms.toFixed(5)}/${cliIntent.absentRms.toFixed(5)} vs dry ${cliMetrics.dryRms.toFixed(5)}, ` +
        `disabled thresholds ${guiIntent.intentAfter}/${cliIntent.intentAfter} vs ${guiIntent.intentBefore}/${cliIntent.intentBefore}, ` +
        `envelope floors ${guiMetrics.insertion.metrics.minWindow.toFixed(5)}/${cliMetrics.insertion.metrics.minWindow.toFixed(5)}, ` +
        `clip ${identity.length}/${identity.waveformId} unchanged, negative controls rejected. Listening not performed.`);
    socket.close();
})().catch(error => { console.error(error); socket?.close(); process.exitCode = 1; });
