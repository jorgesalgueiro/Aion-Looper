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
        await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing '+${JSON.stringify(selector)});e.scrollIntoView({block:'center',behavior:'instant'});})()`);
        await wait(120);
        return evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)}),r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,disabled:!!e.disabled,hit:e.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))};})()`);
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
        return { serial: captureSerial, generation: owner.generation, startFrame: started[0] };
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
    const analyze = (label, capture, markers) => {
        const start = Math.min(480, capture.left.length);
        const settledStart = Math.max(start, capture.left.length - 24000);
        let finite = true, peak = 0, maxDelta = 0, maxDeltaAt = -1, settledMaxDelta = 0, run = 0, maxMuteRun = 0;
        for (let n = 0; n < capture.left.length; ++n) {
            const left = capture.left[n], right = capture.right[n];
            if (!Number.isFinite(left) || !Number.isFinite(right)) finite = false;
            peak = Math.max(peak, Math.abs(left), Math.abs(right));
            if (n >= start) {
                run = Math.min(Math.abs(left), Math.abs(right)) < muteFloor ? run + 1 : 0;
                maxMuteRun = Math.max(maxMuteRun, run);
            }
            if (n > 0 && n >= start) {
                const delta = Math.max(Math.abs(left - capture.left[n - 1]), Math.abs(right - capture.right[n - 1]));
                if (delta > maxDelta) { maxDelta = delta; maxDeltaAt = n; }
                if (n >= settledStart) settledMaxDelta = Math.max(settledMaxDelta, delta);
            }
        }
        // The changed route is the reinsertion. Its window starts after the
        // confirmed removal so the separate removal/edit transient is measured
        // rather than silently folded into the acceptance value.
        const removal = markers.find(marker => /removed/.test(marker.text));
        assert(removal && removal.local > 0 && removal.local < capture.left.length, label + ': removal marker inside capture');
        const reinsertStart = removal.local + 480;
        let reinsertMaxDelta = 0, reinsertMuteRun = 0, reinsertRun = 0;
        for (let n = Math.max(start, reinsertStart); n < capture.left.length; ++n) {
            const left = capture.left[n], right = capture.right[n];
            reinsertRun = Math.min(Math.abs(left), Math.abs(right)) < muteFloor ? reinsertRun + 1 : 0;
            reinsertMuteRun = Math.max(reinsertMuteRun, reinsertRun);
            if (n > reinsertStart) reinsertMaxDelta = Math.max(reinsertMaxDelta, Math.abs(left - capture.left[n - 1]), Math.abs(right - capture.right[n - 1]));
        }
        const metrics = { label, frames: capture.left.length, startFrame: capture.meta.startFrame, finite, peak,
            maxMuteRun, maxDelta, maxDeltaAt, maxDeltaSeconds: maxDeltaAt / sampleRate, settledMaxDelta,
            removalLocal: removal.local, reinsertStart, reinsertMaxDelta, reinsertMuteRun, start };
        stage(`${label} metrics ${JSON.stringify(metrics)}`);
        assert(finite, label + ': finite stereo PCM');
        assert(peak > 0.01, label + ': nonzero rendered output');
        assert(maxMuteRun <= maxMuteRunFrames, label + ': lookahead silence gap ' + maxMuteRun + ' > ' + maxMuteRunFrames);
        assert(reinsertMuteRun <= maxMuteRunFrames, label + ': reinsertion silence gap ' + reinsertMuteRun);
        // The reinsertion must stay at the program's settled discontinuity scale.
        assert(reinsertMaxDelta <= Math.max(0.25, settledMaxDelta * 8), label + ': reinsertion step ' + reinsertMaxDelta);
        // The removal of a fixed-latency stage is a separate graph edit; retain its
        // measured transient and only reject a gross full-scale discontinuity.
        assert(maxDelta <= 0.75, label + ': gross step ' + maxDelta);
        return metrics;
    };
    const chainIs = async (order, label) => until(s => s.tracks[0].signalChain === order, label);

    const route = async (kind, label) => {
        const before = await snapshot();
        assert.equal(before.tracks[0].state, 'playing', label + ': source playing before edit');
        assert.equal(before.tracks[0].compressor.enabled, true, label + ': compressor enabled before edit');
        assert.equal(before.tracks[0].signalChain, 'QC', label + ': starting chain');
        const request = await startCapture(label);
        await wait(250);
        const markers = [];
        const mark = async text => { const s = await snapshot(); markers.push({ text, local: s.frame - request.startFrame, request: s.lastRequestId }); };
        await mark('before removal');
        if (kind === 'gui') {
            await enter(field, 'Q');
            await chainIs('Q', label + ': GUI removes C');
            await mark('GUI C removed');
            assert.equal((await snapshot()).tracks[0].compressor.enabled, true, label + ': C remains enabled while omitted');
            await wait(300);
            await enter(field, 'QC');
            await chainIs('QC', label + ': GUI reinserts C');
            await mark('GUI C reinserted');
        } else {
            const removed = cliOutcome('chain', '1', 'set', 'Q');
            assert.equal(removed.ok, true, label + ': CLI removes C ' + JSON.stringify(removed));
            await chainIs('Q', label + ': CLI chain Q');
            await mark('CLI C removed');
            await wait(300);
            const restored = cliOutcome('chain', '1', 'set', 'QC');
            assert.equal(restored.ok, true, label + ': CLI reinserts C ' + JSON.stringify(restored));
            await chainIs('QC', label + ': CLI chain QC');
            await mark('CLI C reinserted');
        }
        await wait(600);
        const capture = await stopCapture(label, request);
        const after = await snapshot();
        assert.equal(after.tracks[0].state, 'playing', label + ': still playing after edit');
        assert.equal(after.tracks[0].signalChain, 'QC', label + ': final chain');
        assert.equal(after.tracks[0].compressor.enabled, true, label + ': compressor still enabled');
        assert.equal(after.tracks[0].length, identity.length, label + ': clip length unchanged');
        assert.equal(after.tracks[0].waveformId, identity.waveformId, label + ': clip identity unchanged');
        assert.equal(after.tracks[0].undoCount, identity.undoCount, label + ': history unchanged');
        const metrics = analyze(label, capture, markers);metrics.markers = markers;
        const name = `d2b53-chain-${block}-${kind}`;
        writeWav(path.join(repo, 'build', name + '.wav'), capture);
        fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify({
            block, route: kind, fromChain: 'QC', removed: 'Q', restored: 'QC', identity,
            captureSerial: request.serial, captureStartFrame: capture.meta.startFrame, markers,
            generatedAt: new Date().toISOString(), listening: 'not performed', metrics
        }, null, 2));
        stage(`${label} evidence build/${name}.wav`);
        return metrics;
    };
    const guiMetrics = await route('gui', 'GUI live C removal/reinsertion');
    const cliMetrics = await route('cli', 'CLI live C removal/reinsertion');
    const witness = await snapshot();
    assert.equal(witness.tracks[0].state, 'playing', 'source still playing after both routes');
    assert.deepEqual(pageErrors, [], 'no page exceptions');
    console.log(`PASS connected compressor chain provenance ${block}: GUI muteRun ${guiMetrics.maxMuteRun}/${guiMetrics.maxDelta}, ` +
        `CLI muteRun ${cliMetrics.maxMuteRun}/${cliMetrics.maxDelta}, peaks ${guiMetrics.peak}/${cliMetrics.peak}, ` +
        `clip ${identity.length}/${identity.waveformId} unchanged. Listening not performed.`);
    socket.close();
})().catch(error => { console.error(error); socket?.close(); process.exitCode = 1; });
