// SPDX-License-Identifier: AGPL-3.0-only
// D2.7: D2.6's exact immutable float clips, fixed post-mixer gain, integer
// sync-off playback alignment and both rendered output channels, extended to
// audible editor-reload, same-identity replacement and refusal/cancel rollback.
// No wet amplitude or phase fit is ever used.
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
const f32 = Math.fround;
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
        const measure = () => evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing '+${JSON.stringify(selector)});
            const r=e.getBoundingClientRect(),x=r.x+r.width/2,y=r.y+r.height/2,hit=document.elementFromPoint(x,y);
            return {x,y,left:r.x,top:r.y,width:r.width,height:r.height,disabled:!!e.disabled,
                hit:!!hit&&(hit===e||e.contains(hit)||hit.control===e||hit.htmlFor===e.id),
                value:e.value,checked:!!e.checked};})()`);
        // A sticky module/panel header can cover a centered control. Retry with a
        // bounded scroll of the nearest vertical scroll container before failing.
        let measured;
        for (let attempt = 0; attempt < 10; ++attempt) {
            await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});
                e.scrollIntoView({block:'center',inline:'center',behavior:'instant'});
                if(${attempt}===0)return;
                let p=e.parentElement;
                while(p){const s=getComputedStyle(p);
                    if(/(auto|scroll)/.test(s.overflowY)&&p.scrollHeight>p.clientHeight){
                        p.scrollTop += ${attempt % 2 ? 90 : -90};break;}
                    p=p.parentElement;}})()`);
            await wait(90);
            measured = await measure();
            if (measured.disabled || measured.hit) return measured;
        }
        return measured;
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
    const seedDecision = async file => {
        const previous = (await snapshot()).afxImportSerial;
        const ack = path.join(runDir, 'afx-decision-ack');
        fs.rmSync(ack, { force: true });
        fs.writeFileSync(path.join(runDir, 'afx-decision-command.json'), JSON.stringify({ path: file }), 'utf8');
        let acknowledged;
        for (let n = 0; n < 300 && acknowledged === undefined; ++n) {
            try { acknowledged = fs.readFileSync(ack, 'utf8').trim(); } catch {}
            if (acknowledged === undefined) await wait(20);
        }
        assert.equal(acknowledged, '1', 'this picker selection was admitted by the owned host');
        return untilSnapshot(s => s.afxImportSerial > previous && s.afxImportStage !== 'choosing',
            'this picker selection has its own native import outcome', 15000);
    };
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
    // Sync-off playback advances by exactly one sample. Only locate the clip
    // offset; never estimate gain or phase from the effected output. The fixed
    // centre loop pan is cos(pi/4), stored as float by the production mixer.
    const outputScale = f32(Math.SQRT1_2);
    const alignShape = (label, data, clip, shapeAt, frameLimit) => {
        const prefix = Math.min(frameLimit, data.meta.frames, 4096);
        assert(prefix >= 128, label + ': enough source samples for alignment');
        let best = null, bestScore = Infinity;
        for (let o = 0; o + data.meta.frames + 1 < clip.length; ++o) {
            let maximum = 0;
            for (let n = 0; n < 128; ++n) {
                const expected = f32(outputScale * shapeAt(o + n, 0));
                maximum = Math.max(maximum, Math.abs(data.samples[n * 2] - expected),
                    Math.abs(data.samples[n * 2 + 1] - expected));
                if (maximum > 1e-6) break;
            }
            if (maximum < bestScore) { bestScore = maximum; best = { o, fraction: 0, scale: outputScale }; }
            if (maximum <= 1e-7) break;
        }
        assert(best && bestScore <= 1e-6, label + ': fixed-gain integer source alignment: ' + bestScore);
        let maximum = 0;
        for (let n = 0; n < prefix; ++n) {
            const expected = f32(outputScale * shapeAt(best.o + n, 0));
            maximum = Math.max(maximum, Math.abs(data.samples[n * 2] - expected), Math.abs(data.samples[n * 2 + 1] - expected));
        }
        assert(maximum <= 1e-6, label + ': fixed-gain stereo source prefix: ' + maximum);
        stage(label + ' source offset=' + best.o + ' fixed scale=' + outputScale + ' max=' + maximum);
        return best;
    };
    const fitPlayback = (label, data, clip, frameLimit) =>
        alignShape(label, data, clip, (index, fraction) => clipLerpFloat(clip, index, fraction), frameLimit);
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
            maximum = Math.max(maximum, Math.abs(actual - expected), Math.abs(data.samples[n * 2 + 1] - expected));
            changed = Math.max(changed, Math.abs(actual - dryExpected));
        }
        assert.equal(next, edits.length, label + ': every exact receipt frame was reached');
        assert(changed > 0.001, label + ': the imported effect is audible');
        assert(maximum <= 1e-6, `${label} connected imported-effect PCM must match the exact float-clip kernel contract at 1e-6: ${maximum}`);
        stage(label + ' gain oracle max=' + maximum + ' edits=' + edits.length + ' frames=' + data.meta.frames);
        return { maximum, edits: edits.length, frames: data.meta.frames, scale: fit.scale };
    };
    // D2.7: exact steady/clip-kernel oracle at a known committed per-track
    // state. The fixed centre-pan/master scale is never fitted from wet output;
    // only the integer source offset is located, exactly as in D2.6.
    const wetShape = (clip, index, fraction, state) => {
        const source = clipSource(clip, index, fraction);
        if (!state.enabled) return f32(0.5 * f32(source.left + source.right));
        const gain = f32(state.gainCurrent !== undefined ? state.gainCurrent : state.gain);
        const pan = f32(state.panCurrent !== undefined ? state.panCurrent : state.pan);
        const balL = pan <= 0 ? 1 : f32(1 - pan);
        const balR = pan >= 0 ? 1 : f32(1 + pan);
        return f32(0.5 * f32(f32(f32(source.left * gain) * balL) + f32(f32(source.right * gain) * balR)));
    };
    const steadyWet = (label, data, clip, state, rejects = []) => {
        const shape = (index, fraction) => wetShape(clip, index, fraction, state);
        const fit = alignShape(label, data, clip, shape, Math.min(data.meta.frames, 4096));
        let maximum = 0, peak = 0;
        for (let n = 0; n < data.meta.frames; ++n) {
            const index = fit.o + n;
            assert(index + 1 < clip.length, label + ': capture stays inside one clip pass');
            const expected = fit.scale * shape(index, fit.fraction);
            maximum = Math.max(maximum, Math.abs(data.samples[n * 2] - expected),
                Math.abs(data.samples[n * 2 + 1] - expected));
            peak = Math.max(peak, Math.abs(data.samples[n * 2]), Math.abs(data.samples[n * 2 + 1]));
        }
        assert(maximum <= 1e-6, `${label} rendered PCM must match the exact float-clip kernel contract at 1e-6: ${maximum}`);
        for (const [name, rejectShape] of rejects) {
            let difference = 0;
            for (let n = 0; n < data.meta.frames; ++n) {
                const index = fit.o + n;
                const expected = fit.scale * rejectShape(index, fit.fraction);
                difference = Math.max(difference, Math.abs(data.samples[n * 2] - expected),
                    Math.abs(data.samples[n * 2 + 1] - expected));
            }
            assert(difference > 0.001, label + ' rejects ' + name + ' at the fixed scale: ' + difference);
        }
        stage(`${label} steady max=${maximum} peak=${peak} offset=${fit.o} gain=${state.gain} pan=${state.pan} enabled=${state.enabled}`);
        return { maximum, fit, frames: data.meta.frames, peak };
    };
    // D2.7: a rendered window that spans scheduled generated-control receipts.
    // The kernel starts from the committed state and every oracle step follows
    // the same 20 ms ramp contract as the production StereoGainKernel.
    const wetEditsOracle = (label, data, clip, edits, initial, staleInitial = null) => {
        const firstEdit = edits.length ? edits[0].frame - data.meta.startFrame : data.meta.frames;
        assert(firstEdit > 0, label + ': the first edit is inside the capture');
        const fit = alignShape(label, data, clip,
            (index, fraction) => wetShape(clip, index, fraction, initial), Math.min(firstEdit, 4096));
        const state = kernelState(initial.enabled, initial.gain, initial.pan);
        let next = 0, maximum = 0, changed = 0;
        for (let n = 0; n < data.meta.frames; ++n) {
            const frame = data.meta.startFrame + n;
            while (next < edits.length && edits[next].frame === frame) applyReceiptEdit(state, edits[next++], frame);
            advanceKernel(state);
            const index = fit.o + n;
            assert(index + 1 < clip.length, label + ': capture stays inside one clip pass');
            const expected = fit.scale * wetShape(clip, index, fit.fraction, state);
            const dry = fit.scale * wetShape(clip, index, fit.fraction, { enabled: false, gain: 0, pan: 0 });
            const actual = data.samples[n * 2];
            maximum = Math.max(maximum, Math.abs(actual - expected), Math.abs(data.samples[n * 2 + 1] - expected));
            changed = Math.max(changed, Math.abs(actual - dry));
        }
        assert.equal(next, edits.length, label + ': every exact receipt frame was reached');
        assert(changed > 0.001, label + ': the replacement effect is audible');
        assert(maximum <= 1e-6, `${label} replacement-kernel PCM must match its declared values at 1e-6: ${maximum}`);
        let staleDifference = 0;
        if (staleInitial) {
            const stale = kernelState(staleInitial.enabled, staleInitial.gain, staleInitial.pan);
            let applied = 0;
            for (let n = 0; n < data.meta.frames; ++n) {
                const frame = data.meta.startFrame + n;
                while (applied < edits.length && edits[applied].frame === frame) applyReceiptEdit(stale, edits[applied++], frame);
                advanceKernel(stale);
                const expected = fit.scale * wetShape(clip, fit.o + n, fit.fraction, stale);
                // Reject the stale model during the new edit ramp itself;
                // its already-wrong pre-edit prefix is insufficient evidence.
                if (frame >= edits[0].frame && frame < edits[0].frame + rampLength)
                    staleDifference = Math.max(staleDifference, Math.abs(data.samples[n * 2] - expected),
                        Math.abs(data.samples[n * 2 + 1] - expected));
            }
            assert.equal(applied, edits.length, label + ': stale model consumed every edit');
            assert(staleDifference > 0.001, label + " rejects the replaced instance's old state/ramp: " + staleDifference);
        }
        stage(`${label} replacement kernel max=${maximum} stale=${staleDifference} edits=${edits.length} frames=${data.meta.frames}`);
        return { maximum, staleDifference, edits: edits.length, frames: data.meta.frames };
    };
    // Independent TPT state-variable low-pass oracle for the second compiled
    // backend. `g = tan(pi*fc/rate)` and `k = 1/Q` are cached at each target and
    // linearly ramped exactly like the repaired production kernel; the
    // integrator state remains meaningful across live edits, so this model is
    // also the dynamic-edit reference (the pre-repair RBJ coefficient ramp is
    // retained only in the native historical diagnostic).
    const lpState = (cutoff, resonance) => {
        const maximum = Math.min(20000, 0.45 * sampleRate);
        const minimum = Math.min(20, maximum);
        const fc = Math.min(maximum, Math.max(minimum, cutoff));
        const q = Math.min(10, Math.max(0.5, resonance));
        return { g: Math.tan(Math.PI * fc / sampleRate), k: 1 / q };
    };
    const lpRender = (clip, initial, edits, total) => {
        let current = lpState(f32(initial.cutoff), f32(initial.resonance));
        let target = { ...current }, gStep = 0, kStep = 0, remaining = 0;
        const z = [[0, 0], [0, 0]];
        const out = new Float32Array(total);
        let next = 0;
        const setTargets = (cutoff, resonance) => {
            const nextTarget = lpState(f32(cutoff), f32(resonance));
            if (nextTarget.g === target.g && nextTarget.k === target.k) return;
            target = nextTarget;
            remaining = rampLength;
            gStep = (target.g - current.g) / rampLength;
            kStep = (target.k - current.k) / rampLength;
        };
        for (let index = 0; index < total; ++index) {
            while (next < edits.length && edits[next].index === index) {
                setTargets(edits[next].cutoff, edits[next].resonance);
                ++next;
            }
            if (remaining) {
                current = { g: current.g + gStep, k: current.k + kStep };
                if (--remaining === 0) current = { ...target };
            }
            const a1 = 1 / (1 + current.g * (current.g + current.k));
            const a2 = current.g * a1;
            const a3 = current.g * a2;
            let mono = 0;
            for (let channel = 0; channel < 2; ++channel) {
                const input = channel ? clip.right[index] : clip.left[index];
                const state = z[channel];
                const v3 = input - state[1];
                const v1 = a1 * state[0] + a2 * v3;
                const v2 = state[1] + a2 * state[0] + a3 * v3;
                state[0] = 2 * v1 - state[0];
                state[1] = 2 * v2 - state[1];
                if (Math.abs(state[0]) < 1e-30) state[0] = 0;
                if (Math.abs(state[1]) < 1e-30) state[1] = 0;
                mono += f32(v2);
            }
            out[index] = f32(0.5 * mono);
        }
        assert.equal(next, edits.length, 'low-pass oracle consumed every exact edit');
        return out;
    };
    const lowpassShape = (clip, index) => {
        // Steady-state shape used only for the negative control: the compared
        // samples come from the stateful oracle above.
        const source = clipSource(clip, index, 0);
        return f32(0.5 * f32(source.left + source.right));
    };
    const lpFit = (label, data, clip, initial) => {
        const rendered = lpRender(clip, initial, [], clip.length);
        const frames = data.meta.frames;
        let best = null, bestScore = Infinity;
        for (let o = 0; o + frames + 1 < clip.length; ++o) {
            let maximum = 0;
            for (let n = 0; n < 64; ++n) {
                const expected = f32(outputScale * rendered[o + n]);
                maximum = Math.max(maximum, Math.abs(data.samples[n * 2] - expected),
                    Math.abs(data.samples[n * 2 + 1] - expected));
                if (maximum > 1e-5) break;
            }
            if (maximum < bestScore) { bestScore = maximum; best = o; }
            if (maximum <= 1e-7) break;
        }
        assert(best !== null && bestScore <= 1e-6, label + ': low-pass source alignment: ' + bestScore);
        let maximum = 0, dry = 0;
        for (let n = 0; n < frames; ++n) {
            const expected = f32(outputScale * rendered[best + n]);
            maximum = Math.max(maximum, Math.abs(data.samples[n * 2] - expected),
                Math.abs(data.samples[n * 2 + 1] - expected));
            const dryExpected = f32(outputScale * lowpassShape(clip, best + n));
            dry = Math.max(dry, Math.abs(data.samples[n * 2] - dryExpected));
        }
        assert(maximum <= 1e-6, `${label} low-pass PCM must match the independent filter oracle at 1e-6: ${maximum}`);
        assert(dry > 0.001, label + ' rejects the dry/bypassed path at the fixed scale: ' + dry);
        stage(label + ' low-pass oracle max=' + maximum + ' dry=' + dry + ' offset=' + best);
        return { offset: best, rendered, maximum };
    };
    const lpFitWindow = (label, data, clip, initial) => {
        const rendered = lpRender(clip, initial, [], clip.length);
        const frames = data.meta.frames;
        let best = null, bestScore = Infinity;
        for (let o = 0; o + frames + 1 < clip.length; ++o) {
            let maximum = 0;
            for (let n = 0; n < 64; ++n) {
                const expected = f32(outputScale * rendered[o + n]);
                maximum = Math.max(maximum, Math.abs(data.samples[n * 2] - expected),
                    Math.abs(data.samples[n * 2 + 1] - expected));
                if (maximum > 1e-5) break;
            }
            if (maximum < bestScore) { bestScore = maximum; best = o; }
            if (maximum <= 1e-7) break;
        }
        assert(best !== null && bestScore <= 1e-6, label + ': low-pass source alignment: ' + bestScore);
        let maximum = 0;
        for (let n = 0; n < frames; ++n) {
            const expected = f32(outputScale * rendered[best + n]);
            maximum = Math.max(maximum, Math.abs(data.samples[n * 2] - expected),
                Math.abs(data.samples[n * 2 + 1] - expected));
        }
        assert(maximum <= 1e-6, label + ' complete low-pass window matches the independent SVF oracle: ' + maximum);
        stage(label + ' low-pass offset=' + best + ' full-window max=' + maximum + ' frames=' + frames);
        return { offset: best, rendered };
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
    const fitShape = alignShape;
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
        let maximum = 0, bypassError = 0;
        for (let n = 0; n < data.meta.frames; ++n) {
            const index = fit.o + n;
            assert(index + 1 < clip0.length, label + ': capture stays inside one clip pass');
            const dry = f32(fit.scale * f32(f32(clip0.left[index] * g) + f32(clip0.right[index] * g)) * 0.5);
            bypassError = Math.max(bypassError, Math.abs(data.samples[n * 2] - dry));
            maximum = Math.max(maximum, Math.abs(data.samples[n * 2] - fit.scale * shape(index, fit.fraction)),
                Math.abs(data.samples[n * 2 + 1] - fit.scale * shape(index, fit.fraction)));
        }
        assert(maximum <= 1e-6, `${label} pan PCM must match the exact float-clip kernel contract at 1e-6: ${maximum}`);
        assert(bypassError > 0.001, label + ' rejects a broken/bypassed pan at the same fixed scale: ' + bypassError);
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
        otherMaximum = Math.max(otherMaximum, Math.abs(actual - expected), Math.abs(otherData.samples[n * 2 + 1] - expected));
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
    // 9. Clearing an unrelated loop keeps the registry, the routed letter and
    //    loop 1's exact committed clip/history.
    assert(cli('loop', 'clear', '2').ok, 'clear loop 2 through the production CLI');
    await untilSnapshot(s => s.tracks[1].state === 'empty' && s.tracks[1].length === 0, 'loop 2 cleared');
    const afterClear = await snapshot();
    assert.equal(afterClear.afxCount, countBefore, 'clearing an unrelated loop keeps the registry');
    assert(afterClear.afx.find(e => e.id === 'ConnectedGain').tracks[0].enabled, 'the enabled track keeps its effect after DEL');
    unchangedIdentity(afterClear, [0]);
    const sameClipPcm = (a, b, label) => {
        assert.equal(b.waveformId, a.waveformId, label + ': committed identity');
        assert.equal(b.length, a.length, label + ': committed length');
        const bytes = value => Buffer.from(value.buffer, value.byteOffset, value.byteLength);
        assert(Buffer.compare(bytes(a.left), bytes(b.left)) === 0 && Buffer.compare(bytes(a.right), bytes(b.right)) === 0,
            label + ': committed float PCM is unchanged');
    };

    // 10. A clear, settled, nondefault enabled gain/pan set through the real
    //     generated controls, then the exact wet reference rendering.
    await click('#native-stop-all');
    await untilSnapshot(s => s.tracks[0].state === 'stopped', 'stop for the reference wet playback');
    const beforeReference = await snapshot();
    assert(fx(beforeReference).tracks[0].enabled, 'the reference effect is enabled before the reference set');
    const referenceGain = await dragRange('#native-afx-gain', 0.78);
    assert(Math.abs(referenceGain - 0.75) > 0.05, 'the reference gain is a clear nondefault value: ' + referenceGain);
    await waitReceiptAfter(beforeReference.afxLastValueRequest, 'reference gain receipt');
    const afterReferenceGain = await untilSnapshot(s => !s.afxPendingValue &&
        Math.abs(fx(s).tracks[0].values.gain - referenceGain) < 1e-6, 'reference gain settled', 15000);
    const referencePan = await dragRange('#native-afx-pan', 0.72);
    assert(referencePan > 0.1, 'the reference pan is a clear nondefault positive value: ' + referencePan);
    await waitReceiptAfter(afterReferenceGain.afxLastValueRequest, 'reference pan receipt');
    const referenceState = await untilSnapshot(s => !s.afxPendingValue &&
        Math.abs(fx(s).tracks[0].values.pan - referencePan) < 1e-6 &&
        Math.abs(fx(s).tracks[0].values.gain - referenceGain) < 1e-6 &&
        fx(s).tracks[0].enabled, 'reference gain/pan settled', 15000);
    assert.equal(fx(referenceState).tracks[0].enabled, true, 'the reference effect is enabled');
    assert.equal(fx(referenceState).letter, letter, 'the reference effect keeps its routed letter');
    const referenceClipId = referenceState.tracks[0].waveformId;
    const referenceGeneration = referenceState.generation;
    stage('reference state gain=' + referenceGain + ' pan=' + referencePan);
    await click('#loop-action-0');
    await untilSnapshot(s => s.tracks[0].state === 'playing' && s.outputPeak > 0.00005, 'reference wet playback', 20000);
    await wait(350);
    await startCapture('R');
    await wait(500);
    const dataR = await stopCapture('R');
    const referenceWet = steadyWet('R', dataR, clip0,
        { enabled: true, gain: f32(referenceGain), pan: f32(referencePan) },
        [['dry bypass', (index, fraction) => wetShape(clip0, index, fraction, { enabled: false, gain: 0, pan: 0 })]]);
    assert(referenceWet.peak > 0.01, 'the reference wet rendering is nonzero');
    let d27Frames = dataR.meta.frames;

    // 11. Reload the real editor while that wet playback continues. The native
    //     registry, route, committed values and exact clip must survive, the
    //     regenerated panel must show them, and fresh output must still be the
    //     same exact wet kernel. This is an editor reload, not host state
    //     serialization and not a physical OS-picker interaction.
    await call('Page.reload');
    await wait(500);
    for (let n = 0; n < 150; ++n) {
        if (await evaluate(`typeof window.AionNative?.request==='function' && !!document.getElementById('native-afx-import')`)) break;
        await wait(100);
    }
    const reloaded = await untilSnapshot(s => s.audioReady && s.afxCount === countBefore &&
        s.afx.some(e => e.id === 'ConnectedGain'), 'reloaded editor ready');
    const reloadedEffect = reloaded.afx.find(e => e.id === 'ConnectedGain');
    assert.equal(reloaded.generation, referenceGeneration, 'an editor reload does not reconfigure the native clock');
    assert.equal(reloadedEffect.instance, fx(referenceState).instance, 'reload keeps the accepted instance');
    assert.equal(reloadedEffect.letter, letter, 'reload keeps the routed letter');
    assert.equal(reloadedEffect.tracks[0].enabled, true, 'reload keeps the per-track enable state');
    assert(Math.abs(reloadedEffect.tracks[0].values.gain - referenceGain) < 1e-6 &&
        Math.abs(reloadedEffect.tracks[0].values.pan - referencePan) < 1e-6,
        'reload keeps the committed control values: ' + JSON.stringify(reloadedEffect.tracks[0].values));
    assert(reloaded.tracks[0].signalChain.includes(letter), 'reload keeps the per-loop route');
    assert.equal(reloaded.tracks[0].waveformId, referenceClipId, 'reload keeps the committed clip identity');
    await untilDom(async () => await evaluate(`!!document.getElementById('native-afx-module')`), 'generated panel after reload');
    await untilDom(async () => await evaluate(`(()=>{const r=document.getElementById(${JSON.stringify('loop-0-afx-' + letter)});return !!r&&r.checked;})()`), 'regenerated route control after reload');
    const reloadedPanel = await evaluate(`(()=>{const g=document.getElementById('native-afx-gain'),p=document.getElementById('native-afx-pan');
        const route=document.getElementById(${JSON.stringify('loop-0-afx-' + letter)});
        return {gain:{min:Number(g.min),max:Number(g.max),step:Number(g.step),value:Number(g.value)},
                pan:{min:Number(p.min),max:Number(p.max),step:Number(p.step),value:Number(p.value)},
                selected:document.getElementById('native-afx-track').value,
                effect:document.getElementById('native-afx-effect').value,
                enabled:document.getElementById('native-afx-enabled').checked,
                route:!!route&&route.checked};})()`);
    assert.deepEqual(reloadedPanel.gain,
        { min: 0.1, max: 1.6, step: 0.01, value: Number(f32(referenceGain).toPrecision(7)) },
        'reload regenerates the file-defined gain control and value');
    assert.deepEqual(reloadedPanel.pan,
        { min: -0.8, max: 0.8, step: 0.01, value: Number(f32(referencePan).toPrecision(7)) },
        'reload regenerates the file-defined pan control and value');
    assert.equal(reloadedPanel.selected, '0', 'the regenerated panel targets loop 1');
    assert.equal(reloadedPanel.effect, 'ConnectedGain', 'the regenerated panel selects the imported effect');
    assert.equal(reloadedPanel.enabled, true, 'the regenerated enable control shows the native state');
    assert.equal(reloadedPanel.route, true, 'the regenerated route control shows the committed letter');
    await untilSnapshot(s => s.tracks[0].state === 'playing', 'wet playback continues through the editor reload', 10000);
    await wait(250);
    await installEvidence();
    await startCapture('L');
    await wait(500);
    const dataL = await stopCapture('L');
    const reloadWet = steadyWet('post-reload', dataL, clip0,
        { enabled: true, gain: f32(referenceGain), pan: f32(referencePan) },
        [['dry bypass', (index, fraction) => wetShape(clip0, index, fraction, { enabled: false, gain: 0, pan: 0 })]]);
    assert(reloadWet.peak > 0.01, 'the post-reload wet rendering is nonzero');
    d27Frames += dataL.meta.frames;
    const clipAfterReload = await fetchClip(0, 'loop1 after reload');
    assert.equal(clipAfterReload.generation, referenceGeneration, 'post-reload float clip uses the same native generation');
    sameClipPcm(clip0, clipAfterReload, 'post-reload');
    assert.equal((await snapshot()).tracks[0].undoCount, beforeControls.tracks[0].undoCount,
        'editor reload does not add history');

    // 12. Refusal and cancelled letter decision while a nonzero effected clip
    //     plays: the committed values, instance, clip/history and rendered
    //     kernel must stay exactly as they were.
    await click('#native-stop-all');
    await untilSnapshot(s => s.tracks[0].state === 'stopped', 'stop for the refusal playback');
    await click('#loop-action-0');
    await untilSnapshot(s => s.tracks[0].state === 'playing' && s.outputPeak > 0.00005, 'refusal playback', 20000);
    await wait(350);
    const beforeRefusal = await snapshot();
    const refusalValues = { ...fx(beforeRefusal).tracks[0].values };
    const refusalInstance = fx(beforeRefusal).instance;
    const refusedWindows = [];
    for (const [label, name, document] of [
        ['F', 'malformed', '{not json'],
        ['U', 'unsupported', effectDoc({ code: letter, nativeBackend: 'aion.afx.unavailable.v1', processorName: 'UnavailableProcessor' })]
    ]) {
        await startCapture(label);
        await wait(150);
        const beforeAttempt = await snapshot();
        const outcome = await seedDecision(writeFixture('wet-' + name, document));
        assert.equal(outcome.afxImportStage, 'refused', name + ': own native refusal');
        if (name === 'unsupported') assert.match(outcome.afxImportReason, /unsupported|backend/i, 'unsupported backend has an explicit reason');
        await untilDom(async () => (await evaluate(`document.getElementById('native-afx-import').textContent`)).startsWith('IMPORT REFUSED'), name + ' refusal caption while wet');
        const afterAttempt = await snapshot();
        await wait(150);
        const data = await stopCapture(label);
        assert(data.meta.startFrame < beforeAttempt.frame &&
            data.meta.startFrame + data.meta.frames > afterAttempt.frame,
            name + ': actual rendered window spans the acknowledged attempt');
        const result = steadyWet(name, data, clip0,
            { enabled: true, gain: refusalValues.gain, pan: refusalValues.pan },
            [['dry bypass', (index, fraction) => wetShape(clip0, index, fraction, { enabled: false, gain: 0, pan: 0 })]]);
        refusedWindows.push(result); d27Frames += data.meta.frames;
        const after = await snapshot();
        assert.equal(after.afxCount, countBefore, name + ': no registry addition');
        assert.equal(fx(after).instance, refusalInstance, name + ': same instance');
        assert.deepEqual(fx(after).tracks[0], fx(beforeRefusal).tracks[0], name + ': complete native control state unchanged');
        assert.equal(after.generation, beforeRefusal.generation, name + ': native generation unchanged');
        assert.equal(after.tracks[0].signalChain, beforeRefusal.tracks[0].signalChain, name + ': complete route unchanged');
        unchangedIdentity(after, [0]);
    }
    await startCapture('K');
    await wait(150);
    const beforeCancel = await snapshot();
    const wetCancelFile = writeFixture('wet-cancel', effectDoc({ name: 'WetCancelledGain', code: 'Q' }));
    await seedDecision(wetCancelFile);
    await untilDom(async () => await evaluate(`(()=>{const b=document.getElementById('native-afx-decision');return !!b&&!b.hidden&&b.textContent.includes('WetCancelledGain');})()`), 'cancelled letter decision rendered while wet');
    await click('#native-afx-cancel-letter');
    await untilDom(async () => (await evaluate(`document.getElementById('native-afx-import').textContent`)).includes('IMPORT CANCELLED'), 'cancel caption while wet');
    await wait(150);
    const afterCancel = await snapshot();
    const dataK = await stopCapture('K');
    assert(dataK.meta.startFrame < beforeCancel.frame && dataK.meta.startFrame + dataK.meta.frames > afterCancel.frame, 'cancel window spans the acknowledged decision and cancellation');
    const cancelledWet = steadyWet('cancel', dataK, clip0,
        { enabled: true, gain: refusalValues.gain, pan: refusalValues.pan },
        [['dry bypass', (index, fraction) => wetShape(clip0, index, fraction, { enabled: false, gain: 0, pan: 0 })]]);
    d27Frames += dataK.meta.frames;
    assert.equal(afterCancel.afxCount, countBefore, 'a cancelled letter decision imported nothing');
    assert.equal(fx(afterCancel).instance, refusalInstance, 'cancel keeps the instance');
    assert.deepEqual(fx(afterCancel).tracks[0], fx(beforeRefusal).tracks[0], 'cancel keeps the complete native control state');
    assert.equal(afterCancel.tracks[0].signalChain, beforeRefusal.tracks[0].signalChain, 'cancel keeps the route');
    unchangedIdentity(await snapshot(), [0]);

    // 13. Same-identity replacement is the successful recovery import after the
    //     refusal/cancel. It must bump the instance, keep the stable letter,
    //     make the declared disabled defaults an exact audible bypass, then let
    //     the regenerated panel drive the replacement kernel from those declared
    //     defaults. The old instance's state and ramp must never revive.
    await click('#native-stop-all');
    await untilSnapshot(s => s.tracks[0].state === 'stopped', 'stop for the replacement');
    const oldInstance = fx(await snapshot()).instance;
    const replacement = writeFixture('replacement', effectDoc({ code: letter, parameters: [
        { name: 'gain', label: 'Level', defaultValue: 1.2, min: 0.10, max: 1.60, step: 0.01 },
        { name: 'pan', label: 'Balance', defaultValue: 0.0, min: -0.80, max: 0.80, step: 0.01 }] }));
    await seedDecision(replacement);
    const replaced = await untilSnapshot(s => s.afx.some(e => e.id === 'ConnectedGain' && e.instance > oldInstance), 'replacement committed');
    const replacementEffect = replaced.afx.find(e => e.id === 'ConnectedGain');
    assert.equal(replacementEffect.letter, letter, 'same-identity replacement keeps its stable letter');
    assert.equal(replacementEffect.instance, oldInstance + 1, 'replacement bumps the instance exactly once');
    assert.equal(replacementEffect.tracks[0].enabled, false, 'replacement starts disabled');
    assert.equal(replacementEffect.tracks[0].values.gain, f32(1.2), 'replacement file default committed at native float precision');
    assert.equal(replacementEffect.tracks[0].values.pan, 0, 'replacement pan default committed');
    assert(replaced.tracks[0].signalChain.includes(letter), 'replacement keeps the per-loop route');
    unchangedIdentity(replaced, [0]);
    await untilDom(async () => await evaluate(`(()=>{const g=document.getElementById('native-afx-gain'),
        e=document.getElementById('native-afx-enabled');return !!g&&Number(g.value)===1.2&&!e.checked;})()`), 'replacement regenerated panel');
    const clipAfterReplacement = await fetchClip(0, 'loop1 after replacement');
    sameClipPcm(clip0, clipAfterReplacement, 'replacement');
    await click('#loop-action-0');
    await untilSnapshot(s => s.tracks[0].state === 'playing' && s.outputPeak > 0.00005, 'replacement bypass playback', 20000);
    await wait(350);
    await startCapture('X');
    await wait(450);
    const dataX = await stopCapture('X');
    const replacementBypass = steadyWet('replacement bypass', dataX, clip0,
        { enabled: false, gain: 1.2, pan: 0 },
        [['old wet instance', (index, fraction) => wetShape(clip0, index, fraction,
            { enabled: true, gain: f32(referenceGain), pan: f32(referencePan) })]]);
    assert(replacementBypass.peak > 0.01, 'the replacement bypass rendering is nonzero');
    d27Frames += dataX.meta.frames;
    const beforeEnable = await snapshot();
    await click('#native-afx-enabled');
    const enabledReceipt = await waitReceiptAfter(beforeEnable.afxLastValueRequest, 'replacement enable receipt');
    assert.equal(fx(enabledReceipt).tracks[0].enabled, true, 'the regenerated checkbox enabled the replacement on loop 1');
    await untilSnapshot(s => !s.afxPendingValue && fx(s).tracks[0].enabled, 'replacement enable settled', 15000);
    await wait(300);
    await startCapture('Y');
    await wait(450);
    const dataY = await stopCapture('Y');
    const replacementDefault = steadyWet('replacement default', dataY, clip0,
        { enabled: true, gain: f32(1.2), pan: 0 },
        [['old wet instance', (index, fraction) => wetShape(clip0, index, fraction,
            { enabled: true, gain: f32(referenceGain), pan: f32(referencePan) })],
         ['dry bypass', (index, fraction) => wetShape(clip0, index, fraction, { enabled: false, gain: 0, pan: 0 })]]);
    assert(replacementDefault.peak > 0.01, 'the replacement declared-default rendering is nonzero');
    d27Frames += dataY.meta.frames;
    await startCapture('Z');
    await wait(120);
    let beforeEdit = (await snapshot()).afxLastValueRequest;
    const replacementGain = await dragRange('#native-afx-gain', 0.62);
    assert(Math.abs(replacementGain - 1.2) > 0.05, 'the replacement gain edit is nondefault: ' + replacementGain);
    await waitReceiptAfter(beforeEdit, 'replacement gain receipt');
    await wait(60);
    beforeEdit = (await snapshot()).afxLastValueRequest;
    const replacementPan = await dragRange('#native-afx-pan', 0.18);
    assert(replacementPan < -0.05, 'the replacement pan edit is a clear negative value: ' + replacementPan);
    const panReceipt = await waitReceiptAfter(beforeEdit, 'replacement pan receipt');
    assert.equal(panReceipt.afxValueStatus, 'ready', 'the replacement pan edit applied');
    await wait(150);
    const dataZ = await stopCapture('Z');
    const wireZ = await wireFor('Z');
    const editsZ = await editsFor('Z', wireZ);
    assert(editsZ.length >= 2, 'both replacement generated edits reached the native owner');
    stage('Z edits ' + JSON.stringify(editsZ) + ' wire ' + JSON.stringify(wireZ.map(w => ({ track: w.track, values: w.values, enabled: w.enabled }))));
    const replacementWet = wetEditsOracle('Z', dataZ, clip0, editsZ,
        { enabled: true, gain: f32(1.2), pan: 0 },
        { enabled: true, gain: f32(referenceGain), pan: f32(referencePan) });
    d27Frames += dataZ.meta.frames;
    const finalState = await snapshot();
    assert(Math.abs(fx(finalState).tracks[0].values.gain - replacementGain) < 1e-6 &&
        Math.abs(fx(finalState).tracks[0].values.pan - replacementPan) < 1e-6,
        'the replacement committed the generated values at native float precision');
    assert.equal(fx(finalState).tracks[0].enabled, true, 'the replacement stays enabled after its edits');
    unchangedIdentity(finalState, [0]);
    assert.equal(finalState.tracks[1].state, 'empty', 'the unrelated loop stays cleared');
    const finalClip = await fetchClip(0, 'loop1 final');
    sameClipPcm(clip0, finalClip, 'final');

    // 14. Second compiled backend: a file-defined stereo low-pass imported
    //     through the same real picker hook, its generated cutoff/Q controls,
    //     a steady rendered window and a second window spanning both existing
    //     edit routes (generated drag + scheduled CLI) against the independent
    //     two-pole oracle. The gain effect is disabled so only the low-pass is
    //     audible.
    await click('#native-stop-all');
    await untilSnapshot(s => s.tracks[0].state === 'stopped', 'stop for low-pass setup');
    const selectEffect = async name => {
        for (let attempt = 0; attempt < 4; ++attempt) {
            const index = (await snapshot()).afx.findIndex(entry => entry.name === name);
            assert(index >= 0, 'effect present in the registry: ' + name);
            await untilDom(async () => await evaluate(`!!document.getElementById('native-afx-effect')`),
                'generated effect selector exists');
            await evaluate(`document.getElementById('native-afx-effect').focus()`);
            await key('Home', 'Home', 36);
            for (let n = 0; n < index; ++n) await key('ArrowDown', 'ArrowDown', 40);
            await wait(120);
            const selected = await evaluate(`(()=>({title:document.getElementById('native-afx-title')?.textContent||'',
                value:document.getElementById('native-afx-effect')?.value||''}))()`);
            if (selected.title.includes(name)) return;
            await wait(200);
        }
        const visible = await evaluate(`(()=>({title:document.getElementById('native-afx-title')?.textContent||'',
            options:[...(document.getElementById('native-afx-effect')?.options||[])].map(o=>[o.value,o.textContent])}))()`);
        assert.fail('generated panel selects ' + name + ': ' + JSON.stringify(visible));
    };
    await untilDom(async () => await evaluate(`!!document.getElementById('native-afx-module')`), 'gain panel before low-pass import');
    await selectEffect('ConnectedGain');
    await evaluate(`document.getElementById('native-afx-track').focus()`);
    await key('Home', 'Home', 36);
    await untilDom(async () => await evaluate(`document.getElementById('native-afx-track').value==='0'`), 'gain panel targets loop 1');
    if (await evaluate(`document.getElementById('native-afx-enabled').checked`)) {
        const beforeDisable = await snapshot();
        await click('#native-afx-enabled');
        await waitReceiptAfter(beforeDisable.afxLastValueRequest, 'gain disable before low-pass');
        await untilSnapshot(s => fx(s).tracks[0].enabled === false, 'source gain is an exact bypass');
    }
    const lowpassFile = writeFixture('connected-lowpass', {
        id: 'ConnectedLowpass', name: 'ConnectedLowpass', code: 'X',
        nativeBackend: 'aion.afx.stereo-lowpass.v1', processorName: 'AfxStereoLowpassProcessor',
        parameters: [
            { name: 'cutoff', label: 'Cutoff', defaultValue: 1200, min: 20, max: 8000, step: 1 },
            { name: 'resonance', label: 'Resonance', defaultValue: 0.9, min: 0.5, max: 6.0, step: 0.01 }
        ]
    });
    const lowpassBefore = await snapshot();
    await seedDecision(lowpassFile);
    const lowpassImported = await untilSnapshot(s => s.afx.some(entry => entry.id === 'ConnectedLowpass'),
        'low-pass effect committed through the picker', 15000);
    const lowpassEffect = lowpassImported.afx.find(entry => entry.id === 'ConnectedLowpass');
    assert.equal(lowpassEffect.backend, 'aion.afx.stereo-lowpass.v1', 'low-pass backend identity committed');
    assert.equal(lowpassEffect.processor, 'AfxStereoLowpassProcessor', 'low-pass processor identity committed');
    assert.equal(lowpassEffect.letter, 'X', 'low-pass letter is stable routing');
    assert.equal(lowpassEffect.tracks[0].enabled, false, 'the picker import keeps the disabled default');
    assert.equal(lowpassBefore.afxCount + 1, lowpassImported.afxCount, 'low-pass import adds exactly one effect');
    await selectEffect('ConnectedLowpass');
    const lpPanel = await evaluate(`(()=>{
        const m=document.getElementById('native-afx-module');
        const c=document.getElementById('native-afx-cutoff'),r=document.getElementById('native-afx-resonance');
        return {controls:m.querySelectorAll('#native-afx-controls input[type=range]').length,
            cutoff:{min:Number(c.min),max:Number(c.max),step:Number(c.step),value:Number(c.value)},
            resonance:{min:Number(r.min),max:Number(r.max),step:Number(r.step),value:Number(r.value)},
            hasGain:!!document.getElementById('native-afx-gain'),
            hasPan:!!document.getElementById('native-afx-pan')};})()`);
    assert.equal(lpPanel.controls, 2, 'one generated control per low-pass descriptor');
    assert.deepEqual(lpPanel.cutoff, { min: 20, max: 8000, step: 1, value: 1200 }, 'generated cutoff control');
    assert.deepEqual(lpPanel.resonance, { min: 0.5, max: 6, step: 0.01, value: 0.9 }, 'generated resonance control');
    assert(!lpPanel.hasGain && !lpPanel.hasPan, 'the low-pass panel has no gain/pan controls');
    await evaluate(`document.getElementById('native-afx-track').focus()`);
    await key('Home', 'Home', 36);
    await untilDom(async () => await evaluate(`document.getElementById('native-afx-track').value==='0'`), 'low-pass panel targets loop 1');
    await click('#loop-0-afx-X');
    await untilSnapshot(s => s.tracks[0].signalChain.includes('X'), 'low-pass letter routed on loop 1');
    let lowpassReceipt = (await snapshot()).afxLastValueRequest;
    await click('#native-afx-enabled');
    lowpassReceipt = (await waitReceiptAfter(lowpassReceipt, 'low-pass enable receipt')).afxLastValueRequest;
    await untilSnapshot(s => s.afx.find(entry => entry.id === 'ConnectedLowpass').tracks[0].enabled === true,
        'low-pass enabled on loop 1');
    const cutoffTarget = await dragRange('#native-afx-cutoff', 0.45);
    lowpassReceipt = (await waitReceiptAfter(lowpassReceipt, 'low-pass cutoff receipt')).afxLastValueRequest;
    const resonanceTarget = await dragRange('#native-afx-resonance', 0.4);
    lowpassReceipt = (await waitReceiptAfter(lowpassReceipt, 'low-pass resonance receipt')).afxLastValueRequest;
    const lowpassConfigured = await untilSnapshot(s => {
        const entry = s.afx.find(effect => effect.id === 'ConnectedLowpass');
        return !s.afxPendingValue && Math.abs(entry.tracks[0].values.cutoff - cutoffTarget) < 1e-6 &&
            Math.abs(entry.tracks[0].values.resonance - resonanceTarget) < 1e-6;
    }, 'low-pass generated controls settled', 15000);
    assert(lowpassConfigured.tracks[0].signalChain.includes('X'), 'low-pass route stays committed');
    // STOP ALL resets the filter history and snaps the cached coefficients to the
    // committed targets; playback then starts at integer phase 0.
    await click('#native-stop-all');
    await untilSnapshot(s => s.tracks[0].state === 'stopped' && !s.afxPendingValue, 'stop/reset before low-pass playback');
    await click('#loop-action-0');
    await untilSnapshot(s => s.tracks[0].state === 'playing' && s.outputPeak > 0.00005, 'low-pass playback', 20000);
    await wait(350);
    const lowpassInitial = {
        cutoff: lowpassConfigured.afx.find(e => e.id === 'ConnectedLowpass').tracks[0].values.cutoff,
        resonance: lowpassConfigured.afx.find(e => e.id === 'ConnectedLowpass').tracks[0].values.resonance
    };
    await startCapture('LP');
    await wait(500);
    const lowpassData = await stopCapture('LP');
    const lowpassFit = lpFit('LP', lowpassData, clip0, lowpassInitial);
    const playStartFrame = lowpassData.meta.startFrame - lowpassFit.offset;
    stage('LP low-pass cutoff=' + lowpassInitial.cutoff + ' q=' + lowpassInitial.resonance +
        ' offset=' + lowpassFit.offset + ' playStart=' + playStartFrame);
    // Second window: a generated cutoff drag and a scheduled CLI edit while the
    // same playback continues, so the absolute play start (and each filter
    // history sample before the window) is already known.
    await startCapture('LP2');
    await wait(200);
    let beforeLowpassEdit = (await snapshot()).afxLastValueRequest;
    const cutoffEditTarget = await dragRange('#native-afx-cutoff', 0.05);
    assert(cutoffEditTarget < 1000, 'the low-pass edit is a clearly audible downward cutoff move: ' + cutoffEditTarget);
    const cutoffReceipt = await waitReceiptAfter(beforeLowpassEdit, 'low-pass cutoff edit receipt');
    assert.equal(cutoffReceipt.afxValueStatus, 'ready', 'low-pass cutoff edit applied');
    await wait(60);
    const beforeCli = await snapshot();
    const lpCliReply = raw({ operation: 'afx', action: 'set', id: 'ConnectedLowpass', track: 0,
        values: { cutoff: 700, resonance: 1.1 }, enabled: true, offset: 2048,
        generation: beforeCli.generation });
    assert(lpCliReply.ok && lpCliReply.afxStatus === 'queued', 'scheduled low-pass CLI edit admitted: ' + JSON.stringify(lpCliReply));
    const lpCliSettled = await waitReceiptAfter(lpCliReply.requestId - 1, 'scheduled low-pass CLI receipt');
    assert.equal(lpCliSettled.afxLastValueRequest, lpCliReply.requestId, 'low-pass CLI receipt is its own request');
    assert.equal(lpCliSettled.afxLastValueFrame, lpCliReply.frame, 'low-pass CLI applied at its exact frame');
    assert.equal(lpCliSettled.afxValueStatus, 'ready', 'low-pass CLI edit applied');
    await wait(150);
    const lowpassData2 = await stopCapture('LP2');
    const lowpassWire = await wireFor('LP2');
    const lowpassReceipts = receiptsByCapture.LP2.filter(receipt => receipt.id !== lpCliReply.requestId);
    assert.equal(lowpassWire.length, lowpassReceipts.length,
        'LP2: every generated low-pass request has one exact receipt: ' + JSON.stringify({ wire: lowpassWire, receipts: lowpassReceipts }));
    const lowpassEdits = lowpassWire.map((request, index) => ({
        frame: lowpassReceipts[index].frame,
        cutoff: f32(request.values.cutoff), resonance: f32(request.values.resonance)
    }));
    lowpassEdits.push({ frame: lpCliReply.frame, cutoff: f32(700), resonance: f32(1.1) });
    lowpassEdits.sort((a, b) => a.frame - b.frame);
    for (let i = 1; i < lowpassEdits.length; ++i) assert(lowpassEdits[i].frame > lowpassEdits[i - 1].frame,
        'LP2: distinct exact low-pass edit frames');
    const lowpassWindowStart = lowpassData2.meta.startFrame - playStartFrame;
    assert(lowpassWindowStart >= 0 && lowpassWindowStart + lowpassData2.meta.frames + 1 < clip0.length,
        'low-pass second window stays inside one clip pass');
    const oracleEdits = lowpassEdits.map(edit => ({ index: edit.frame - playStartFrame,
        cutoff: edit.cutoff, resonance: edit.resonance }));
    for (const edit of oracleEdits) {
        assert(edit.index >= lowpassWindowStart && edit.index < lowpassWindowStart + lowpassData2.meta.frames,
            'low-pass edit frame is inside the rendered window: ' + JSON.stringify({ edit, lowpassWindowStart }));
    }
    const rendered2 = lpRender(clip0, lowpassInitial, oracleEdits, lowpassWindowStart + lowpassData2.meta.frames + 2);
    let lowpassMaximum = 0, lowpassChanged = 0, staleMaximum = 0;
    const staleRender = lpRender(clip0, lowpassInitial, [], lowpassWindowStart + lowpassData2.meta.frames + 2);
    for (let n = 0; n < lowpassData2.meta.frames; ++n) {
        const index = lowpassWindowStart + n;
        const expected = f32(outputScale * rendered2[index]);
        const stale = f32(outputScale * staleRender[index]);
        lowpassMaximum = Math.max(lowpassMaximum, Math.abs(lowpassData2.samples[n * 2] - expected),
            Math.abs(lowpassData2.samples[n * 2 + 1] - expected));
        lowpassChanged = Math.max(lowpassChanged, Math.abs(lowpassData2.samples[n * 2] - stale));
        // The old-state model must disagree after the first low-pass edit; the
        // coefficient ramp's first samples are only a few LSB on this material.
        const frame = lowpassData2.meta.startFrame + n;
        if (frame >= lowpassEdits[0].frame) {
            staleMaximum = Math.max(staleMaximum, Math.abs(lowpassData2.samples[n * 2] - stale));
        }
    }
    assert(lowpassMaximum <= 1e-6, 'LP2 low-pass edits match the independent filter oracle: ' + lowpassMaximum);
    assert(lowpassChanged > 0.001, 'low-pass edits are audible in the rendered window');
    assert(staleMaximum > 0.001, 'the old-state low-pass model is rejected after the edit: ' + staleMaximum);
    const lowpassFinal = (await snapshot()).afx.find(entry => entry.id === 'ConnectedLowpass');
    assert(Math.abs(lowpassFinal.tracks[0].values.cutoff - 700) < 1e-6 &&
        Math.abs(lowpassFinal.tracks[0].values.resonance - 1.1) < 1e-6,
        'low-pass scheduled values are committed at native float precision');
    unchangedIdentity(await snapshot(), [0]);
    stage('LP2 low-pass edit oracle max=' + lowpassMaximum + ' stale=' + staleMaximum +
        ' cutoffTarget=' + cutoffEditTarget);

    // 15. D3.1 large live low-pass edits on quiet nonzero playback. The source
    // clip peaks around 0.18; a 20 kHz -> 20 Hz -> 20 kHz transition must not
    // consume that headroom. Both edits are real shared CLI requests with exact
    // public receipts, and the capture must match the repaired SVF oracle. The
    // pre-repair coefficient ramp clipped 10,477/10,233 Engine frames here.
    const lpfx = s => s.afx.find(entry => entry.id === 'ConnectedLowpass');
    await click('#native-stop-all');
    await untilSnapshot(s => s.tracks[0].state === 'stopped', 'stop before large low-pass edits');
    await selectEffect('ConnectedLowpass');
    await evaluate(`document.getElementById('native-afx-track').focus()`);
    await key('Home', 'Home', 36);
    let largeState = await snapshot();
    const setHigh = raw({ operation: 'afx', action: 'set', id: 'ConnectedLowpass', track: 0,
        values: { cutoff: 8000, resonance: 0.707 }, enabled: true, offset: 2048,
        generation: largeState.generation });
    assert(setHigh.ok && setHigh.afxStatus === 'queued', 'large-edit high cutoff admitted: ' + JSON.stringify(setHigh));
    let largeSettled = await waitReceiptAfter(setHigh.requestId - 1, 'large-edit high cutoff receipt');
    assert.equal(largeSettled.afxValueStatus, 'ready', 'large-edit high cutoff applied');
    const largeInitial = {
        cutoff: lpfx(largeSettled).tracks[0].values.cutoff,
        resonance: lpfx(largeSettled).tracks[0].values.resonance
    };
    assert(Math.abs(largeInitial.cutoff - 8000) < 1e-6 && Math.abs(largeInitial.resonance - 0.707) < 1e-6,
        'large-edit initial control state: ' + JSON.stringify(largeInitial));
    // Reset the filter history, then play from integer phase 0. A steady capture
    // locates the exact play start before the edit window begins.
    await click('#native-stop-all');
    await untilSnapshot(s => s.tracks[0].state === 'stopped' && !s.afxPendingValue, 'reset before large-edit playback');
    await click('#loop-action-0');
    await untilSnapshot(s => s.tracks[0].state === 'playing' && s.outputPeak > 0.00005, 'large-edit playback', 20000);
    await wait(350);
    await startCapture('LE0');
    await wait(220);
    const largeBase = await stopCapture('LE0');
    const largeBaseFit = lpFitWindow('LE0', largeBase, clip0, largeInitial);
    const largePlayStart = largeBase.meta.startFrame - largeBaseFit.offset;
    stage('LE base playStart=' + largePlayStart + ' cutoff=' + largeInitial.cutoff);
    await startCapture('LE');
    await wait(120);
    const beforeDown = await snapshot();
    const downEdit = raw({ operation: 'afx', action: 'set', id: 'ConnectedLowpass', track: 0,
        values: { cutoff: 20, resonance: 0.707 }, enabled: true, offset: 2048,
        generation: beforeDown.generation });
    assert(downEdit.ok && downEdit.afxStatus === 'queued', 'large downward edit admitted: ' + JSON.stringify(downEdit));
    const downSettled = await waitReceiptAfter(downEdit.requestId - 1, 'large downward edit receipt');
    assert.equal(downSettled.afxLastValueRequest, downEdit.requestId, 'downward edit has its own receipt');
    assert.equal(downSettled.afxLastValueFrame, downEdit.frame, 'downward edit applied at its exact frame');
    assert.equal(downSettled.afxValueStatus, 'ready', 'downward edit applied');
    assert(Math.abs(lpfx(downSettled).tracks[0].values.cutoff - 20) < 1e-6, 'downward cutoff committed');
    await wait(100);
    const beforeUp = await snapshot();
    const upEdit = raw({ operation: 'afx', action: 'set', id: 'ConnectedLowpass', track: 0,
        values: { cutoff: 8000, resonance: 0.707 }, enabled: true, offset: 2048,
        generation: beforeUp.generation });
    assert(upEdit.ok && upEdit.afxStatus === 'queued', 'large upward edit admitted: ' + JSON.stringify(upEdit));
    const upSettled = await waitReceiptAfter(upEdit.requestId - 1, 'large upward edit receipt');
    assert.equal(upSettled.afxLastValueFrame, upEdit.frame, 'upward edit applied at its exact frame');
    assert.equal(upSettled.afxValueStatus, 'ready', 'upward edit applied');
    assert(Math.abs(lpfx(upSettled).tracks[0].values.cutoff - 8000) < 1e-6, 'upward cutoff committed');
    await wait(250);
    const largeData = await stopCapture('LE');
    const largeWindow = largeData.meta.startFrame - largePlayStart;
    assert(largeWindow >= 0 && largeWindow + largeData.meta.frames + 1 < clip0.length,
        'large-edit window stays inside one clip pass');
    const largeEdits = [
        { frame: downEdit.frame, cutoff: 20, resonance: 0.707 },
        { frame: upEdit.frame, cutoff: 8000, resonance: 0.707 }
    ].map(edit => ({ index: edit.frame - largePlayStart, cutoff: f32(edit.cutoff), resonance: f32(edit.resonance) }));
    for (const edit of largeEdits) {
        assert(edit.index >= largeWindow && edit.index < largeWindow + largeData.meta.frames,
            'large edit frame is inside the rendered window: ' + JSON.stringify({ edit, largeWindow }));
    }
    const largeRendered = lpRender(clip0, largeInitial, largeEdits,
        largeWindow + largeData.meta.frames + 2);
    const largeStale = lpRender(clip0, largeInitial, [],
        largeWindow + largeData.meta.frames + 2);
    let largeMaximum = 0, largePeak = 0, largeClipped = 0, largeStaleDifference = 0;
    for (let n = 0; n < largeData.meta.frames; ++n) {
        const index = largeWindow + n;
        const expected = f32(outputScale * largeRendered[index]);
        const stale = f32(outputScale * largeStale[index]);
        const left = largeData.samples[n * 2], right = largeData.samples[n * 2 + 1];
        largeMaximum = Math.max(largeMaximum, Math.abs(left - expected), Math.abs(right - expected));
        largePeak = Math.max(largePeak, Math.abs(left), Math.abs(right));
        if (Math.abs(left) >= 0.999999 || Math.abs(right) >= 0.999999) ++largeClipped;
        largeStaleDifference = Math.max(largeStaleDifference, Math.abs(left - stale));
    }
    assert(largeMaximum <= 1e-6, 'large low-pass edits match the independent SVF oracle: ' + largeMaximum);
    assert(largePeak < 0.75, 'quiet large low-pass edits keep headroom: peak ' + largePeak);
    assert.equal(largeClipped, 0, 'quiet large low-pass edits never hit full scale');
    assert(largeStaleDifference > 0.001, 'the no-edit low-pass model is rejected after large edits: ' + largeStaleDifference);
    unchangedIdentity(await snapshot(), [0]);
    stage('LE large-edit peak=' + largePeak + ' clipped=' + largeClipped + ' max=' + largeMaximum +
        ' stale=' + largeStaleDifference);

    // 15a. Low-pass-specific editor reload: the registry, route, values,
    // instance and generated controls survive, and a fresh playback pass still
    // matches the SVF oracle. This is not the gain-only reload window above.
    const beforeReloadLowpass = await snapshot();
    const lowpassInstance = lpfx(beforeReloadLowpass).instance;
    await call('Page.reload');
    await wait(500);
    for (let n = 0; n < 150; ++n) {
        if (await evaluate(`typeof window.AionNative?.request==='function' && !!document.getElementById('native-afx-import')`)) break;
        await wait(100);
    }
    const reloadedLowpass = await untilSnapshot(s => s.audioReady && lpfx(s) &&
        lpfx(s).instance === lowpassInstance && Math.abs(lpfx(s).tracks[0].values.cutoff - 8000) < 1e-6,
        'low-pass survives editor reload');
    assert.equal(lpfx(reloadedLowpass).letter, 'X', 'low-pass reload keeps its letter');
    assert(lpfx(reloadedLowpass).tracks[0].enabled, 'low-pass reload keeps the loop enabled');
    assert(reloadedLowpass.tracks[0].signalChain.includes('X'), 'low-pass reload keeps the route');
    assert.equal(reloadedLowpass.tracks[0].waveformId, beforeReloadLowpass.tracks[0].waveformId,
        'low-pass reload keeps the clip identity');
    await untilDom(async () => await evaluate(`!!document.getElementById('native-afx-module')`), 'low-pass panel after reload');
    await selectEffect('ConnectedLowpass');
    const lowpassReloadPanel = await evaluate(`(()=>({
        cutoff:Number(document.getElementById('native-afx-cutoff').value),
        resonance:Number(document.getElementById('native-afx-resonance').value),
        route:!!document.querySelector('#loop-0-afx-X')&&document.querySelector('#loop-0-afx-X').checked,
        enabled:document.getElementById('native-afx-enabled').checked}))()`);
    assert(Math.abs(lowpassReloadPanel.cutoff - 8000) < 1e-6, 'reloaded low-pass cutoff control');
    assert(Math.abs(lowpassReloadPanel.resonance - 0.707) < 0.005, 'reloaded low-pass resonance control');
    assert(lowpassReloadPanel.route && lowpassReloadPanel.enabled, 'reloaded low-pass route/enable controls');
    // Restart playback so the filter history is the same clean pass the oracle
    // models from sample zero.
    await click('#native-stop-all');
    await untilSnapshot(s => s.tracks[0].state === 'stopped', 'stop after low-pass reload');
    await click('#loop-action-0');
    await untilSnapshot(s => s.tracks[0].state === 'playing' && s.outputPeak > 0.00005, 'post-reload low-pass playback', 20000);
    await wait(350);
    await startCapture('LR');
    await wait(300);
    const reloadLowpassData = await stopCapture('LR');
    lpFitWindow('LR', reloadLowpassData, clip0, { cutoff: 8000, resonance: 0.707 });
    unchangedIdentity(await snapshot(), [0]);

    // 15b. Refusal while the low-pass is wet: malformed input changes no
    // registry/value/route/clip/history state and the rendered filter is
    // unchanged.
    const beforeRefusalLowpass = await snapshot();
    await startCapture('LRF');
    await wait(120);
    const malformedLowpass = writeFixture('lowpass-malformed', '{not json');
    const refusedLowpass = await seedDecision(malformedLowpass);
    assert.equal(refusedLowpass.afxImportStage, 'refused', 'low-pass malformed import refused');
    await wait(120);
    const refusalLowpassData = await stopCapture('LRF');
    const afterRefusalLowpass = await snapshot();
    assert(Number.isSafeInteger(refusedLowpass.frame) &&
        refusedLowpass.frame >= refusalLowpassData.meta.startFrame &&
        refusedLowpass.frame < refusalLowpassData.meta.startFrame + refusalLowpassData.meta.frames,
        'the complete refusal capture spans its own native refusal snapshot');
    assert.equal(afterRefusalLowpass.afxCount, beforeRefusalLowpass.afxCount,
        'low-pass refusal adds no registry slot');
    assert.equal(lpfx(afterRefusalLowpass).instance, beforeRefusalLowpass.afx.find(e => e.id === 'ConnectedLowpass').instance,
        'low-pass refusal keeps the instance');
    assert.deepEqual(lpfx(afterRefusalLowpass).tracks[0], beforeRefusalLowpass.afx.find(e => e.id === 'ConnectedLowpass').tracks[0],
        'low-pass refusal keeps complete per-track state');
    assert.equal(afterRefusalLowpass.tracks[0].signalChain, beforeRefusalLowpass.tracks[0].signalChain,
        'low-pass refusal keeps the route');
    lpFitWindow('LRF', refusalLowpassData, clip0, { cutoff: 8000, resonance: 0.707 });
    unchangedIdentity(await snapshot(), [0]);

    // 15c. Low-pass same-identity replacement: instance bumps, letter/route
    // stay, the declared defaults are disabled and an exact bypass, and the old
    // wet state cannot revive.
    await click('#native-stop-all');
    await untilSnapshot(s => s.tracks[0].state === 'stopped', 'stop before low-pass replacement');
    const oldLowpassInstance = lpfx(await snapshot()).instance;
    const lowpassReplacement = writeFixture('lowpass-replacement', {
        id: 'ConnectedLowpass', name: 'ConnectedLowpass', code: 'X',
        nativeBackend: 'aion.afx.stereo-lowpass.v1', processorName: 'AfxStereoLowpassProcessor',
        parameters: [
            { name: 'cutoff', label: 'Cutoff', defaultValue: 3000, min: 20, max: 8000, step: 1 },
            { name: 'resonance', label: 'Resonance', defaultValue: 1.5, min: 0.5, max: 6.0, step: 0.01 }
        ]
    });
    await seedDecision(lowpassReplacement);
    const replacedLowpass = await untilSnapshot(s => lpfx(s) && lpfx(s).instance > oldLowpassInstance,
        'low-pass replacement committed');
    assert.equal(lpfx(replacedLowpass).letter, 'X', 'low-pass replacement keeps the stable letter');
    assert.equal(lpfx(replacedLowpass).tracks[0].enabled, false, 'low-pass replacement starts disabled');
    assert(Math.abs(lpfx(replacedLowpass).tracks[0].values.cutoff - 3000) < 1e-6 &&
        Math.abs(lpfx(replacedLowpass).tracks[0].values.resonance - 1.5) < 1e-6,
        'low-pass replacement declared defaults committed');
    assert(replacedLowpass.tracks[0].signalChain.includes('X'), 'low-pass replacement keeps the route');
    unchangedIdentity(replacedLowpass, [0]);
    await click('#loop-action-0');
    await untilSnapshot(s => s.tracks[0].state === 'playing' && s.outputPeak > 0.00005, 'replacement bypass playback', 20000);
    await wait(300);
    await startCapture('LRP');
    await wait(300);
    const replacedData = await stopCapture('LRP');
    // The replacement is disabled: compare against the exact dry source. Locate
    // the integer source offset, then reject the replaced effect's old wet state
    // at the same fixed scale.
    const replacementFit = alignShape('LRP-dry', replacedData, clip0,
        (index, fraction) => lowpassShape(clip0, index), Math.min(replacedData.meta.frames, 4096));
    const oldWetRendered = lpRender(clip0, { cutoff: 8000, resonance: 0.707 }, [], clip0.length);
    let replacedMaximum = 0, replacedDryDifference = 0;
    for (let n = 0; n < replacedData.meta.frames; ++n) {
        const index = replacementFit.o + n;
        const expected = f32(replacementFit.scale * lowpassShape(clip0, index));
        replacedMaximum = Math.max(replacedMaximum, Math.abs(replacedData.samples[n * 2] - expected),
            Math.abs(replacedData.samples[n * 2 + 1] - expected));
        const oldWet = f32(outputScale * oldWetRendered[index]);
        replacedDryDifference = Math.max(replacedDryDifference,
            Math.abs(replacedData.samples[n * 2] - oldWet));
    }
    assert(replacedMaximum <= 1e-6, 'disabled low-pass replacement is an exact dry bypass: ' + replacedMaximum);
    assert(replacedDryDifference > 0.001, 'the replaced wet state cannot revive after the disabled replacement: ' + replacedDryDifference);
    unchangedIdentity(await snapshot(), [0]);
    stage('LRP replacement dry max=' + replacedMaximum + ' oldWetDifference=' + replacedDryDifference);

    assert.deepEqual(pageErrors, [], 'no page exceptions during the connected flow');
    const d27Maximum = Math.max(referenceWet.maximum, reloadWet.maximum, ...refusedWindows.map(result => result.maximum), cancelledWet.maximum,
        replacementBypass.maximum, replacementDefault.maximum, replacementWet.maximum);
    console.log(`PASS connected imported-effect DSP at ${block}: two real clips, picker decision, generated controls, routed ${letter}, ` +
        `${editsA.length} exact receipts (${wireA.length} GUI + 1 CLI), ${captureFrames + d27Frames} stereo frames, rendered-source error ${maximum}, ` +
        `ramp ${rampLength}, other track unchanged, D2.7 post-reload/replacement/refusal maximum ${d27Maximum}, ` +
        `replacement edits ${editsZ.length}`);
})().catch(error => { polling = false; console.error(error); process.exitCode = 1; }).finally(() => {
    polling = false;
    for (const file of fixtures) { try { fs.unlinkSync(file); } catch {} }
    for (const name of ['afx-decision-command.json', 'afx-decision-ack', 'output-capture-start', 'output-capture-stop', 'output-capture-started']) {
        try { fs.unlinkSync(path.join(runDir, name)); } catch {}
    }
    socket?.close();
});
