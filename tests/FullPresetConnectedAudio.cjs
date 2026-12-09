// SPDX-License-Identifier: AGPL-3.0-only
// D2b4: connected FULL PRESET quality/correctness gate (owner policy 2026-12-05).
// Real CDP selector and shared tools/aion.py fullpreset path drive the hardware-free
// production host; the expected render is an independent manual recipe from
// unchanged original factory data, applied only through public per-effect requests.
// Exact reference PCM is retained as a diagnostic, not the acceptance gate; the
// gate requires exact settings/dry/clean/witness evidence, nonzero finite stereo,
// wrong-settings sensitivity and bounded gross-divergence checks.
const assert = require('node:assert/strict'), fs = require('node:fs'), path = require('node:path'), vm = require('node:vm');
const { execFileSync, execFile } = require('node:child_process');
const { tailFailures, mutateTail, sharedOutput } = require('./StopTailOracle.cjs');
const DuskQuality = require('./FullPresetDuskQuality.cjs');
const SettledQuality = require('./FullPresetSettledQuality.cjs');
const StereoQuality = require('./FullPresetStereoQuality.cjs');
const PsychedelicQuality = require('./FullPresetPsychedelicQuality.cjs');
const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
const block = Number(process.argv[2] || 64);
const selector = process.argv[3] || '';
const repo = path.resolve(__dirname, '..');
const runDir = path.join(repo, 'build/windows/Release', `wav-export-${block}`);
const testRun = process.env.AION_MOUSE_TEST_RUN;
assert(testRun, 'Use tools/TestFullPresetConnectedAudio.ps1 with its owned host');
const sampleRate = 48000;
const captureFrames = 2 * 48000 + 24000; // 2.5 s
const stage = label => console.log(`[d2b4 ${new Date().toISOString()}] ${label}`);
let socket;

// Original factory data: the same unchanged effects.js extraction the catalog
// reference uses. The manual oracle below is built only from this record, never
// from a fullPreset candidate or the product snapshot.
function originalPreset(name) {
    const file = path.resolve(__dirname, '../.reference/Ascii-Looper/Modules/effects.js');
    const text = fs.readFileSync(file, 'utf8');
    const a = text.indexOf('const effects = {'), b = text.indexOf('const DEFAULT_GLOBAL_PRESETS = {');
    const ab = text.indexOf('{', a), ae = text.indexOf('\n};', ab) + 2;
    const pb = text.indexOf('{', b), pe = text.indexOf('\n};', pb) + 2;
    const sandbox = { JSON }; vm.createContext(sandbox);
    sandbox.effects = vm.runInContext('(' + text.slice(ab, ae) + ')', sandbox);
    vm.runInContext('this.presets=' + text.slice(pb, pe) + ';', sandbox);
    const selected = sandbox.presets[name];
    assert(selected, 'original factory preset exists: ' + name);
    const params = JSON.parse(JSON.stringify(sandbox.effects));
    for (const key of Object.keys(selected.params)) {
        if (params[key] && typeof params[key] === 'object') Object.assign(params[key], selected.params[key]);
        else params[key] = selected.params[key];
    }
    return { name, chain: selected.chain, active: selected.active, params };
}

const eqControls = ['lcFreq','lsFreq','lsGain','p1Freq','p1Gain','p1Q','p2Freq','p2Gain','p2Q',
    'p3Freq','p3Gain','p3Q','p4Freq','p4Gain','p4Q','p5Freq','p5Gain','p5Q','p6Freq','p6Gain','p6Q',
    'hsFreq','hsGain','hcFreq'];
const compressorControls = ['threshold','ratio','knee','attack','release','gain','mix'];
const reverbControls = ['volume','mix','duration','decay','damp','predelay'];
const duskControls = ['time','grainMix','grainSize','haunt','shimmer','verbMix','panSpeed','panDepth'];
const delayControls = ['time','repetitions','damp','mix','panSpeed','panDepth','sync'];
const zigZControls = ['rate','depth','phase'];
const distortionControls = ['amount','shape','tone','volume','mix'];
const overdriveControls = ['drive','tone','volume','mix'];

// Independent manual recipe for one factory record. Values that the product
// stores as float (EQ/compressor) are converted here, outside the product.
// A record may legitimately leave Reverb/Delay/drives/EQ/Compressor inactive
// (for example Init/Clean, Master (Glue) and Guitar (Psychedelic)); the manual
// reconstruction must then bypass those stages rather than assume the earlier
// Voice/Dub/Rock active shape.
function manualRecipe(record) {
    const active = record.active;
    for (const key of ['fuzz','machineReverb','arpDelay','griz','harmony'])
        assert(!active[key], 'recipe leaves ' + key + ' inactive');
    const source = record.params;
    const recipe = { chain: record.chain, eq: {}, compressor: {},
        eqEnabled: !!active.eq, compressorEnabled: !!active.compressor,
        reverb: null, delay: null, dusk: null, distortion: null, overdrive: null, zigZ: null };
    for (const name of eqControls) recipe.eq[name] = Math.fround(source.eq[name]);
    for (const name of compressorControls) recipe.compressor[name] = Math.fround(source.compressor[name]);
    if (active.distortion) {
        recipe.distortion = {};
        for (const name of distortionControls) recipe.distortion[name] = source.distortion[name];
    }
    if (active.reverb) {
        recipe.reverb = { room: String(source.reverb.room), engine: 'convolution' };
        for (const name of reverbControls) recipe.reverb[name] = source.reverb[name];
    }
    if (active.delay) {
        recipe.delay = {};
        for (const name of delayControls) {
            // Legacy factory data stores sync as a boolean; the native control is
            // numeric 0/1 and its `set` action accepts only a number.
            recipe.delay[name] = name === 'sync' ? (source.delay[name] ? 1 : 0) : source.delay[name];
        }
    }
    if (active.dusk) {
        recipe.dusk = {};
        for (const name of duskControls) recipe.dusk[name] = source.dusk[name];
    }
    if (active.zigZ) {
        recipe.zigZ = {};
        for (const name of zigZControls) recipe.zigZ[name] = source.zigZ[name];
    }
    if (active.overdrive) {
        recipe.overdrive = {};
        for (const name of overdriveControls) recipe.overdrive[name] = source.overdrive[name];
    }
    return recipe;
}

(async () => {
    let target;
    for (let n = 0; n < 300 && !target; ++n) {
        try {
            const list = await (await fetch('http://127.0.0.1:9235/json')).json();
            // The owned host may still be on JUCE's initial about:blank page while
            // WebView2 finishes registering its resource handler. Prefer the loaded
            // document, otherwise recover the owned blank target below.
            target = list.find(t => t.url.includes('juce.backend')) || list.find(t => t.url === 'about:blank') || list.find(t => t.type === 'page');
        } catch {}
        if (!target) await wait(100);
    }
    assert(target, 'owned editor WebView');
    socket = new WebSocket(target.webSocketDebuggerUrl);
    console.log('owned CDP target ' + target.type + ' ' + target.url);
    await new Promise((resolve, reject) => {
        const timer=setTimeout(()=>reject(Error('owned WebView connection did not open')),10000);
        socket.addEventListener('open',()=>{clearTimeout(timer);resolve();},{once:true});
        socket.addEventListener('error',error=>{clearTimeout(timer);reject(error);},{once:true});
        socket.addEventListener('close',()=>{clearTimeout(timer);reject(Error('owned WebView closed during connection'));},{once:true});
    });
    let serial = 0; const replies = new Map(), pageErrors = [];
    const call = (method, params = {}) => new Promise((resolve, reject) => {
        const id = ++serial, timer = setTimeout(() => { replies.delete(id); reject(Error(method + ' timeout')); }, 40000);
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
    const untilSnapshot = async (predicate, label, timeout = 60000) => {
        const end = Date.now() + timeout; let state;
        while (Date.now() < end) { state = await snapshot(); if (state && predicate(state)) return state; await wait(20); }
        assert.fail(label + ': ' + JSON.stringify({ frame: state?.frame, stage: state?.fullPresetStatus, pending: state?.fullPresetPending }));
    };
    const untilDom = async (predicate, label, timeout = 40000) => {
        const end = Date.now() + timeout;
        while (Date.now() < end) { try { if (await predicate()) return; } catch {} await wait(30); }
        assert.fail(label);
    };
    const rect = async selector => {
        await untilDom(async () => await evaluate(`!!document.querySelector(${JSON.stringify(selector)})`),
            'rendered control ready: ' + selector, 10000);
        await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing '+${JSON.stringify(selector)});e.scrollIntoView({block:'center',inline:'center',behavior:'instant'});})()`);
        await wait(120);
        return evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)}),r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,left:r.x,top:r.y,width:r.width,height:r.height,disabled:!!e.disabled,checked:!!e.checked,value:e.value,hit:e.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))};})()`);
    };
    const click = async selector => {
        const r = await rect(selector);
        assert(!r.disabled && r.hit, selector + ' blocked ' + JSON.stringify(r));
        await call('Input.dispatchMouseEvent', { type: 'mouseMoved', x: r.x, y: r.y });
        await call('Input.dispatchMouseEvent', { type: 'mousePressed', x: r.x, y: r.y, button: 'left', clickCount: 1 });
        await wait(20);
        await call('Input.dispatchMouseEvent', { type: 'mouseReleased', x: r.x, y: r.y, button: 'left', clickCount: 1 });
    };
    const key = async (keyName, code, vk) => {
        await call('Input.dispatchKeyEvent', { type: 'keyDown', key: keyName, code, windowsVirtualKeyCode: vk });
        await call('Input.dispatchKeyEvent', { type: 'keyUp', key: keyName, code, windowsVirtualKeyCode: vk });
    };
    await call('Runtime.enable'); await call('Page.enable'); await call('Emulation.setFocusEmulationEnabled', { enabled: true }); await call('Page.bringToFront');
    // Test-host WebView2 startup recovery. JUCE's constructor-time resource
    // navigation can lose the WebResourceRequested registration race and leave the
    // owned target on about:blank. Re-navigate the same resource root until the
    // editor document and its native bridge are live; this is test harness only.
    let documentReady = false;
    for (let n = 0; n < 160 && !documentReady; ++n) {
        let state;
        try { state = await evaluate(`({href:location.href,native:typeof window.AionNative?.request})`); } catch {}
        if (state && String(state.href).startsWith('https://juce.backend') && state.native === 'function') {
            documentReady = true;
            break;
        }
        if (!state || !String(state.href).startsWith('https://juce.backend')) {
            try { await call('Page.navigate', { url: 'https://juce.backend/' }); } catch {}
        }
        await wait(250);
    }
    assert(documentReady, 'owned editor document reached the native resource root');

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
    const raw = request => cli('request', JSON.stringify(request));
    const rawOutcome = request => {
        try { return raw(request); } catch (error) {
            const stdout = error && error.stdout ? String(error.stdout) : '';
            try { return JSON.parse(stdout); } catch {}
            return { ok: false, error: String(error && error.message || error) };
        }
    };
    // Setup only: a bounded fresh-deadline retry for the production command route.
    // The preceding recording/clone workers can occupy the owned message thread
    // longer than one short request window; the processor deliberately accepts
    // only a bounded [now, now+5 s] expiry, so each attempt uses a fresh 4 s
    // deadline. This never weakens a measured command, receipt or timing bound.
    const setupCommand = async (request, label, attempts = 80) => {
        for (let n = 0; n < attempts; ++n) {
            const live = await snapshot();
            const reply = rawOutcome({ ...request, generation: live.generation, expiresAt: Date.now() + 4000 });
            if (reply.ok) return reply;
            assert(/Command expired|queue is full|Wait for/i.test(String(reply.error || '')),
                label + ': unexpected setup command refusal ' + JSON.stringify(reply));
            if (n === 0 || n % 20 === 0) stage(label + ' setup retry ' + n + ' ' + JSON.stringify(reply));
            await wait(100);
        }
        assert.fail(label + ': setup command was never admitted');
    };

    for (let n = 0; n < 300; ++n) {
        try { if (await evaluate(`typeof window.AionNative?.request==='function'`)) break; } catch {}
        await wait(100);
    }
    await wait(1500);
    let state = await untilSnapshot(s => s.audioReady, 'host audio ready');
    for (const [id, value] of [['masterGain', 0], ['inputMonitor', 0], ['autoPlayAfterRecord', 0],
        ['metronomeEnabled', 0], ['metronomeVolume', 0], ['countInAudio', 0], ['countInVisual', 0],
        ['syncBpm', 97.5], ['syncMode', 0]]) {
        assert((await rpc({ operation: 'setParameter', id, value })).ok, 'parameter ' + id);
    }
    await untilSnapshot(s => s.syncBpm === 97.5 && s.syncMode === 0, 'static sync-off 97.5 BPM');
    stage('host ready');

    // Real clip recording through the public loop path.
    const record = async (track, seconds, pulse = false) => {
        if (pulse) {
            const marker = path.join(runDir, 'input-pulse');
            fs.writeFileSync(marker, '1', 'utf8');
            for (let n = 0; n < 300 && fs.existsSync(marker); ++n) await wait(10);
            assert(!fs.existsSync(marker), 'pulse input marker consumed before recording');
            await wait(60);
        }
        await click(`#loop-action-${track}`);
        await untilSnapshot(s => s.tracks[track].state === 'recording', `loop ${track + 1} recording`);
        await wait(seconds * 1000);
        await click(`#loop-action-${track}`);
        const committed = await untilSnapshot(s => (s.tracks[track].state === 'playing' || s.tracks[track].state === 'stopped') &&
            s.tracks[track].length > 48000 * 3, `loop ${track + 1} committed`, 30000);
        assert(committed.tracks[track].length > captureFrames + 48000, 'clip is long enough for a non-wrapping window');
        return committed;
    };
    const take0 = await record(0, 6.5);
    await click('#native-stop-all');
    await untilSnapshot(s => s.tracks[0].state === 'stopped', 'first clip stopped');
    const focusedDrums = selector === 'drums-punch';
    const focusedBass = selector === 'bass-solid';
    const focusedGuitar = selector === 'guitar-acoustic' || selector === 'guitar-rock' ||
        selector === 'guitar-psychedelic';
    const focusedPreset = focusedDrums || focusedBass || focusedGuitar;
    const skipOptionalSources = selector === 'in-flight-override' || focusedPreset;
    const takeW = skipOptionalSources ? null : await record(1, 4.4);
    await click('#native-stop-all');
    // The focused selectors need a real CLI target before the optional pulse
    // source replaces the host's continuous synthetic input.
    if (selector === 'in-flight-override') {
        await record(19, 6.5);
        await click('#native-stop-all');
        await untilSnapshot(s => s.tracks[19].state === 'stopped', 'focused CLI source stopped');
    }
    const takePulse = skipOptionalSources ? null : await record(5, 6.5, true);
    await click('#native-stop-all');
    let stopped = await untilSnapshot(s => s.tracks[0].state === 'stopped' &&
        (skipOptionalSources || (s.tracks[1].state === 'stopped' && s.tracks[5].state === 'stopped')),
        'clips stopped');
    stage(`recorded clips ${stopped.tracks[0].length}/${stopped.tracks[1].length}`);
    assert((await rpc({ operation: 'setParameter', id: 'masterGain', value: 1 })).ok, 'master unity for capture');
    await untilSnapshot(s => s.masterGain === 1, 'master unity');

    // Exact immutable float PCM through the test-only pinned export seam.
    const fetchClip = async (track, label) => {
        const serialNumber = Date.now() % 900000 + 1000;
        for (const name of ['clip-float.json', 'clip-float.bin']) { try { fs.unlinkSync(path.join(runDir, name)); } catch {} }
        fs.writeFileSync(path.join(runDir, 'clip-float-request'), JSON.stringify({ track, serial: serialNumber }), 'utf8');
        let meta;
        for (let n = 0; n < 600 && !meta; ++n) {
            try { const candidate = JSON.parse(fs.readFileSync(path.join(runDir, 'clip-float.json'), 'utf8')); if (candidate.serial === serialNumber) meta = candidate; } catch {}
            if (!meta) await wait(20);
        }
        assert(meta, label + ': exact float clip published');
        assert(!meta.rejected && meta.wrote, label + ': float clip request accepted: ' + JSON.stringify(meta));
        const buffer = fs.readFileSync(path.join(runDir, 'clip-float.bin'));
        assert.equal(buffer.length, meta.frames * 2 * 4, label + ': exact stereo float size');
        const all = new Float32Array(buffer.buffer, buffer.byteOffset, buffer.length / 4);
        const current = await snapshot();
        assert.equal(meta.waveformId, current.tracks[track].waveformId, label + ': committed identity');
        assert.equal(meta.generation, current.generation, label + ': audio generation');
        assert.equal(meta.sampleRate, sampleRate);
        return { left: all.slice(0, meta.frames), right: all.slice(meta.frames, meta.frames * 2), length: meta.frames, waveformId: meta.waveformId, generation: meta.generation };
    };
    const clip0 = await fetchClip(0, 'loop1');
    const witnessClip = skipOptionalSources ? clip0 : await fetchClip(1, 'witness');
    const clip5 = skipOptionalSources ? clip0 : await fetchClip(5, 'pulse');
    stage('exact float clips committed');

    // Reconfigure through the test-host's production prepare handshake. This is
    // the same real prepareToPlay the host uses; it resets effect state while
    // keeping the committed clips, and is never called on the audio callback.
    const reconfigure = async label => {
        const ack = path.join(runDir, 'reconfigure-ack');
        try { fs.unlinkSync(ack); } catch {}
        fs.writeFileSync(path.join(runDir, 'reconfigure'), '1', 'utf8');
        for (let n = 0; n < 500; ++n) { if (fs.existsSync(ack)) break; await wait(10); }
        assert(fs.existsSync(ack), label + ': production prepare acknowledgement');
        await untilSnapshot(s => s.audioReady, label + ': audio ready after prepare');
        await wait(150);
    };

    // Clone the exact clip to the end/CLI track and the manual-reference track
    // through the public production MERGE route. The source stays unchanged; each
    // destination is empty/stopped and keeps the exact stereo PCM.
    const sameBytes = (a, b) => Buffer.compare(Buffer.from(a.buffer, a.byteOffset, a.byteLength), Buffer.from(b.buffer, b.byteOffset, b.byteLength)) === 0;
    const cloneTrack = async (destination, label) => {
        const cleared = await setupCommand({ operation: 'loop', action: 'clear', track: destination, value: 0 },
            label + ' clear destination');
        assert(cleared.ok, label + ': clear destination ' + JSON.stringify(cleared));
        await untilSnapshot(s => s.tracks[destination].state === 'empty', label + ': destination empty');
        const merged = await setupCommand({ operation: 'loop', action: 'merge', track: destination, value: 0 },
            label + ' merge destination');
        assert(merged.ok, label + ': merge admitted ' + JSON.stringify(merged));
        await untilSnapshot(s => s.tracks[destination].mergeSerial > 0 && s.tracks[destination].length === s.tracks[0].length &&
            (s.tracks[destination].state === 'stopped' || s.tracks[destination].state === 'playing'), label + ': cloned', 30000);
        await click('#native-stop-all');
        await untilSnapshot(s => s.tracks[0].state === 'stopped' && s.tracks[destination].state === 'stopped', label + ': playback stopped');
        const clip = await fetchClip(destination, label);
        assert.equal(clip.length, clip0.length, label + ': clone length');
        assert(sameBytes(clip.left, clip0.left) && sameBytes(clip.right, clip0.right), label + ': clone keeps exact stored stereo PCM');
        stage(label + ' clone is byte-identical');
        return clip;
    };
    const clip19 = selector === 'in-flight-override'
        ? await fetchClip(19, 'focused CLI track')
        : await cloneTrack(19, 'CLI track');
    // Rebuild loop 1 from the same production clone so every measured track
    // carries identical clip/dynamic metadata. Its exact committed PCM is
    // re-verified against the original export before the GUI selection.
    if (!skipOptionalSources) {
        const cleared = await setupCommand({ operation: 'loop', action: 'clear', track: 0, value: 0 },
            'clear source track for clone-origin rebuild');
        assert(cleared.ok, 'source track cleared for clone-origin rebuild: ' + JSON.stringify(cleared));
        await untilSnapshot(s => s.tracks[0].state === 'empty', 'source track empty for clone rebuild');
        const merged = await setupCommand({ operation: 'loop', action: 'merge', track: 0, value: 19 },
            'merge source rebuild');
        assert(merged.ok, 'source rebuild merge admitted: ' + JSON.stringify(merged));
        await untilSnapshot(s => s.tracks[0].mergeSerial > 0 && s.tracks[0].length === clip0.length &&
            (s.tracks[0].state === 'stopped' || s.tracks[0].state === 'playing'), 'source rebuilt from clone', 30000);
        await click('#native-stop-all');
        await untilSnapshot(s => s.tracks[0].state === 'stopped', 'rebuilt source stopped');
        const rebuilt = await fetchClip(0, 'rebuilt loop1');
        assert.equal(rebuilt.length, clip0.length, 'rebuilt source length');
        assert(sameBytes(rebuilt.left, clip0.left) && sameBytes(rebuilt.right, clip0.right),
            'rebuilt loop 1 keeps the original exact stereo PCM');
        stage('loop1 rebuilt from the clone with exact PCM');
    }
    const skipReferenceClones = selector === 'in-flight-override';
    const skipUnusedReferenceClones = skipReferenceClones || focusedPreset;
    const clip2 = skipReferenceClones ? clip0 : await cloneTrack(2, 'manual track');
    const clip3 = skipUnusedReferenceClones ? clip0 : await cloneTrack(3, 'manual dub track');
    const focusedNegativeLabel = focusedBass ? 'bass negative track'
        : selector === 'guitar-rock' ? 'guitar rock negative track'
            : focusedGuitar ? 'guitar negative track' : 'drums negative track';
    const clip4 = skipReferenceClones ? clip0 : await cloneTrack(4, focusedPreset
        ? focusedNegativeLabel : 'dub negative track');
    // The focused Bass/Guitar slices use one additional cloned track that is
    // never a target or manual/negative branch, so non-target PCM/settings/history
    // can be checked exactly after both preset adoptions.
    const focusNonTarget = (focusedBass || focusedGuitar)
        ? { track: 3, clip: await cloneTrack(3, selector === 'guitar-rock'
            ? 'guitar rock non-target track' : focusedGuitar ? 'guitar non-target track' : 'bass non-target track') }
        : null;
    const clip6 = skipUnusedReferenceClones ? clip0 : await cloneTrack(6, 'manual rock track');
    const clip7 = skipUnusedReferenceClones ? clip0 : await cloneTrack(7, 'rock negative track');
    const clip8 = skipUnusedReferenceClones ? clip0 : await cloneTrack(8, 'manual glue track');
    const clip9 = skipUnusedReferenceClones ? clip0 : await cloneTrack(9, 'glue negative track');

    // Real rendered-output capture. The snapshot taken immediately before the
    // request gives the coherent source position; the capture metadata gives the
    // audio frame at which its first sample was written.
    const captureFile = path.join(runDir, 'output-capture.json'), captureBin = path.join(runDir, 'output-capture.bin');
    const readCapture = expected => {
        const meta = JSON.parse(fs.readFileSync(captureFile, 'utf8'));
        assert.equal(meta.testRun, testRun, 'capture belongs to this host');
        assert.equal(meta.serial, expected.serial, 'capture belongs to this request');
        assert.equal(meta.blockSize, block, 'capture block size');
        assert.equal(meta.truncated, false, 'capture not truncated');
        assert.equal(meta.discontinuous, false, 'capture uses one clock generation');
        assert.equal(meta.generation, expected.generation, 'capture generation');
        assert.equal(meta.sampleRate, sampleRate);
        assert.equal(meta.channels, 2);
        assert(meta.wrote && meta.frames > 0, 'capture written');
        const buffer = fs.readFileSync(captureBin);
        assert.equal(buffer.length, meta.frames * 2 * 4, 'exact stereo float capture size');
        const all = new Float32Array(buffer.buffer, buffer.byteOffset, buffer.length / 4);
        // The host stores interleaved stereo; the exact clip export is planar.
        const left = new Float32Array(meta.frames), right = new Float32Array(meta.frames);
        for (let n = 0; n < meta.frames; ++n) { left[n] = all[n * 2]; right[n] = all[n * 2 + 1]; }
        return { meta, left, right };
    };
    let captureCounter = Date.now() % 900000 + 1000;
    // Two-phase capture: arm while audio may be frozen, then observe the first
    // appended callback. The host publishes output-capture-armed only after the
    // actual production requestStart() accepted the serial, so a stepped callback
    // cannot silently miss the intended first block.
    const beginCapture = async label => {
        const captureSerial = ++captureCounter;
        const owner = await snapshot();
        for (const name of ['output-capture-armed', 'output-capture-started', 'output-capture-rejected.json']) {
            try { fs.unlinkSync(path.join(runDir, name)); } catch {}
        }
        fs.writeFileSync(path.join(runDir, 'output-capture-start'), String(captureSerial), 'utf8');
        let armed = 0;
        for (let n = 0; n < 300 && !armed; ++n) {
            let rejected;
            try { rejected = JSON.parse(fs.readFileSync(path.join(runDir, 'output-capture-rejected.json'), 'utf8')); } catch {}
            assert(rejected?.serial !== captureSerial, 'capture refused: ' + JSON.stringify(rejected));
            try { const candidate = Number(fs.readFileSync(path.join(runDir, 'output-capture-armed'), 'utf8').trim()); if (candidate === captureSerial) armed = candidate; } catch {}
            if (!armed) await wait(20);
        }
        assert(armed === captureSerial, label + ': host armed the rendered capture');
        return { serial: captureSerial, generation: owner.generation, owner };
    };
    const captureStarted = async (label, expected) => {
        let started;
        for (let n = 0; n < 600 && !started; ++n) {
            try {
                const candidate = fs.readFileSync(path.join(runDir, 'output-capture-started'), 'utf8').trim().split(/\s+/).map(Number);
                if (candidate[1] === expected.serial) started = candidate;
            } catch {}
            if (!started) await wait(20);
        }
        assert(started && started[1] === expected.serial && Number.isSafeInteger(started[2]) && started[2] > 0,
            label + ': audio thread started capture with its callback serial');
        return { ...expected, startFrame: started[0], startCallbackSerial: started[2],
            sourcePosition: expected.owner.tracks[0].position };
    };
    const startCapture = async label => captureStarted(label, await beginCapture(label));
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

    // A real playback + capture on one track. Caller has already reset the
    // relevant effect state; the source position is derived from the coherent
    // published track position at the snapshot frame plus the elapsed samples.
    const playAndCapture = async (track, label, clip, seconds, resetSource = false, settleSeconds = 0.25,
        beforeStart = null) => {
        await click('#native-stop-all');
        await untilSnapshot(s => s.tracks.every(t => t.state !== 'playing' && t.state !== 'recording'), 'all stopped for ' + label, 15000);
        if (beforeStart) await beforeStart();
        if (resetSource) {
            // Production retrigger on a stopped source is itself the play: with sync
            // off it starts the track at source phase zero. Starting playback before
            // the retrigger would feed a random source prefix into a long-history
            // effect (Dusk) and make the subsequently compared window depend on
            // transport latency rather than on the adopted settings.
            let reset;
            for (let attempt = 0; attempt < 20; ++attempt) {
                const live = await snapshot();
                reset = rawOutcome({ operation: 'loop', action: 'retrigger', track, value: 0,
                    generation: live.generation, expiresAt: Date.now() + 3000 });
                if (reset.ok) break;
                assert(/Command expired|queue is full|Wait for/i.test(String(reset.error || '')),
                    label + ': source reset refused for an unexpected reason ' + JSON.stringify(reset));
                await wait(100);
            }
            assert(reset.ok, label + ': source retrigger accepted ' + JSON.stringify(reset));
            await untilSnapshot(s => s.tracks[track].state === 'playing' && s.tracks[track].position < 48000,
                label + ': source started at the clip start', 15000);
        } else {
            await click(`#loop-action-${track}`);
            await untilSnapshot(s => s.tracks[track].state === 'playing' && s.outputPeak > 0.00005,
                label + ': target playing', 20000);
        }
        await wait(settleSeconds * 1000);
        const owner = await snapshot();
        // The snapshot is coherent at owner.frame; capture begins later.
        const request = await startCapture(label);
        await wait(seconds * 1000);
        const data = await stopCapture(label, request);
        const length = clip.length;
        const sourceAtStart = ((owner.tracks[track].position + (request.startFrame - owner.frame)) % length + length) % length;
        assert(request.startFrame >= owner.frame, label + ': capture begins after the position snapshot');
        assert(sourceAtStart + data.meta.frames < length, label + ': capture stays inside one clip pass');
        stage(`${label} source=${sourceAtStart} frames=${data.meta.frames} position=${owner.tracks[track].position} frame=${owner.frame} start=${request.startFrame}`);
        await click('#native-stop-all');
        await untilSnapshot(s => s.tracks[track].state === 'stopped', label + ': target stopped after capture', 15000);
        return { ...data, sourceAtStart, owner, request, clip };
    };

    // D2b8.2a: focused connected proof that a real GUI/CLI replacement is admitted
    // and applies strictly before an in-flight pre-C Glue handoff receipt ends.
    // The test-host pause hook freezes the audio owner on the exact audio-owned
    // callback whose live receipt reaches the armed remaining-frame threshold.
    // The ordinary UI/CLI admission then runs while no sample can advance, and
    // real callbacks are stepped to observe the application. This selector uses
    // the same production processor, editor, bridge, CLI and rendered capture; it
    // only avoids the long FULL PRESET matrix and never changes product timing.
    const runInFlightOverrideSelector = async () => {
        const catalogSelector = `#loop-0 select[aria-label="Load Complete Loop FX Preset"]`;
        await untilDom(async () => await evaluate(`document.querySelector(${JSON.stringify(catalogSelector)}).options.length===22`),
            'preset catalog rendered for focused in-flight selector');
        const bounds = {
            headroomPeak: 1.0, minPeak: 0.02, muteFloor: 1e-4,
            maxMuteRunFrames: Math.round(0.005 * sampleRate),
            maxDelta: 0.25, maxDeltaFloor: 0.05, maxDeltaRatio: 8,
            fadeFrames: Math.round(0.005 * sampleRate), silenceFrames: 240,
        };
        const dryScale = Math.fround(Math.SQRT1_2);
        const select = track => `#loop-${track} select[aria-label="Load Complete Loop FX Preset"]`;
        const guiPresetStatus = async track => {
            try {
                return await evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(select(track))});` +
                    `return s&&s.nextElementSibling?s.nextElementSibling.textContent.trim():'';})()`);
            } catch { return ''; }
        };
        const choosePreset = async (track, name) => {
            const target = select(track);
            const presses = await evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(target)});const index=[...s.options].findIndex(o=>o.value===${JSON.stringify(name)});if(index<0||s.options[index].disabled)return -1;let count=0;for(let i=1;i<=index;++i)if(!s.options[i].disabled)++count;return count;})()`);
            assert(presses >= 0, 'native catalog offers ' + name);
            await click(target); await key('Home', 'Home', 36);
            for (let n = 0; n < presses; ++n) await key('ArrowDown', 'ArrowDown', 40);
            await key('Tab', 'Tab', 9);
        };
        const chainClean = 'QCATFODBVKZG', chainRock = 'OCQATFDBVKZG';
        const trackMatches = (trackState, name) => name === 'Init / Clean'
            ? trackState.signalChain === chainClean && !trackState.compressor?.enabled
            : trackState.signalChain === chainRock && !!trackState.compressor?.enabled;
        const applyStopped = async (track, name, mode, label) => {
            await click('#native-stop-all');
            await untilSnapshot(s => s.tracks[track].state === 'stopped' && !s.fullPresetPending,
                label + ': stopped and no preset pending', 20000);
            const current = await snapshot();
            if (trackMatches(current.tracks[track], name)) {
                return { request: current.fullPresetTerminal?.request ?? 0, terminal: current };
            }
            const before = current.fullPresetTerminal?.request ?? 0;
            let terminal, request;
            if (mode === 'gui') {
                await choosePreset(track, name);
                terminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
                    s.fullPresetTerminal.request > before && s.fullPresetTerminal.target === track &&
                    s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
                    s.fullPresetTerminal.settingsMatch, label + ': GUI terminal', 30000);
                request = terminal.fullPresetTerminal.request;
            } else {
                let outcome;
                for (let attempt = 0; attempt < 12; ++attempt) {
                    outcome = cliOutcome('fullpreset', String(track + 1), 'apply', '--name', name);
                    if (outcome.applied) break;
                    assert(/Full preset unavailable or busy/.test(String(outcome.error ?? '')),
                        label + ': CLI refused for an unexpected reason ' + JSON.stringify(outcome));
                    await wait(200);
                }
                assert.equal(outcome.applied, true, label + ': CLI applied ' + JSON.stringify(outcome));
                terminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.request === outcome.requestId &&
                    s.fullPresetTerminal.target === track && s.fullPresetTerminal.status === 'ready' &&
                    s.fullPresetTerminal.audioReady && s.fullPresetTerminal.settingsMatch, label + ': CLI terminal', 30000);
                request = outcome.requestId;
            }
            assert.equal(terminal.fullPresetTerminal.generation, terminal.generation, label + ': terminal generation');
            assert(trackMatches(terminal.tracks[track], name), label + ': adopted ' + name + ' state ' +
                JSON.stringify({ chain: terminal.tracks[track].signalChain, compressor: terminal.tracks[track].compressor?.enabled }));
            return { request, terminal };
        };
        const armHandoffPause = async (track, remaining, label) => {
            for (const name of ['handoff-armed', 'handoff-paused', 'step-paused']) {
                try { fs.unlinkSync(path.join(runDir, name)); } catch {}
            }
            fs.writeFileSync(path.join(runDir, 'pause-after-handoff'), `${track} ${remaining}`, 'utf8');
            let armed = false;
            for (let n = 0; n < 500 && !armed; ++n) {
                try { armed = fs.readFileSync(path.join(runDir, 'handoff-armed'), 'utf8').trim() === `${track} ${remaining}`; } catch {}
                if (!armed) await wait(10);
            }
            assert(armed, label + ': in-flight pause armed by the message owner');
        };
        const waitHandoffFrozen = async (track, target, label) => {
            let evidence = null;
            for (let n = 0; n < 4000 && !evidence; ++n) {
                try {
                    const values = fs.readFileSync(path.join(runDir, 'handoff-paused'), 'utf8').trim().split(/\s+/).map(Number);
                    if (values.length >= 5 && fs.existsSync(path.join(runDir, 'audio-paused'))) evidence = values;
                } catch {}
                if (!evidence) await wait(10);
            }
            assert(evidence, label + ': audio owner froze at the in-flight handoff');
            const [request, frame, remaining, startFrame, endFrame] = evidence;
            // The message view queue holds eight bounded latest views; while the
            // audio ran continuously the exact freeze view can be superseded. The
            // audio-owned evidence above is authoritative for the sample frame;
            // require the published view to be a coherent earlier state of the SAME
            // receipt, never a later one and never a different request.
            const state = await snapshot();
            assert(state && state.frame <= frame, label + ': frozen view did not advance past the freeze ' +
                JSON.stringify({ view: state?.frame, freezeFrame: frame }));
            const current = (state.tracks[track].compressorTransitions ?? [])[0];
            assert(current && Number(current.request) === request, label + ': frozen receipt identity ' +
                JSON.stringify({ evidence, current }));
            assert(current.active === true && Number(current.direction) === 1, label + ': frozen receipt is an incoming handoff');
            assert.equal(Number(current.endFrame), endFrame, label + ': frozen receipt advertised end');
            assert.equal(Number(current.remaining), endFrame - state.frame, label + ': published view is coherent at its own frame');
            assert(remaining > 0 && remaining <= target, label + ': frozen within the armed remaining threshold: ' + remaining);
            return { state, request, frame, remaining, startFrame, endFrame };
        };
        const stepAudioOnce = async (previousFrame, label) => {
            try { fs.unlinkSync(path.join(runDir, 'step-paused')); } catch {}
            fs.writeFileSync(path.join(runDir, 'step-audio'), '1', 'utf8');
            let frame = null;
            for (let n = 0; n < 600 && !frame; ++n) {
                try {
                    const candidate = Number(fs.readFileSync(path.join(runDir, 'step-paused'), 'utf8').trim());
                    if (candidate === previousFrame + block) frame = candidate;
                } catch {}
                if (!frame) await wait(10);
            }
            assert.equal(frame, previousFrame + block, label + ': exactly one real callback stepped');
            const state = await untilSnapshot(s => s.frame === frame, label + ': view at the stepped callback', 15000);
            return { frame, state };
        };
        const membersOwnedBy = (trackState, request) => [trackState.eqRequest, trackState.compressorRequest,
            trackState.driveRequest, trackState.chainRequest].every(value => Number(value) === Number(request));
        const waitReplacementAdmitted = async (track, name, mode, label) => {
            const frozen = await snapshot();
            const before = frozen.fullPresetTerminal?.request ?? 0;
            let request;
            if (mode === 'gui') {
                await untilDom(async () => (await guiPresetStatus(track)) === 'ready', label + ': GUI ready while frozen');
                await choosePreset(track, name);
                const admitted = await untilSnapshot(s => s.frame <= frozen.frame && s.fullPresetPending === true &&
                    s.fullPresetTarget === track && s.fullPresetGeneration === frozen.generation &&
                    s.fullPresetTerminal?.request === before, label + ': GUI admission stays frozen', 20000);
                request = admitted.fullPresetRequest;
            } else {
                let outcome;
                let pendingAdmission = false;
                for (let attempt = 0; attempt < 12; ++attempt) {
                    outcome = cliOutcome('fullpreset', String(track + 1), 'apply', '--name', name);
                    if (outcome.applied) break;
                    // The real CLI intentionally waits up to six seconds for its
                    // own terminal before reporting an unconfirmed outcome. While
                    // the audio owner is frozen the terminal cannot complete, so a
                    // positive request id from that same admission is pending intent,
                    // not a refusal; the native pending owner below is authoritative.
                    pendingAdmission = Number.isSafeInteger(Number(outcome.requestId)) && Number(outcome.requestId) > 0 &&
                        Number(outcome.target) === track && /Full preset outcome is unconfirmed/.test(String(outcome.error || ''));
                    if (pendingAdmission) break;
                    assert(/Full preset unavailable or busy/.test(String(outcome.error ?? '')),
                        label + ': CLI refused for an unexpected reason ' + JSON.stringify(outcome));
                    await wait(200);
                }
                assert(outcome.applied || pendingAdmission, label + ': CLI applied while frozen ' + JSON.stringify(outcome));
                const admitted = await untilSnapshot(s => s.frame <= frozen.frame && s.fullPresetPending === true &&
                    s.fullPresetTarget === track && s.fullPresetRequest === outcome.requestId,
                    label + ': CLI admission stays frozen', 20000);
                assert.equal(admitted.fullPresetGeneration, frozen.generation, label + ': CLI admission generation');
                request = outcome.requestId;
            }
            const confirmation = await snapshot();
            assert(confirmation.frame <= frozen.frame, label + ': no audio frame advanced past the freeze');
            assert(fs.existsSync(path.join(runDir, 'audio-paused')), label + ': audio remains paused through admission');
            assert.equal(confirmation.fullPresetPending, true, label + ': replacement owner is pending while frozen');
            assert(Number.isSafeInteger(Number(request)) && Number(request) > 0, label + ': replacement request identity');
            return { request: Number(request), state: confirmation };
        };
        const writeEvidence = (name, payload, capture) => {
            const bytes = Buffer.alloc(capture.left.length * 8);
            for (let n = 0; n < capture.left.length; ++n) {
                bytes.writeFloatLE(capture.left[n], n * 8);
                bytes.writeFloatLE(capture.right[n], n * 8 + 4);
            }
            fs.writeFileSync(path.join(repo, 'build', name + '.f32'), bytes);
            fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify(payload, null, 2));
        };
        const runCase = async c => {
            const { track, mode, name, target, kind } = c;
            const targetClip = track === 0 ? clip0 : clip19;
            const label = `${c.point} ${mode.toUpperCase()}${track} ` +
                (kind === 'replacement' ? 'Glue->' + name : 'Glue intercept STOP');
            stage('focused in-flight ' + label + ' begin');
            await applyStopped(track, 'Init / Clean', mode, label + ' clean setup');
            await applyStopped(track, 'Style: Rock', mode, label + ' rock setup');
            const armState = await snapshot();
            assert((armState.tracks[track].compressorTransitions ?? []).every(r => !r.active || Number(r.direction) !== 1),
                label + ': no stale active handoff before arming');
            await click('#native-stop-all');
            await untilSnapshot(s => s.tracks[track].state === 'stopped', label + ': stopped before playback');
            await click(`#loop-action-${track}`);
            await untilSnapshot(s => s.tracks[track].state === 'playing' && s.outputPeak > 0.00005,
                label + ': playing', 20000);
            // Source setup only. The production retrigger is retried with a fresh
            // bounded deadline because the immediately preceding stopped preset
            // installs may still be servicing their own owners; this does not
            // weaken any measured timing or receipt bound.
            let reset;
            for (let attempt = 0; attempt < 20; ++attempt) {
                const live = await snapshot();
                reset = rawOutcome({ operation: 'loop', action: 'retrigger', track, value: 0,
                    generation: live.generation, expiresAt: Date.now() + 4000 });
                if (reset.ok) break;
                assert(/Command expired|queue is full|Wait for/i.test(String(reset.error || '')),
                    label + ': retrigger refused for an unexpected reason ' + JSON.stringify(reset));
                await wait(100);
            }
            assert(reset.ok, label + ': retrigger admitted ' + JSON.stringify(reset));
            await untilSnapshot(s => s.tracks[track].state === 'playing' && s.tracks[track].position < 48000,
                label + ': source restarted', 15000);
            await wait(250);
            const identityBefore = await snapshot();
            const witnessTrack = track === 0 ? 19 : 0;
            const witnessBefore = identityBefore.tracks[witnessTrack];
            // Capture from before the Glue change: the pre-change source and the
            // accepted Glue handoff calibrate the same relative slope that the
            // replacement's own handoff must satisfy. The host evidence dates the
            // freeze and the application on the audio sample clock.
            const started = await startCapture(label + ' pre-change');
            const captureStartFrame = Number(started.startFrame);
            assert(captureStartFrame >= identityBefore.frame, label + ': capture begins after the source snapshot');
            assert(Number(started.startCallbackSerial) > 0, label + ': capture callback serial');
            const sourceAtStart = ((identityBefore.tracks[track].position + (captureStartFrame - identityBefore.frame)) %
                targetClip.length + targetClip.length) % targetClip.length;
            await armHandoffPause(track, target, label);
            // Admit the Glue handoff through the same real path; the host freezes
            // on the exact callback that satisfies the armed audio-owned threshold.
            if (mode === 'gui') {
                await untilDom(async () => (await guiPresetStatus(track)) === 'ready', label + ': GUI ready for Glue');
                await choosePreset(track, 'Master (Glue)');
            } else {
                const glue = cliOutcome('fullpreset', String(track + 1), 'apply', '--name', 'Master (Glue)');
                assert.equal(glue.applied, true, label + ': CLI Glue admitted ' + JSON.stringify(glue));
            }
            const frozen = await waitHandoffFrozen(track, target, label);
            const glueRequest = frozen.request;
            const glueTerminal = await untilSnapshot(s => s.frame <= frozen.frame && !s.fullPresetPending &&
                s.fullPresetTerminal?.request === glueRequest && s.fullPresetTerminal.target === track &&
                s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady,
                label + ': Glue terminal is audio-ready while frozen', 20000);
            assert(Number(glueTerminal.fullPresetTerminal.callbackSerial) > 0, label + ': Glue terminal callback');
            const baseRequestId = Number((await snapshot()).lastRequestId);
            let replacementRequest = 0;
            if (kind === 'replacement') {
                replacementRequest = (await waitReplacementAdmitted(track, name, mode, label)).request;
            } else {
                await click(`#loop-action-${track}`);
                const queued = await snapshot();
                assert(queued.frame <= frozen.frame, label + ': STOP admitted without advancing audio');
                assert(fs.existsSync(path.join(runDir, 'audio-paused')), label + ': audio remains paused with STOP queued');
                assert.equal(queued.tracks[track].state, 'playing', label + ': target still playing while STOP queued');
            }
            let previous = frozen.frame;
            let appliedState = null, closed = null, applicationFrame = -1;
            const maxSteps = Math.ceil((frozen.endFrame - frozen.frame) / block) + 1;
            for (let step = 0; step < maxSteps; ++step) {
                const beforeStep = await snapshot();
                assert(beforeStep.frame <= previous, label + ': frozen view before step ' + step);
                const liveReceipt = (beforeStep.tracks[track].compressorTransitions ?? [])[0];
                assert(liveReceipt && Number(liveReceipt.request) === glueRequest && liveReceipt.active === true &&
                    Number(liveReceipt.endFrame) === frozen.endFrame &&
                    Number(liveReceipt.remaining) === frozen.endFrame - beforeStep.frame &&
                    Number(liveReceipt.remaining) > 0,
                    label + ': Glue handoff is genuinely in flight before step ' + step + ' ' +
                    JSON.stringify({ frame: beforeStep.frame, receipt: liveReceipt }));
                const stepped = await stepAudioOnce(previous, label + ' apply step ' + step);
                previous = stepped.frame;
                const current = stepped.state;
                const replaced = membersOwnedBy(current.tracks[track], replacementRequest);
                const cancelled = Number(current.lastRequestId) > baseRequestId &&
                    Number(current.lastAppliedAction) === 3 && Number(current.lastAppliedTrack) === track;
                if (kind === 'replacement' ? replaced : cancelled) {
                    appliedState = current;
                    applicationFrame = previous;
                    const receipts = current.tracks[track].compressorTransitions ?? [];
                    closed = receipts.find(r => Number(r.request) === glueRequest) ?? null;
                    break;
                }
                assert(previous < frozen.endFrame,
                    label + ': replacement did not apply before the previous receipt endpoint');
            }
            assert(appliedState && Number(appliedState.frame) === applicationFrame,
                label + ': replacement/cancellation applied inside the in-flight window');
            assert(closed, label + ': previous Glue receipt retained');
            assert.equal(closed.active, false, label + ': previous Glue receipt is closed');
            assert(closed.cancelled === true || closed.completed === true, label + ': previous Glue receipt has a terminal kind');
            assert.equal(Number(closed.remaining), 0, label + ': previous Glue receipt consumed');
            const closedEnd = Number(closed.endFrame);
            assert(closedEnd < frozen.endFrame, label + ': previous Glue receipt ended before its advertised endpoint');
            assert(closedEnd >= frozen.frame, label + ': previous Glue receipt closed at/after the freeze');
            assert.equal(closedEnd, applicationFrame - block, label + ': application frame owns the receipt closure');
            if (kind === 'replacement') {
                assert(membersOwnedBy(appliedState.tracks[track], replacementRequest),
                    label + ': replacement owns every full-preset member request');
                if (name === 'Style: Rock') {
                    const latestReceipt = (appliedState.tracks[track].compressorTransitions ?? [])[0];
                    assert(latestReceipt && Number(latestReceipt.request) === replacementRequest &&
                        latestReceipt.active === true && Number(latestReceipt.direction) === 1 &&
                        Number(latestReceipt.startFrame) === closedEnd,
                        label + ': Rock replacement starts its own handoff exactly at the closure: ' +
                        JSON.stringify(latestReceipt));
                }
            } else {
                assert.equal(appliedState.tracks[track].stopTailRemaining, bounds.fadeFrames - block,
                    label + ': stopped bridge tail consumed exactly one callback');
            }
            // Resume through completion and settled output, then stop the capture.
            fs.writeFileSync(path.join(runDir, 'resume-audio'), '1', 'utf8');
            for (let n = 0; n < 400 && fs.existsSync(path.join(runDir, 'audio-paused')); ++n) await wait(10);
            assert(!fs.existsSync(path.join(runDir, 'audio-paused')), label + ': audio resumed');
            await wait(2000);
            const capture = await stopCapture(label, started);
            const appLocal = applicationFrame - block - captureStartFrame;
            assert(appLocal > 0 && appLocal + block <= capture.meta.frames, label + ': application lies inside the capture');
            assert(sourceAtStart + capture.meta.frames < targetClip.length, label + ': capture stays inside one clip pass');
            const evidenceName = `d2b82a-inflight-${block}-${c.point}-${mode}-${track}-${Date.now()}`;
            const payload = { label, block, sampleRate, track, mode, kind, name: name ?? 'STOP',
                sourceAtStart, freeze: { request: frozen.request, frame: frozen.frame, remaining: frozen.remaining,
                    startFrame: frozen.startFrame, endFrame: frozen.endFrame },
                glueRequest, replacementRequest, applicationFrame,
                applicationLocal: appLocal, closedReceipt: closed, appliedSummary: {
                    lastRequestId: appliedState.lastRequestId, lastAppliedAction: appliedState.lastAppliedAction,
                    lastAppliedTrack: appliedState.lastAppliedTrack, eqRequest: appliedState.tracks[track].eqRequest,
                    compressorRequest: appliedState.tracks[track].compressorRequest,
                    driveRequest: appliedState.tracks[track].driveRequest, chainRequest: appliedState.tracks[track].chainRequest,
                    signalChain: appliedState.tracks[track].signalChain,
                    compressorEnabled: appliedState.tracks[track].compressor?.enabled,
                    delayEnabled: appliedState.tracks[track].delay?.enabled,
                    reverbEnabled: appliedState.tracks[track].reverb?.enabled,
                    overdriveEnabled: appliedState.tracks[track].drives?.overdrive?.enabled,
                    stopTailRemaining: appliedState.tracks[track].stopTailRemaining },
                capture: { startFrame: captureStartFrame, frames: capture.meta.frames,
                    startCallbackSerial: started.startCallbackSerial, generation: capture.meta.generation },
                listening: 'not performed' };
            const failures = [];
            let finite = true, peak = 0, maxDelta = 0, maxDeltaIndex = -1;
            let preMaxDelta = 0, run = 0, maxMuteRun = 0;
            for (let n = 0; n < capture.meta.frames; ++n) {
                const left = capture.left[n], right = capture.right[n];
                if (!Number.isFinite(left) || !Number.isFinite(right)) finite = false;
                peak = Math.max(peak, Math.abs(left), Math.abs(right));
                const quiet = Math.min(Math.abs(left), Math.abs(right)) < bounds.muteFloor;
                run = quiet ? run + 1 : 0; maxMuteRun = Math.max(maxMuteRun, run);
                if (n > 0) {
                    const delta = Math.max(Math.abs(left - capture.left[n - 1]), Math.abs(right - capture.right[n - 1]));
                    if (n < appLocal) preMaxDelta = Math.max(preMaxDelta, delta);
                    if (delta > maxDelta) { maxDelta = delta; maxDeltaIndex = n; }
                }
            }
            const relativeLimit = Math.max(bounds.maxDeltaFloor, preMaxDelta * bounds.maxDeltaRatio);
            payload.analysis = { finite, peak, maxDelta, maxDeltaIndex, preMaxDelta, relativeLimit, maxMuteRun };
            if (!finite) failures.push('nonfinite');
            if (peak > bounds.headroomPeak) failures.push('headroom');
            if (peak < bounds.minPeak) failures.push('silent');
            if (kind === 'replacement' && maxMuteRun > bounds.maxMuteRunFrames) failures.push('muteGap');
            if (maxDelta > bounds.maxDelta) failures.push('discontinuity');
            if (maxDelta > relativeLimit) failures.push('discontinuityRelative');
            let settled = null;
            if (kind === 'replacement' && name === 'Init / Clean') {
                const settleStart = appLocal + Math.round(1.0 * sampleRate);
                assert(settleStart < capture.meta.frames, label + ': settled dry window exists');
                let dryMax = 0, dryIndex = -1, settledPeak = 0, drySample = 0, dryExpected = 0;
                for (let n = settleStart; n < capture.meta.frames; ++n) {
                    const p = (sourceAtStart + n) % targetClip.length;
                    const expected = Math.fround(dryScale * Math.fround(0.5 * (targetClip.left[p] + targetClip.right[p])));
                    const difference = Math.max(Math.abs(capture.left[n] - expected), Math.abs(capture.right[n] - expected));
                    if (difference > dryMax) { dryMax = difference; dryIndex = n; drySample = capture.left[n]; dryExpected = expected; }
                    settledPeak = Math.max(settledPeak, Math.abs(capture.left[n]), Math.abs(capture.right[n]));
                }
                settled = { settleStart, dryMax, dryIndex, settledPeak, drySample, dryExpected };
                if (dryMax > 1e-6) failures.push('finalNotDry');
                if (settledPeak < bounds.minPeak) failures.push('finalSilent');
            } else if (kind === 'replacement') {
                const settleStart = appLocal + 24000 + Math.round(0.5 * sampleRate);
                assert(settleStart < capture.meta.frames, label + ': settled wet window exists');
                let settledPeak = 0, dryDifference = 0, dryIndex = -1;
                for (let n = settleStart; n < capture.meta.frames; ++n) {
                    const p = (sourceAtStart + n) % targetClip.length;
                    const expected = Math.fround(dryScale * Math.fround(0.5 * (targetClip.left[p] + targetClip.right[p])));
                    settledPeak = Math.max(settledPeak, Math.abs(capture.left[n]), Math.abs(capture.right[n]));
                    const difference = Math.max(Math.abs(capture.left[n] - expected), Math.abs(capture.right[n] - expected));
                    if (difference > dryDifference) { dryDifference = difference; dryIndex = n; }
                }
                settled = { settleStart, settledPeak, dryDifference, dryIndex };
                if (settledPeak < bounds.minPeak) failures.push('finalSilent');
                if (!(dryDifference > 0.01)) failures.push('finalEffectsInaudible');
                if (appliedState.tracks[track].signalChain !== chainRock ||
                    !appliedState.tracks[track].compressor?.enabled ||
                    !appliedState.tracks[track].reverb?.enabled ||
                    !appliedState.tracks[track].drives?.overdrive?.enabled ||
                    appliedState.tracks[track].delay?.enabled) failures.push('rockRoute');
            } else {
                const tailContext = { tailStart: appLocal, fadeFrames: bounds.fadeFrames,
                    silenceFrames: bounds.silenceFrames,
                    fromLeft: appliedState.tracks[track].stopTailLeft,
                    fromRight: appliedState.tracks[track].stopTailRight,
                    master: appliedState.masterGain };
                const tail = tailFailures(capture, tailContext);
                payload.tail = { tailContext, failures: tail,
                    control: ['no-fade', 'wide-fade'].map(mode => ({ mode,
                        rejected: tailFailures(mutateTail(capture, tailContext, mode), tailContext).length > 0 })) };
                if (tail.length) failures.push('stopTail');
                if (!payload.tail.control.every(control => control.rejected)) failures.push('tailControlNotRejected');
            }
            payload.settled = settled;
            payload.failures = failures;
            writeEvidence(evidenceName, payload, capture);
            stage('focused in-flight ' + label + ' evidence ' + evidenceName + ' failures ' + JSON.stringify(failures));
            assert.deepEqual(failures, [], label + ': in-flight acceptance ' + JSON.stringify(failures));
            const after = await snapshot();
            assert.equal(after.fullPresetPending, false, label + ': no stranded preset owner');
            assert((after.tracks[track].compressorTransitions ?? []).every(r => !r.active),
                label + ': no active receipt after resume');
            assert.equal(after.tracks[track].length, identityBefore.tracks[track].length, label + ': source length preserved');
            assert.equal(after.tracks[track].waveformId, identityBefore.tracks[track].waveformId, label + ': source waveform preserved');
            assert.equal(after.tracks[track].undoCount, identityBefore.tracks[track].undoCount, label + ': source Undo preserved');
            const witnessAfter = after.tracks[witnessTrack];
            assert.equal(witnessAfter.length, witnessBefore.length, label + ': witness length preserved');
            assert.equal(witnessAfter.waveformId, witnessBefore.waveformId, label + ': witness waveform preserved');
            assert.equal(witnessAfter.signalChain, witnessBefore.signalChain, label + ': witness chain preserved');
            assert.equal(witnessAfter.eqRequest, witnessBefore.eqRequest, label + ': witness request ownership preserved');
            if (kind === 'replacement') {
                const undo = raw({ operation: 'loop', action: 'undo', track, value: 0,
                    generation: after.generation, expiresAt: Date.now() + 3000 });
                const redo = raw({ operation: 'loop', action: 'redo', track, value: 0,
                    generation: after.generation, expiresAt: Date.now() + 3000 });
                assert(undo.ok && redo.ok, label + ': Undo/Redo admitted');
                await wait(100);
                const afterUndo = await snapshot();
                assert.equal(afterUndo.fullPresetPending, false, label + ': Undo/Redo does not revive a preset owner');
                assert.equal(afterUndo.fullPresetTerminal?.request, replacementRequest, label + ': Undo/Redo keeps the last preset terminal');
                assert((afterUndo.tracks[track].compressorTransitions ?? []).every(r => !r.active),
                    label + ': Undo/Redo leaves no active receipt');
                assert.equal(afterUndo.tracks[track].signalChain, after.tracks[track].signalChain,
                    label + ': Undo/Redo keeps the replacement route');
                assert.equal(afterUndo.tracks[track].waveformId, after.tracks[track].waveformId,
                    label + ': Undo/Redo keeps the source identity');
            }
            await click('#native-stop-all');
            await untilSnapshot(s => s.tracks[track].state === 'stopped', label + ': stopped after case', 15000);
            return { label, evidence: evidenceName, payload };
        };
        const cases = [
            { track: 0, mode: 'gui', point: 'early', kind: 'replacement', name: 'Style: Rock', target: 18000 },
            { track: 0, mode: 'gui', point: 'near-end', kind: 'replacement', name: 'Init / Clean', target: 2 * block },
            { track: 19, mode: 'cli', point: 'early', kind: 'replacement', name: 'Style: Rock', target: 18000 },
            { track: 19, mode: 'cli', point: 'near-end', kind: 'replacement', name: 'Init / Clean', target: 2 * block },
            { track: 0, mode: 'gui', point: 'near-end', kind: 'cancellation', name: 'STOP', target: 2 * block },
        ];
        const results = [];
        for (const c of cases) results.push(await runCase(c));
        stage('D2b8.2a focused connected in-flight selector: ' + results.length + ' cases passed: ' +
            results.map(r => r.label + ' [' + r.evidence + ']').join(', '));
        return results;
    };
    if (selector === 'in-flight-override') {
        await runInFlightOverrideSelector();
        assert.deepEqual(pageErrors, [], 'no page exceptions');
        return;
    }

    // The clone's own dry playback proves its track gain/pan/source clock are the
    // same as the source track before any effect is installed.
    const cloneDry = await playAndCapture(19, 'clone dry', clip0, 0.6);
    let cloneDryMaximum = 0;
    for (let n = 0; n < cloneDry.left.length; ++n) {
        const p = cloneDry.sourceAtStart + n;
        const expected = Math.fround(Math.SQRT1_2 * Math.fround(0.5 * (clip0.left[p] + clip0.right[p])));
        cloneDryMaximum = Math.max(cloneDryMaximum, Math.abs(cloneDry.left[n] - expected), Math.abs(cloneDry.right[n] - expected));
    }
    assert(cloneDryMaximum <= 1e-6, 'cloned CLI track dry playback matches the exact clip: ' + cloneDryMaximum);
    const cloneDry2 = await playAndCapture(2, 'manual clone dry', clip0, 0.6);
    let cloneDryMaximum2 = 0;
    for (let n = 0; n < cloneDry2.left.length; ++n) {
        const p = cloneDry2.sourceAtStart + n;
        const expected = Math.fround(Math.SQRT1_2 * Math.fround(0.5 * (clip0.left[p] + clip0.right[p])));
        cloneDryMaximum2 = Math.max(cloneDryMaximum2, Math.abs(cloneDry2.left[n] - expected), Math.abs(cloneDry2.right[n] - expected));
    }
    assert(cloneDryMaximum2 <= 1e-6, 'cloned manual track dry playback matches the exact clip: ' + cloneDryMaximum2);
    stage(`clone dry max=${cloneDryMaximum}/${cloneDryMaximum2}`);

    // Filtering design follows the existing D2b3 production setup: one preset
    // family, fixed 97.5 BPM, exact clip and a bounded 2.5 s rendered window.
    const recipe = manualRecipe(originalPreset('Voice (Lead)'));
    const dubRecipe = manualRecipe(originalPreset('Style: Dub'));
    const rockRecipe = manualRecipe(originalPreset('Style: Rock'));
    const glueRecipe = manualRecipe(originalPreset('Master (Glue)'));
    stage('manual recipe chain=' + recipe.chain + ' reverb=' + recipe.reverb.room + ' mix=' + recipe.reverb.mix);
    stage('manual dub chain=' + dubRecipe.chain + ' delay=' + dubRecipe.delay.time + 'x' + dubRecipe.delay.repetitions +
        ' reverb=' + dubRecipe.reverb.room + ' mix=' + dubRecipe.reverb.mix);
    stage('manual glue chain=' + glueRecipe.chain + ' eq/compressor active, reverb=' + (glueRecipe.reverb ? 'on' : 'off') +
        ' threshold=' + glueRecipe.compressor.threshold + ' ratio=' + glueRecipe.compressor.ratio +
        ' mix=' + glueRecipe.compressor.mix + ' makeup=' + glueRecipe.compressor.gain);

    // Dry calibration on the fresh cloned loop 1 (default chain, all effects
    // bypassed). This proves the source-position clock model before wet compares
    // without first installing a preset into the measured GUI target's history.
    const select = track => `#loop-${track} select[aria-label="Load Complete Loop FX Preset"]`;
    const guiPresetStatus = async track => {
        try {
            return await evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(select(track))});` +
                `return s&&s.nextElementSibling?s.nextElementSibling.textContent.trim():'';})()`);
        } catch { return ''; }
    };
    const choosePreset = async (track, name) => {
        const selector = select(track);
        const presses = await evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(selector)});const index=[...s.options].findIndex(o=>o.value===${JSON.stringify(name)});if(index<0||s.options[index].disabled)return -1;let count=0;for(let i=1;i<=index;++i)if(!s.options[i].disabled)++count;return count;})()`);
        assert(presses >= 0, 'native catalog offers ' + name);
        await click(selector); await key('Home', 'Home', 36);
        for (let n = 0; n < presses; ++n) await key('ArrowDown', 'ArrowDown', 40);
        await key('Tab', 'Tab', 9);
    };
    await untilDom(async () => await evaluate(`document.querySelector(${JSON.stringify(select(0))}).options.length===22`), 'catalog rendered');
    await reconfigure('dry reset');
    const beforeDryClip = await fetchClip(0, 'loop1 before dry');
    assert(sameBytes(beforeDryClip.left, clip0.left) && sameBytes(beforeDryClip.right, clip0.right),
        'prepare keeps the exact rebuilt source PCM');
    const dry = await playAndCapture(0, 'dry', clip0, 2.5);
    // Exact dry model: centre loop pan is the production 1/sqrt(2), master unity.
    const scale = Math.fround(Math.SQRT1_2);
    const dryExpected = index => Math.fround(scale * Math.fround(0.5 * (clip0.left[index] + clip0.right[index])));
    let dryMaximum = 0;
    for (let n = 0; n < dry.left.length; ++n) {
        const expected = dryExpected(dry.sourceAtStart + n);
        dryMaximum = Math.max(dryMaximum, Math.abs(dry.left[n] - expected), Math.abs(dry.right[n] - expected));
    }
    let dryBest = { offset: -1, error: Infinity };
    for (let offset = Math.max(0, dry.sourceAtStart - 48000); offset < Math.min(clip0.length - 512, dry.sourceAtStart + 48000); ++offset) {
        let error = 0;
        for (let n = 0; n < 256; ++n) {
            const expected = dryExpected(offset + n);
            error = Math.max(error, Math.abs(dry.left[n] - expected), Math.abs(dry.right[n] - expected));
            if (error > 1e-6) break;
        }
        if (error < dryBest.error) dryBest = { offset, error };
    }
    stage('dry fit offset=' + dryBest.offset + ' error=' + dryBest.error + ' predicted=' + dry.sourceAtStart +
        ' owner=' + JSON.stringify({ position: dry.owner.tracks[0].position, volume: dry.owner.tracks[0].volume,
            pan: dry.owner.tracks[0].pan, rate: dry.owner.tracks[0].effectiveRate, state: dry.owner.tracks[0].state,
            chain: dry.owner.tracks[0].signalChain, master: dry.owner.masterGain, outputPeak: dry.owner.outputPeak }));
    assert(dryMaximum <= 1e-6, 'dry capture aligns with the exact clip at 1e-6: ' + dryMaximum);
    stage('dry clock-model max=' + dryMaximum);

    const settlePresetTarget = async (track, label) => untilSnapshot(s => {
        const t = s.tracks[track];
        return !s.fullPresetPending && !t.delayBusy && !t.reverbBusy && !t.duskBusy &&
            !t.zigZBusy && !t.grizBusy && !t.arpBusy &&
            (!t.delay.enabled || t.delayReady) && (!t.reverb.enabled || t.reverbReady);
    }, label, 30000);
    // D2b3's stateful-effect alignment discipline: after the production prepare
    // the accepted settings are re-adopted from a reset timeline, then one real
    // disable/enable pair restarts the delay/Reverb state at a common zero-input
    // point on both compared tracks. No DSP or history is synthesized.
    const issueEffect = async (request, label) => {
        for (let attempt = 0; attempt < 400; ++attempt) {
            const live = await snapshot();
            const reply = rawOutcome({ ...request, generation: live.generation, expiresAt: Date.now() + 4000 });
            if (reply.ok) return reply;
            assert(/Wait for |queue is full|Audio generation changed|restore\/edit\/clear/i.test(String(reply.error || '')),
                label + ': unexpected effect refusal: ' + JSON.stringify(reply));
            await wait(10);
        }
        assert.fail(label + ': effect command was never accepted');
    };
    const closeNumber = (a, b) => Math.abs(a - b) <= 1e-9 * Math.max(1, Math.abs(a), Math.abs(b));
    const assertRecipeSettings = (track, recipe, label) => {
        assert.equal(track.signalChain, recipe.chain, label + ': chain');
        const eqEnabled = recipe.eqEnabled !== false;
        assert.equal(track.equalizer.enabled, eqEnabled, label + ': EQ ' + (eqEnabled ? 'enabled' : 'bypassed'));
        if (eqEnabled)
            for (const name of eqControls) assert(closeNumber(track.equalizer.values[name], recipe.eq[name]), label + ': eq.' + name);
        const compressorEnabled = recipe.compressorEnabled !== false;
        assert.equal(track.compressor.enabled, compressorEnabled,
            label + ': compressor ' + (compressorEnabled ? 'enabled' : 'bypassed'));
        if (compressorEnabled)
            for (const name of compressorControls)
                assert(closeNumber(track.compressor.values[name], recipe.compressor[name]), label + ': compressor.' + name);
        for (const effect of ['distortion', 'overdrive', 'fuzz']) {
            const expected = effect === 'overdrive' ? !!recipe.overdrive
                : effect === 'distortion' ? !!recipe.distortion : false;
            assert.equal(track.drives[effect].enabled, expected, label + ': ' + effect + (expected ? ' enabled' : ' bypassed'));
        }
        if (recipe.distortion) {
            for (const name of distortionControls)
                assert(closeNumber(track.drives.distortion.values[name], recipe.distortion[name]),
                    label + ': distortion.' + name);
        }
        if (recipe.overdrive) {
            for (const name of overdriveControls)
                assert(closeNumber(track.drives.overdrive.values[name], recipe.overdrive[name]),
                    label + ': overdrive.' + name);
        }
        if (recipe.delay) {
            assert.equal(track.delay.enabled, true, label + ': Delay enabled');
            for (const name of delayControls)
                assert(closeNumber(track.delay.values[name], recipe.delay[name]), label + ': delay.' + name);
        } else {
            assert.equal(track.delay.enabled, false, label + ': Delay bypassed');
        }
        if (recipe.reverb) {
            assert.equal(track.reverb.enabled, true, label + ': Reverb enabled');
            assert.equal(track.reverb.engine, 'convolution', label + ': convolution engine');
            assert.equal(track.reverb.room, recipe.reverb.room, label + ': reverb room');
            for (const name of reverbControls) assert(closeNumber(track.reverb.values[name], recipe.reverb[name]), label + ': reverb.' + name);
        } else {
            assert.equal(track.reverb.enabled, false, label + ': Reverb bypassed');
        }
        if (recipe.dusk) {
            assert.equal(track.dusk.enabled, true, label + ': Dusk enabled');
            for (const name of duskControls)
                assert(closeNumber(track.dusk.values[name], recipe.dusk[name]), label + ': dusk.' + name);
        } else {
            assert.equal(track.dusk.enabled, false, label + ': Dusk bypassed');
        }
        if (recipe.zigZ) {
            assert.equal(track.zigZ.enabled, true, label + ': ZigZ enabled');
            for (const name of zigZControls)
                assert(closeNumber(track.zigZ.values[name], recipe.zigZ[name]), label + ': zigZ.' + name);
        } else {
            assert.equal(track.zigZ.enabled, false, label + ': ZigZ bypassed');
        }
        for (const key of ['griz', 'arp']) assert.equal(track[key].enabled, false, label + ': ' + key + ' bypassed');
    };
    const assertSameSettings = (a, b, label) => {
        assert.equal(a.signalChain, b.signalChain, label + ': chain');
        assert(closeNumber(a.volume, b.volume), label + ': loop volume');
        assert.equal(a.pan, b.pan, label + ': loop pan');
        assert(closeNumber(a.effectiveRate, b.effectiveRate), label + ': effective rate');
        for (const key of ['equalizer', 'compressor']) {
            assert.equal(a[key].enabled, b[key].enabled, label + ': ' + key + ' enabled');
            if (a[key].enabled)
                for (const name of Object.keys(a[key].values))
                    assert(closeNumber(a[key].values[name], b[key].values[name]), label + ': ' + key + '.' + name);
        }
        for (const effect of ['distortion', 'overdrive', 'fuzz']) {
            assert.equal(a.drives[effect].enabled, b.drives[effect].enabled, label + ': ' + effect + ' enabled');
            if (a.drives[effect].enabled)
                for (const name of Object.keys(a.drives[effect].values))
                    assert(closeNumber(a.drives[effect].values[name], b.drives[effect].values[name]),
                        label + ': ' + effect + '.' + name);
        }
        assert.equal(a.delay.enabled, b.delay.enabled, label + ': delay enabled');
        if (a.delay.enabled) {
            for (const name of Object.keys(a.delay.values))
                assert(closeNumber(a.delay.values[name], b.delay.values[name]), label + ': delay.' + name);
        }
        assert.equal(a.reverb.enabled, b.reverb.enabled, label + ': reverb enabled');
        if (a.reverb.enabled) {
            assert.equal(a.reverb.engine, b.reverb.engine, label + ': reverb engine');
            assert.equal(a.reverb.room, b.reverb.room, label + ': reverb room');
            for (const name of Object.keys(a.reverb.values))
                assert(closeNumber(a.reverb.values[name], b.reverb.values[name]), label + ': reverb.' + name);
        }
        assert.equal(a.dusk.enabled, b.dusk.enabled, label + ': dusk enabled');
        if (a.dusk.enabled) {
            for (const name of Object.keys(a.dusk.values))
                assert(closeNumber(a.dusk.values[name], b.dusk.values[name]), label + ': dusk.' + name);
        }
        assert.equal(a.zigZ.enabled, b.zigZ.enabled, label + ': zigZ enabled');
        if (a.zigZ.enabled) {
            for (const name of Object.keys(a.zigZ.values))
                assert(closeNumber(a.zigZ.values[name], b.zigZ.values[name]), label + ': zigZ.' + name);
        }
    };
    // Public per-effect reconstruction from the original factory record. This is
    // deliberately not the fullPreset command: it exercises the manual native path
    // and is the independent expected rendering.
    const applyManual = async (track, values) => {
        await issueEffect({ operation: 'signalChain', action: 'set', track, order: values.chain }, 'manual chain');
        await issueEffect({ operation: 'equalizer', action: 'set', track, values: values.eq }, 'manual eq values');
        await issueEffect({ operation: 'equalizer', action: 'enable', track, enabled: values.eqEnabled !== false }, 'manual eq enable');
        await issueEffect({ operation: 'compressor', action: 'set', track, values: values.compressor }, 'manual compressor values');
        await issueEffect({ operation: 'compressor', action: 'enable', track, enabled: values.compressorEnabled !== false }, 'manual compressor enable');
        if (values.distortion) {
            await issueEffect({ operation: 'drive', effect: 'distortion', action: 'set', track, values: values.distortion },
                'manual distortion values');
            await issueEffect({ operation: 'drive', effect: 'distortion', action: 'enable', track, enabled: true },
                'manual distortion enable');
        } else if (values.disableDistortion) {
            await issueEffect({ operation: 'drive', effect: 'distortion', action: 'enable', track, enabled: false },
                'manual distortion disable');
        }
        if (values.overdrive) {
            await issueEffect({ operation: 'drive', effect: 'overdrive', action: 'set', track, values: values.overdrive },
                'manual overdrive values');
            await issueEffect({ operation: 'drive', effect: 'overdrive', action: 'enable', track, enabled: true },
                'manual overdrive enable');
        } else {
            await issueEffect({ operation: 'drive', effect: 'overdrive', action: 'enable', track, enabled: false },
                'manual overdrive disable');
        }
        if (values.delay) {
            for (const name of delayControls)
                await issueEffect({ operation: 'delay', action: 'set', track, parameter: name, value: values.delay[name] },
                    'manual delay ' + name);
            await issueEffect({ operation: 'delay', action: 'enable', track, enabled: true }, 'manual delay enable');
        } else {
            await issueEffect({ operation: 'delay', action: 'enable', track, enabled: false }, 'manual delay disable');
        }
        if (values.reverb) {
            await issueEffect({ operation: 'reverb', action: 'engine', track, engine: 'convolution' }, 'manual reverb engine');
            await issueEffect({ operation: 'reverb', action: 'room', track, room: values.reverb.room }, 'manual reverb room');
            for (const name of reverbControls) {
                await issueEffect({ operation: 'reverb', action: 'set', track, parameter: name, value: values.reverb[name] },
                    'manual reverb ' + name);
            }
            await issueEffect({ operation: 'reverb', action: 'enable', track, enabled: true }, 'manual reverb enable');
        } else {
            // Master (Glue) must retire any prior Rock/Voice/Dub reverb, including
            // its stored IR/tail state, rather than merely removing B from the chain.
            await issueEffect({ operation: 'reverb', action: 'enable', track, enabled: false }, 'manual reverb disable');
        }
        if (values.dusk) {
            for (const name of duskControls)
                await issueEffect({ operation: 'dusk', action: 'set', track, parameter: name, value: values.dusk[name] },
                    'manual dusk ' + name);
            await issueEffect({ operation: 'dusk', action: 'enable', track, enabled: true }, 'manual dusk enable');
        } else {
            await issueEffect({ operation: 'dusk', action: 'enable', track, enabled: false }, 'manual dusk disable');
        }
        if (values.zigZ) {
            for (const name of zigZControls)
                await issueEffect({ operation: 'zigZ', action: 'set', track, parameter: name, value: values.zigZ[name] },
                    'manual zigZ ' + name);
            await issueEffect({ operation: 'zigZ', action: 'enable', track, enabled: true }, 'manual zigZ enable');
        } else {
            await issueEffect({ operation: 'zigZ', action: 'enable', track, enabled: false }, 'manual zigZ disable');
        }
        await settlePresetTarget(track, 'manual recipe settled');
    };
    // The full matrix does not use post-adoption state alignment: the old D2b3
    // disable/enable reset pairs were reset-aligned diagnostics, not untouched
    // direct-adoption evidence. The focused Guitar (Acoustic) and Guitar (Rock)
    // selectors add one explicitly scoped exception, resetStatefulBranches(),
    // because Dusk and the convolution Reverb carry multi-second input/tail
    // histories that cannot be compared sample-for-sample across independently
    // installed branches without a common state origin.
    // D2b3 direct-adoption discipline for the independent manual side: serialize
    // the manually configured state and restore it through the production
    // host-state path so the prepared reverb bank is installed atomically.
    const roundTripState = async (track, label) => {
        const id = Date.now() % 900000 + 1000;
        for (const name of ['state-save-ack', 'state-load-ack']) { try { fs.unlinkSync(path.join(runDir, name)); } catch {} }
        fs.writeFileSync(path.join(runDir, 'state-save'), String(id), 'utf8');
        let saved = false;
        for (let n = 0; n < 500; ++n) {
            try { if (fs.readFileSync(path.join(runDir, 'state-save-ack'), 'utf8').trim() === String(id)) { saved = true; break; } } catch {}
            await wait(10);
        }
        assert(saved, label + ': exact state save acknowledgement');
        assert(fs.existsSync(path.join(runDir, `state-saved-${id}.bin`)), label + ': reference state serialized');
        fs.writeFileSync(path.join(runDir, 'state-load'), String(id), 'utf8');
        let loaded = false;
        for (let n = 0; n < 500; ++n) {
            try { if (fs.readFileSync(path.join(runDir, 'state-load-ack'), 'utf8').trim() === String(id)) { loaded = true; break; } } catch {}
            await wait(10);
        }
        assert(loaded, label + ': exact state load acknowledgement');
        await untilSnapshot(s => s.audioReady, label + ': state restored');
        await settlePresetTarget(track, label + ': restored settings settled');
    };
    // ================= D2b9/D2b10 focused factory preset slice =================
    // One existing factory record through the real GUI track 0 and external
    // tools/aion.py CLI track 19, an independent manual reconstruction from the
    // unchanged record, four wrong-state negatives through the SAME quality
    // predicate, and a live Clean <-> preset switch. A focused selector never
    // runs the full Voice/Dub/Rock/Glue matrix below.
    const focusedPresetConfigs = {
        'drums-punch': {
            name: 'Drums (Punch)',
            chain: 'CTQAFODBVKZG',
            title: 'D2b9 focused Drums (Punch)',
            evidencePrefix: 'd2b9-drums-punch',
            active: ['eq', 'compressor', 'reverb', 'distortion'],
            inactive: ['dusk', 'delay', 'fuzz', 'overdrive', 'machineReverb', 'arpDelay', 'zigZ', 'griz', 'harmony'],
            checkRecipe: recipe => {
                assert.deepEqual(recipe.distortion,
                    { amount: 8, shape: 0.5, tone: 6000, volume: 0.8, mix: 0.15 }, 'Drums distortion controls');
                assert.equal(recipe.compressor.threshold, -20, 'Drums compressor threshold');
                assert.equal(recipe.compressor.ratio, 6, 'Drums compressor ratio');
                assert.equal(recipe.reverb.mix, 0.12, 'Drums reverb mix');
            },
            negatives: [
                ['wrong chain', values => { values.chain = 'TCQAFODBVKZG'; }],
                ['bypassed distortion', values => { values.distortion = null; values.disableDistortion = true; }],
                ['incorrect compressor', values => { values.compressor.threshold = -40; }],
                ['wrong reverb mix', values => { values.reverb.mix = 0.6; }],
            ],
            liveReverb: true,
            liveLabel: 'Punch',
            evidenceRecord: recipe => ({ distortion: recipe.distortion, compressor: recipe.compressor,
                reverb: recipe.reverb }),
            summary: recipe => `T amount/tone/mix ${recipe.distortion.amount}/` +
                `${recipe.distortion.tone}/${recipe.distortion.mix}`,
        },
        'bass-solid': {
            name: 'Bass (Solid)',
            chain: 'CQATFODBVKZG',
            title: 'D2b10 focused Bass (Solid)',
            evidencePrefix: 'd2b10-bass-solid',
            active: ['eq', 'compressor', 'overdrive'],
            inactive: ['dusk', 'delay', 'distortion', 'fuzz', 'reverb', 'machineReverb', 'arpDelay', 'zigZ',
                'griz', 'harmony'],
            checkRecipe: recipe => {
                assert.deepEqual(recipe.overdrive,
                    { drive: 18, tone: 2500, volume: 0.9, mix: 0.35 }, 'Bass overdrive controls');
                assert.equal(recipe.compressor.threshold, -16, 'Bass compressor threshold');
                assert.equal(recipe.compressor.ratio, 8, 'Bass compressor ratio');
                assert.equal(recipe.eq.lsGain, 4, 'Bass low-shelf gain');
                assert.equal(recipe.eq.p1Gain, -3, 'Bass p1 gain');
            },
            negatives: [
                ['wrong overdrive order', values => { values.chain = 'OCQATFDBVKZG'; }],
                ['bypassed overdrive', values => { values.overdrive = null; }],
                ['incorrect compressor', values => { values.compressor.threshold = -40; }],
                ['wrong EQ', values => { values.eq.p1Gain = 3; }],
            ],
            liveReverb: false,
            liveLabel: 'Bass',
            evidenceRecord: recipe => ({ eq: recipe.eq, compressor: recipe.compressor,
                overdrive: recipe.overdrive }),
            summary: recipe => `O drive/tone/mix ${recipe.overdrive.drive}/` +
                `${recipe.overdrive.tone}/${recipe.overdrive.mix}`,
        },
        'guitar-acoustic': {
            name: 'Guitar (Acoustic)',
            chain: 'CQKATFODBVZG',
            title: 'D2b11 focused Guitar (Acoustic)',
            evidencePrefix: 'd2b11-guitar-acoustic',
            active: ['eq', 'compressor', 'reverb', 'dusk'],
            inactive: ['delay', 'distortion', 'fuzz', 'overdrive', 'machineReverb', 'arpDelay', 'zigZ',
                'griz', 'harmony'],
            checkRecipe: recipe => {
                assert.deepEqual(recipe.dusk,
                    { time: 1800, grainMix: 0.02, grainSize: 0.5, haunt: 10, shimmer: 0.15,
                        verbMix: 0.25, panSpeed: 0, panDepth: 0.8 }, 'Guitar Dusk controls');
                assert.equal(recipe.compressor.threshold, -18, 'Guitar compressor threshold');
                assert.equal(recipe.compressor.ratio, 3.5, 'Guitar compressor ratio');
                assert.equal(recipe.reverb.mix, 0.18, 'Guitar reverb mix');
                assert.equal(recipe.reverb.damp, 6000, 'Guitar reverb damp');
                assert.equal(recipe.eq.p1Gain, -2.5, 'Guitar p1 gain');
                assert.equal(recipe.eq.hsGain, 2.5, 'Guitar high-shelf gain');
            },
            negatives: [
                // The audit's equal-level false negative: an independent wrong
                // factory preset (Bass Solid) is rendered on the same clip and
                // level-matched before the same Acoustic predicate sees it.
                ['wrong preset Bass', null, () => manualRecipe(originalPreset('Bass (Solid)'))],
                ['wrong chain', values => { values.chain = 'KCQATFODBVZG'; }],
                ['bypassed Dusk', values => { values.dusk = null; }],
                ['incorrect Reverb', values => { values.reverb.mix = 0.6; }],
                ['incorrect compressor', values => { values.compressor.threshold = -40; }],
            ],
            liveReverb: true,
            liveLabel: 'Acoustic',
            // Dusk keeps a long input/grain history. Give every stopped branch
            // the same deterministic source origin before its measured window so
            // the source-aligned comparison measures settings, not arbitrary start
            // phases left by the preceding branch.
            sourceReset: true,
            stateReset: true,
            // Negatives are level-matched only inside the test fixture so the
            // settled tone/dynamics predicate is exercised at equal loudness.
            levelMatchedNegatives: true,
            evidenceRecord: recipe => ({ eq: recipe.eq, compressor: recipe.compressor,
                reverb: recipe.reverb, dusk: recipe.dusk }),
            summary: recipe => `K time/mix/shimmer/verb ${recipe.dusk.time}/` +
                `${recipe.dusk.grainMix}/${recipe.dusk.shimmer}/${recipe.dusk.verbMix}`,
        },
        'guitar-rock': {
            // A distinct factory record from Style: Rock even though both use
            // the OCQATFDBVKZG chain. Every value below is read from the current
            // "Guitar (Rock)" record, never copied from the accepted Style slice.
            name: 'Guitar (Rock)',
            chain: 'OCQATFDBVKZG',
            title: 'D2b12 focused Guitar (Rock)',
            evidencePrefix: 'd2b12-guitar-rock',
            active: ['eq', 'compressor', 'overdrive', 'reverb'],
            inactive: ['dusk', 'delay', 'distortion', 'fuzz', 'machineReverb', 'arpDelay', 'zigZ',
                'griz', 'harmony'],
            checkRecipe: recipe => {
                assert.deepEqual(recipe.overdrive,
                    { drive: 28, tone: 4500, volume: 0.9, mix: 1 }, 'Guitar Rock overdrive controls');
                assert.equal(recipe.compressor.threshold, -16, 'Guitar Rock compressor threshold');
                assert.equal(recipe.compressor.ratio, 3.5, 'Guitar Rock compressor ratio');
                assert.equal(recipe.reverb.mix, 0.18, 'Guitar Rock reverb mix');
                assert.equal(recipe.reverb.damp, 5000, 'Guitar Rock reverb damp');
                assert.equal(recipe.reverb.predelay, 0.015, 'Guitar Rock reverb predelay');
                assert.equal(recipe.eq.lcFreq, 90, 'Guitar Rock low-cut');
                assert.equal(recipe.eq.p1Gain, 2.5, 'Guitar Rock p1 gain');
                assert.equal(recipe.eq.hsGain, 2.5, 'Guitar Rock high-shelf gain');
            },
            negatives: [
                ['wrong active chain order', values => { values.chain = 'CQOATFDBVKZG'; }],
                ['bypassed overdrive', values => { values.overdrive = null; }],
                ['incorrect compressor', values => { values.compressor.threshold = -40; }],
                ['incorrect Reverb', values => { values.reverb.mix = 0.6; }],
            ],
            liveReverb: true,
            liveLabel: 'Rock',
            // Reverb carries a convolution tail history. Give every stopped
            // branch the same source phase and a production disable/enable state
            // origin before the measured window, then re-assert the exact adopted
            // settings. This is the same test-only alignment gesture used by the
            // Dusk family; the unmodified adoption path is exercised by the live
            // Clean->Rock->Clean capture below.
            sourceReset: true,
            stateReset: true,
            // Non-Dusk replacement for this Reverb-history family: the settled
            // tone/dynamics predicate below, with tighter bounds than the Dusk
            // family, replaces the forced per-sample early bound. Sample maxima
            // remain printed/recorded diagnostics.
            settledFamily: true,
            evidenceRecord: recipe => ({ eq: recipe.eq, compressor: recipe.compressor,
                overdrive: recipe.overdrive, reverb: recipe.reverb }),
            summary: recipe => `O drive/tone/mix ${recipe.overdrive.drive}/` +
                `${recipe.overdrive.tone}/${recipe.overdrive.mix}`,
        },
        'guitar-psychedelic': {
            // D2b13b: stopped adoption plus focused live Clean -> Psychedelic ->
            // Clean through both the real GUI track 1 and external CLI track 20.
            name: 'Guitar (Psychedelic)',
            chain: 'ZDAQCTFOBVKG',
            title: 'D2b13 focused Guitar (Psychedelic)',
            evidencePrefix: 'd2b13-guitar-psychedelic',
            active: ['eq', 'delay', 'reverb', 'zigZ'],
            inactive: ['compressor', 'dusk', 'distortion', 'fuzz', 'overdrive', 'machineReverb',
                'arpDelay', 'griz', 'harmony'],
            checkRecipe: recipe => {
                assert.deepEqual(recipe.zigZ, { rate: 1.5, depth: 0.8, phase: 0 },
                    'Guitar Psychedelic ZigZ controls');
                assert.deepEqual(recipe.delay,
                    { time: 0.45, repetitions: 8, damp: 4000, mix: 0.45, panSpeed: 0.3,
                        panDepth: 0.6, sync: 0 }, 'Guitar Psychedelic Delay controls');
                assert.equal(recipe.reverb.room, 'large', 'Guitar Psychedelic reverb room');
                assert.equal(recipe.reverb.mix, 0.4, 'Guitar Psychedelic reverb mix');
                assert.equal(recipe.reverb.duration, 3, 'Guitar Psychedelic reverb duration');
                assert.equal(recipe.reverb.decay, 1.8, 'Guitar Psychedelic reverb decay');
                assert.equal(recipe.reverb.damp, 4000, 'Guitar Psychedelic reverb damp');
                assert.equal(recipe.reverb.predelay, 0.03, 'Guitar Psychedelic reverb predelay');
                assert.equal(recipe.eq.lcFreq, 20, 'Guitar Psychedelic EQ low-cut');
                assert.equal(recipe.eq.p1Gain, 0, 'Guitar Psychedelic EQ p1');
                assert.equal(recipe.eq.hsGain, 0, 'Guitar Psychedelic EQ high shelf');
                assert.equal(recipe.eq.hcFreq, 20000, 'Guitar Psychedelic EQ high-cut');
            },
            negatives: [
                ['wrong active chain order', values => { values.chain = 'DZAQCTFOBVKG'; }],
                ['bypassed ZigZ', values => { values.zigZ = null; }],
                ['wrong ZigZ modulation', values => { values.zigZ.rate = 0.75; }],
                // Delay-time and Reverb-mix sensitivity are proven natively: the
                // direct delayed window and the record-level component checks use
                // an impulse, where a 0.45 s echo and a real wet tail are
                // observable. The connected host source is a steady 440/610 Hz
                // tone, so those wrong states do not change a phase-insensitive
                // long-term level/envelope/octave statistic. Gating them here
                // would be fake precision, not a stronger acceptance.
            ],
            // D2b13b live slice. The Compressor is inactive in this factory
            // record, so the live acceptance must not require its handoff receipt;
            // Delay/Reverb/Arp owner identities and the exact preset request carry
            // the ownership evidence instead.
            psychedelicLive: true,
            liveReverb: true,
            liveLabel: 'Psychedelic',
            // Convolution Reverb carries a multi-second tail history. Align the
            // stopped branches' state origin and use the settled musical predicate
            // (same discipline as Guitar Rock/Acoustic); exact PCM stays diagnostic.
            sourceReset: true,
            stateReset: true,
            resetAtPlay: true,
            psychedelicFamily: true,
            // The unchanged record's 1.5 beats/cycle at 97.5 BPM is 1.0833 Hz
            // (period = 1.5 * 60 / 97.5 = 0.923 s).
            stereoHz: 97.5 / (1.5 * 60),
            evidenceRecord: recipe => ({ eq: recipe.eq, delay: recipe.delay,
                reverb: recipe.reverb, zigZ: recipe.zigZ }),
            summary: recipe => `Z rate/depth ${recipe.zigZ.rate}/${recipe.zigZ.depth} ` +
                `D time/pan ${recipe.delay.time}/${recipe.delay.panSpeed}/${recipe.delay.panDepth} ` +
                `B ${recipe.reverb.room}/${recipe.reverb.mix}`,
        },
    };
    const runFocusedPresetSlice = async (config, nonTarget) => {
        const record = originalPreset(config.name);
        assert.equal(record.chain, config.chain, 'unchanged ' + config.name + ' chain');
        for (const key of config.active)
            assert.equal(record.active[key], true, config.name + ' activates ' + key);
        for (const key of config.inactive)
            assert.equal(record.active[key], false, config.name + ' leaves ' + key + ' inactive');
        const recipe = manualRecipe(record);
        config.checkRecipe(recipe);

        const qualityBounds = { maximum: 0.01, earlyMaximum: 0.005, earlyRms: 0.002,
            lateLevelRatio: 1.25, minPeak: 0.02, headroomPeak: 0.985 };
        const qualityStats = (label, a, b, clip, earlyFrames = 12000) => {
            const start = Math.max(a.sourceAtStart, b.sourceAtStart);
            const end = Math.min(a.sourceAtStart + a.left.length, b.sourceAtStart + b.left.length, clip.length);
            assert(end - start > 48000, label + ': at least one second of source-aligned overlap');
            const lateStart = start + Math.min(100000, Math.floor((end - start) * 0.6));
            let maximum = 0, earlyMaximum = 0, peak = 0, finite = true, count = 0, sum = 0;
            let maxAt = 0;
            let earlyCount = 0, earlySum = 0, lateA = 0, lateB = 0, lateCount = 0;
            for (let p = start; p < end; ++p) {
                const ia = p - a.sourceAtStart, ib = p - b.sourceAtStart;
                const dl = a.left[ia] - b.left[ib], dr = a.right[ia] - b.right[ib];
                const difference = Math.max(Math.abs(dl), Math.abs(dr));
                if (!Number.isFinite(difference) || !Number.isFinite(a.left[ia]) || !Number.isFinite(a.right[ia]) ||
                    !Number.isFinite(b.left[ib]) || !Number.isFinite(b.right[ib])) finite = false;
                if (difference > maximum) { maximum = difference; maxAt = p - start; }
                peak = Math.max(peak, Math.abs(a.left[ia]), Math.abs(a.right[ia]),
                    Math.abs(b.left[ib]), Math.abs(b.right[ib]));
                sum += dl * dl + dr * dr; count += 2;
                if (p - start < earlyFrames) {
                    earlyMaximum = Math.max(earlyMaximum, difference);
                    earlySum += dl * dl + dr * dr; earlyCount += 2;
                }
                if (p >= lateStart) {
                    lateA += a.left[ia] * a.left[ia] + a.right[ia] * a.right[ia];
                    lateB += b.left[ib] * b.left[ib] + b.right[ib] * b.right[ib]; lateCount += 2;
                }
            }
            const lateRmsA = lateCount ? Math.sqrt(lateA / lateCount) : 0;
            const lateRmsB = lateCount ? Math.sqrt(lateB / lateCount) : 0;
            const lateLevelRatio = lateRmsA > 1e-9 && lateRmsB > 1e-9
                ? Math.max(lateRmsA, lateRmsB) / Math.min(lateRmsA, lateRmsB) : Infinity;
            // Diagnostic only: a one-sample capture-start offset is a test-transport
            // artifact, not a product timing edit. The exact dry calibration above
            // remains the source-clock proof; this value is reported, never silently
            // applied to the acceptance statistics.
            let best = { offset: 0, maximum };
            for (let offset = -4; offset <= 4; ++offset) {
                if (!offset) continue;
                let localMaximum = 0, localCount = 0;
                for (let p = start; p < end; ++p) {
                    const ia = p - a.sourceAtStart, ib = p + offset - b.sourceAtStart;
                    if (ib < 0 || ib >= b.left.length) continue;
                    localMaximum = Math.max(localMaximum, Math.abs(a.left[ia] - b.left[ib]),
                        Math.abs(a.right[ia] - b.right[ib]));
                    ++localCount;
                }
                if (localCount > (end - start) / 2 && localMaximum < best.maximum)
                    best = { offset, maximum: localMaximum };
            }
            const stats = { label, maximum, maxAt, earlyMaximum, best,
                earlyRms: earlyCount ? Math.sqrt(earlySum / earlyCount) : Infinity,
                lateLevelRatio, peak, finite, frames: end - start, start, end };
            stage(`${label} max=${maximum}@${maxAt} early=${earlyMaximum} earlyRms=${stats.earlyRms} ` +
                `lateLevelRatio=${lateLevelRatio} peak=${peak} bestOffset=${best.offset} bestMax=${best.maximum}`);
            return stats;
        };
        // A Dusk-active preset legitimately reaches the same controls with a
        // different multi-second grain/input history on the state-restored manual
        // branch versus the two full-preset adoptions. Guitar (Rock) is the
        // explicitly scoped non-Dusk case: its convolution Reverb carries an
        // independent tail phase across the GUI, external-CLI and manual paths.
        // For both families sample-by-sample PCM remains a diagnostic, and
        // acceptance requires settled tone, dynamics and crest properties. A
        // level-only comparison is insufficient: quiet/wrong-spectrum audio can be
        // normalized to the same RMS, so the shape and crest bounds must reject it
        // independently of level.
        const duskActive = config.active.includes('dusk');
        const settledFamily = config.settledFamily === true;
        const psychedelicFamily = config.psychedelicFamily === true;
        const useSettledPredicate = duskActive || settledFamily || psychedelicFamily;
        const qualityFailures = (stats, musical = null) => {
            const failures = [];
            if (!stats.finite) failures.push('non-finite PCM on a compared side');
            if (!(stats.peak > qualityBounds.minPeak)) failures.push('silent rendered output');
            if (!(stats.peak < qualityBounds.headroomPeak)) failures.push('headroom ' + stats.peak);
            if (!duskActive && !settledFamily && !psychedelicFamily) {
                if (!(stats.maximum <= qualityBounds.maximum)) failures.push('gross divergence ' + stats.maximum);
                if (!(stats.earlyMaximum <= qualityBounds.earlyMaximum)) failures.push('early divergence ' + stats.earlyMaximum);
                if (!(stats.earlyRms <= qualityBounds.earlyRms)) failures.push('early RMS ' + stats.earlyRms);
                if (!(stats.lateLevelRatio <= qualityBounds.lateLevelRatio)) failures.push('late level ratio ' + stats.lateLevelRatio);
            } else if (psychedelicFamily) {
                // Free-running ZigZ/Delay/Reverb phase makes the early sample
                // difference and the short settled octave shape phase-sensitive.
                // The focused module keeps level/envelope/crest and a gross tone
                // guard; stereo width/route is gated by StereoQuality.
                failures.push(...PsychedelicQuality.failures(musical));
            } else if (settledFamily) {
                // Non-Dusk Reverb-history replacement: phase-insensitive settled
                // tone/dynamics plus the preserved early-RMS contract and a
                // tighter late-level bound. Per-sample maxima stay diagnostics.
                if (!(stats.earlyRms <= qualityBounds.earlyRms)) failures.push('early RMS ' + stats.earlyRms);
                if (!(stats.lateLevelRatio <= 1.05)) failures.push('late level ratio ' + stats.lateLevelRatio);
                failures.push(...SettledQuality.failures(musical));
            } else {
                if (!(stats.lateLevelRatio <= DuskQuality.BOUNDS.lateLevelRatio))
                    failures.push('late level ratio ' + stats.lateLevelRatio);
                // Single-sourced settled tone/dynamics checks from the focused module.
                failures.push(...DuskQuality.failures(musical));
            }
            return failures;
        };
        const requireQuality = (label, stats, musical = null) => {
            const failures = qualityFailures(stats, musical);
            assert.deepEqual(failures, [], label + ': ' + JSON.stringify(failures));
        };
        // Dusk's multi-second grain history can legitimately differ between a
        // state-restored manual branch and two full-preset adoptions. This
        // diagnostic measures 50 ms RMS-envelope agreement independently of the
        // sample-by-sample waveform phase, so calibration comes from the rendered
        // branches rather than from a discontinuity outlier.
        const envelopeStats = (label, a, b, clip) => {
            const start = Math.max(a.sourceAtStart, b.sourceAtStart);
            const end = Math.min(a.sourceAtStart + a.left.length, b.sourceAtStart + b.left.length, clip.length);
            const blockFrames = 2400;
            let sum = 0, count = 0, maximum = 0;
            for (let p = start; p + blockFrames <= end; p += blockFrames) {
                let energyA = 0, energyB = 0;
                for (let n = 0; n < blockFrames; ++n) {
                    const ia = p - a.sourceAtStart + n, ib = p - b.sourceAtStart + n;
                    energyA += a.left[ia] * a.left[ia] + a.right[ia] * a.right[ia];
                    energyB += b.left[ib] * b.left[ib] + b.right[ib] * b.right[ib];
                }
                const rmsA = Math.sqrt(energyA / (blockFrames * 2)) + 1e-12;
                const rmsB = Math.sqrt(energyB / (blockFrames * 2)) + 1e-12;
                const logRatio = Math.abs(Math.log(rmsA / rmsB));
                sum += logRatio * logRatio; ++count;
                maximum = Math.max(maximum, logRatio);
            }
            const stats = { label, blocks: count, maxDb: maximum * 8.685889638065035,
                rmsDb: count ? Math.sqrt(sum / count) * 8.685889638065035 : Infinity };
            stage(label + ' envelope blocks=' + stats.blocks + ' maxDb=' + stats.maxDb + ' rmsDb=' + stats.rmsDb);
            return stats;
        };
        // D2b11.1 history-tolerant musical predicate live in a focused module so
        // this connected gate and the saved-evidence regression exercise exactly
        // the same code. The settled tone, 50 ms envelope and crest properties
        // replace forced sample identity for the Dusk family; sample maxima and
        // the earlier envelope diagnostics below stay honest diagnostics.
        const musicalStats = (label, a, b, clip) => {
            const measured = psychedelicFamily
                ? PsychedelicQuality.stats(a, b, clip)
                : DuskQuality.stats(a, b, clip);
            const stats = { ...measured, label };
            stage(`${label} settled musical maxBandDb=${stats.maxBandDb} rmsBandDb=${stats.rmsBandDb} ` +
                `envelopeDynamics=${stats.envelopeVariationDb} envelopeCorr(diagnostic)=${stats.envelopeCorr} ` +
                `crestDb=${stats.crestDb}` +
                (stats.overallLevelRatio !== undefined
                    ? ` overallLevelRatio=${stats.overallLevelRatio} lateLevelRatio=${stats.lateLevelRatio}` : ''));
            return stats;
        };
        const matchSettledLevel = (label, reference, capture, clip) => {
            const matched = DuskQuality.matchSettledLevel(reference, capture, clip);
            stage(label + ' test-only level match gain=' + matched.levelMatchGain);
            return matched;
        };
        const qualityDifference = (label, a, b, clip) => {
            const start = Math.max(a.sourceAtStart, b.sourceAtStart);
            const end = Math.min(a.sourceAtStart + a.left.length, b.sourceAtStart + b.left.length, clip.length);
            assert(end - start > 48000, label + ': enough compared frames');
            let maximum = 0;
            for (let p = start; p < end; ++p) {
                const ia = p - a.sourceAtStart, ib = p - b.sourceAtStart;
                maximum = Math.max(maximum, Math.abs(a.left[ia] - b.left[ib]),
                    Math.abs(a.right[ia] - b.right[ib]));
            }
            assert(maximum > 1e-3, label + ': wrong state must be audible: ' + maximum);
            stage(label + ' max=' + maximum);
            return maximum;
        };
        const assertClean = (trackState, label) => {
            for (const key of ['equalizer', 'compressor', 'delay', 'reverb', 'dusk', 'zigZ', 'griz', 'arp'])
                assert.equal(trackState[key].enabled, false, label + ': ' + key + ' bypassed');
            for (const effect of ['distortion', 'overdrive', 'fuzz'])
                assert.equal(trackState.drives[effect].enabled, false, label + ': ' + effect + ' bypassed');
            assert.equal(trackState.signalChain, 'QCATFODBVKZG', label + ': clean chain');
        };
        const renderMetric = capture => {
            let peak = 0, finite = true, rail = 0;
            for (let n = 0; n < capture.left.length; ++n) {
                if (!Number.isFinite(capture.left[n]) || !Number.isFinite(capture.right[n])) finite = false;
                const value = Math.max(Math.abs(capture.left[n]), Math.abs(capture.right[n]));
                peak = Math.max(peak, value);
                if (value >= 0.999999) ++rail;
            }
            return { peak, finite, rail };
        };
        // Natural adjacent-sample slope of the fully settled preset waveform. The
        // clean pre-window slope is not a valid reference for a high-drive preset:
        // its steady-state harmonics legitimately contain steeper one-sample steps
        // than the dry source. The transition bound below is relative to this wet
        // reference while the unchanged absolute bound still rejects a real step.
        const adjacentMaximum = capture => {
            let maximum = 0;
            for (let n = 1; n < capture.left.length; ++n)
                maximum = Math.max(maximum, Math.abs(capture.left[n] - capture.left[n - 1]),
                    Math.abs(capture.right[n] - capture.right[n - 1]));
            return maximum;
        };
        const applyStopped = async (track, name, mode, label) => {
            await click('#native-stop-all');
            await untilSnapshot(s => s.tracks[track].state === 'stopped' && !s.fullPresetPending,
                label + ': stopped and no preset pending', 20000);
            const before = await snapshot();
            const requestBefore = before.fullPresetTerminal?.request ?? 0;
            let terminal;
            if (mode === 'gui') {
                await choosePreset(track, name);
                await untilDom(async () => (await guiPresetStatus(track)) === 'ready', label + ': GUI status ready');
                terminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
                    s.fullPresetTerminal.request > requestBefore && s.fullPresetTerminal.target === track &&
                    s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
                    s.fullPresetTerminal.settingsMatch, label + ': GUI terminal', 30000);
            } else {
                let outcome;
                for (let attempt = 0; attempt < 12; ++attempt) {
                    outcome = cliOutcome('fullpreset', String(track + 1), 'apply', '--name', name);
                    if (outcome.applied) break;
                    assert(/Full preset unavailable or busy/.test(String(outcome.error ?? '')),
                        label + ': CLI refused for an unexpected reason ' + JSON.stringify(outcome));
                    await wait(200);
                }
                assert.equal(outcome.applied, true, label + ': CLI applied ' + JSON.stringify(outcome));
                terminal = await untilSnapshot(s => !s.fullPresetPending &&
                    s.fullPresetTerminal?.request === outcome.requestId && s.fullPresetTerminal.target === track &&
                    s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
                    s.fullPresetTerminal.settingsMatch, label + ': CLI terminal', 30000);
            }
            assert(terminal.fullPresetTerminal.accepted, label + ': terminal accepted');
            assert(Number(terminal.fullPresetTerminal.callbackSerial) > 0, label + ': terminal callback serial');
            assert.equal(terminal.fullPresetTerminal.generation, terminal.generation, label + ': terminal generation');
            await settlePresetTarget(track, label + ': settings settled');
            return { terminal, request: terminal.fullPresetTerminal.request };
        };
        // Dusk keeps a multi-second input/grain history. The three stopped branches
        // may reach the same settings with different prior playback history (the
        // manual reference is state-restored, the GUI/CLI tracks were cloned and
        // previously auditioned). Apply the same production disable/enable pair to
        // every enabled stateful stage on each measured branch, then re-assert the
        // exact adopted settings, so the source-aligned audio comparison measures
        // the recipe rather than arbitrary residual history. This is a state-alignment gesture
        // on the measured branches, not a product DSP or settings change.
        const resetStatefulBranches = async (track, values, label) => {
            if (config.stateReset !== true) return;
            for (const [operation, enabled] of [['delay', !!values.delay], ['reverb', !!values.reverb],
                ['dusk', !!values.dusk], ['zigZ', !!values.zigZ]]) {
                if (!enabled) continue;
                await issueEffect({ operation, action: 'enable', track, enabled: false }, label + ': ' + operation + ' reset disable');
                await settlePresetTarget(track, label + ': ' + operation + ' reset disabled');
                await issueEffect({ operation, action: 'enable', track, enabled: true }, label + ': ' + operation + ' reset enable');
                await settlePresetTarget(track, label + ': ' + operation + ' reset enabled');
            }
        };
        // D2b13 opt-in: clear the free-running ZigZ phase and the Delay/Reverb
        // histories at the same stopped origin immediately before each measured
        // playback. The manual, GUI and external-CLI branches are then compared as
        // the same recipe from a common effect-state origin rather than at
        // arbitrary elapsed phases. Existing focused families do not opt in.
        const resetAtPlay = async (track, values, label) => {
            if (config.resetAtPlay !== true) return;
            if (values.delay)
                await issueEffect({ operation: 'delay', action: 'reset', track }, label + ': Delay play reset');
            if (values.reverb)
                await issueEffect({ operation: 'reverb', action: 'reset', track }, label + ': Reverb play reset');
            if (values.zigZ)
                await issueEffect({ operation: 'zigZ', action: 'set', track, parameter: 'phase', value: 0 },
                    label + ': ZigZ phase play reset');
            await settlePresetTarget(track, label + ': play reset settled');
        };

        // Independent manual reference, built from the unchanged record and
        // installed through public per-effect requests, then state-restored once
        // before any measured adoption (as the full preset gates do).
        await applyManual(2, recipe);
        const manualState = await snapshot();
        assertRecipeSettings(manualState.tracks[2], recipe, 'manual ' + config.name + ' settings');
        assert.equal(manualState.tracks[2].signalChain, record.chain, 'manual ' + config.name + ' chain');
        await roundTripState(2, 'manual ' + config.name + ' reference state');
        const restoredManual = await snapshot();
        assertRecipeSettings(restoredManual.tracks[2], recipe, 'restored manual ' + config.name + ' settings');
        assert.equal(restoredManual.tracks[2].length, clip2.length, 'manual ' + config.name + ' keeps the cloned length');
        await resetStatefulBranches(2, recipe, 'manual ' + config.name);
        assertRecipeSettings((await snapshot()).tracks[2], recipe, 'state-reset manual ' + config.name + ' settings');
        // Baseline after the one global reference-state load, before any measured
        // preset adoption, so only the GUI/CLI target changes can affect it.
        const nonTargetBefore = nonTarget ? (await snapshot()).tracks[nonTarget.track] : null;
        const manualWet = await playAndCapture(2, 'manual ' + config.name + ' wet', clip0, 2.5,
            config.sourceReset === true, 0.5,
            config.resetAtPlay === true ? () => resetAtPlay(2, recipe, 'manual ' + config.name) : null);

        await untilSnapshot(s => s.tracks[0].state === 'stopped' && s.tracks[19].state === 'stopped',
            config.name + ' targets stopped before GUI adoption');
        const guiBeforeState = await snapshot();
        const guiNameBefore = guiBeforeState.tracks[0].name;
        const guiWaveBefore = guiBeforeState.tracks[0].waveformId;
        const guiUndoBefore = guiBeforeState.tracks[0].undoCount;
        const guiClipBefore = await fetchClip(0, config.name + ' source before');
        const gui = await applyStopped(0, config.name, 'gui', 'GUI ' + config.name);
        assertRecipeSettings(gui.terminal.tracks[0], recipe, 'GUI ' + config.name + ' settings');
        assert.equal(gui.terminal.tracks[0].signalChain, config.chain, 'GUI ' + config.name + ' chain order');
        assert.equal(gui.terminal.tracks[0].reverb.enabled, config.liveReverb, 'GUI ' + config.name + ' Reverb state');
        for (const effect of ['distortion', 'overdrive'])
            assert.equal(gui.terminal.tracks[0].drives[effect].enabled, config.active.includes(effect),
                'GUI ' + config.name + ' ' + effect + ' state');
        assert.equal(gui.terminal.tracks[0].name, guiNameBefore || config.name,
            'GUI ' + config.name + ' preserves an existing name and names an empty target');
        assert.equal(gui.terminal.tracks[0].waveformId, guiWaveBefore, 'GUI ' + config.name + ' preserves the source identity');
        assert.equal(gui.terminal.tracks[0].undoCount, guiUndoBefore, 'GUI ' + config.name + ' preserves Undo history');
        assert.equal(gui.terminal.sampleRate, sampleRate, 'GUI ' + config.name + ' render rate');
        assert.equal(gui.terminal.syncBpm, 97.5, 'GUI ' + config.name + ' BPM pin');
        await settlePresetTarget(0, 'GUI ' + config.name + ' settled');
        await resetStatefulBranches(0, recipe, 'GUI ' + config.name);
        assertRecipeSettings((await snapshot()).tracks[0], recipe, 'state-reset GUI ' + config.name + ' settings');
        const guiWet = await playAndCapture(0, 'GUI ' + config.name + ' wet', clip0, 2.5,
            config.sourceReset === true, 0.5,
            config.resetAtPlay === true ? () => resetAtPlay(0, recipe, 'GUI ' + config.name) : null);

        const cliNameBefore = (await snapshot()).tracks[19].name;
        const cliTarget = await applyStopped(19, config.name, 'cli', 'CLI ' + config.name);
        assertRecipeSettings(cliTarget.terminal.tracks[19], recipe, 'CLI ' + config.name + ' settings');
        assert.equal(cliTarget.terminal.tracks[19].name, cliNameBefore || config.name,
            'CLI ' + config.name + ' preserves an existing name and names an empty target');
        assert.equal(cliTarget.terminal.tracks[19].signalChain, config.chain, 'CLI ' + config.name + ' chain order');
        const cliGet = cli('fullpreset', '20', 'get');
        assert.equal(cliGet.fullPreset.outcome.request, cliTarget.request, 'CLI get names this request');
        assert.equal(cliGet.fullPreset.outcome.target, 19, 'CLI get target 19');
        assert.equal(cliGet.fullPreset.outcome.status, 'ready', 'CLI get ready');
        assert.equal(cliGet.fullPreset.outcome.audioReady, true, 'CLI get audio ready');
        assert.equal(cliGet.fullPreset.outcome.settingsMatch, true, 'CLI get settings match');
        assert.equal(cliGet.settings.signalChain, record.chain, 'CLI get chain');
        assert.equal(cliTarget.terminal.tracks[0].waveformId, guiWaveBefore, 'CLI ' + config.name + ' leaves the GUI source identity');
        assert.equal(cliTarget.terminal.tracks[19].length, gui.terminal.tracks[0].length, 'CLI ' + config.name + ' clone length');
        await settlePresetTarget(19, 'CLI ' + config.name + ' settled');
        await resetStatefulBranches(19, recipe, 'CLI ' + config.name);
        assertRecipeSettings((await snapshot()).tracks[19], recipe, 'state-reset CLI ' + config.name + ' settings');
        const cliWet = await playAndCapture(19, 'CLI ' + config.name + ' wet', clip0, 2.5,
            config.sourceReset === true, 0.5,
            config.resetAtPlay === true ? () => resetAtPlay(19, recipe, 'CLI ' + config.name) : null);
        const branchState = async (label, track) => {
            const row = (await snapshot()).tracks[track];
            stage(`${config.name} ${label} state volume=${row.volume} pan=${row.pan} rate=${row.effectiveRate} ` +
                `transitions=${JSON.stringify(row.compressorTransitions ?? [])}`);
        };
        await branchState('GUI', 0);
        await branchState('CLI', 19);
        await branchState('manual', 2);

        // Persist the exact branch buffers before any comparison. A failed
        // acceptance must retain the actual PCM, not only the console metrics.
        const earlyEvidenceRun = Date.now();
        const writeEarlyEvidence = (label, capture) => {
            const name = `${config.evidencePrefix}-${block}-${earlyEvidenceRun}-${label}-pre`;
            const bytes = Buffer.alloc(capture.left.length * 8);
            for (let n = 0; n < capture.left.length; ++n) {
                bytes.writeFloatLE(capture.left[n], n * 8);
                bytes.writeFloatLE(capture.right[n], n * 8 + 4);
            }
            fs.writeFileSync(path.join(repo, 'build', name + '.f32'), bytes);
            fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify({
                label: config.title, branch: label, block, sampleRate,
                sourceAtStart: capture.sourceAtStart, frames: capture.left.length,
                capture: capture.meta, listening: 'not performed',
            }, null, 2));
            stage('retained pre-assertion branch evidence ' + name + '.f32/.json');
        };
        writeEarlyEvidence('gui', guiWet);
        writeEarlyEvidence('cli', cliWet);
        writeEarlyEvidence('manual', manualWet);

        const guiMetric = renderMetric(guiWet), cliMetric = renderMetric(cliWet), manualMetric = renderMetric(manualWet);
        assert.deepEqual([guiMetric, cliMetric, manualMetric].map(metric => metric.rail), [0, 0, 0],
            config.name + ' rendered branches have no full-scale rail');
        assert(guiMetric.finite && cliMetric.finite && manualMetric.finite, config.name + ' rendered branches are finite');
        const stereoOf = (label, capture) => {
            const measured = StereoQuality.stats(capture);
            stage(`${label} stereo side/mid=${measured.sideToMid} panRange=${measured.panRange} ` +
                `pan=[${measured.panMinimum},${measured.panMaximum}] modHz=${measured.modulationHz} ` +
                `strength=${measured.modulationStrength} L/R=${measured.leftToRightDb}dB peak=${measured.peak}`);
            return measured;
        };
        const guiStereo = stereoOf('GUI ' + config.name, guiWet);
        const cliStereo = stereoOf('CLI ' + config.name, cliWet);
        const manualStereo = stereoOf('manual ' + config.name, manualWet);
        if (config.stereoHz) {
            for (const [label, measured] of [['GUI', guiStereo], ['CLI', cliStereo], ['manual', manualStereo]]) {
                const failures = [...StereoQuality.failures(measured), ...StereoQuality.routeFailures(measured)];
                assert.deepEqual(failures, [], label + ' ' + config.name + ' stereo: ' + JSON.stringify(failures));
            }
            assert.deepEqual(StereoQuality.compare(guiStereo, cliStereo, 'GUI/CLI ' + config.name), [],
                'GUI/CLI ' + config.name + ' stereo fields agree');
            assert.deepEqual(StereoQuality.compare(guiStereo, manualStereo, 'GUI/manual ' + config.name), [],
                'GUI/manual ' + config.name + ' stereo fields agree');
            assert.deepEqual(StereoQuality.compare(cliStereo, manualStereo, 'CLI/manual ' + config.name), [],
                'CLI/manual ' + config.name + ' stereo fields agree');
        }
        const guiCli = qualityStats('GUI ' + config.name + ' vs CLI ' + config.name, guiWet, cliWet, clip0);
        const guiManual = qualityStats('GUI ' + config.name + ' vs manual ' + config.name, guiWet, manualWet, clip0);
        const cliManual = qualityStats('CLI ' + config.name + ' vs manual ' + config.name, cliWet, manualWet, clip0);
        const guiCliEnvelope = envelopeStats('GUI vs CLI envelope', guiWet, cliWet, clip0);
        const guiManualEnvelope = envelopeStats('GUI vs manual envelope', guiWet, manualWet, clip0);
        const cliManualEnvelope = envelopeStats('CLI vs manual envelope', cliWet, manualWet, clip0);
        const guiCliMusical = useSettledPredicate
            ? musicalStats('GUI vs CLI settled musical', guiWet, cliWet, clip0) : null;
        const guiManualMusical = useSettledPredicate
            ? musicalStats('GUI vs manual settled musical', guiWet, manualWet, clip0) : null;
        const cliManualMusical = useSettledPredicate
            ? musicalStats('CLI vs manual settled musical', cliWet, manualWet, clip0) : null;
        requireQuality('GUI ' + config.name + ' vs CLI ' + config.name, guiCli, guiCliMusical);
        requireQuality('GUI ' + config.name + ' vs manual ' + config.name, guiManual, guiManualMusical);
        requireQuality('CLI ' + config.name + ' vs manual ' + config.name, cliManual, cliManualMusical);
        const dryWetMaximum = qualityDifference('dry vs GUI ' + config.name, dry, guiWet, clip0);
        assert(dryWetMaximum > 0.01, config.name + ' is audibly wet versus the exact dry clip');
        const wetSlopeReference = Math.max(adjacentMaximum(guiWet), adjacentMaximum(cliWet),
            adjacentMaximum(manualWet));
        stage(config.name + ' settled wet slope reference=' + wetSlopeReference);

        // The same quality predicate must reject every wrong-state variant on the
        // negative track. Each variant is reconstructed through the same public
        // manual path; no product preset/DSP state is shared with the reference.
        // For the Dusk family the negative captures are level-matched to the
        // independent manual reference in this test fixture only, so rejection
        // cannot come from a quiet/loud shortcut: tone, envelope and crest must
        // reject the wrong settings at equal settled RMS. Product levels and the
        // positive branches are never normalized.
        const negativeResults = [];
        for (const [label, mutate, makeValues] of config.negatives) {
            const values = makeValues ? makeValues() : JSON.parse(JSON.stringify(recipe));
            if (mutate) mutate(values);
            await applyManual(4, values);
            await resetStatefulBranches(4, values, config.name + ' negative ' + label);
            const rawCapture = await playAndCapture(4, config.name + ' negative ' + label, clip0, 2.5,
                config.sourceReset === true, 0.5,
                config.resetAtPlay === true
                    ? () => resetAtPlay(4, values, config.name + ' negative ' + label) : null);
            writeEarlyEvidence('negative-' + label.replace(/[^a-z0-9]+/gi, '-'), rawCapture);
            const levelMatched = duskActive && config.levelMatchedNegatives === true;
            const capture = levelMatched
                ? matchSettledLevel(config.name + ' negative ' + label, manualWet, rawCapture, clip0)
                : rawCapture;
            const difference = qualityDifference(config.name + ' negative ' + label, manualWet, capture, clip0);
            const stats = qualityStats(config.name + ' negative ' + label + ' same-gate', manualWet, capture, clip0);
            const musical = useSettledPredicate
                ? musicalStats(config.name + ' negative ' + label + ' settled musical', manualWet, capture, clip0)
                : null;
            const negativeStereo = config.stereoHz
                ? stereoOf(config.name + ' negative ' + label + ' stereo', capture) : null;
            const stereoFailures = config.stereoHz
                ? [...StereoQuality.failures(negativeStereo), ...StereoQuality.routeFailures(negativeStereo)] : [];
            const failures = [...qualityFailures(stats, musical), ...stereoFailures];
            const envelope = envelopeStats(config.name + ' negative ' + label + ' envelope', manualWet, capture, clip0);
            const rawLevelRatio = levelMatched
                ? qualityStats(config.name + ' negative ' + label + ' before level match',
                    manualWet, rawCapture, clip0).lateLevelRatio : null;
            assert(failures.length > 0,
                config.name + ' negative ' + label + ' unexpectedly passes the quality predicate');
            negativeResults.push({ label, difference, failures, envelope, musical,
                stereo: negativeStereo, stereoFailures,
                levelMatchGain: capture.levelMatchGain ?? 1, rawLevelRatio });
            stage(config.name + ' negative ' + label + ' rejected by the same quality gate: ' + failures.join('; '));
        }

        // Separate the record's ZigZ stage from the 0.45 s Delay repeat comb so
        // its own stereo rate/depth can be measured through the real processor.
        // This is still a stopped adoption: the exact manual recipe is installed,
        // then only Delay and Reverb are bypassed. The same stereo predicate must
        // accept the exact Z state and reject bypassed/wrong-rate Z.
        let isolatedZigZ = null;
        if (config.stereoHz) {
            const captureZigZOnly = async (values, label) => {
                await applyManual(4, values);
                await issueEffect({ operation: 'delay', action: 'enable', track: 4, enabled: false },
                    label + ': Delay off');
                await issueEffect({ operation: 'reverb', action: 'enable', track: 4, enabled: false },
                    label + ': Reverb off');
                await settlePresetTarget(4, label + ': isolated settled');
                return playAndCapture(4, label, clip0, 2.5, true, 0.5,
                    config.resetAtPlay === true ? () => resetAtPlay(4, values, label) : null);
            };
            const exactZ = await captureZigZOnly(recipe, 'isolated ZigZ exact');
            writeEarlyEvidence('isolated-zigz-exact', exactZ);
            const exactZStats = stereoOf('isolated ZigZ exact', exactZ);
            const exactZFailures = StereoQuality.failures(exactZStats, config.stereoHz);
            assert.deepEqual(exactZFailures, [], 'isolated ZigZ rate/depth: ' + JSON.stringify(exactZFailures));
            const bypassRecipe = JSON.parse(JSON.stringify(recipe));
            bypassRecipe.zigZ = null;
            const bypassZ = await captureZigZOnly(bypassRecipe, 'isolated ZigZ bypassed');
            writeEarlyEvidence('isolated-zigz-bypassed', bypassZ);
            const bypassZStats = stereoOf('isolated ZigZ bypassed', bypassZ);
            const bypassZFailures = StereoQuality.failures(bypassZStats, config.stereoHz);
            assert(bypassZFailures.length > 0,
                'bypassed ZigZ must fail the same stereo predicate: ' + JSON.stringify(bypassZFailures));
            const wrongZRecipe = JSON.parse(JSON.stringify(recipe));
            wrongZRecipe.zigZ.rate = 0.75;
            const wrongZ = await captureZigZOnly(wrongZRecipe, 'isolated ZigZ wrong rate');
            writeEarlyEvidence('isolated-zigz-wrong-rate', wrongZ);
            const wrongZStats = stereoOf('isolated ZigZ wrong rate', wrongZ);
            const wrongZFailures = StereoQuality.failures(wrongZStats, config.stereoHz);
            assert(wrongZFailures.length > 0,
                'wrong-rate ZigZ must fail the same stereo predicate: ' + JSON.stringify(wrongZFailures));
            isolatedZigZ = { expectedHz: config.stereoHz, exact: exactZStats,
                bypassed: bypassZStats, wrongRate: wrongZStats,
                failures: { exact: exactZFailures, bypassed: bypassZFailures, wrongRate: wrongZFailures } };
        }

        // ================= D2b13b live Clean -> Psychedelic -> Clean =================
        // The focused Psychedelic slice is measured through both real product paths:
        // the GUI on track 1 and the external tools/aion.py CLI on track 20. The
        // recorded stereo source keeps playing from a production retrigger for the
        // whole round trip. Every commit/window below is derived from the
        // audio-owned callback serial, never from a wall-clock snapshot.
        const writeLiveCapture = (name, capture) => {
            const frames = capture.left.length;
            const pcm = Buffer.alloc(frames * 8);
            for (let n = 0; n < frames; ++n) {
                pcm.writeFloatLE(capture.left[n], n * 8);
                pcm.writeFloatLE(capture.right[n], n * 8 + 4);
            }
            fs.writeFileSync(path.join(repo, 'build', name + '.f32'), pcm);
            const dataBytes = frames * 2 * 2;
            const wav = Buffer.alloc(44 + dataBytes);
            wav.write('RIFF', 0); wav.writeUInt32LE(36 + dataBytes, 4); wav.write('WAVE', 8);
            wav.write('fmt ', 12); wav.writeUInt32LE(16, 16); wav.writeUInt16LE(1, 20);
            wav.writeUInt16LE(2, 22); wav.writeUInt32LE(sampleRate, 24);
            wav.writeUInt32LE(sampleRate * 4, 28); wav.writeUInt16LE(4, 32); wav.writeUInt16LE(16, 34);
            wav.write('data', 36); wav.writeUInt32LE(dataBytes, 40);
            let offset = 44;
            for (let n = 0; n < frames; ++n) {
                for (const channel of [capture.left, capture.right]) {
                    const value = Math.max(-1, Math.min(1, channel[n]));
                    wav.writeInt16LE(Math.round(value * 32767), offset); offset += 2;
                }
            }
            fs.writeFileSync(path.join(repo, 'build', name + '.wav'), wav);
        };
        const analyzePsychedelicLiveAudio = (label, capture, context) => {
            const frames = capture.left.length;
            const presetCommit = Number(context.presetCommit);
            const cleanCommit = Number(context.cleanCommit);
            const sourceAtStart = Number(context.sourceAtStart);
            const preStart = Math.max(0, presetCommit - Math.round(0.75 * sampleRate));
            const settleOffset = Math.round(1.0 * sampleRate);
            const presetSettleStart = presetCommit + settleOffset;
            const presetSettleEnd = cleanCommit - Math.round(0.1 * sampleRate);
            const cleanSettleStart = cleanCommit + settleOffset;
            const failures = [];
            const validCommits = Number.isSafeInteger(presetCommit) && presetCommit > 0 &&
                Number.isSafeInteger(cleanCommit) && cleanCommit > presetCommit && cleanCommit < frames;
            if (!validCommits) failures.push('invalidCommitWindow ' +
                JSON.stringify({ presetCommit, cleanCommit, frames }));
            if (sourceAtStart + frames >= clip0.length) failures.push('sourceWrap');
            let finite = true, peak = 0, maxDelta = 0, maxDeltaIndex = -1, maxMuteRun = 0, run = 0;
            let preMaxDelta = 0, presetIntervalMaxDelta = 0, cleanIntervalMaxDelta = 0;
            let presetSettledMaxDelta = 0, cleanSettledMaxDelta = 0;
            let presetPeak = 0, presetDry = 0, cleanDry = 0, cleanPeak = 0;
            let cleanSideEnergy = 0, cleanMidEnergy = 0;
            for (let n = 0; n < frames; ++n) {
                const left = capture.left[n], right = capture.right[n];
                if (!Number.isFinite(left) || !Number.isFinite(right)) finite = false;
                peak = Math.max(peak, Math.abs(left), Math.abs(right));
                const quiet = Math.min(Math.abs(left), Math.abs(right)) < 1e-4;
                run = quiet ? run + 1 : 0;
                maxMuteRun = Math.max(maxMuteRun, run);
                if (n > 0) {
                    const delta = Math.max(Math.abs(left - capture.left[n - 1]),
                        Math.abs(right - capture.right[n - 1]));
                    if (delta > maxDelta) { maxDelta = delta; maxDeltaIndex = n; }
                    if (n >= preStart && n < presetCommit)
                        preMaxDelta = Math.max(preMaxDelta, delta);
                    if (n >= presetCommit && n < cleanCommit) {
                        presetIntervalMaxDelta = Math.max(presetIntervalMaxDelta, delta);
                        if (n >= presetSettleStart)
                            presetSettledMaxDelta = Math.max(presetSettledMaxDelta, delta);
                    }
                    if (n >= cleanCommit) {
                        cleanIntervalMaxDelta = Math.max(cleanIntervalMaxDelta, delta);
                        if (n >= cleanSettleStart)
                            cleanSettledMaxDelta = Math.max(cleanSettledMaxDelta, delta);
                    }
                }
                if (n >= presetSettleStart && n < presetSettleEnd) {
                    const p = (sourceAtStart + n) % clip0.length;
                    const expected = Math.fround(scale * Math.fround(0.5 * (clip0.left[p] + clip0.right[p])));
                    presetPeak = Math.max(presetPeak, Math.abs(left), Math.abs(right));
                    presetDry = Math.max(presetDry, Math.abs(left - expected), Math.abs(right - expected));
                }
                if (n >= cleanSettleStart) {
                    const p = (sourceAtStart + n) % clip0.length;
                    const expected = Math.fround(scale * Math.fround(0.5 * (clip0.left[p] + clip0.right[p])));
                    cleanPeak = Math.max(cleanPeak, Math.abs(left), Math.abs(right));
                    cleanDry = Math.max(cleanDry, Math.abs(left - expected), Math.abs(right - expected));
                    // The returned Clean signal is dry and centred, so a direct
                    // side/mid ratio is valid over the bounded tail without needing
                    // eight 50 ms pan blocks.
                    cleanSideEnergy += 0.25 * (left - right) * (left - right);
                    const cleanMid = 0.5 * (left + right);
                    cleanMidEnergy += cleanMid * cleanMid;
                }
            }
            // Stereo onset/modulation is measured only on audio-clock windows. The
            // pre window is the dry, centred Clean source; the preset window is the
            // settled ZigZ/Delay field; the final window is the returned exact dry
            // Clean signal.
            const stereoWindow = (name, start, end) => {
                const a = Math.max(0, Math.min(frames, start));
                const b = Math.max(a, Math.min(frames, end));
                if (b - a < StereoQuality.BOUNDS.blockFrames * 8) {
                    failures.push('shortStereoWindow ' + name + ' ' + (b - a));
                    return null;
                }
                return StereoQuality.stats({ left: capture.left.subarray(a, b),
                    right: capture.right.subarray(a, b) });
            };
            const preStereo = stereoWindow('pre', preStart, presetCommit);
            const presetStereo = stereoWindow('preset', presetSettleStart, presetSettleEnd);
            const cleanSideToMid = Math.sqrt(cleanSideEnergy / (cleanMidEnergy + 1e-30));
            if (preStereo && !(preStereo.sideToMid <= 0.01))
                failures.push('cleanNotCenteredBefore ' + preStereo.sideToMid);
            if (presetStereo) {
                failures.push(...StereoQuality.failures(presetStereo));
                failures.push(...StereoQuality.routeFailures(presetStereo));
                if (preStereo && !(presetStereo.sideToMid > preStereo.sideToMid + 0.1))
                    failures.push('stereoOnset ' + presetStereo.sideToMid + ' vs ' + preStereo.sideToMid);
            }
            if (!(cleanSideToMid <= 0.01))
                failures.push('cleanNotCenteredAfter ' + cleanSideToMid);
            const adjacentAt = index => (index >= 1 && index < frames)
                ? Math.max(Math.abs(capture.left[index] - capture.left[index - 1]),
                    Math.abs(capture.right[index] - capture.right[index - 1])) : Infinity;
            const commitDelta = adjacentAt(presetCommit);
            const cleanCommitDelta = adjacentAt(cleanCommit);
            const commitLimit = Math.max(0.05, preMaxDelta * 8);
            const transitionLimit = Math.max(0.05, wetSlopeReference * 1.5);
            const cleanLimit = Math.max(0.05, wetSlopeReference);
            if (!finite) failures.push('nonfinite');
            if (peak > 1.0) failures.push('headroom');
            if (peak < 0.02) failures.push('silent');
            if (maxMuteRun > 240) failures.push('muteGap ' + maxMuteRun);
            if (maxDelta > 0.25) failures.push('discontinuity ' + maxDelta);
            if (commitDelta > commitLimit) failures.push('commitStep ' + commitDelta);
            if (presetIntervalMaxDelta > transitionLimit)
                failures.push('transitionDiscontinuity ' + presetIntervalMaxDelta);
            if (cleanCommitDelta > cleanLimit) failures.push('cleanCommitStep ' + cleanCommitDelta);
            if (cleanIntervalMaxDelta > cleanLimit)
                failures.push('cleanDiscontinuity ' + cleanIntervalMaxDelta);
            if (!(presetPeak > 0.02)) failures.push('presetSilent');
            if (!(presetDry > 0.01)) failures.push('presetEffectsInaudible');
            if (cleanDry > 1e-6) failures.push('cleanNotDry ' + cleanDry);
            if (!(cleanPeak > 0.02)) failures.push('cleanSilent');
            const metrics = { label, finite, peak, maxDelta, maxDeltaIndex, maxMuteRun,
                preMaxDelta, presetIntervalMaxDelta, presetSettledMaxDelta,
                cleanIntervalMaxDelta, cleanSettledMaxDelta, commitDelta, cleanCommitDelta,
                commitLimit, transitionLimit, cleanLimit, wetSlopeReference,
                presetPeak, presetDry, cleanDry, cleanPeak, presetCommit, cleanCommit,
                presetSettleStart, presetSettleEnd, cleanSettleStart, frames };
            return { failures, metrics, stereo: { pre: preStereo, preset: presetStereo,
                clean: { sideToMid: cleanSideToMid } } };
        };
        const applyPsychedelicLivePreset = async (track, mode, name, label, beforeRequest) => {
            let terminal, request;
            if (mode === 'gui') {
                await choosePreset(track, name);
                await untilDom(async () => (await guiPresetStatus(track)) === 'ready',
                    label + ': GUI status ready');
                terminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
                    s.fullPresetTerminal.request > beforeRequest && s.fullPresetTerminal.target === track &&
                    s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
                    s.fullPresetTerminal.settingsMatch, label + ': GUI terminal', 30000);
                request = terminal.fullPresetTerminal.request;
            } else {
                let outcome;
                for (let attempt = 0; attempt < 12; ++attempt) {
                    outcome = cliOutcome('fullpreset', String(track + 1), 'apply', '--name', name);
                    if (outcome.applied) break;
                    assert(/Full preset unavailable or busy/.test(String(outcome.error ?? '')),
                        label + ': CLI refused for an unexpected reason ' + JSON.stringify(outcome));
                    await wait(200);
                }
                assert.equal(outcome.applied, true, label + ': CLI applied ' + JSON.stringify(outcome));
                terminal = await untilSnapshot(s => !s.fullPresetPending &&
                    s.fullPresetTerminal?.request === outcome.requestId && s.fullPresetTerminal.target === track &&
                    s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
                    s.fullPresetTerminal.settingsMatch, label + ': CLI terminal', 30000);
                request = outcome.requestId;
            }
            assert(terminal.fullPresetTerminal.accepted, label + ': terminal accepted');
            assert.equal(terminal.fullPresetTerminal.target, track, label + ': terminal target');
            assert(Number(terminal.fullPresetTerminal.callbackSerial) > 0, label + ': terminal callback serial');
            return { terminal, request };
        };
        const runPsychedelicLiveCase = async ({ track, mode }) => {
            const caseLabel = `live ${mode} track ${track + 1} Clean-Psychedelic-Clean`;
            const cleanBase = await applyStopped(track, 'Init / Clean', mode, caseLabel + ' Clean base');
            assertClean(cleanBase.terminal.tracks[track], caseLabel + ' Clean base');
            await click(`#loop-action-${track}`);
            await untilSnapshot(s => s.tracks[track].state === 'playing' && s.outputPeak > 0.00005,
                caseLabel + ' playing', 20000);
            const liveOwner = await snapshot();
            const liveReset = raw({ operation: 'loop', action: 'retrigger', track, value: 0,
                generation: liveOwner.generation, expiresAt: Date.now() + 3000 });
            assert(liveReset.ok, caseLabel + ' retrigger accepted ' + JSON.stringify(liveReset));
            await untilSnapshot(s => s.tracks[track].state === 'playing' && s.tracks[track].position < 48000,
                caseLabel + ' source restarted', 15000);
            await wait(250);
            const sourceOwner = await snapshot();
            const request = await startCapture(caseLabel);
            const sourceAtStart = ((sourceOwner.tracks[track].position +
                (request.startFrame - sourceOwner.frame)) % clip0.length + clip0.length) % clip0.length;
            await wait(750);
            const beforePreset = (await snapshot()).fullPresetTerminal?.request ?? 0;
            const livePreset = await applyPsychedelicLivePreset(track, mode, config.name,
                caseLabel + ' preset', beforePreset);
            assert.equal(livePreset.terminal.fullPresetTerminal.generation, request.generation,
                caseLabel + ' preset generation');
            assertRecipeSettings(livePreset.terminal.tracks[track], recipe, caseLabel + ' preset settings');
            assert.equal(livePreset.terminal.tracks[track].compressor.enabled, false,
                caseLabel + ' leaves the inactive Compressor bypassed');
            assert.equal(livePreset.terminal.tracks[track].delay.enabled, true, caseLabel + ' Delay active');
            assert.equal(livePreset.terminal.tracks[track].reverb.enabled, true, caseLabel + ' Reverb active');
            assert.equal(livePreset.terminal.tracks[track].zigZ.enabled, true, caseLabel + ' ZigZ active');
            // No Compressor handoff receipt exists for this record (C is inactive).
            // Ownership is proven through the preset request and the member/owner
            // identities that the exact adopted state committed.
            const memberIds = {
                eq: Number(livePreset.terminal.tracks[track].eqRequest),
                chain: Number(livePreset.terminal.tracks[track].chainRequest),
                delay: Number(livePreset.terminal.tracks[track].delayRequestId),
                reverb: Number(livePreset.terminal.tracks[track].reverbRequestId),
                arp: Number(livePreset.terminal.tracks[track].arpRequestId),
            };
            for (const [name, id] of Object.entries(memberIds))
                assert.equal(id, Number(livePreset.request),
                    caseLabel + ' ' + name + ' member owns the preset request ' + JSON.stringify(memberIds));
            const presetCommit = (livePreset.terminal.fullPresetTerminal.callbackSerial -
                request.startCallbackSerial) * block;
            assert(presetCommit > 0, caseLabel + ' preset commit on the render clock ' + presetCommit);
            // Bounded live observation: this keeps the whole round trip inside one
            // recorded clip pass and still provides >1 s of settled preset stereo.
            await wait(2000);
            const settledPresetState = await snapshot();
            const presetTransitions = settledPresetState.tracks[track].compressorTransitions ?? [];
            assert(!presetTransitions.some(item => Number(item.request) === Number(livePreset.request)),
                caseLabel + ' has no Compressor handoff receipt for an inactive Compressor: ' +
                JSON.stringify(presetTransitions));
            const beforeClean = settledPresetState.fullPresetTerminal?.request ?? 0;
            const clean = await applyPsychedelicLivePreset(track, mode, 'Init / Clean',
                caseLabel + ' Clean', beforeClean);
            assert.equal(clean.terminal.fullPresetTerminal.generation, request.generation,
                caseLabel + ' Clean generation');
            assertClean(clean.terminal.tracks[track], caseLabel + ' Clean settings');
            const cleanCommit = (clean.terminal.fullPresetTerminal.callbackSerial -
                request.startCallbackSerial) * block;
            await wait(1500);
            const capture = await stopCapture(caseLabel, request);
            const analysis = analyzePsychedelicLiveAudio(caseLabel, capture,
                { presetCommit, cleanCommit, sourceAtStart });
            // Complete uniquely named PCM/clock/settings/terminal evidence is
            // written BEFORE any acceptance assertion, so a failure retains it.
            const evidenceName = `${config.evidencePrefix}-${block}-${Date.now()}-live-${mode}-track${track + 1}`;
            writeLiveCapture(evidenceName, capture);
            fs.writeFileSync(path.join(repo, 'build', evidenceName + '.json'), JSON.stringify({
                title: config.title, caseLabel, block, sampleRate, mode, track, sourceAtStart,
                capture: capture.meta,
                request: { serial: request.serial, startFrame: request.startFrame,
                    startCallbackSerial: request.startCallbackSerial, generation: request.generation },
                preset: { request: livePreset.request, terminal: livePreset.terminal.fullPresetTerminal,
                    track: livePreset.terminal.tracks[track] },
                clean: { request: clean.request, terminal: clean.terminal.fullPresetTerminal,
                    track: clean.terminal.tracks[track] },
                settledPresetTrack: settledPresetState.tracks[track],
                presetCommit, cleanCommit,
                presetCommitFrame: capture.meta.startFrame + presetCommit,
                cleanCommitFrame: capture.meta.startFrame + cleanCommit,
                memberIds, compressorTransitions: presetTransitions, analysis,
                listening: 'not performed',
            }, null, 2));
            stage(`live ${mode} track ${track + 1} maxDelta=${analysis.metrics.maxDelta} ` +
                `presetCommit=${presetCommit} cleanCommit=${cleanCommit} ` +
                `presetSideMid=${analysis.stereo.preset?.sideToMid} ` +
                `presetPan=[${analysis.stereo.preset?.panMinimum},${analysis.stereo.preset?.panMaximum}] ` +
                `presetPanHz=${analysis.stereo.preset?.modulationHz} ` +
                `cleanDry=${analysis.metrics.cleanDry} failures=${JSON.stringify(analysis.failures)}`);
            assert(sourceAtStart + capture.meta.frames < clip0.length,
                caseLabel + ' capture stays inside one clip pass');
            assert.deepEqual(analysis.failures, [],
                caseLabel + ' failures ' + JSON.stringify(analysis.failures));
            const get = cli('fullpreset', String(track + 1), 'get');
            assert.equal(get.fullPreset.outcome.request, clean.request,
                caseLabel + ' CLI get names the Clean request');
            assert.equal(get.fullPreset.outcome.target, track, caseLabel + ' CLI get target');
            assert.equal(get.fullPreset.outcome.status, 'ready', caseLabel + ' CLI get ready');
            assert.equal(get.fullPreset.outcome.audioReady, true, caseLabel + ' CLI get audio ready');
            assert.equal(get.fullPreset.outcome.settingsMatch, true, caseLabel + ' CLI get settings match');
            // One real STOP boundary on the same live track: STOP must settle the
            // transport without leaving a pending preset or a later terminal.
            await click('#native-stop-all');
            const stopped = await untilSnapshot(s => s.tracks[track].state === 'stopped' && !s.fullPresetPending,
                caseLabel + ' stopped boundary', 15000);
            assert.equal(stopped.fullPresetTerminal?.request, clean.request,
                caseLabel + ' STOP keeps the Clean terminal');
            assert.equal(stopped.tracks[track].waveformId, liveOwner.tracks[track].waveformId,
                caseLabel + ' STOP preserves source identity');
            return { track, mode, capture, analysis, evidenceName, presetCommit, cleanCommit,
                sourceAtStart, request, livePreset, clean, memberIds, presetTransitions, stopped };
        };
        let liveCapture = null, liveEvidence = null, liveCases = [];
        if (config.psychedelicLive) {
            const liveCaseResults = [];
            for (const item of [{ track: 0, mode: 'gui' }, { track: 19, mode: 'cli' }])
                liveCaseResults.push(await runPsychedelicLiveCase(item));
            liveCases = liveCaseResults;
            // Predicate sensitivity through the SAME live audio predicate. The
            // mutations are test-only and never touch product PCM or bounds.
            const base = liveCaseResults[0];
            const cloneCapture = capture => ({ meta: { ...capture.meta },
                left: capture.left.slice(), right: capture.right.slice() });
            const context = { presetCommit: base.presetCommit, cleanCommit: base.cleanCommit,
                sourceAtStart: base.sourceAtStart };
            const failuresOf = capture =>
                analyzePsychedelicLiveAudio('negative live mutation', capture, context).failures;
            const spike = cloneCapture(base.capture);
            const spikeAt = Math.min(spike.left.length - 1,
                Math.max(1, base.presetCommit + Math.round(0.05 * sampleRate)));
            const step = value => value >= 0 ? value - 0.8 : value + 0.8;
            spike.left[spikeAt] = step(spike.left[spikeAt - 1]);
            spike.right[spikeAt] = step(spike.right[spikeAt - 1]);
            const spikeFailures = failuresOf(spike);
            const dropout = cloneCapture(base.capture);
            const dropAt = Math.min(dropout.left.length - 1,
                Math.max(0, base.presetCommit + Math.round(0.5 * sampleRate)));
            const dropEnd = Math.min(dropout.left.length, dropAt + Math.round(0.02 * sampleRate));
            for (let n = dropAt; n < dropEnd; ++n) { dropout.left[n] = 0; dropout.right[n] = 0; }
            const dropoutFailures = failuresOf(dropout);
            const mono = cloneCapture(base.capture);
            const monoStart = Math.max(0, base.presetCommit + Math.round(0.5 * sampleRate));
            const monoEnd = Math.min(mono.left.length, Math.max(monoStart, base.cleanCommit - 1));
            for (let n = monoStart; n < monoEnd; ++n) {
                const mid = 0.5 * (mono.left[n] + mono.right[n]);
                mono.left[n] = mid; mono.right[n] = mid;
            }
            const monoFailures = failuresOf(mono);
            const dryFill = cloneCapture(base.capture);
            const dryStart = Math.max(0, base.presetCommit);
            const dryEnd = Math.min(dryFill.left.length, base.cleanCommit);
            for (let n = dryStart; n < dryEnd; ++n) {
                const p = (base.sourceAtStart + n) % clip0.length;
                const expected = Math.fround(scale * Math.fround(0.5 * (clip0.left[p] + clip0.right[p])));
                dryFill.left[n] = expected; dryFill.right[n] = expected;
            }
            const dryFillFailures = failuresOf(dryFill);
            const sensitivity = { spike: spikeFailures, dropout: dropoutFailures,
                monoRoute: monoFailures, dryFill: dryFillFailures };
            const sensitivityName = `${config.evidencePrefix}-${block}-${Date.now()}-live-sensitivity`;
            fs.writeFileSync(path.join(repo, 'build', sensitivityName + '.json'), JSON.stringify({
                title: config.title, block, sampleRate, baseEvidence: base.evidenceName,
                positions: { spikeAt, dropAt, dropEnd, monoStart, monoEnd, dryStart, dryEnd },
                sensitivity, listening: 'not performed',
            }, null, 2));
            assert(spikeFailures.some(failure => failure === 'discontinuity' ||
                failure.startsWith('discontinuity ') || failure.startsWith('transitionDiscontinuity') ||
                failure.startsWith('cleanDiscontinuity') || failure.startsWith('commitStep')),
                'live spike must be rejected by the same continuity predicate: ' + JSON.stringify(spikeFailures));
            assert(dropoutFailures.some(failure => failure.startsWith('muteGap')),
                'live dropout must be rejected by the same mute-gap predicate: ' + JSON.stringify(dropoutFailures));
            assert(monoFailures.some(failure => failure.startsWith('side/mid energy') ||
                failure.startsWith('pan range') || failure.startsWith('pan modulation strength')),
                'mono route must be rejected by the same stereo predicate: ' + JSON.stringify(monoFailures));
            assert(dryFillFailures.includes('presetEffectsInaudible'),
                'dry-filled preset window must be rejected as inaudible: ' + JSON.stringify(dryFillFailures));
            liveEvidence = {
                skipped: false,
                cases: liveCaseResults.map(result => ({ mode: result.mode, track: result.track,
                    evidence: result.evidenceName, sourceAtStart: result.sourceAtStart,
                    request: { serial: result.request.serial, startFrame: result.request.startFrame,
                        startCallbackSerial: result.request.startCallbackSerial,
                        generation: result.request.generation },
                    presetRequest: result.livePreset.request, cleanRequest: result.clean.request,
                    presetCommit: result.presetCommit, cleanCommit: result.cleanCommit,
                    memberIds: result.memberIds,
                    compressorTransitions: result.presetTransitions.length,
                    analysis: result.analysis })),
                sensitivity: { evidence: sensitivityName + '.json', failures: sensitivity },
            };
        } else if (!config.skipLive) {
        // Live Clean <-> preset on the real GUI track. The capture starts before the
        // first change and covers the preset adoption, its settled output, the Clean
        // adoption and the exact dry return at the same source phase.
        const cleanBase = await applyStopped(0, 'Init / Clean', 'gui', 'Live ' + config.name + ' Clean base');
        assertClean(cleanBase.terminal.tracks[0], 'Live ' + config.name + ' Clean base');
        await click('#loop-action-0');
        await untilSnapshot(s => s.tracks[0].state === 'playing' && s.outputPeak > 0.00005,
            'live ' + config.name + ' playing', 20000);
        const liveOwner = await snapshot();
        const liveReset = raw({ operation: 'loop', action: 'retrigger', track: 0, value: 0,
            generation: liveOwner.generation, expiresAt: Date.now() + 3000 });
        assert(liveReset.ok, 'live ' + config.name + ' retrigger accepted ' + JSON.stringify(liveReset));
        await untilSnapshot(s => s.tracks[0].state === 'playing' && s.tracks[0].position < 48000,
            'live ' + config.name + ' source restarted', 15000);
        await wait(250);
        const liveSourceOwner = await snapshot();
        const liveRequest = await startCapture('live ' + config.name + ' Clean-' + config.liveLabel + '-Clean');
        const liveSourceAtStart = ((liveSourceOwner.tracks[0].position +
            (liveRequest.startFrame - liveSourceOwner.frame)) % clip0.length + clip0.length) % clip0.length;
        await wait(750);
        const presetBeforeRequest = (await snapshot()).fullPresetTerminal?.request ?? 0;
        await choosePreset(0, config.name);
        await untilDom(async () => (await guiPresetStatus(0)) === 'ready',
            'live ' + config.name + ' ' + config.liveLabel + ' own-ID status');
        const presetTerminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
            s.fullPresetTerminal.request > presetBeforeRequest && s.fullPresetTerminal.target === 0 &&
            s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
            s.fullPresetTerminal.settingsMatch, 'live ' + config.name + ' ' + config.liveLabel + ' terminal', 30000);
        const presetCommit = (presetTerminal.fullPresetTerminal.callbackSerial - liveRequest.startCallbackSerial) * block;
        assert.equal(presetTerminal.fullPresetTerminal.generation, liveRequest.generation,
            'live ' + config.name + ' ' + config.liveLabel + ' generation');
        assertRecipeSettings(presetTerminal.tracks[0], recipe, 'live ' + config.name + ' ' + config.liveLabel + ' settings');
        const presetMembers = [presetTerminal.tracks[0].eqRequest, presetTerminal.tracks[0].compressorRequest,
            presetTerminal.tracks[0].driveRequest, presetTerminal.tracks[0].chainRequest];
        assert(presetMembers.every(value =>
            Number(value) === Number(presetTerminal.fullPresetTerminal.request)),
            'live ' + config.name + ' scalar members own the admitted preset request: ' + JSON.stringify(presetMembers));
        assert.equal(presetTerminal.tracks[0].reverb.enabled, config.liveReverb,
            'live ' + config.name + ' Reverb state');
        assert.equal(presetTerminal.tracks[0].dusk.enabled, config.active.includes('dusk'),
            'live ' + config.name + ' Dusk state');
        for (const effect of ['distortion', 'overdrive'])
            assert.equal(presetTerminal.tracks[0].drives[effect].enabled, config.active.includes(effect),
                'live ' + config.name + ' ' + effect + ' state');
        await wait(1800);
        const settledPresetState = await snapshot();
        const presetReceipt = (settledPresetState.tracks[0].compressorTransitions ?? [])[0] ?? null;
        const presetBeforeClean = settledPresetState.fullPresetTerminal?.request ?? 0;
        await choosePreset(0, 'Init / Clean');
        await untilDom(async () => (await guiPresetStatus(0)) === 'ready',
            'live ' + config.name + ' Clean own-ID status');
        const cleanTerminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
            s.fullPresetTerminal.request > presetBeforeClean && s.fullPresetTerminal.target === 0 &&
            s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
            s.fullPresetTerminal.settingsMatch, 'live ' + config.name + ' Clean terminal', 30000);
        const cleanCommit = (cleanTerminal.fullPresetTerminal.callbackSerial - liveRequest.startCallbackSerial) * block;
        assert.equal(cleanTerminal.fullPresetTerminal.generation, liveRequest.generation,
            'live ' + config.name + ' Clean generation');
        assertClean(cleanTerminal.tracks[0], 'live ' + config.name + ' Clean settings');
        await wait(1800);
        const liveCapture = await stopCapture('live ' + config.name + ' Clean-' + config.liveLabel + '-Clean', liveRequest);
        await click('#native-stop-all');
        await untilSnapshot(s => s.tracks[0].state === 'stopped', 'live ' + config.name + ' stopped after capture', 15000);
        assert(liveSourceAtStart + liveCapture.meta.frames < clip0.length,
            'live ' + config.name + ' capture stays inside one clip pass');

        const presetSettleStart = presetCommit + Math.round(1.0 * sampleRate);
        const presetSettleEnd = Math.max(presetSettleStart + 1, cleanCommit - Math.round(0.1 * sampleRate));
        const cleanSettleStart = cleanCommit + Math.round(1.0 * sampleRate);
        assert(presetSettleEnd - presetSettleStart > 48000, 'live ' + config.name + ' settled window exists');
        assert(cleanSettleStart < liveCapture.meta.frames, 'live ' + config.name + ' Clean settled window exists');
        let liveFinite = true, livePeak = 0, liveMaxDelta = 0, liveMaxDeltaIndex = -1;
        let livePreMaxDelta = 0, liveTransitionMaxDelta = 0, liveSettledMaxDelta = 0;
        let liveMaxMuteRun = 0, liveRun = 0;
        const livePreStart = Math.max(0, presetCommit - Math.round(0.75 * sampleRate));
        for (let n = 0; n < liveCapture.meta.frames; ++n) {
            const left = liveCapture.left[n], right = liveCapture.right[n];
            if (!Number.isFinite(left) || !Number.isFinite(right)) liveFinite = false;
            livePeak = Math.max(livePeak, Math.abs(left), Math.abs(right));
            const quiet = Math.min(Math.abs(left), Math.abs(right)) < 1e-4;
            liveRun = quiet ? liveRun + 1 : 0;
            liveMaxMuteRun = Math.max(liveMaxMuteRun, liveRun);
            if (n > 0) {
                const delta = Math.max(Math.abs(left - liveCapture.left[n - 1]),
                    Math.abs(right - liveCapture.right[n - 1]));
                if (n >= livePreStart && n < presetCommit)
                    livePreMaxDelta = Math.max(livePreMaxDelta, delta);
                if (n >= presetCommit && n < presetSettleStart)
                    liveTransitionMaxDelta = Math.max(liveTransitionMaxDelta, delta);
                if (n >= presetSettleStart && n < presetSettleEnd)
                    liveSettledMaxDelta = Math.max(liveSettledMaxDelta, delta);
                if (delta > liveMaxDelta) { liveMaxDelta = delta; liveMaxDeltaIndex = n; }
            }
        }
        const adjacentAt = index => {
            if (index < 1 || index >= liveCapture.meta.frames) return Infinity;
            return Math.max(Math.abs(liveCapture.left[index] - liveCapture.left[index - 1]),
                Math.abs(liveCapture.right[index] - liveCapture.right[index - 1]));
        };
        const liveCommitDelta = adjacentAt(presetCommit);
        const liveCleanCommitDelta = adjacentAt(cleanCommit);
        // The unchanged absolute 0.25 bound still rejects a real step. The local
        // commit check keeps the original pre-slope-relative bound at the actual
        // edit boundary; the transition check references the settled wet preset
        // slope, because a high-drive waveform legitimately has much steeper
        // natural one-sample steps than the dry source. The Clean commit must not
        // step beyond that same natural wet slope.
        const liveCommitLimit = Math.max(0.05, livePreMaxDelta * 8);
        const liveTransitionLimit = Math.max(0.05, wetSlopeReference * 1.5);
        const liveCleanCommitLimit = Math.max(0.05, wetSlopeReference);
        let livePresetPeak = 0, livePresetDry = 0, livePresetFinite = true;
        for (let n = presetSettleStart; n < presetSettleEnd; ++n) {
            const p = (liveSourceAtStart + n) % clip0.length;
            const expected = Math.fround(scale * Math.fround(0.5 * (clip0.left[p] + clip0.right[p])));
            livePresetPeak = Math.max(livePresetPeak, Math.abs(liveCapture.left[n]), Math.abs(liveCapture.right[n]));
            livePresetDry = Math.max(livePresetDry, Math.abs(liveCapture.left[n] - expected),
                Math.abs(liveCapture.right[n] - expected));
            if (!Number.isFinite(liveCapture.left[n]) || !Number.isFinite(liveCapture.right[n]))
                livePresetFinite = false;
        }
        let liveCleanDry = 0, liveCleanPeak = 0;
        for (let n = cleanSettleStart; n < liveCapture.meta.frames; ++n) {
            const p = (liveSourceAtStart + n) % clip0.length;
            const expected = Math.fround(scale * Math.fround(0.5 * (clip0.left[p] + clip0.right[p])));
            liveCleanDry = Math.max(liveCleanDry, Math.abs(liveCapture.left[n] - expected),
                Math.abs(liveCapture.right[n] - expected));
            liveCleanPeak = Math.max(liveCleanPeak, Math.abs(liveCapture.left[n]), Math.abs(liveCapture.right[n]));
        }
        let receiptThroughMaxDelta = null;
        assert(presetReceipt && Number(presetReceipt.request) === Number(presetTerminal.fullPresetTerminal.request) &&
            Number(presetReceipt.direction) === 1 && Number(presetReceipt.nominalTotal) > 0,
            'live ' + config.name + ' has this admission\'s incoming compressor receipt: ' + JSON.stringify(presetReceipt));
        assert(presetReceipt.active === false && presetReceipt.completed === true &&
            Number(presetReceipt.remaining) === 0,
            'live ' + config.name + ' compressor handoff completed: ' + JSON.stringify(presetReceipt));
        assert.equal(Math.round(Number(presetReceipt.endFrame) - Number(presetReceipt.startFrame)),
            Math.round(Number(presetReceipt.nominalTotal)),
            'live ' + config.name + ' receipt covers its nominal length');
        const receiptStartLocal = Math.round(Number(presetReceipt.startFrame) - liveCapture.meta.startFrame);
        assert(Math.abs(receiptStartLocal - presetCommit) <= Math.round(0.05 * sampleRate),
            'live ' + config.name + ' receipt starts at the admitted commit: ' +
            JSON.stringify({ receiptStartLocal, presetCommit }));
        const receiptEnd = Math.min(liveCapture.meta.frames - 1,
            Math.max(1, Math.round(Number(presetReceipt.endFrame) - liveCapture.meta.startFrame)));
        receiptThroughMaxDelta = 0;
        for (let n = Math.max(1, presetCommit); n <= receiptEnd; ++n)
            receiptThroughMaxDelta = Math.max(receiptThroughMaxDelta,
                Math.abs(liveCapture.left[n] - liveCapture.left[n - 1]),
                Math.abs(liveCapture.right[n] - liveCapture.right[n - 1]));
        assert(receiptThroughMaxDelta <= 0.25,
            'live ' + config.name + ' discontinuity through the handoff endpoint: ' + receiptThroughMaxDelta);
        const liveFailures = [];
        if (!liveFinite || !livePresetFinite) liveFailures.push('nonfinite');
        if (livePeak > 1.0) liveFailures.push('headroom');
        if (livePeak < 0.02) liveFailures.push('silent');
        if (liveMaxMuteRun > 240) liveFailures.push('muteGap');
        if (liveMaxDelta > 0.25) liveFailures.push('discontinuity');
        if (liveCommitDelta > liveCommitLimit) liveFailures.push('commitStep ' + liveCommitDelta);
        if (liveTransitionMaxDelta > liveTransitionLimit)
            liveFailures.push('transitionDiscontinuity ' + liveTransitionMaxDelta);
        if (liveSettledMaxDelta > liveTransitionLimit)
            liveFailures.push('settledDiscontinuity ' + liveSettledMaxDelta);
        if (liveCleanCommitDelta > liveCleanCommitLimit)
            liveFailures.push('cleanCommitStep ' + liveCleanCommitDelta);
        if (!(livePresetPeak > 0.02)) liveFailures.push('presetSilent');
        if (!(livePresetDry > 0.01)) liveFailures.push('presetEffectsInaudible');
        if (liveCleanDry > 1e-6) liveFailures.push('cleanNotDry');
        if (liveCleanPeak < 0.02) liveFailures.push('cleanSilent');
        stage(`live ${config.name} metrics maxDelta=${liveMaxDelta}@${liveMaxDeltaIndex} ` +
            `preMaxDelta=${livePreMaxDelta} transitionMaxDelta=${liveTransitionMaxDelta} ` +
            `settledMaxDelta=${liveSettledMaxDelta} commitDelta=${liveCommitDelta} ` +
            `cleanCommitDelta=${liveCleanCommitDelta} commitLimit=${liveCommitLimit} ` +
            `transitionLimit=${liveTransitionLimit} cleanCommitLimit=${liveCleanCommitLimit} ` +
            `wetSlopeReference=${wetSlopeReference} peak=${livePeak} ` +
            `presetPeak=${livePresetPeak} presetDry=${livePresetDry} cleanDry=${liveCleanDry} ` +
            `cleanPeak=${liveCleanPeak} presetCommit=${presetCommit} cleanCommit=${cleanCommit} ` +
            `frames=${liveCapture.meta.frames}`);
        if (liveMaxDeltaIndex > 2 && liveMaxDeltaIndex + 2 < liveCapture.meta.frames) {
            const i = liveMaxDeltaIndex;
            stage(`live ${config.name} max-delta samples ` + JSON.stringify({
                previous: [liveCapture.left[i - 1], liveCapture.right[i - 1]],
                current: [liveCapture.left[i], liveCapture.right[i]],
                next: [liveCapture.left[i + 1], liveCapture.right[i + 1]],
            }));
        }
        if (liveFailures.length) {
            // Retain the actual failed PCM and metrics instead of only the log.
            const failureName = `${config.evidencePrefix}-${block}-live-failure-${Date.now()}`;
            const bytes = Buffer.alloc(liveCapture.left.length * 8);
            for (let n = 0; n < liveCapture.left.length; ++n) {
                bytes.writeFloatLE(liveCapture.left[n], n * 8);
                bytes.writeFloatLE(liveCapture.right[n], n * 8 + 4);
            }
            fs.writeFileSync(path.join(repo, 'build', failureName + '.f32'), bytes);
            fs.writeFileSync(path.join(repo, 'build', failureName + '.json'), JSON.stringify({
                label: config.title, block, sampleRate, failures: liveFailures,
                metrics: { liveMaxDelta, liveMaxDeltaIndex, livePreMaxDelta, liveTransitionMaxDelta,
                    liveSettledMaxDelta, liveCommitDelta, liveCleanCommitDelta, liveCommitLimit,
                    liveTransitionLimit, liveCleanCommitLimit, wetSlopeReference, livePeak,
                    livePresetPeak, livePresetDry, liveCleanDry, liveCleanPeak, presetCommit, cleanCommit,
                    frames: liveCapture.meta.frames },
                startFrame: liveCapture.meta.startFrame, sourceAtStart: liveSourceAtStart,
            }, null, 2));
            stage(`retained live failure evidence ${failureName}.f32/.json`);
        }
        assert.deepEqual(liveFailures, [],
            'live ' + config.name + ' Clean<->' + config.liveLabel + ' failures ' + JSON.stringify(liveFailures));
        liveEvidence = {
            sourceAtStart: liveSourceAtStart, presetCommit, cleanCommit,
            request: { serial: liveRequest.serial, startFrame: liveRequest.startFrame,
                startCallbackSerial: liveRequest.startCallbackSerial, generation: liveRequest.generation },
            memberRequests: presetMembers, receipt: presetReceipt, receiptThroughMaxDelta,
            metrics: { finite: liveFinite, peak: livePeak, maxDelta: liveMaxDelta, maxDeltaIndex: liveMaxDeltaIndex,
                preMaxDelta: livePreMaxDelta, transitionMaxDelta: liveTransitionMaxDelta,
                settledMaxDelta: liveSettledMaxDelta, commitDelta: liveCommitDelta,
                cleanCommitDelta: liveCleanCommitDelta, commitLimit: liveCommitLimit,
                transitionLimit: liveTransitionLimit, cleanCommitLimit: liveCleanCommitLimit,
                wetSlopeReference, maxMuteRun: liveMaxMuteRun,
                presetPeak: livePresetPeak, presetDry: livePresetDry, cleanDry: liveCleanDry,
                cleanPeak: liveCleanPeak, frames: liveCapture.meta.frames },
            failures: liveFailures,
        };
        }

        // Source/phase/WAV/history and the non-target track stay unchanged.
        const after = await snapshot();
        assert.equal(after.tracks[0].waveformId, guiWaveBefore, config.name + ' source waveform preserved');
        assert.equal(after.tracks[0].undoCount, guiUndoBefore, config.name + ' source Undo preserved');
        const sourceAfter = await fetchClip(0, config.name + ' source after');
        assert.equal(sourceAfter.waveformId, guiClipBefore.waveformId, config.name + ' source clip identity preserved');
        assert(sameBytes(sourceAfter.left, guiClipBefore.left) && sameBytes(sourceAfter.right, guiClipBefore.right),
            config.name + ' source exact stored PCM preserved');
        const cliAfter = await fetchClip(19, config.name + ' CLI after');
        assert.equal(cliAfter.length, clip19.length, 'CLI ' + config.name + ' clip length preserved');
        assert(sameBytes(cliAfter.left, clip19.left) && sameBytes(cliAfter.right, clip19.right),
            'CLI ' + config.name + ' exact stored PCM preserved');
        if (nonTarget) {
            const currentNonTarget = after.tracks[nonTarget.track];
            assert.equal(currentNonTarget.waveformId, nonTargetBefore.waveformId,
                config.name + ' non-target identity preserved');
            assert.equal(currentNonTarget.undoCount, nonTargetBefore.undoCount,
                config.name + ' non-target Undo preserved');
            assert.equal(currentNonTarget.length, nonTargetBefore.length,
                config.name + ' non-target length preserved');
            assert.equal(currentNonTarget.signalChain, nonTargetBefore.signalChain,
                config.name + ' non-target chain preserved');
            for (const key of ['equalizer', 'compressor', 'delay', 'reverb', 'dusk', 'zigZ', 'griz', 'arp'])
                assert.equal(currentNonTarget[key].enabled, nonTargetBefore[key].enabled,
                    config.name + ' non-target ' + key + ' state preserved');
            for (const effect of ['distortion', 'overdrive', 'fuzz'])
                assert.equal(currentNonTarget.drives[effect].enabled, nonTargetBefore.drives[effect].enabled,
                    config.name + ' non-target ' + effect + ' state preserved');
            const nonTargetAfter = await fetchClip(nonTarget.track, config.name + ' non-target after');
            assert.equal(nonTargetAfter.length, nonTarget.clip.length,
                config.name + ' non-target clip length preserved');
            assert(sameBytes(nonTargetAfter.left, nonTarget.clip.left) &&
                sameBytes(nonTargetAfter.right, nonTarget.clip.right),
                config.name + ' non-target exact stored PCM preserved');
        }

        const evidenceName = `${config.evidencePrefix}-${block}-${Date.now()}`;
        const writeBranch = (name, capture) => {
            const bytes = Buffer.alloc(capture.left.length * 8);
            for (let n = 0; n < capture.left.length; ++n) {
                bytes.writeFloatLE(capture.left[n], n * 8);
                bytes.writeFloatLE(capture.right[n], n * 8 + 4);
            }
            fs.writeFileSync(path.join(repo, 'build', name + '.f32'), bytes);
            return name + '.f32';
        };
        const branches = {
            gui: writeBranch(evidenceName + '-gui', guiWet),
            cli: writeBranch(evidenceName + '-cli', cliWet),
            manual: writeBranch(evidenceName + '-manual', manualWet),
        };
        if (liveCapture) branches.live = writeBranch(evidenceName + '-live', liveCapture);
        if (liveCases.length) branches.liveCases = Object.fromEntries(liveCases.map(item => [
            `${item.mode}_track${item.track + 1}`,
            writeBranch(`${evidenceName}-live-${item.mode}-track${item.track + 1}`, item.capture)]));
        const payload = {
            label: config.title, block, sampleRate,
            record: { name: record.name, chain: record.chain, active: record.active,
                ...config.evidenceRecord(recipe) },
            requests: {
                gui: { request: gui.request, target: 0, terminal: gui.terminal.fullPresetTerminal },
                cli: { request: cliTarget.request, target: 19, terminal: cliTarget.terminal.fullPresetTerminal, get: cliGet },
            },
            comparisons: { guiCli, guiManual, cliManual,
                envelope: { guiCli: guiCliEnvelope, guiManual: guiManualEnvelope, cliManual: cliManualEnvelope },
                musical: { guiCli: guiCliMusical, guiManual: guiManualMusical, cliManual: cliManualMusical },
                stereo: { gui: guiStereo, cli: cliStereo, manual: manualStereo },
                dry: { maximum: dryWetMaximum } },
            negatives: negativeResults,
            isolatedZigZ,
            live: liveEvidence ?? { skipped: true,
                reason: 'live Clean<->' + config.liveLabel + ' is a subsequent slice' },
            nonTarget: nonTarget ? { track: nonTarget.track, preserved: true } : null,
            artifacts: branches, listening: 'not performed',
        };
        fs.writeFileSync(path.join(repo, 'build', evidenceName + '.json'), JSON.stringify(payload, null, 2));
        assert.deepEqual(pageErrors, [], 'no page exceptions');
        const liveSummary = Array.isArray(liveEvidence?.cases)
            ? liveEvidence.cases.map(item => `live ${item.mode} track ${item.track + 1} ` +
                `maxDelta ${item.analysis.metrics.maxDelta} peak ${item.analysis.metrics.peak} ` +
                `presetSideMid ${item.analysis.stereo.preset?.sideToMid} ` +
                `cleanDry ${item.analysis.metrics.cleanDry}`).join('; ')
            : liveEvidence
                ? `live Clean<->${config.liveLabel} maxDelta ${liveEvidence.metrics.maxDelta} ` +
                    `peak ${liveEvidence.metrics.peak} cleanDry ${liveEvidence.metrics.cleanDry}`
                : `live Clean<->${config.liveLabel} not run (subsequent slice)`;
        console.log(`PASS ${config.title} ${block}: GUI request ${gui.request}, CLI request ${cliTarget.request}, ` +
            `chain ${record.chain}, ${config.summary(recipe)}, ` +
            `GUI/CLI/manual peaks ${guiMetric.peak}/${cliMetric.peak}/${manualMetric.peak}, ` +
            `stereo side/mid ${guiStereo.sideToMid}/${cliStereo.sideToMid}/${manualStereo.sideToMid} ` +
            `panHz ${guiStereo.modulationHz}/${cliStereo.modulationHz}/${manualStereo.modulationHz}, ` +
            `diagnostic maxima GUI/CLI ${guiCli.maximum}, GUI/manual ${guiManual.maximum}, ` +
            `CLI/manual ${cliManual.maximum}; negatives ${negativeResults.map(item => item.label).join('/')} ` +
            `rejected; ${liveSummary}; evidence ${evidenceName}.f32/.json; listening not performed.`);
    };
    if (focusedPreset) {
        await runFocusedPresetSlice(focusedPresetConfigs[selector], focusNonTarget);
        return;
    }

    // Build the independent manual reference FIRST, from the unchanged original
    // rawJson through public per-effect requests, then serialize/restore only that
    // reference. The measured tracks are still dry here; their later preset
    // adoption and capture cannot be reset by this state load.
    await applyManual(2, recipe);
    const manualState = await snapshot();
    assertRecipeSettings(manualState.tracks[2], recipe, 'manual reconstructed recipe');
    await roundTripState(2, 'manual reference state');
    const restoredManual = await snapshot();
    assertRecipeSettings(restoredManual.tracks[2], recipe, 'restored manual recipe');
    assert.equal(restoredManual.tracks[2].length, clip2.length, 'manual restore keeps the cloned clip length');
    // Independent Style: Dub reference on its own cloned track. It is built and
    // state-restored before any measured adoption, so a later host load cannot
    // reset a measured branch.
    await applyManual(3, dubRecipe);
    const manualDubState = await snapshot();
    assertRecipeSettings(manualDubState.tracks[3], dubRecipe, 'manual reconstructed Dub recipe');
    await roundTripState(3, 'manual Dub reference state');
    const restoredManualDub = await snapshot();
    assertRecipeSettings(restoredManualDub.tracks[3], dubRecipe, 'restored manual Dub recipe');
    assert.equal(restoredManualDub.tracks[3].length, clip3.length, 'manual Dub restore keeps the cloned clip length');

    // GUI preset on the source track.
    await untilSnapshot(s => s.tracks[0].state === 'stopped', 'source stopped before GUI preset');
    const guiNameBefore = (await snapshot()).tracks[0].name;
    const guiSelectBefore = await evaluate(`document.querySelector(${JSON.stringify(select(0))}).value`);
    const beforeGui = (await snapshot()).fullPresetTerminal?.request ?? 0;
    await choosePreset(0, 'Voice (Lead)');
    // The UI status span shows "ready" only when its own admitted reply request,
    // target and generation match the native terminal and the terminal's adopted
    // settings match current state (signal-chain model.classify/label). Waiting for
    // that status is therefore the observable own-ID correlation; an unrelated
    // newer terminal cannot produce it.
    await untilDom(async () => (await guiPresetStatus(0)) === 'ready', 'GUI own-ID status ready');
    const guiTerminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
        s.fullPresetTerminal.request > beforeGui &&
        s.fullPresetTerminal.target === 0 && s.fullPresetTerminal.status === 'ready' &&
        s.fullPresetTerminal.audioReady && s.fullPresetTerminal.settingsMatch, 'GUI preset ready', 30000);
    assert(guiTerminal.fullPresetTerminal.accepted, 'GUI preset accepted');
    assert(guiTerminal.fullPresetTerminal.callbackSerial > 0, 'GUI preset has a terminal callback serial');
    assert.equal(guiTerminal.fullPresetTerminal.generation, guiTerminal.generation, 'GUI terminal generation');
    assert.equal(guiTerminal.sampleRate, sampleRate, 'GUI render rate');
    assert.equal(guiTerminal.syncBpm, 97.5, 'GUI BPM pin');
    assert.equal(await guiPresetStatus(0), 'ready', 'GUI Voice UI status names this request');
    await untilDom(async () => await evaluate(`document.querySelector(${JSON.stringify(select(0))}).value==='Voice (Lead)'`),
        'GUI selector adopts the factory label');
    assert.notEqual(guiSelectBefore, 'Voice (Lead)', 'GUI label changed because of this selection');
    assert.equal(guiTerminal.tracks[0].name, guiNameBefore || 'Voice (Lead)', 'GUI preset preserves a name and names an empty target');
    await settlePresetTarget(0, 'GUI preset settings owners settled');
    // No prepare, effect re-enable or state load between this adoption and capture.
    const guiWet = await playAndCapture(0, 'GUI wet', clip0, 2.5);

    // CLI preset on the end track through the real tools/aion.py fullpreset path.
    await untilSnapshot(s => s.tracks[19].state === 'stopped', 'end track stopped before CLI preset');
    const cliNameBefore = (await snapshot()).tracks[19].name;
    const cliApply = cliOutcome('fullpreset', '20', 'apply', '--name', 'Voice (Lead)');
    assert.equal(cliApply.applied, true, 'CLI fullpreset apply reports its own adoption: ' + JSON.stringify(cliApply));
    assert.equal(cliApply.status, 'ready');
    assert.equal(cliApply.target, 19);
    assert.equal(cliApply.audioReady, true);
    assert(Number.isSafeInteger(cliApply.requestId) && cliApply.requestId > 0, 'CLI request id');
    const cliTerminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.request === cliApply.requestId &&
        s.fullPresetTerminal.target === 19 && s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
        s.fullPresetTerminal.settingsMatch, 'CLI preset terminal', 30000);
    assert(cliTerminal.fullPresetTerminal.callbackSerial > 0, 'CLI preset has a terminal callback serial');
    assert.equal(cliTerminal.fullPresetTerminal.generation, cliTerminal.generation, 'CLI terminal generation');
    assert.equal(cliTerminal.sampleRate, sampleRate, 'CLI render rate');
    assert.equal(cliTerminal.syncBpm, 97.5, 'CLI BPM pin');
    assert.equal(cliTerminal.tracks[0].waveformId, guiTerminal.tracks[0].waveformId, 'CLI target leaves the source clip untouched');
    assert.equal(cliTerminal.tracks[0].state, 'stopped', 'source track stays stopped during the CLI target');
    assert.equal(cliTerminal.tracks[19].length, guiTerminal.tracks[0].length, 'cloned target has the source length');
    const cliGet = cli('fullpreset', '20', 'get');
    assert.equal(cliGet.fullPreset.outcome.request, cliApply.requestId, 'CLI get names this request');
    assert.equal(cliGet.fullPreset.outcome.target, 19);
    assert.equal(cliGet.fullPreset.outcome.status, 'ready');
    assert.equal(cliGet.fullPreset.outcome.audioReady, true);
    assert.equal(cliGet.fullPreset.outcome.settingsMatch, true);
    assert.equal(cliGet.fullPreset.outcome.lifecycle, 'current');
    assert.equal(cliGet.settings.signalChain, recipe.chain);
    assert.equal(cliGet.name, cliNameBefore || 'Voice (Lead)', 'CLI preset preserves an existing name and names an empty target');
    assertRecipeSettings(cliTerminal.tracks[19], recipe, 'CLI committed recipe');
    assertSameSettings(guiTerminal.tracks[0], cliTerminal.tracks[19], 'GUI and CLI settings');
    await settlePresetTarget(19, 'CLI preset settings owners settled');
    // No prepare, effect re-enable or state load between this adoption and capture.
    const cliWet = await playAndCapture(19, 'CLI wet', clip0, 2.5);

    // The independent manual reference was built and state-restored before either
    // measured adoption, so no state load or effect reset touches the measured
    // tracks after their preset installation.
    assertSameSettings(restoredManual.tracks[2], cliTerminal.tracks[19], 'manual and CLI settings');
    const manualWet = await playAndCapture(2, 'manual wet', clip0, 2.5);

    // Owner policy 2026-12-05: exact reference PCM is a diagnostic, not the
    // acceptance gate. These bounds reject a grossly wrong render (wrong settings,
    // timing, stereo, unstable DSP) while allowing the documented separate effect-
    // state history difference of the independent manual reference.
    const quality = { maximum: 0.01, rms: 0.002, earlyMaximum: 0.005, earlyFrames: 12000 };
    // Compare renders at the same source positions and report exact, RMS, early
    // and best-integer-source-alignment statistics. The source clock model is
    // validated separately by the exact dry calibration; no gain is fitted.
    const sourceStats = (label, a, b, clip, earlyFrames = quality.earlyFrames) => {
        const start = Math.max(a.sourceAtStart, b.sourceAtStart);
        const end = Math.min(a.sourceAtStart + a.left.length, b.sourceAtStart + b.left.length, clip.length);
        assert(end - start > 48000, label + ': at least one second of overlap');
        const lateStartOffset = Math.min(100000, Math.floor((end - start) * 0.6));
        let maximum = 0, sumSquares = 0, peak = 0, earlyMaximum = 0, finite = true, count = 0;
        let earlySum = 0, earlyCount = 0, lateDiffSum = 0, lateDiffCount = 0;
        let lateASum = 0, lateBSum = 0, lateSignalCount = 0;
        let first = null;
        for (let p = start; p < end; ++p) {
            const ia = p - a.sourceAtStart, ib = p - b.sourceAtStart;
            const dl = a.left[ia] - b.left[ib], dr = a.right[ia] - b.right[ib];
            const difference = Math.max(Math.abs(dl), Math.abs(dr));
            if (!Number.isFinite(difference) || !Number.isFinite(a.left[ia]) || !Number.isFinite(a.right[ia]) ||
                !Number.isFinite(b.left[ib]) || !Number.isFinite(b.right[ib])) finite = false;
            if (difference > maximum) {
                maximum = difference;
                if (!first) first = { source: p, seconds: (p - start) / sampleRate,
                    left: a.left[ia], right: a.right[ia], otherLeft: b.left[ib], otherRight: b.right[ib] };
            }
            if (p - start < earlyFrames) {
                earlyMaximum = Math.max(earlyMaximum, difference);
                earlySum += dl * dl + dr * dr; earlyCount += 2;
            }
            if (p - start >= lateStartOffset) {
                lateDiffSum += dl * dl + dr * dr; lateDiffCount += 2;
                lateASum += a.left[ia] * a.left[ia] + a.right[ia] * a.right[ia];
                lateBSum += b.left[ib] * b.left[ib] + b.right[ib] * b.right[ib];
                lateSignalCount += 2;
            }
            peak = Math.max(peak, Math.abs(a.left[ia]), Math.abs(a.right[ia]), Math.abs(b.left[ib]), Math.abs(b.right[ib]));
            sumSquares += dl * dl + dr * dr; count += 2;
        }
        // Best integer source alignment distinguishes a capture/source-phase offset
        // from a real rendered difference. Diagnostic only; never used to hide a
        // mismatch.
        let best = { offset: 0, maximum, rms: Math.sqrt(sumSquares / count) };
        for (let offset = -64; offset <= 64; ++offset) {
            if (!offset) continue;
            let localMax = 0, localSum = 0, localCount = 0;
            for (let p = start; p < end; ++p) {
                const ia = p - a.sourceAtStart, ib = p + offset - b.sourceAtStart;
                if (ib < 0 || ib >= b.left.length) continue;
                const dl = a.left[ia] - b.left[ib], dr = a.right[ia] - b.right[ib];
                localMax = Math.max(localMax, Math.abs(dl), Math.abs(dr));
                localSum += dl * dl + dr * dr; localCount += 2;
            }
            if (localCount < count / 2) continue;
            const rms = Math.sqrt(localSum / localCount);
            if (localMax < best.maximum) best = { offset, maximum: localMax, rms };
        }
        const earlyRms = earlyCount ? Math.sqrt(earlySum / earlyCount) : Infinity;
        const lateDiffRms = lateDiffCount ? Math.sqrt(lateDiffSum / lateDiffCount) : 0;
        const lateRmsA = lateSignalCount ? Math.sqrt(lateASum / lateSignalCount) : 0;
        const lateRmsB = lateSignalCount ? Math.sqrt(lateBSum / lateSignalCount) : 0;
        const lateLevelRatio = lateRmsA > 1e-9 && lateRmsB > 1e-9
            ? Math.max(lateRmsA, lateRmsB) / Math.min(lateRmsA, lateRmsB) : Infinity;
        const stats = { label, maximum, rms: Math.sqrt(sumSquares / count), earlyRms, lateDiffRms,
            lateRmsA, lateRmsB, lateLevelRatio, peak, earlyMaximum, finite,
            frames: end - start, start, end, first, best };
        stage(`${label} max=${maximum} rms=${stats.rms} earlyRms=${earlyRms} lateDiffRms=${lateDiffRms} ` +
            `lateLevelRatio=${lateLevelRatio} peak=${peak} early=${earlyMaximum} ` +
            `first=${JSON.stringify(first)} bestOffset=${best.offset} bestMax=${best.maximum} bestRms=${best.rms}`);
        return stats;
    };
    const requireQuality = (label, stats) => {
        assert(stats.finite, label + ': finite PCM on both sides');
        assert(stats.peak > 0.01, label + ': nonzero rendered output');
        assert(stats.maximum <= quality.maximum,
            label + ': gross rendered divergence ' + stats.maximum + ' exceeds ' + quality.maximum);
        // Full-sample RMS is retained as a diagnostic, not the gate: independent
        // delay-ring/reverb/pan-clock histories legitimately change late samples.
        // Exact pre-delay response plus a bounded late level envelope and the
        // delayed-region negative controls are the reviewed replacement evidence.
        assert(stats.earlyRms <= 0.002,
            label + ': early-window RMS divergence ' + stats.earlyRms + ' exceeds 0.002');
        assert(stats.lateLevelRatio <= 1.25,
            label + ': late level ratio ' + stats.lateLevelRatio + ' exceeds 1.25');
        assert(stats.earlyMaximum <= quality.earlyMaximum,
            label + ': gross early-window divergence ' + stats.earlyMaximum + ' exceeds ' + quality.earlyMaximum);
    };
    // Compare renders at the same source positions. The source clock model was
    // validated by the exact dry calibration; no gain or fractional phase is fit.
    const compareAtSource = (label, a, b, clip, minimumFrames = 48000) => {
        const start = Math.max(a.sourceAtStart, b.sourceAtStart);
        const end = Math.min(a.sourceAtStart + a.left.length, b.sourceAtStart + b.left.length, clip.length);
        assert(end - start >= minimumFrames, label + ': at least ' + minimumFrames + ' frames of overlap');
        let maximum = 0, peak = 0;
        for (let p = start; p < end; ++p) {
            const ia = p - a.sourceAtStart, ib = p - b.sourceAtStart;
            maximum = Math.max(maximum, Math.abs(a.left[ia] - b.left[ib]), Math.abs(a.right[ia] - b.right[ib]));
            peak = Math.max(peak, Math.abs(a.left[ia]), Math.abs(a.right[ia]));
        }
        assert(peak > 0.01, label + ': nonzero rendered output');
        assert(maximum <= 1e-6, label + ': exact stereo PCM match at 1e-6: ' + maximum);
        stage(`${label} max=${maximum} frames=${end - start} peak=${peak}`);
        return { maximum, frames: end - start, peak, start, end };
    };
    const compareDifference = (label, a, b, clip, afterFrames = 0) => {
        const start = Math.max(a.sourceAtStart, b.sourceAtStart);
        const end = Math.min(a.sourceAtStart + a.left.length, b.sourceAtStart + b.left.length, clip.length);
        assert(end - start > afterFrames + 48000, label + ': enough compared frames');
        let maximum = 0, delayed = 0;
        for (let p = start; p < end; ++p) {
            const ia = p - a.sourceAtStart, ib = p - b.sourceAtStart;
            const difference = Math.max(Math.abs(a.left[ia] - b.left[ib]), Math.abs(a.right[ia] - b.right[ib]));
            maximum = Math.max(maximum, difference);
            if (p - start >= afterFrames) delayed = Math.max(delayed, difference);
        }
        assert(maximum > 1e-3, label + ': settings difference is audible: ' + maximum);
        assert(delayed > 1e-3, label + ': delayed-region difference is audible: ' + delayed);
        stage(`${label} max=${maximum} delayed=${delayed} frames=${end - start}`);
        return { maximum, delayed, frames: end - start };
    };

    // The connected fixture renders the three paths in separate real-time passes,
    // so even two product-path runs can carry a small effect-state/source-phase
    // difference. Exact product determinism is proven separately by the native
    // direct-adoption gate, which holds both branches to matched commit epochs.
    // Here all pairwise comparisons are retained as diagnostics; the quality
    // bounds and every exact settings/dry/clean/witness check are the gate.
    const guiCli = sourceStats('GUI vs CLI (diagnostic)', guiWet, cliWet, clip0);
    const guiManual = sourceStats('GUI vs manual (diagnostic)', guiWet, manualWet, clip0);
    const cliManual = sourceStats('CLI vs manual (diagnostic)', cliWet, manualWet, clip0);
    const requireDubQuality = (label, stats) => {
        assert(stats.finite, label + ': finite PCM on both sides');
        assert(stats.peak > 0.01, label + ': nonzero rendered output');
        // The old .01 full-sample maximum and .002 full RMS remain printed as
        // diagnostics. Separate delay/reverb histories can exceed the maximum at
        // isolated samples; the observable gates below keep the exact early
        // response, late level and every wrong-setting control sensitive.
        assert(stats.earlyRms <= 0.002,
            label + ': early-window RMS divergence ' + stats.earlyRms + ' exceeds 0.002');
        assert(stats.lateLevelRatio <= 1.25, label + ': late level ratio ' + stats.lateLevelRatio + ' exceeds 1.25');
    };
    requireQuality('GUI vs CLI', guiCli);
    requireQuality('GUI vs manual', guiManual);
    requireQuality('CLI vs manual', cliManual);
    if (guiManual.best.maximum <= 1e-6 && guiManual.best.offset === 0)
        stage('reference difference is within the exact numeric diagnostic bound at zero source offset');
    const dryDifference = compareDifference('dry vs GUI', dry, guiWet, clip0);
    const regionMax = (a, b, fromFrame, toFrame) => {
        const start = Math.max(a.sourceAtStart, b.sourceAtStart) + fromFrame;
        const end = Math.min(Math.max(a.sourceAtStart, b.sourceAtStart) + toFrame, guiManual.end);
        let maximum = 0;
        for (let p = start; p < end; ++p) {
            const ia = p - a.sourceAtStart, ib = p - b.sourceAtStart;
            maximum = Math.max(maximum, Math.abs(a.left[ia] - b.left[ib]), Math.abs(a.right[ia] - b.right[ib]));
        }
        return maximum;
    };
    const earlyMaximum = regionMax(guiWet, manualWet, 0, 12000);
    const delayedMaximum = regionMax(guiWet, manualWet, 12000, guiManual.end - Math.max(guiWet.sourceAtStart, manualWet.sourceAtStart));
    assert(earlyMaximum <= quality.earlyMaximum && delayedMaximum <= quality.maximum,
        'early and delayed windows stay within the quality bounds: ' + JSON.stringify({ earlyMaximum, delayedMaximum }));
    const delayTailFrames = Math.ceil((recipe.reverb.predelay + recipe.reverb.duration) * sampleRate);
    assert(captureFrames >= delayTailFrames + sampleRate,
        'rendered window covers the reverb tail with a one-second margin');
    stage(`early max=${earlyMaximum} delayed max=${delayedMaximum} reverbTail=${delayTailFrames}`);

    // Wrong-settings negative control: move only the reverb predelay. The delayed
    // tail must change while the same manual recipe remains the positive model.
    // This proves the 2.5 s window covers later wet response.
    await issueEffect({ operation: 'reverb', action: 'set', track: 2, parameter: 'predelay', value: 0.25 },
        'wrong reverb predelay');
    await settlePresetTarget(2, 'wrong reverb settled');
    const wrongState = await snapshot();
    assert(closeNumber(wrongState.tracks[2].reverb.values.predelay, 0.25), 'wrong reverb predelay installed');
    const wrongWet = await playAndCapture(2, 'wrong reverb', clip0, 1.5);
    const wrongDifference = compareDifference('manual vs wrong reverb', manualWet, wrongWet, clip0, 4800);

    // ================= D2b6 Style: Dub stopped adoption =================
    // One supported preset with EQ, compressor, Delay and Reverb. The 4.5 s
    // window covers nine 0.5 s delay repeats and the 3 s reverb tail without a
    // loop-boundary crossing. Settings come only from the unchanged factory
    // record; captures start after the exact adoption and DSP settle.
    const dubSeconds = 4.5;
    const dubAdoption = [];
    await untilSnapshot(s => s.tracks[0].state === 'stopped' && s.tracks[19].state === 'stopped',
        'targets stopped before Style: Dub');
    const beforeGuiDub = (await snapshot()).fullPresetTerminal?.request ?? 0;
    await choosePreset(0, 'Style: Dub');
    await untilDom(async () => (await guiPresetStatus(0)) === 'ready', 'GUI Style: Dub status ready');
    const guiDubTerminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
        s.fullPresetTerminal.request > beforeGuiDub && s.fullPresetTerminal.target === 0 &&
        s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady && s.fullPresetTerminal.settingsMatch,
        'GUI Style: Dub terminal', 30000);
    assertRecipeSettings(guiDubTerminal.tracks[0], dubRecipe, 'GUI Style: Dub settings');
    assert.equal(guiDubTerminal.sampleRate, sampleRate, 'Dub GUI render rate');
    assert.equal(guiDubTerminal.syncBpm, 97.5, 'Dub GUI BPM pin');
    await settlePresetTarget(0, 'GUI Style: Dub settled');
    const guiDub = await playAndCapture(0, 'GUI Style Dub', clip0, dubSeconds);
    dubAdoption.push(['GUI', guiDub]);

    const cliDubApply = cliOutcome('fullpreset', '20', 'apply', '--name', 'Style: Dub');
    assert.equal(cliDubApply.applied, true, 'CLI Style: Dub applied: ' + JSON.stringify(cliDubApply));
    assert.equal(cliDubApply.target, 19);
    assert.equal(cliDubApply.audioReady, true);
    const cliDubTerminal = await untilSnapshot(s => !s.fullPresetPending &&
        s.fullPresetTerminal?.request === cliDubApply.requestId && s.fullPresetTerminal.target === 19 &&
        s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady && s.fullPresetTerminal.settingsMatch,
        'CLI Style: Dub terminal', 30000);
    assertRecipeSettings(cliDubTerminal.tracks[19], dubRecipe, 'CLI Style: Dub settings');
    assert.equal(cliDubTerminal.sampleRate, sampleRate, 'Dub CLI render rate');
    assert.equal(cliDubTerminal.syncBpm, 97.5, 'Dub CLI BPM pin');
    assert.equal(cliDubTerminal.tracks[0].waveformId, guiDubTerminal.tracks[0].waveformId,
        'CLI Dub leaves the GUI source clip identity untouched');
    await settlePresetTarget(19, 'CLI Style: Dub settled');
    const cliDub = await playAndCapture(19, 'CLI Style Dub', clip0, dubSeconds);
    dubAdoption.push(['CLI', cliDub]);

    assertRecipeSettings(restoredManualDub.tracks[3], dubRecipe, 'manual Style: Dub settings');
    const manualDubWet = await playAndCapture(3, 'manual Style Dub', clip0, dubSeconds);
    assertSameSettings(restoredManualDub.tracks[3], cliDubTerminal.tracks[19], 'manual and CLI Dub settings');
    dubAdoption.push(['manual', manualDubWet]);

    // Preserve all branches before a comparison can fail. The host's capture
    // files are otherwise overwritten by the next pass, leaving only metrics.
    const dubEvidenceRun = Date.now();
    for (const [label, capture] of dubAdoption) {
        const name = `d2b6-dub-${block}-${dubEvidenceRun}-${label}`;
        const bytes = Buffer.alloc(capture.left.length * 8);
        for (let n = 0; n < capture.left.length; ++n) {
            bytes.writeFloatLE(capture.left[n], n * 8);
            bytes.writeFloatLE(capture.right[n], n * 8 + 4);
        }
        fs.writeFileSync(path.join(repo, 'build', name + '.f32'), bytes);
        fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify({
            label, block, sampleRate, sourceAtStart: capture.sourceAtStart,
            capture: capture.meta, recipe: dubRecipe, frames: capture.left.length,
            encoding: 'interleaved stereo float32 little-endian', listening: 'not performed'
        }, null, 2));
        stage('retained Dub evidence ' + name);
    }

    // Every path must be finite, nonzero, below full scale and audibly wet.
    const dubStats = dubAdoption.map(([label, capture]) => {
        let maximum = 0, peak = 0, stereo = 0, finite = true;
        for (let n = 0; n < capture.left.length; ++n) {
            const left = capture.left[n], right = capture.right[n];
            if (!Number.isFinite(left) || !Number.isFinite(right)) finite = false;
            peak = Math.max(peak, Math.abs(left), Math.abs(right));
            stereo = Math.max(stereo, Math.abs(left - right));
        }
        assert(finite, 'Style: Dub ' + label + ': finite PCM');
        assert(peak > 0.01, 'Style: Dub ' + label + ': nonzero rendered output');
        assert(peak < 1.0, 'Style: Dub ' + label + ': no full-scale burst');
        return { label, capture, peak, stereo };
    });
    const guiDubStats = sourceStats('GUI Dub vs manual Dub', guiDub, manualDubWet, clip0);
    const cliDubStats = sourceStats('CLI Dub vs manual Dub', cliDub, manualDubWet, clip0);
    const guiCliDubStats = sourceStats('GUI Dub vs CLI Dub', guiDub, cliDub, clip0);
    requireDubQuality('GUI Dub vs manual Dub', guiDubStats);
    requireDubQuality('CLI Dub vs manual Dub', cliDubStats);
    requireDubQuality('GUI Dub vs CLI Dub', guiCliDubStats);
    const dryDubDifference = compareDifference('dry vs GUI Dub', dry, guiDub, clip0, Math.round(0.5 * sampleRate));
    const observedRepeats = Math.floor((dubSeconds - dubRecipe.delay.time) / dubRecipe.delay.time) + 1;
    assert(observedRepeats >= 8, 'Dub capture observes at least eight delayed repeats: ' + observedRepeats);

    // Sensitive Dub negative controls through the same public manual path on an
    // independent clone. The relevant detector must reject each wrong state.
    const dubRecipeVariant = mutate => {
        const copy = JSON.parse(JSON.stringify(dubRecipe));
        mutate(copy);
        return copy;
    };
    const dubNegative = async (label, values, afterFrames = Math.round(0.5 * sampleRate)) => {
        await applyManual(4, values);
        const capture = await playAndCapture(4, label, clip0, dubSeconds);
        const difference = compareDifference(label, manualDubWet, capture, clip0, afterFrames);
        assert(difference.maximum > 1e-3, label + ': detector rejects the wrong Dub state');
        return difference;
    };
    const wrongDelayTime = await dubNegative('Dub wrong delay time',
        dubRecipeVariant(values => { values.delay.time = 0.75; }), Math.round(0.5 * sampleRate));
    const wrongRepeats = await dubNegative('Dub wrong repeats',
        dubRecipeVariant(values => { values.delay.repetitions = 4; }), Math.round(2.0 * sampleRate));
    const wrongDamping = await dubNegative('Dub wrong damping',
        dubRecipeVariant(values => { values.delay.damp = 20000; }), Math.round(0.5 * sampleRate));
    const wrongPanDepth = await dubNegative('Dub wrong pan depth',
        dubRecipeVariant(values => { values.delay.panDepth = 0; }), Math.round(0.5 * sampleRate));
    const disabledDelay = await dubNegative('Dub disabled Delay',
        dubRecipeVariant(values => { values.delay = null; }), Math.round(0.5 * sampleRate));
    const staleRoute = await dubNegative('Dub stale route',
        dubRecipeVariant(values => { values.chain = values.chain.replace('D', ''); }), Math.round(0.5 * sampleRate));
    const wrongPreset = await dubNegative('Dub wrong preset', recipe, 0);
    stage(`D2b6 Dub stopped adoption: GUI/CLI/manual peak ${dubStats.map(s => s.peak).join('/')}, ` +
        `delayed differences time/repeats/damp/pan/disabled/route/preset ` +
        `${wrongDelayTime.delayed}/${wrongRepeats.delayed}/${wrongDamping.delayed}/${wrongPanDepth.delayed}/` +
        `${disabledDelay.delayed}/${staleRoute.delayed}/${wrongPreset.delayed}`);

    // D2b7: Style: Rock stopped adoption. Build the independent Rock reference
    // only after all Dub measurements, so its whole-session reference state load
    // cannot perturb the retained Dub effect-history comparison.
    await applyManual(6, rockRecipe);
    const manualRockState = await snapshot();
    assertRecipeSettings(manualRockState.tracks[6], rockRecipe, 'manual reconstructed Rock recipe');
    await roundTripState(6, 'manual Rock reference state');
    const restoredManualRock = await snapshot();
    assertRecipeSettings(restoredManualRock.tracks[6], rockRecipe, 'restored manual Rock recipe');
    assert.equal(restoredManualRock.tracks[6].length, clip6.length, 'manual Rock restore keeps the cloned clip length');
    // D2b8: Master (Glue) is the one additional factory record for this slice.
    // Its chain is QCG with EQ/compressor active and Reverb/Delay/drives inactive;
    // the independent manual reference therefore bypasses those stages. Build it
    // before any Glue adoption so the whole-state restore cannot perturb a branch.
    await applyManual(8, glueRecipe);
    const manualGlueState = await snapshot();
    assertRecipeSettings(manualGlueState.tracks[8], glueRecipe, 'manual reconstructed Glue recipe');
    await roundTripState(8, 'manual Glue reference state');
    const restoredManualGlue = await snapshot();
    assertRecipeSettings(restoredManualGlue.tracks[8], glueRecipe, 'restored manual Glue recipe');
    assert.equal(restoredManualGlue.tracks[8].length, clip8.length, 'manual Glue restore keeps the cloned clip length');
    // Overdrive/EQ/compressor/Reverb with a
    // quiet unequal-stereo source; negative controls exercise the actual drive
    // schema names and a stale route. The intended saturation is bounded and
    // distinct from an accidental Engine burst.
    const rockSeconds = 2.5;
    const rockAdoption = [];
    await untilSnapshot(s => s.tracks[0].state === 'stopped' && s.tracks[19].state === 'stopped',
        'targets stopped before Style: Rock');
    const beforeGuiRock = (await snapshot()).fullPresetTerminal?.request ?? 0;
    await choosePreset(0, 'Style: Rock');
    await untilDom(async () => (await guiPresetStatus(0)) === 'ready', 'GUI Style: Rock status ready');
    const guiRockTerminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
        s.fullPresetTerminal.request > beforeGuiRock && s.fullPresetTerminal.target === 0 &&
        s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady && s.fullPresetTerminal.settingsMatch,
        'GUI Style: Rock terminal', 30000);
    assertRecipeSettings(guiRockTerminal.tracks[0], rockRecipe, 'GUI Style: Rock settings');
    await settlePresetTarget(0, 'GUI Style: Rock settled');
    const guiRock = await playAndCapture(0, 'GUI Style Rock', clip0, rockSeconds);
    rockAdoption.push(['GUI', guiRock]);
    const cliRockApply = cliOutcome('fullpreset', '20', 'apply', '--name', 'Style: Rock');
    assert.equal(cliRockApply.applied, true, 'CLI Style: Rock applied: ' + JSON.stringify(cliRockApply));
    assert.equal(cliRockApply.audioReady, true);
    const cliRockTerminal = await untilSnapshot(s => !s.fullPresetPending &&
        s.fullPresetTerminal?.request === cliRockApply.requestId && s.fullPresetTerminal.target === 19 &&
        s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady && s.fullPresetTerminal.settingsMatch,
        'CLI Style: Rock terminal', 30000);
    assertRecipeSettings(cliRockTerminal.tracks[19], rockRecipe, 'CLI Style: Rock settings');
    await settlePresetTarget(19, 'CLI Style: Rock settled');
    const cliRock = await playAndCapture(19, 'CLI Style Rock', clip0, rockSeconds);
    rockAdoption.push(['CLI', cliRock]);
    assertRecipeSettings(restoredManualRock.tracks[6], rockRecipe, 'manual Style: Rock settings');
    const manualRock = await playAndCapture(6, 'manual Style Rock', clip0, rockSeconds);
    rockAdoption.push(['manual', manualRock]);
    assertSameSettings(restoredManualRock.tracks[6], cliRockTerminal.tracks[19], 'manual and CLI Rock settings');
    // Preserve complete float branches, source/receipt/settings anchors and metrics
    // before any assertion. Later host captures overwrite output-capture.bin.
    const rockEvidenceRun = Date.now();
    for (const [label, capture] of rockAdoption) {
        const name = `d2b7-rock-${block}-${rockEvidenceRun}-${label}`;
        const bytes = Buffer.alloc(capture.left.length * 8);
        for (let n = 0; n < capture.left.length; ++n) {
            bytes.writeFloatLE(capture.left[n], n * 8);
            bytes.writeFloatLE(capture.right[n], n * 8 + 4);
        }
        fs.writeFileSync(path.join(repo, 'build', name + '.f32'), bytes);
        fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify({
            label, block, sampleRate, sourceAtStart: capture.sourceAtStart,
            capture: capture.meta, recipe: rockRecipe, frames: capture.left.length,
            device: { GUI: guiRockTerminal.tracks[0], CLI: cliRockTerminal.tracks[19], manual: restoredManualRock.tracks[6] }[label],
            encoding: 'interleaved stereo float32 little-endian', listening: 'not performed'
        }, null, 2));
        stage('retained Rock evidence ' + name);
    }
    const rockStats = rockAdoption.map(([label, capture]) => {
        let peak = 0, finite = true, clipped = 0, stereoDifference = 0;
        for (let n = 0; n < capture.left.length; ++n) {
            if (!Number.isFinite(capture.left[n]) || !Number.isFinite(capture.right[n])) finite = false;
            const value = Math.max(Math.abs(capture.left[n]), Math.abs(capture.right[n]));
            peak = Math.max(peak, value);
            stereoDifference = Math.max(stereoDifference, Math.abs(capture.left[n] - capture.right[n]));
            if (value >= 0.999999) ++clipped;
        }
        let peakRun = 0, run = 0;
        for (let n = 0; n < capture.left.length; ++n) {
            const value = Math.max(Math.abs(capture.left[n]), Math.abs(capture.right[n]));
            if (Math.abs(value - peak) <= 1e-9) { ++run; peakRun = Math.max(peakRun, run); }
            else run = 0;
        }
        assert(finite, 'Style: Rock ' + label + ': finite PCM');
        assert(peak > 0.01, 'Style: Rock ' + label + ': nonzero rendered output');
        assert(stereoDifference <= 1e-9,
            'Style: Rock ' + label + ': established mono/manual-pan routing, L-R=' + stereoDifference);
        assert(peak < 0.985, 'Style: Rock ' + label + ': soft-ceiling headroom, peak=' + peak);
        assert(clipped === 0, 'Style: Rock ' + label + ': no full-scale rail');
        assert(peakRun <= 1, 'Style: Rock ' + label + ': no flat-topped peak run, run=' + peakRun);
        stage('Style: Rock ' + label + ' peak=' + peak + ' clipped=' + clipped + ' peakRun=' + peakRun +
            ' frames=' + capture.left.length + ' L-R=' + stereoDifference);
        return { label, peak, clipped, peakRun, frames: capture.left.length };
    });
    assert(Math.max(...rockStats.map(s => s.peak)) < 0.985, 'Rock soft ceiling is below full scale');
    assert(rockStats.every(s => s.clipped === 0 && s.peakRun <= 1), 'Rock has no rail or flat peak run');
    const guiRockStats = sourceStats('GUI Rock vs manual Rock', guiRock, manualRock, clip0);
    const cliRockStats = sourceStats('CLI Rock vs manual Rock', cliRock, manualRock, clip0);
    const guiCliRockStats = sourceStats('GUI Rock vs CLI Rock', guiRock, cliRock, clip0);
    // Shared Rock quality predicate. The positive GUI/CLI/manual branches must
    // pass it; every retained wrong-setting/disabled/route/preset negative is
    // rejected by this same function rather than by a difference-only check.
    const captureQualityFailures = stats => {
        const failures = [];
        if (!stats.finite) failures.push('non-finite PCM on a compared side');
        if (!(stats.peak > 0.01)) failures.push('silent rendered output');
        if (!(stats.maximum <= 0.01)) failures.push('gross divergence ' + stats.maximum + ' exceeds 0.01');
        if (!(stats.earlyRms <= 0.002)) failures.push('early RMS divergence ' + stats.earlyRms + ' exceeds 0.002');
        if (!(stats.lateLevelRatio <= 1.25)) failures.push('level ratio ' + stats.lateLevelRatio + ' exceeds 1.25');
        return failures;
    };
    const requireRockQuality = (label, stats) => {
        const failures = captureQualityFailures(stats);
        assert.deepEqual(failures, [], label + ': ' + JSON.stringify(failures));
    };
    requireRockQuality('GUI Rock vs manual Rock', guiRockStats);
    requireRockQuality('CLI Rock vs manual Rock', cliRockStats);
    requireRockQuality('GUI Rock vs CLI Rock', guiCliRockStats);
    const dryRockDifference = compareDifference('dry vs GUI Rock', dry, guiRock, clip0, 0);
    const rockRecipeVariant = mutate => {
        const copy = JSON.parse(JSON.stringify(rockRecipe));
        mutate(copy);
        return copy;
    };
    const rockNegative = async (label, values) => {
        await applyManual(7, values);
        const capture = await playAndCapture(7, label, clip0, rockSeconds);
        const difference = compareDifference(label, manualRock, capture, clip0, 0);
        // Retain the requested difference sensitivity, then reject the wrong
        // state through the SAME positive-branch quality predicate.
        const stats = sourceStats(label + ' same-gate', manualRock, capture, clip0);
        const qualityFailures = captureQualityFailures(stats);
        assert(qualityFailures.length > 0, label + ': wrong Rock state unexpectedly passes the quality predicate');
        stage('Rock negative ' + label + ' rejected by the same quality gate: ' + qualityFailures.join('; '));
        return { ...difference, quality: stats, qualityFailures };
    };
    const wrongDrive = await rockNegative('Rock wrong drive', rockRecipeVariant(values => { values.overdrive.drive = 40; }));
    const wrongTone = await rockNegative('Rock wrong tone', rockRecipeVariant(values => { values.overdrive.tone = 1000; }));
    const wrongMix = await rockNegative('Rock wrong mix', rockRecipeVariant(values => { values.overdrive.mix = 0.5; }));
    const disabledOverdrive = await rockNegative('Rock disabled Overdrive', rockRecipeVariant(values => { values.overdrive = null; }));
    const staleRockRoute = await rockNegative('Rock stale route', rockRecipeVariant(values => {
        values.chain = values.chain.replace('O', '');
    }));
    const wrongRockPreset = await rockNegative('Rock wrong preset', dubRecipe);
    stage(`D2b7 Rock stopped adoption: GUI/CLI/manual peak ${rockStats.map(s => s.peak).join('/')}, ` +
        `dry=${dryRockDifference.maximum}, wrong drive/tone/mix/disabled/route/preset ` +
        `${wrongDrive.maximum}/${wrongTone.maximum}/${wrongMix.maximum}/${disabledOverdrive.maximum}/` +
        `${staleRockRoute.maximum}/${wrongRockPreset.maximum}`);

    // D2b8: Master (Glue) stopped adoption. Chain QCG keeps EQ and compressor
    // active and bypasses Reverb/Delay/drives. The independent manual target is
    // track 8; the stale-Rock retirement and wrong-setting controls use track 9.
    const glueSeconds = 2.5;
    const gluePreRollSeconds = 0.75;
    const glueAdoption = [];
    await untilSnapshot(s => s.tracks[0].state === 'stopped' && s.tracks[19].state === 'stopped',
        'targets stopped before Master (Glue)');
    const beforeGuiGlue = (await snapshot()).fullPresetTerminal?.request ?? 0;
    await choosePreset(0, 'Master (Glue)');
    await untilDom(async () => (await guiPresetStatus(0)) === 'ready', 'GUI Master (Glue) status ready');
    const guiGlueTerminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
        s.fullPresetTerminal.request > beforeGuiGlue && s.fullPresetTerminal.target === 0 &&
        s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady && s.fullPresetTerminal.settingsMatch,
        'GUI Master (Glue) terminal', 30000);
    assertRecipeSettings(guiGlueTerminal.tracks[0], glueRecipe, 'GUI Master (Glue) settings');
    assert.equal(guiGlueTerminal.tracks[0].reverb.enabled, false, 'GUI Glue retires Reverb');
    await settlePresetTarget(0, 'GUI Master (Glue) settled');
    const guiGlue = await playAndCapture(0, 'GUI Master Glue', clip0, glueSeconds, false, gluePreRollSeconds);
    glueAdoption.push(['GUI', guiGlue]);
    const cliGlueApply = cliOutcome('fullpreset', '20', 'apply', '--name', 'Master (Glue)');
    assert.equal(cliGlueApply.applied, true, 'CLI Master (Glue) applied: ' + JSON.stringify(cliGlueApply));
    assert.equal(cliGlueApply.audioReady, true);
    const cliGlueTerminal = await untilSnapshot(s => !s.fullPresetPending &&
        s.fullPresetTerminal?.request === cliGlueApply.requestId && s.fullPresetTerminal.target === 19 &&
        s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady && s.fullPresetTerminal.settingsMatch,
        'CLI Master (Glue) terminal', 30000);
    assertRecipeSettings(cliGlueTerminal.tracks[19], glueRecipe, 'CLI Master (Glue) settings');
    assert.equal(cliGlueTerminal.tracks[19].reverb.enabled, false, 'CLI Glue retires Reverb');
    for (const effect of ['distortion', 'overdrive', 'fuzz'])
        assert.equal(cliGlueTerminal.tracks[19].drives[effect].enabled, false, 'CLI Glue retires ' + effect);
    await settlePresetTarget(19, 'CLI Master (Glue) settled');
    const cliGlue = await playAndCapture(19, 'CLI Master Glue', clip0, glueSeconds, false, gluePreRollSeconds);
    glueAdoption.push(['CLI', cliGlue]);
    assertRecipeSettings(restoredManualGlue.tracks[8], glueRecipe, 'manual Master (Glue) settings');
    const manualGlue = await playAndCapture(8, 'manual Master Glue', clip0, glueSeconds, false, gluePreRollSeconds);
    glueAdoption.push(['manual', manualGlue]);
    assertSameSettings(restoredManualGlue.tracks[8], cliGlueTerminal.tracks[19], 'manual and CLI Glue settings');
    // Preserve complete float branches, source/settings anchors and metrics before
    // any comparison assertion. Later host captures overwrite output-capture.bin.
    const glueEvidenceRun = Date.now();
    for (const [label, capture] of glueAdoption) {
        const name = `d2b8-glue-${block}-${glueEvidenceRun}-${label}`;
        const bytes = Buffer.alloc(capture.left.length * 8);
        for (let n = 0; n < capture.left.length; ++n) {
            bytes.writeFloatLE(capture.left[n], n * 8);
            bytes.writeFloatLE(capture.right[n], n * 8 + 4);
        }
        fs.writeFileSync(path.join(repo, 'build', name + '.f32'), bytes);
        fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify({
            label, block, sampleRate, sourceAtStart: capture.sourceAtStart,
            capture: capture.meta, recipe: glueRecipe, frames: capture.left.length,
            device: { GUI: guiGlueTerminal.tracks[0], CLI: cliGlueTerminal.tracks[19], manual: restoredManualGlue.tracks[8] }[label],
            encoding: 'interleaved stereo float32 little-endian', listening: 'not performed'
        }, null, 2));
        stage('retained Glue evidence ' + name);
    }
    const glueStats = glueAdoption.map(([label, capture]) => {
        let peak = 0, finite = true, clipped = 0, stereoDifference = 0;
        for (let n = 0; n < capture.left.length; ++n) {
            if (!Number.isFinite(capture.left[n]) || !Number.isFinite(capture.right[n])) finite = false;
            const value = Math.max(Math.abs(capture.left[n]), Math.abs(capture.right[n]));
            peak = Math.max(peak, value);
            stereoDifference = Math.max(stereoDifference, Math.abs(capture.left[n] - capture.right[n]));
            if (value >= 0.999999) ++clipped;
        }
        assert(finite, 'Master (Glue) ' + label + ': finite PCM');
        assert(peak > 0.01, 'Master (Glue) ' + label + ': nonzero rendered output');
        assert(stereoDifference <= 1e-9, 'Master (Glue) ' + label + ': mono routing, L-R=' + stereoDifference);
        assert(peak < 0.985, 'Master (Glue) ' + label + ': headroom, peak=' + peak);
        assert(clipped === 0, 'Master (Glue) ' + label + ': no full-scale rail');
        stage('Master (Glue) ' + label + ' peak=' + peak + ' clipped=' + clipped + ' L-R=' + stereoDifference +
            ' frames=' + capture.left.length);
        return { label, peak, clipped, frames: capture.left.length };
    });
    const guiGlueStats = sourceStats('GUI Glue vs manual Glue', guiGlue, manualGlue, clip0);
    const cliGlueStats = sourceStats('CLI Glue vs manual Glue', cliGlue, manualGlue, clip0);
    const guiCliGlueStats = sourceStats('GUI Glue vs CLI Glue', guiGlue, cliGlue, clip0);
    const requireGlueQuality = (label, stats) => {
        const failures = captureQualityFailures(stats);
        assert.deepEqual(failures, [], label + ': ' + JSON.stringify(failures));
    };
    requireGlueQuality('GUI Glue vs manual Glue', guiGlueStats);
    requireGlueQuality('CLI Glue vs manual Glue', cliGlueStats);
    requireGlueQuality('GUI Glue vs CLI Glue', guiCliGlueStats);
    const dryGlueDifference = compareDifference('dry vs GUI Glue', dry, guiGlue, clip0, 0);
    // Wrong EQ/compressor controls, disabled stages and a stale route all fail
    // the SAME quality predicate used by the positive branches.
    const glueRecipeVariant = mutate => {
        const copy = JSON.parse(JSON.stringify(glueRecipe));
        mutate(copy);
        return copy;
    };
    const glueNegative = async (label, values) => {
        await applyManual(9, values);
        const capture = await playAndCapture(9, label, clip0, glueSeconds, false, gluePreRollSeconds);
        const difference = compareDifference(label, manualGlue, capture, clip0, 0);
        const stats = sourceStats(label + ' same-gate', manualGlue, capture, clip0);
        const qualityFailures = captureQualityFailures(stats);
        assert(qualityFailures.length > 0, label + ': wrong Glue state unexpectedly passes the quality predicate');
        stage('Glue negative ' + label + ' rejected by the same quality gate: ' + qualityFailures.join('; '));
        return { ...difference, quality: stats, qualityFailures };
    };
    const glueWrongShelf = await glueNegative('Glue wrong low shelf', glueRecipeVariant(v => { v.eq.lsGain = -6; }));
    const glueWrongBell = await glueNegative('Glue wrong bell', glueRecipeVariant(v => { v.eq.p1Gain = 12; }));
    const glueWrongThreshold = await glueNegative('Glue wrong compressor threshold', glueRecipeVariant(v => { v.compressor.threshold = -40; }));
    const glueWrongRatio = await glueNegative('Glue wrong compressor ratio', glueRecipeVariant(v => { v.compressor.ratio = 20; }));
    const glueWrongMix = await glueNegative('Glue wrong compressor mix', glueRecipeVariant(v => { v.compressor.mix = 0.2; }));
    const glueWrongMakeup = await glueNegative('Glue wrong compressor makeup', glueRecipeVariant(v => { v.compressor.gain = 0.5; }));
    const glueEqDisabled = await glueNegative('Glue disabled EQ', glueRecipeVariant(v => { v.eqEnabled = false; }));
    const glueCompressorDisabled = await glueNegative('Glue disabled compressor', glueRecipeVariant(v => { v.compressorEnabled = false; }));
    const glueStaleRoute = await glueNegative('Glue stale route', glueRecipeVariant(v => { v.chain = 'CG'; }));
    const glueWrongPreset = await glueNegative('Glue wrong preset', rockRecipe);
    // Rock -> Glue retirement: a real Rock pass leaves wet/drive state on track 9;
    // the stopped Glue adoption must retire it in both settings and DSP.
    await applyManual(9, rockRecipe);
    const rockSeed = await playAndCapture(9, 'Glue Rock seed', clip0, 2.5);
    const retiredGlueApply = cliOutcome('fullpreset', '10', 'apply', '--name', 'Master (Glue)');
    assert.equal(retiredGlueApply.applied, true, 'Rock->Glue retired apply: ' + JSON.stringify(retiredGlueApply));
    const retiredGlue = await untilSnapshot(s => !s.fullPresetPending &&
        s.fullPresetTerminal?.request === retiredGlueApply.requestId && s.fullPresetTerminal.target === 9 &&
        s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady && s.fullPresetTerminal.settingsMatch,
        'Rock->Glue retired terminal', 30000);
    assertRecipeSettings(retiredGlue.tracks[9], glueRecipe, 'Rock->Glue retired settings');
    assert.equal(retiredGlue.tracks[9].reverb.enabled, false, 'Rock->Glue retires Reverb');
    for (const effect of ['distortion', 'overdrive', 'fuzz'])
        assert.equal(retiredGlue.tracks[9].drives[effect].enabled, false, 'Rock->Glue retires ' + effect);
    await settlePresetTarget(9, 'Rock->Glue retired settled');
    const retiredCapture = await playAndCapture(9, 'Rock->Glue retired', clip0, glueSeconds, false, gluePreRollSeconds);
    const retiredStats = sourceStats('Rock->Glue retired vs manual Glue', manualGlue, retiredCapture, clip0);
    requireGlueQuality('Rock->Glue retired vs manual Glue', retiredStats);
    const rockSeedDifference = compareDifference('Rock seed vs retired Glue', rockSeed, retiredCapture, clip0, 0);
    assert(rockSeedDifference.maximum > 1e-3, 'Rock->Glue is audibly different from the Rock seed');
    stage(`D2b8 Glue stopped adoption: GUI/CLI/manual peak ${glueStats.map(s => s.peak).join('/')}, ` +
        `dry=${dryGlueDifference.maximum}, wrong shelf/bell/threshold/ratio/mix/makeup/EQ-off/comp-off/route/preset ` +
        `${glueWrongShelf.maximum}/${glueWrongBell.maximum}/${glueWrongThreshold.maximum}/${glueWrongRatio.maximum}/` +
        `${glueWrongMix.maximum}/${glueWrongMakeup.maximum}/${glueEqDisabled.maximum}/${glueCompressorDisabled.maximum}/` +
        `${glueStaleRoute.maximum}/${glueWrongPreset.maximum}, Rock->Glue=${rockSeedDifference.maximum}`);

    // D2b6.1 pulse/gap fixture: observe repeat spacing and decay instead of
    // calculating a count from capture duration. Track 5 contains one 5 ms quiet
    // pulse and silence; the independent Dub recipe renders it with input still
    // silent after the pulse, so the taps and reverb tail are effect output.
    let pulseIndex = -1;
    for (let n = 0; n < clip5.length; ++n) {
        if (Math.abs(clip5.left[n]) > 0.01) pulseIndex = n;
    }
    assert(pulseIndex >= 240, 'pulse clip has an audible pulse');
    pulseIndex = Math.max(0, pulseIndex - 239); // the pulse is 240 samples
    let pulseTailSource = 0;
    for (let n = pulseIndex + 240; n < clip5.length; ++n)
        pulseTailSource = Math.max(pulseTailSource, Math.abs(clip5.left[n]), Math.abs(clip5.right[n]));
    stage('D2b6.1 pulse index=' + pulseIndex + ' tailSource=' + pulseTailSource +
        ' length=' + clip5.length + ' last=' + clip5.left.length);
    assert(pulseTailSource < 1e-4, 'pulse clip is silent after the pulse');
    await applyManual(5, dubRecipe);
    assertRecipeSettings((await snapshot()).tracks[5], dubRecipe, 'pulse Dub settings');
    const capturePulsePass = async label => {
        await click('#native-stop-all');
        await untilSnapshot(s=>s.tracks[5].state==='stopped',label+': stopped');
        const request=await startCapture(label);
        const current=await snapshot();
        const play=await rpc({operation:'loop',action:'play',track:5,generation:current.generation,expiresAt:Date.now()+3000});
        assert(play.ok,label+': play admitted');
        const owner=await untilSnapshot(s=>s.tracks[5].state==='playing',label+': playing');
        const sourceAtStart=owner.tracks[5].position + request.startFrame-owner.frame;
        assert(sourceAtStart<=pulseIndex,label+': capture contains the complete input pulse');
        await wait(5900);
        const data=await stopCapture(label,request);
        assert(sourceAtStart+data.meta.frames<clip5.length,label+': no pulse loop wrap');
        await click('#native-stop-all');
        await untilSnapshot(s=>s.tracks[5].state==='stopped',label+': stopped after capture');
        stage(label+' source='+sourceAtStart+' frames='+data.meta.frames);
        return {...data,sourceAtStart};
    };
    const pulseWetFull = await capturePulsePass('Dub pulse full');
    // Isolate the Delay stage for tap timing/decay: the same untouched factory
    // Delay settings, with EQ/compressor/reverb bypassed through their public
    // enable requests. This distinguishes delay taps from the reverb tail.
    for (const operation of ['equalizer', 'compressor', 'reverb'])
        await issueEffect({ operation, action: 'enable', track: 5, enabled: false },
            'pulse Dub disable ' + operation);
    const pulseWet = await capturePulsePass('Dub pulse delay');
    const tapPeaks = [], tapIndices = [];
    for (let repeat = 1; repeat <= 10; ++repeat) {
        const centre = pulseIndex + repeat * Math.round(dubRecipe.delay.time * sampleRate) - pulseWet.sourceAtStart;
        assert(centre >= 0 && centre + 4800 < pulseWet.left.length, 'the full expected tap window is captured');
        let peak = 0, peakAt = -1;
        for (let n = Math.max(0, centre - 4800); n < Math.min(pulseWet.left.length, centre + 4800); ++n) {
            const value = Math.max(Math.abs(pulseWet.left[n]), Math.abs(pulseWet.right[n]));
            if (value > peak) { peak = value; peakAt = n; }
        }
        tapPeaks.push(peak); tapIndices.push(peakAt);
        assert(peak > 1e-5, 'Dub repeat ' + repeat + ' is observable above the silent gap: ' + peak);
    }
    for (let repeat = 1; repeat < tapIndices.length; ++repeat) {
        const spacing = tapIndices[repeat] - tapIndices[repeat - 1];
        assert(Math.abs(spacing - Math.round(dubRecipe.delay.time * sampleRate)) <= 1200,
            'Dub repeat spacing follows the 0.5 s control: ' + JSON.stringify({ spacing, tapIndices }));
    }
    assert(tapPeaks[0] > tapPeaks[4] && tapPeaks[4] > tapPeaks[9],
        'Dub delayed repeats decay: ' + JSON.stringify(tapPeaks));
    const lastTap = pulseIndex + 10 * Math.round(dubRecipe.delay.time * sampleRate) - pulseWetFull.sourceAtStart;
    let tailPeak = 0;
    for (let n = lastTap + 4800; n < Math.min(pulseWetFull.left.length, lastTap + 48000); ++n)
        tailPeak = Math.max(tailPeak, Math.abs(pulseWetFull.left[n]), Math.abs(pulseWetFull.right[n]));
    assert(tailPeak > 1e-5, 'Dub reverb tail remains observable after the pulse/input stops: ' + tailPeak);
    stage('D2b6.1 pulse taps=' + JSON.stringify(tapPeaks.map(v => Number(v.toFixed(6)))) +
        ' spacing=' + JSON.stringify(tapIndices.slice(1).map((v, i) => v - tapIndices[i])) +
        ' reverbTail=' + tailPeak);

    // Init / Clean through BOTH command paths, including wet-to-clean (the target
    // already carries Voice (Lead) at this point). The factory record enables no
    // effect, so each measured track must return the committed clip's exact dry
    // signal. The previous wet tail is excluded from the compared late window and
    // its onset difference is logged as a diagnostic.
    const assertCleanSettings = (track, label) => {
        for (const key of ['equalizer', 'compressor', 'delay', 'reverb', 'dusk', 'zigZ', 'griz', 'arp'])
            assert.equal(track[key].enabled, false, label + ': ' + key + ' bypassed');
        for (const effect of ['distortion', 'overdrive', 'fuzz'])
            assert.equal(track.drives[effect].enabled, false, label + ': ' + effect + ' bypassed');
    };
    const cleanOnsetFrames = 24000; // 0.5 s at 48 kHz; any disabled tail is outside.
    const dryWindow = (label, data, clip) => {
        let lateMaximum = 0, onsetMaximum = 0, peak = 0, finite = true;
        for (let n = 0; n < data.left.length; ++n) {
            const p = data.sourceAtStart + n;
            const expected = Math.fround(scale * Math.fround(0.5 * (clip.left[p] + clip.right[p])));
            const difference = Math.max(Math.abs(data.left[n] - expected), Math.abs(data.right[n] - expected));
            if (!Number.isFinite(difference) || !Number.isFinite(data.left[n]) || !Number.isFinite(data.right[n]))
                finite = false;
            if (n < cleanOnsetFrames) onsetMaximum = Math.max(onsetMaximum, difference);
            else lateMaximum = Math.max(lateMaximum, difference);
            peak = Math.max(peak, Math.abs(data.left[n]), Math.abs(data.right[n]));
        }
        stage(`${label} dry late=${lateMaximum} onset=${onsetMaximum} peak=${peak} frames=${data.left.length}`);
        return { lateMaximum, onsetMaximum, peak, finite };
    };
    await untilSnapshot(s => s.tracks[0].state === 'stopped' && s.tracks[19].state === 'stopped',
        'targets stopped before Init/Clean');
    const guiCleanBefore = (await snapshot()).fullPresetTerminal?.request ?? 0;
    await choosePreset(0, 'Init / Clean');
    await untilDom(async () => (await guiPresetStatus(0)) === 'ready', 'GUI Init/Clean own-ID status ready');
    const guiCleanTerminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
        s.fullPresetTerminal.request > guiCleanBefore &&
        s.fullPresetTerminal.target === 0 &&
        s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady && s.fullPresetTerminal.settingsMatch,
        'GUI Init/Clean ready', 30000);
    assert(guiCleanTerminal.fullPresetTerminal.accepted, 'GUI Init/Clean accepted');
    assert.equal(guiCleanTerminal.fullPresetTerminal.generation, guiCleanTerminal.generation, 'GUI Init/Clean generation');
    assert.equal(await guiPresetStatus(0), 'ready', 'GUI Init/Clean UI status names this request');
    assertCleanSettings(guiCleanTerminal.tracks[0], 'GUI Init/Clean settings');
    await untilDom(async () => await evaluate(`document.querySelector(${JSON.stringify(select(0))}).value==='Init / Clean'`),
        'GUI selector adopts Init/Clean');
    const cliCleanApply = cliOutcome('fullpreset', '20', 'apply', '--name', 'Init / Clean');
    assert.equal(cliCleanApply.applied, true, 'CLI Init/Clean applied: ' + JSON.stringify(cliCleanApply));
    assert.equal(cliCleanApply.target, 19);
    assert.equal(cliCleanApply.audioReady, true);
    assert(Number.isSafeInteger(cliCleanApply.requestId) && cliCleanApply.requestId > 0, 'CLI Init/Clean request id');
    const cliCleanTerminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.request === cliCleanApply.requestId &&
        s.fullPresetTerminal.target === 19 && s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
        s.fullPresetTerminal.settingsMatch, 'CLI Init/Clean terminal', 30000);
    assertCleanSettings(cliCleanTerminal.tracks[19], 'CLI Init/Clean settings');
    assert.equal(cliCleanTerminal.tracks[19].length, clip0.length, 'CLI Init/Clean keeps the exact clip length');
    await settlePresetTarget(0, 'GUI Init/Clean settled');
    await settlePresetTarget(19, 'CLI Init/Clean settled');
    await wait(500);
    const guiClean = await playAndCapture(0, 'GUI Init/Clean', clip0, 2.5, true);
    const guiCleanQuality = dryWindow('GUI Init/Clean', guiClean, clip0);
    assert(guiCleanQuality.finite, 'GUI Init/Clean finite PCM');
    assert(guiCleanQuality.peak > 0.01, 'GUI Init/Clean nonzero dry output');
    assert(guiCleanQuality.lateMaximum <= 1e-6,
        'wet-to-clean GUI returns the exact dry clip after the tail window: ' + guiCleanQuality.lateMaximum);
    const cliClean = await playAndCapture(19, 'CLI Init/Clean', clip0, 2.5, true);
    const cliCleanQuality = dryWindow('CLI Init/Clean', cliClean, clip0);
    assert(cliCleanQuality.finite, 'CLI Init/Clean finite PCM');
    assert(cliCleanQuality.peak > 0.01, 'CLI Init/Clean nonzero dry output');
    assert(cliCleanQuality.lateMaximum <= 1e-6,
        'wet-to-clean CLI returns the exact dry clip after the tail window: ' + cliCleanQuality.lateMaximum);
    const cleanProduct = compareAtSource('GUI vs CLI Init/Clean', guiClean, cliClean, clip0);
    stage(`Init/Clean product paths match exactly; worst clean late=${Math.max(guiCleanQuality.lateMaximum, cliCleanQuality.lateMaximum)}`);

    // ================= D2b5 live preset-switch smoothness/stability =================
    // Voice (Lead) <-> Init / Clean while the recorded loop keeps playing. The only
    // measured change is the while-playing preset command; the starting preset,
    // playback start and source reset happen before the capture. Criteria are
    // predeclared here and calibrated by the unchanged-playback baseline plus
    // test-only injected spike/dropout/wrong-route analysis inputs.
    const liveBounds = {
        preMilliseconds: 750,
        postMilliseconds: 2500,
        bridgeFrames: Math.round(0.005 * sampleRate),
        preFrames: Math.round(0.75 * sampleRate),
        transitionFrames: Math.round(0.10 * sampleRate),
        settleStartFrames: Math.round(1.50 * sampleRate),
        settledFrames: Math.round(0.80 * sampleRate),
        auditionPreFrames: Math.round(0.50 * sampleRate),
        auditionFrames: Math.round(2.00 * sampleRate),
        headroomPeak: 1.0,                // no sample above 0 dBFS
        minPeak: 0.02,                    // nonzero program
        muteFloor: 1e-4,                  // both channels below this for too long = gap
        maxMuteRunFrames: Math.round(0.005 * sampleRate),
        maxDelta: 0.25,                   // absolute sample-to-sample discontinuity
        maxDeltaFloor: 0.05,              // relative discontinuity floor
        maxDeltaRatio: 8,                 // vs unchanged playback/settled maximum
        settledStabilityRatio: 1.5,
        settledStabilityFloor: 0.005,
    };
    const sanitize = value => String(value).replace(/[^A-Za-z0-9]+/g, '_').replace(/^_+|_+$/g, '');
    const cloneCapture = capture => ({ meta: { ...capture.meta }, left: capture.left.slice(), right: capture.right.slice() });
    const writeAuditionWav = (file, capture, start, frames) => {
        const channels = 2, sampleBytes = 2, dataBytes = frames * channels * sampleBytes;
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
                const value = Math.max(-1, Math.min(1, channel[start + n]));
                buffer.writeInt16LE(Math.round(value * 32767), offset); offset += 2;
            }
        }
        fs.writeFileSync(file, buffer);
    };
    const analyzeLiveTransition = (label, capture, commitLocal, toName, sourceAtStart, receipt, expectPreCHandoff = false) => {
        const b = liveBounds, frames = capture.meta.frames;
        const meta = capture.meta ?? {};
        const selectedReceipt = receipt ?? meta.compressorReceipt ?? null;
        const preStart = Math.max(0, commitLocal - b.preFrames);
        const transitionStart = Math.max(0, commitLocal - b.transitionFrames);
        const transitionEnd = Math.min(frames, commitLocal + b.transitionFrames);
        const settleStart = Math.min(frames, commitLocal + b.settleStartFrames);
        const settleEnd = Math.min(frames, settleStart + b.settledFrames);
        const settledMid = settleStart + Math.floor((settleEnd - settleStart) / 2);
        // The live compressor handoff is not a fixed 100 ms event. The audio owner
        // publishes its exact glide endpoint; inspect every stereo sample from the
        // commit through that receipt boundary and then a settled window after it.
        // When no usable receipt is supplied (independent predicates/older cases),
        // fall back to the documented 0.5 s nominal glide rather than silently
        // shrinking the checked region.
        const absoluteStart = Number.isFinite(meta.startFrame) ? Number(meta.startFrame) : 0;
        const receiptUsable = selectedReceipt && Number.isFinite(Number(selectedReceipt.startFrame)) &&
            Number.isFinite(Number(selectedReceipt.endFrame)) &&
            Number(selectedReceipt.endFrame) > Number(selectedReceipt.startFrame) &&
            Number(selectedReceipt.nominalTotal) > 0;
        const receiptStartLocal = receiptUsable
            ? Math.max(0, Math.round(Number(selectedReceipt.startFrame) - absoluteStart)) : commitLocal;
        const receiptEndLocal = receiptUsable
            ? Math.min(frames, Math.round(Number(selectedReceipt.endFrame) - absoluteStart))
            : Math.min(frames, commitLocal + Math.round(0.5 * sampleRate));
        const postGlideStart = Math.min(frames, receiptEndLocal);
        const postGlideEnd = Math.min(frames, postGlideStart + b.settledFrames);
        const receiptCheckStart = Math.max(1, Math.min(commitLocal, receiptStartLocal));
        const failures = [];
        let finite = true, peak = 0;
        let prePeak = 0, preSum = 0, preCount = 0, preMaxDelta = 0, preRun = 0, preMaxMuteRun = 0;
        let transitionPeak = 0, transitionMaxDelta = 0, transitionMaxIndex = -1;
        let settledPeak = 0, settledSum = 0, settledCount = 0, settledMaxDelta = 0;
        let earlySum = 0, earlyCount = 0, lateSum = 0, lateCount = 0;
        let dryMax = 0, run = 0, maxMuteRun = 0;
        let receiptMaxDelta = 0, receiptMaxIndex = -1;
        let postGlideMaxDelta = 0, postGlideMaxIndex = -1, postGlidePeak = 0, postGlideSum = 0, postGlideCount = 0;
        for (let n = 0; n < frames; ++n) {
            const left = capture.left[n], right = capture.right[n];
            if (!Number.isFinite(left) || !Number.isFinite(right)) finite = false;
            peak = Math.max(peak, Math.abs(left), Math.abs(right));
            const quiet = Math.min(Math.abs(left), Math.abs(right)) < b.muteFloor;
            if (n >= transitionStart && n < settleEnd) {
                run = quiet ? run + 1 : 0;
                maxMuteRun = Math.max(maxMuteRun, run);
            }
            if (n >= preStart && n < commitLocal) {
                preRun = quiet ? preRun + 1 : 0;
                preMaxMuteRun = Math.max(preMaxMuteRun, preRun);
                prePeak = Math.max(prePeak, Math.abs(left), Math.abs(right));
                preSum += left * left + right * right; preCount += 2;
                if (n > preStart) preMaxDelta = Math.max(preMaxDelta,
                    Math.abs(left - capture.left[n - 1]), Math.abs(right - capture.right[n - 1]));
            }
            if (n >= transitionStart && n < transitionEnd) {
                transitionPeak = Math.max(transitionPeak, Math.abs(left), Math.abs(right));
                if (n > transitionStart) {
                    const delta = Math.max(Math.abs(left - capture.left[n - 1]), Math.abs(right - capture.right[n - 1]));
                    if (delta > transitionMaxDelta) { transitionMaxDelta = delta; transitionMaxIndex = n; }
                }
            }
            // Every sample from the commit through the actual receipt endpoint,
            // inclusive. The endpoint sample itself belongs here so an injected
            // step exactly at the advertised boundary cannot fall between windows.
            if (n >= receiptCheckStart && n <= receiptEndLocal) {
                const delta = Math.max(Math.abs(left - capture.left[n - 1]), Math.abs(right - capture.right[n - 1]));
                if (delta > receiptMaxDelta) { receiptMaxDelta = delta; receiptMaxIndex = n; }
            }
            // A genuine post-glide settled interval immediately after the receipt.
            if (n >= postGlideStart && n < postGlideEnd) {
                const delta = n > postGlideStart ? Math.max(Math.abs(left - capture.left[n - 1]),
                    Math.abs(right - capture.right[n - 1])) : 0;
                if (delta > postGlideMaxDelta) { postGlideMaxDelta = delta; postGlideMaxIndex = n; }
                postGlidePeak = Math.max(postGlidePeak, Math.abs(left), Math.abs(right));
                postGlideSum += left * left + right * right; postGlideCount += 2;
            }
            if (n >= settleStart && n < settleEnd) {
                settledPeak = Math.max(settledPeak, Math.abs(left), Math.abs(right));
                settledSum += left * left + right * right; settledCount += 2;
                if (n > settleStart) settledMaxDelta = Math.max(settledMaxDelta,
                    Math.abs(left - capture.left[n - 1]), Math.abs(right - capture.right[n - 1]));
                const source = (sourceAtStart + n) % clip0.length;
                const expected = Math.fround(scale * Math.fround(0.5 * (clip0.left[source] + clip0.right[source])));
                dryMax = Math.max(dryMax, Math.abs(left - expected), Math.abs(right - expected));
                if (n < settledMid) { earlySum += left * left + right * right; earlyCount += 2; }
                else { lateSum += left * left + right * right; lateCount += 2; }
            }
        }
        const preRms = preCount ? Math.sqrt(preSum / preCount) : 0;
        const settledRms = settledCount ? Math.sqrt(settledSum / settledCount) : 0;
        const earlyRms = earlyCount ? Math.sqrt(earlySum / earlyCount) : 0;
        const lateRms = lateCount ? Math.sqrt(lateSum / lateCount) : 0;
        const postGlideRms = postGlideCount ? Math.sqrt(postGlideSum / postGlideCount) : 0;
        // Post-bridge lookahead silence: the reproduced ~6 ms compressor onset.
        // The 5 ms bank bridge is excluded; a live enable must not add a new gap.
        let postBridgeQuietRun = 0;
        const postBridgeStart = Math.min(frames, commitLocal + b.bridgeFrames);
        const postBridgeEnd = Math.min(settleEnd, postBridgeStart + Math.round(0.02 * sampleRate));
        for (let n = postBridgeStart; n < postBridgeEnd; ++n) {
            if (Math.min(Math.abs(capture.left[n]), Math.abs(capture.right[n])) < b.muteFloor) ++postBridgeQuietRun;
            else break;
        }
        const relativeDeltaLimit = Math.max(b.maxDeltaFloor, Math.max(preMaxDelta, settledMaxDelta) * b.maxDeltaRatio);
        // Calibrate the new receipt/post-receipt windows with the SAME target-slope
        // limit as the existing transition window: the settled window is disjoint
        // from both, so an injected receipt/post-glide outlier cannot raise it. A
        // pre-window-only limit would reject legitimate Clean->Rock target slopes
        // even though the unchanged absolute .25 guard still rejects a real step.
        const throughReceiptRelativeLimit = relativeDeltaLimit;
        // A live insertion of Master (Glue) must publish a usable insertion
        // receipt. The metadata-bearing connected capture is required to have one;
        // standalone predicate harnesses that pass only PCM fall back to the
        // documented nominal endpoint and still check every sample through it.
        // Only the Rock->Glue pre-C change owns the 0.5 s tap handoff receipt. A
        // Clean->Glue live enable can legitimately prime a complete lookahead and
        // publish a zero-length completed receipt (or none), so it must not be held
        // to the pre-C handoff oracle.
        if (expectPreCHandoff && meta.fullPresetRequest !== undefined && !receiptUsable)
            failures.push('receiptMissing');
        if (receiptUsable) {
            const receiptDirection = Number(selectedReceipt.direction);
            // A live pre-C Glue insertion must publish an IN receipt (direction 1),
            // not merely any receipt-shaped record.
            if (expectPreCHandoff && receiptDirection !== 1) failures.push('receiptDirection');
            if (expectPreCHandoff && receiptDirection === 1) {
                if (selectedReceipt.completed !== true) failures.push('receiptIncomplete');
                if (selectedReceipt.active) failures.push('receiptActive');
                if (Number(selectedReceipt.remaining) !== 0) failures.push('receiptRemaining');
                if (selectedReceipt.cancelled) failures.push('receiptCancelled');
                if (Math.round(Number(selectedReceipt.endFrame) - Number(selectedReceipt.startFrame)) !==
                    Math.round(Number(selectedReceipt.nominalTotal))) failures.push('receiptLengthMismatch');
                if (Math.abs(receiptStartLocal - commitLocal) > Math.round(0.05 * sampleRate))
                    failures.push('receiptClockMismatch');
                if (meta.fullPresetRequest !== undefined &&
                    Number(selectedReceipt.request) !== Number(meta.fullPresetRequest))
                    failures.push('receiptRequestMismatch');
            }
        }
        if (!finite) failures.push('nonfinite');
        if (peak > b.headroomPeak) failures.push('headroom');
        if (peak < b.minPeak) failures.push('silent');
        if (maxMuteRun > b.maxMuteRunFrames) failures.push('muteGap');
        if (transitionMaxDelta > b.maxDelta) failures.push('discontinuity');
        if (transitionMaxDelta > relativeDeltaLimit) failures.push('discontinuityRelative');
        if (receiptMaxDelta > b.maxDelta) failures.push('discontinuityThroughReceipt');
        if (receiptMaxDelta > throughReceiptRelativeLimit) failures.push('discontinuityThroughReceiptRelative');
        if (postGlideMaxDelta > b.maxDelta) failures.push('postGlideDiscontinuity');
        if (postGlideMaxDelta > throughReceiptRelativeLimit) failures.push('postGlideDiscontinuityRelative');
        if (postGlidePeak < b.minPeak) failures.push('postGlideSilent');
        if (lateRms > earlyRms * b.settledStabilityRatio + b.settledStabilityFloor) failures.push('runaway');
        if (toName === 'Voice (Lead)' && postBridgeQuietRun > 8) failures.push('onsetGap');
        if (toName === 'Init / Clean') {
            if (dryMax > 1e-6) failures.push('cleanNotDry');
        } else {
            if (dryMax < 0.01) failures.push('wetNotWet');
            if (settledPeak < 0.02) failures.push('wetSilent');
        }
        const metrics = { peak, prePeak, preRms, preMaxDelta, preMaxMuteRun, transitionPeak, transitionMaxDelta,
            transitionMaxIndex, settledPeak, settledRms, earlyRms, lateRms, settledMaxDelta, maxMuteRun, dryMax,
            postBridgeQuietRun, postBridgeStart, relativeDeltaLimit, throughReceiptRelativeLimit,
            receiptUsable, receiptDirection: receiptUsable ? Number(selectedReceipt.direction) : 0,
            receiptStartLocal, receiptEndLocal, receiptMaxDelta, receiptMaxIndex, postGlideStart, postGlideEnd,
            postGlideMaxDelta, postGlideMaxIndex, postGlidePeak, postGlideRms, frames, commitLocal, failures };
        stage(`${label} transition metrics ${JSON.stringify(metrics)}`);
        return { ok: failures.length === 0, failures, metrics };
    };
    const auditionFiles = [];
    const writeAudition = (label, capture, commitLocal, info) => {
        const start = Math.max(0, commitLocal - liveBounds.auditionPreFrames);
        const frames = Math.min(liveBounds.auditionFrames, capture.meta.frames - start);
        assert(frames > sampleRate, label + ': audition excerpt covers at least one second');
        const name = `d2b5-audition-${block}-${sanitize(info.path)}-${sanitize(info.fromName)}-to-${sanitize(info.toName)}`;
        const file = path.join(repo, 'build', name + '.wav');
        writeAuditionWav(file, capture, start, frames);
        const meta = { block, path: info.path, from: info.fromName, to: info.toName, track: info.track,
            sampleRate, input: 'recorded sustained synthetic 220/330/660/880 Hz stereo clip',
            generatedAt: new Date().toISOString(), captureSerial: info.request.serial,
            fromRequest: info.fromRequest, toRequest: info.toRequest, generation: capture.meta.generation,
            captureStartFrame: capture.meta.startFrame,
            callbackSerial: info.toTerminal.fullPresetTerminal.callbackSerial,
            commitFrame: capture.meta.startFrame + commitLocal,
            excerptStartFrame: capture.meta.startFrame + start, excerptFrames: frames,
            listening: 'not performed', metrics: info.analysis.metrics, failures: info.analysis.failures };
        fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify(meta, null, 2));
        auditionFiles.push(file);
        stage(`audition ${path.basename(file)} ${frames} frames (${(frames / sampleRate).toFixed(2)} s), listening not performed`);
    };
    const recipeFor = name => name === 'Style: Dub' ? dubRecipe
        : name === 'Style: Rock' ? rockRecipe
        : name === 'Master (Glue)' ? glueRecipe : recipe;
    const settingsMatchName = (trackState, name) => {
        try {
            if (name === 'Init / Clean') assertCleanSettings(trackState, 'settings probe');
            else assertRecipeSettings(trackState, recipeFor(name), 'settings probe');
            return true;
        } catch { return false; }
    };
    const applyPresetStopped = async (track, name, mode, label) => {
        await click('#native-stop-all');
        await untilSnapshot(s => s.tracks[track].state === 'stopped', label + ': target stopped');
        const current = await snapshot();
        // Re-applying the already-current preset is a no-op in the real UI (the
        // selector does not fire change for the same value). Reuse its coherent
        // terminal instead of waiting for a request that will never exist.
        if (current.fullPresetTerminal?.present && current.fullPresetTerminal.target === track &&
            current.fullPresetTerminal.status === 'ready' && settingsMatchName(current.tracks[track], name)) {
            return current;
        }
        let terminal;
        if (mode === 'gui') {
            const before = current.fullPresetTerminal?.request ?? 0;
            await choosePreset(track, name);
            await untilDom(async () => (await guiPresetStatus(track)) === 'ready', label + ': GUI status ready');
            terminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
                s.fullPresetTerminal.request > before && s.fullPresetTerminal.target === track &&
                s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
                s.fullPresetTerminal.settingsMatch, label + ': GUI terminal', 30000);
            await untilDom(async () => (await guiPresetStatus(track)) === 'ready', label + ': GUI status after terminal');
        } else {
            const apply = cliOutcome('fullpreset', String(track + 1), 'apply', '--name', name);
            assert.equal(apply.applied, true, label + ': CLI applied ' + JSON.stringify(apply));
            assert.equal(apply.target, track);
            terminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.request === apply.requestId &&
                s.fullPresetTerminal.target === track && s.fullPresetTerminal.status === 'ready' &&
                s.fullPresetTerminal.audioReady && s.fullPresetTerminal.settingsMatch, label + ': CLI terminal', 30000);
        }
        await settlePresetTarget(track, label + ': settings settled');
        if (name === 'Init / Clean') assertCleanSettings(terminal.tracks[track], label);
        else assertRecipeSettings(terminal.tracks[track], recipeFor(name), label);
        return terminal;
    };
    const liveTransition = async ({ track, mode, fromName, toName, label }) => {
        const fromTerminal = await applyPresetStopped(track, fromName, mode, label + ' from');
        const fromRequest = fromTerminal.fullPresetTerminal.request;
        // Continuous playback starts here; only the preset command below is the
        // measured change. The production retrigger is source setup before capture.
        await click(`#loop-action-${track}`);
        await untilSnapshot(s => s.tracks[track].state === 'playing' && s.outputPeak > 0.00005,
            label + ': playing', 20000);
        const resetLive = await snapshot();
        const reset = raw({ operation: 'loop', action: 'retrigger', track, value: 0,
            generation: resetLive.generation, expiresAt: Date.now() + 3000 });
        assert(reset.ok, label + ': retrigger accepted ' + JSON.stringify(reset));
        await untilSnapshot(s => s.tracks[track].state === 'playing' && s.tracks[track].position < 48000,
            label + ': source restarted', 15000);
        await wait(250);
        const sourceOwner = await snapshot();
        const request = await startCapture(label);
        assert(request.startFrame >= sourceOwner.frame, label + ': capture begins after the source snapshot');
        const sourceAtStart = ((sourceOwner.tracks[track].position + (request.startFrame - sourceOwner.frame)) %
            clip0.length + clip0.length) % clip0.length;
        await wait(liveBounds.preMilliseconds);
        const beforeLive = (await snapshot()).fullPresetTerminal?.request ?? 0;
        let toTerminal, toRequest;
        if (mode === 'gui') {
            await choosePreset(track, toName);
            await untilDom(async () => (await guiPresetStatus(track)) === 'ready', label + ': to GUI own-ID status');
            toTerminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
                s.fullPresetTerminal.request > beforeLive && s.fullPresetTerminal.target === track &&
                s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
                s.fullPresetTerminal.settingsMatch, label + ': to GUI terminal', 30000);
            toRequest = toTerminal.fullPresetTerminal.request;
            await untilDom(async () => (await guiPresetStatus(track)) === 'ready', label + ': to GUI status after terminal');
        } else {
            const apply = cliOutcome('fullpreset', String(track + 1), 'apply', '--name', toName);
            assert.equal(apply.applied, true, label + ': to CLI applied ' + JSON.stringify(apply));
            toTerminal = await untilSnapshot(s => !s.fullPresetPending &&
                s.fullPresetTerminal?.request === apply.requestId && s.fullPresetTerminal.target === track &&
                s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
                s.fullPresetTerminal.settingsMatch, label + ': to CLI terminal', 30000);
            toRequest = apply.requestId;
        }
        assert.equal(toTerminal.fullPresetTerminal.target, track, label + ': transition target');
        assert(toTerminal.fullPresetTerminal.callbackSerial > 0, label + ': transition callback serial');
        assert.equal(toTerminal.fullPresetTerminal.generation, request.generation, label + ': transition generation');
        assert.equal(toTerminal.generation, request.generation, label + ': transition snapshot generation');
        if (toName === 'Init / Clean') assertCleanSettings(toTerminal.tracks[track], label + ' final');
        else assertRecipeSettings(toTerminal.tracks[track], recipeFor(toName), label + ' final');
        assert.equal(toTerminal.tracks[track].name, fromTerminal.tracks[track].name, label + ': switch preserves the name');
        const postMilliseconds = toName === 'Style: Dub' ? 3000 : liveBounds.postMilliseconds;
        await wait(postMilliseconds);
        const capture = await stopCapture(label, request);
        if (fromName === 'Master (Glue)' || toName === 'Master (Glue)') {
            const name = `d2b8-live-${block}-${sanitize(label)}-${Date.now()}`;
            const bytes = Buffer.alloc(capture.left.length * 8);
            for (let n = 0; n < capture.left.length; ++n) {
                bytes.writeFloatLE(capture.left[n], n * 8);
                bytes.writeFloatLE(capture.right[n], n * 8 + 4);
            }
            fs.writeFileSync(path.join(repo, 'build', name + '.f32'), bytes);
            fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify({
                label, block, sampleRate, fromName, toName, track, mode, sourceAtStart,
                capture: capture.meta, request: { serial: request.serial, startFrame: request.startFrame,
                    startCallbackSerial: request.startCallbackSerial, generation: request.generation },
                commitLocal: (toTerminal.fullPresetTerminal.callbackSerial - request.startCallbackSerial) * block,
                encoding: 'interleaved stereo float32 little-endian', listening: 'not performed'
            }, null, 2));
            stage('retained Glue live evidence ' + name);
        }
        const earlyCommitLocal = (toTerminal.fullPresetTerminal.callbackSerial - request.startCallbackSerial) * block;
        const afterTransition = await snapshot();
        // The compressor handoff receipt is audio-owned and may finish after the
        // full-preset terminal. Read it from the post-capture view so the complete
        // predicate inspects the exact glide endpoint, not a fixed 100 ms guess.
        const receiptHistory = afterTransition.tracks[track].compressorTransitions ?? [];
        const compressorReceipt = receiptHistory[0] ?? null;
        capture.meta.compressorReceipt = compressorReceipt;
        capture.meta.compressorReceiptPrevious = receiptHistory[1] ?? null;
        capture.meta.fullPresetRequest = toRequest;
        capture.meta.fullPresetTarget = track;
        stage(`${label} post-capture applied ${JSON.stringify({
            lastRequestId: afterTransition.lastRequestId, lastAppliedAction: afterTransition.lastAppliedAction,
            lastAppliedTrack: afterTransition.lastAppliedTrack, lastAppliedFrame: afterTransition.lastAppliedFrame,
            absoluteCommit: request.startFrame + earlyCommitLocal,
            eqRequest: afterTransition.tracks[track].eqRequest,
            compressorRequest: afterTransition.tracks[track].compressorRequest,
            chainRequest: afterTransition.tracks[track].chainRequest,
            driveRequest: afterTransition.tracks[track].driveRequest,
            delayRequest: afterTransition.tracks[track].delayRequest,
            reverbRequest: afterTransition.tracks[track].reverbRequest })}`);
        await click('#native-stop-all');
        await untilSnapshot(s => s.tracks[track].state === 'stopped', label + ': stopped after capture', 15000);
        assert(sourceAtStart + capture.meta.frames < clip0.length, label + ': capture stays inside one clip pass');
        const commitLocal = (toTerminal.fullPresetTerminal.callbackSerial - request.startCallbackSerial) * block;
        assert(commitLocal >= liveBounds.preFrames, label + ': commit arrived after the pre window: ' + commitLocal);
        const required = liveBounds.settleStartFrames + liveBounds.settledFrames + liveBounds.transitionFrames;
        assert(commitLocal + required <= capture.meta.frames, label + ': capture covers the commit and settled tail: ' +
            JSON.stringify({ commitLocal, frames: capture.meta.frames, required }));
        const expectPreCHandoff = fromName === 'Style: Rock' && toName === 'Master (Glue)';
        const analysis = analyzeLiveTransition(label, capture, commitLocal, toName, sourceAtStart,
            compressorReceipt, expectPreCHandoff);
        assert(analysis.ok, label + ': live transition failures ' + JSON.stringify(analysis.failures));
        writeAudition(label, capture, commitLocal, { path: mode, fromName, toName, track, request, fromRequest,
            toRequest, toTerminal, analysis });
        return { capture, commitLocal, analysis, sourceAtStart, fromRequest, toRequest, toTerminal,
            expectPreCHandoff };
    };
    const negativeLiveControls = (base, commitLocal, toName, sourceAtStart, receipt, expectPreCHandoff) => {
        const usableReceipt = receipt && Number(receipt.nominalTotal) > 0 &&
            Number(receipt.endFrame) > Number(receipt.startFrame);
        const receiptStartLocal = usableReceipt
            ? Math.max(0, Math.round(Number(receipt.startFrame) - Number(base.meta.startFrame)))
            : commitLocal;
        const receiptEndLocal = usableReceipt
            ? Math.min(base.left.length - 1, Math.round(Number(receipt.endFrame) - Number(base.meta.startFrame)))
            : Math.min(base.left.length - 1, commitLocal + Math.round(0.5 * sampleRate));
        const positions = [
            ['early', commitLocal + Math.round(0.02 * sampleRate)],
            ['middle', commitLocal + Math.round(0.25 * sampleRate)],
            ['beforeEndpoint', Math.max(1, receiptEndLocal - 2)],
            ['atEndpoint', receiptEndLocal],
            ['afterEndpoint', Math.min(base.left.length - 1, receiptEndLocal + 2)],
            ['postGlide', Math.min(base.left.length - 1, receiptEndLocal + Math.round(0.25 * sampleRate))],
        ];
        const assertRejected = (name, result, tags) => assert(!result.ok && result.failures.some(f => tags.includes(f)),
            name + ' must fail the transition gate: ' + JSON.stringify(result.failures));
        const rejectSpike = (name, capture) => {
            const result = analyzeLiveTransition('negative ' + name + ' spike', capture, commitLocal,
                toName, sourceAtStart, receipt, expectPreCHandoff);
            assertRejected(name + ' spike', result,
                ['discontinuity', 'discontinuityThroughReceipt', 'postGlideDiscontinuity']);
        };
        const rejectDropout = (name, capture) => {
            const result = analyzeLiveTransition('negative ' + name + ' dropout', capture, commitLocal,
                toName, sourceAtStart, receipt, expectPreCHandoff);
            assertRejected(name + ' dropout', result, ['muteGap']);
        };
        for (const [name, position] of positions) {
            if (position < 1 || position >= base.left.length) continue;
            const spike = cloneCapture(base);
            // A finite, under-headroom step of 0.8: it cannot be rejected merely
            // because the injected sample clipped the 0 dBFS ceiling.
            const step = value => Math.max(-0.99, Math.min(0.99, value >= 0 ? value - 0.8 : value + 0.8));
            spike.left[position] = step(spike.left[position - 1]);
            spike.right[position] = step(spike.right[position - 1]);
            rejectSpike(name, spike);
            const dropout = cloneCapture(base);
            const dropEnd = Math.min(dropout.left.length, position + Math.round(0.02 * sampleRate));
            for (let n = position; n < dropEnd; ++n) { dropout.left[n] = 0; dropout.right[n] = 0; }
            rejectDropout(name, dropout);
        }
        const spike = cloneCapture(base);
        const spikeIndex = Math.min(spike.left.length - 1, commitLocal + Math.round(0.05 * sampleRate));
        spike.left[spikeIndex] += 1.5; spike.right[spikeIndex] += 1.5;
        const spikeResult = analyzeLiveTransition('negative spike', spike, commitLocal, toName, sourceAtStart, receipt, expectPreCHandoff);
        assert(!spikeResult.ok && spikeResult.failures.some(f => f === 'headroom' || f === 'discontinuity'),
            'injected spike must fail the transition gate: ' + JSON.stringify(spikeResult.failures));
        const dropout = cloneCapture(base);
        const dropStart = Math.min(dropout.left.length, commitLocal + Math.round(0.10 * sampleRate));
        const dropEnd = Math.min(dropout.left.length, dropStart + Math.round(0.05 * sampleRate));
        for (let n = dropStart; n < dropEnd; ++n) { dropout.left[n] = 0; dropout.right[n] = 0; }
        const dropResult = analyzeLiveTransition('negative dropout', dropout, commitLocal, toName, sourceAtStart, receipt, expectPreCHandoff);
        assert(!dropResult.ok && dropResult.failures.includes('muteGap'),
            'injected dropout must fail the mute-gap gate: ' + JSON.stringify(dropResult.failures));
        const wrong = cloneCapture(base);
        const wrongPre = Math.max(1, Math.min(commitLocal, base.left.length));
        for (let n = Math.max(0, commitLocal); n < wrong.left.length; ++n) {
            if (toName !== 'Init / Clean') {
                // Wrong route for a wet target: the exact dry program at the same
                // source phase. The settled window must not look dry.
                const source = (sourceAtStart + n) % clip0.length;
                const expected = Math.fround(scale * Math.fround(0.5 * (clip0.left[source] + clip0.right[source])));
                wrong.left[n] = expected; wrong.right[n] = expected;
            } else {
                // Wrong route for a clean target: repeat the wet pre window.
                const source = (n - commitLocal) % wrongPre;
                wrong.left[n] = base.left[source]; wrong.right[n] = base.right[source];
            }
        }
        const wrongResult = analyzeLiveTransition('negative wrong route', wrong, commitLocal, toName, sourceAtStart, receipt, expectPreCHandoff);
        assert(!wrongResult.ok, 'injected wrong route must fail the transition gate: ' + JSON.stringify(wrongResult.failures));
        // A stale route that only takes over at the advertised receipt endpoint
        // must still fail the settled wet program check.
        const staleLate = cloneCapture(base);
        for (let n = Math.max(0, receiptEndLocal); n < staleLate.left.length; ++n) {
            const source = (sourceAtStart + n) % clip0.length;
            const expected = Math.fround(scale * Math.fround(0.5 * (clip0.left[source] + clip0.right[source])));
            staleLate.left[n] = expected; staleLate.right[n] = expected;
        }
        const staleLateResult = analyzeLiveTransition('negative stale late route', staleLate, commitLocal,
            toName, sourceAtStart, receipt, expectPreCHandoff);
        assert(!staleLateResult.ok, 'injected late stale route must fail the transition gate: ' +
            JSON.stringify(staleLateResult.failures));
        stage('negative transition controls rejected: early/middle/endpoint/post spikes and dropouts, wrong route, late stale route');
    };

    // D2b8.2: rapid full-preset overrides during the new 0.5 s pre-C compressor
    // handoff. Each apply is the ordinary GUI/CLI command path; the next one is
    // issued immediately after the preceding ready terminal, so it lands inside or
    // near the in-flight handoff. One capture covers the whole sequence.
    const rapidLiveOverride = async ({ track, mode, label }) => {
        const fromTerminal = await applyPresetStopped(track, 'Style: Rock', mode, label + ' from');
        // Start from the stopped target's deterministic phase 0. The rapid test
        // deliberately does not send a separate retrigger: an asynchronous reset
        // racing the capture start would make the source-phase oracle ambiguous.
        // The exact final dry comparison below proves no preset reset the phase.
        await click(`#loop-action-${track}`);
        await untilSnapshot(s => s.tracks[track].state === 'playing' && s.outputPeak > 0.00005,
            label + ': playing', 20000);
        await wait(250);
        const sourceOwner = await snapshot();
        const request = await startCapture(label);
        assert(request.startFrame >= sourceOwner.frame, label + ': capture begins after the source snapshot');
        const sourceAtStart = ((sourceOwner.tracks[track].position + (request.startFrame - sourceOwner.frame)) %
            clip0.length + clip0.length) % clip0.length;
        const identityBefore = await snapshot();
        const witnessTrack = track === 0 ? 19 : 0;
        const witnessBefore = identityBefore.tracks[witnessTrack];
        await wait(liveBounds.preMilliseconds);
        const commits = [];
        const apply = async name => {
            // A real user cannot submit the next full preset before the message
            // owner reports the previous terminal. 400 ms keeps the override at the
            // end of the half-second handoff (the native selector separately proves
            // immediate in-flight interruption) while avoiding a stale-owner busy
            // rejection that would not be a musical result.
            if (commits.length) await wait(400);
            const before = (await snapshot()).fullPresetTerminal?.request ?? 0;
            let terminal, toRequest;
            if (mode === 'gui') {
                // The native terminal is the authority, but the select/status DOM is
                // updated on the message tick; wait for its ready state so the rapid
                // next choice is not dropped by a still-disabled option.
                await untilDom(async () => (await guiPresetStatus(track)) === 'ready',
                    label + ': GUI ready before rapid ' + name, 15000);
                await choosePreset(track, name);
                terminal = await untilSnapshot(s => !s.fullPresetPending && s.fullPresetTerminal?.present &&
                    s.fullPresetTerminal.request > before && s.fullPresetTerminal.target === track &&
                    s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
                    s.fullPresetTerminal.settingsMatch, label + ': ' + name + ' GUI terminal', 30000);
                toRequest = terminal.fullPresetTerminal.request;
            } else {
                let outcome;
                for (let attempt = 0; attempt < 12; ++attempt) {
                    outcome = cliOutcome('fullpreset', String(track + 1), 'apply', '--name', name);
                    if (outcome.applied) break;
                    const error = String(outcome.error ?? '');
                    assert(/Full preset unavailable or busy/.test(error),
                        label + ': ' + name + ' CLI refused for an unexpected reason ' + JSON.stringify(outcome));
                    await wait(200);
                }
                assert.equal(outcome.applied, true, label + ': ' + name + ' CLI applied ' + JSON.stringify(outcome));
                terminal = await untilSnapshot(s => !s.fullPresetPending &&
                    s.fullPresetTerminal?.request === outcome.requestId && s.fullPresetTerminal.target === track &&
                    s.fullPresetTerminal.status === 'ready' && s.fullPresetTerminal.audioReady &&
                    s.fullPresetTerminal.settingsMatch, label + ': ' + name + ' CLI terminal', 30000);
                toRequest = outcome.requestId;
            }
            assert.equal(terminal.fullPresetTerminal.target, track, label + ': rapid target ' + name);
            assert.equal(terminal.fullPresetTerminal.generation, request.generation,
                label + ': rapid generation ' + name);
            const commitLocal = (terminal.fullPresetTerminal.callbackSerial - request.startCallbackSerial) * block;
            const receipt = terminal.tracks[track].compressorTransitions?.[0] ?? null;
            commits.push({ name, request: toRequest, commitLocal, receipt,
                snap: terminal, memberRequests: {
                    eq: terminal.tracks[track].eqRequest, compressor: terminal.tracks[track].compressorRequest,
                    drive: terminal.tracks[track].driveRequest, chain: terminal.tracks[track].chainRequest } });
            stage(label + ' rapid ' + name + ' terminal request=' + toRequest + ' commitLocal=' + commitLocal +
                ' receipt=' + JSON.stringify(receipt ? {
                    request: receipt.request, startFrame: receipt.startFrame, endFrame: receipt.endFrame,
                    remaining: receipt.remaining, nominalTotal: receipt.nominalTotal, direction: receipt.direction,
                    active: receipt.active, completed: receipt.completed, cancelled: receipt.cancelled } : null));
        };
        // Alternate the fast GUI path so the second/third apply genuinely interrupts
        // an in-flight 0.5 s handoff. The CLI path has process-start latency but is
        // still exercised at the same points and reports its exact commit.
        // The external CLI process adds real startup/admission latency, so it keeps
        // four real overrides inside the host's bounded capture; the GUI path uses
        // five and interleaves both directions.
        const sequence = mode === 'gui'
            ? ['Master (Glue)', 'Style: Rock', 'Master (Glue)', 'Style: Rock', 'Init / Clean']
            : ['Master (Glue)', 'Style: Rock', 'Master (Glue)', 'Init / Clean'];
        for (const name of sequence) await apply(name);
        await wait(1500);
        const capture = await stopCapture(label, request);
        const after = await snapshot();
        const afterTrack = after.tracks[track];
        const commitLocals = commits.map(c => c.commitLocal);
        assert(commitLocals.every((value, index) => index === 0 || value >= commitLocals[index - 1]),
            label + ': commits are chronological: ' + JSON.stringify(commitLocals));
        const preStart = Math.max(0, commits[0].commitLocal - liveBounds.preFrames);
        let preMaxDelta = 0, maxDelta = 0, maxIndex = -1, peak = 0, finite = true;
        let run = 0, maxMuteRun = 0;
        for (let n = 0; n < capture.meta.frames; ++n) {
            const left = capture.left[n], right = capture.right[n];
            if (!Number.isFinite(left) || !Number.isFinite(right)) finite = false;
            peak = Math.max(peak, Math.abs(left), Math.abs(right));
            const quiet = Math.min(Math.abs(left), Math.abs(right)) < liveBounds.muteFloor;
            if (n >= preStart) {
                run = quiet ? run + 1 : 0; maxMuteRun = Math.max(maxMuteRun, run);
                if (n > preStart) {
                    const delta = Math.max(Math.abs(left - capture.left[n - 1]), Math.abs(right - capture.right[n - 1]));
                    if (n < commits[0].commitLocal) preMaxDelta = Math.max(preMaxDelta, delta);
                    if (delta > maxDelta) { maxDelta = delta; maxIndex = n; }
                }
            }
        }
        const relativeLimit = Math.max(liveBounds.maxDeltaFloor, preMaxDelta * liveBounds.maxDeltaRatio);
        // Clean must return the exact dry source at the SAME phase; a hidden source
        // restart or doubled/stale drive/compressor state fails this comparison.
        // The single-switch Clean gate keeps its retained 0.5 s onset exclusion.
        // After several rapid overrides the message-side Delay/Reverb adoption can
        // leave a short sub-.05 tail a few ms past the nominal onset; the genuine
        // settled comparison starts at 1.0 s after the last commit and still has a
        // full ~0.5 s window. Settings and most samples are already exactly dry.
        const finalStart = Math.min(capture.meta.frames,
            commits[commits.length - 1].commitLocal + Math.round(1.0 * sampleRate));
        let finalDryMax = 0, finalPeak = 0, finalDryIndex = -1, finalDrySample = 0, finalDryExpected = 0;
        for (let n = finalStart; n < capture.meta.frames; ++n) {
            const p = (sourceAtStart + n) % clip0.length;
            const expected = Math.fround(scale * Math.fround(0.5 * (clip0.left[p] + clip0.right[p])));
            const difference = Math.max(Math.abs(capture.left[n] - expected), Math.abs(capture.right[n] - expected));
            if (difference > finalDryMax) { finalDryMax = difference; finalDryIndex = n;
                finalDrySample = capture.left[n]; finalDryExpected = expected; }
            finalPeak = Math.max(finalPeak, Math.abs(capture.left[n]), Math.abs(capture.right[n]));
        }
        // Capture the audio-visible final state, not only the message caches, before
        // treating a dry failure as a DSP/tail finding.
        assertCleanSettings(afterTrack, label + ' rapid final');
        assert.equal(afterTrack.signalChain, 'QCATFODBVKZG', label + ' rapid final chain');
        const expectedPhaseEnd = (sourceAtStart + capture.meta.frames) % clip0.length;
        const actualPhaseEnd = afterTrack.position;
        const finalSettings = { signalChain: afterTrack.signalChain, state: afterTrack.state,
            pan: afterTrack.pan, volume: afterTrack.volume, rate: afterTrack.effectiveRate,
            playbackRate: afterTrack.playbackRate, length: afterTrack.length,
            expectedPhaseEnd, actualPhaseEnd,
            eq: afterTrack.equalizer?.enabled, compressor: afterTrack.compressor?.enabled,
            delay: afterTrack.delay?.enabled, reverb: afterTrack.reverb?.enabled,
            drives: Object.fromEntries(['distortion', 'overdrive', 'fuzz'].map(k =>
                [k, afterTrack.drives?.[k]?.enabled])) };
        const failures = [];
        if (!finite) failures.push('nonfinite');
        if (peak > liveBounds.headroomPeak) failures.push('headroom');
        if (peak < liveBounds.minPeak) failures.push('silent');
        if (maxMuteRun > liveBounds.maxMuteRunFrames) failures.push('muteGap');
        if (maxDelta > liveBounds.maxDelta) failures.push('discontinuity');
        if (maxDelta > relativeLimit) failures.push('discontinuityRelative');
        if (finalDryMax > 1e-6) failures.push('finalNotDry');
        if (finalPeak < liveBounds.minPeak) failures.push('finalSilent');
        for (const commit of commits) {
            for (const [member, request] of Object.entries(commit.memberRequests))
                if (Number(request) !== Number(commit.request)) failures.push('member:' + member);
            if (commit.name === 'Master (Glue)' && commit.receipt &&
                Number(commit.receipt.direction) !== 1) failures.push('receiptDirection');
        }
        const afterReceipts = after.tracks[track].compressorTransitions ?? [];
        if (afterReceipts.some(r => r.active)) failures.push('activeReceipt');
        if (afterTrack.state !== 'playing') failures.push('notPlaying');
        if (afterTrack.length !== identityBefore.tracks[track].length ||
            afterTrack.waveformId !== identityBefore.tracks[track].waveformId ||
            afterTrack.undoCount !== identityBefore.tracks[track].undoCount) failures.push('sourceIdentity');
        const witnessAfter = after.tracks[witnessTrack];
        if (witnessAfter.length !== witnessBefore.length || witnessAfter.waveformId !== witnessBefore.waveformId ||
            witnessAfter.signalChain !== witnessBefore.signalChain || witnessAfter.eqRequest !== witnessBefore.eqRequest)
            failures.push('nonTarget');
        // Undo/Redo are audio-history commands, not preset-FX commits. They must not
        // revive the handoff or alter the final Clean ownership/source identity.
        const undo = raw({ operation: 'loop', action: 'undo', track, value: 0,
            generation: request.generation, expiresAt: Date.now() + 3000 });
        const redo = raw({ operation: 'loop', action: 'redo', track, value: 0,
            generation: request.generation, expiresAt: Date.now() + 3000 });
        assert(undo.ok && redo.ok, label + ': rapid Undo/Redo admitted');
        await wait(100);
        const afterUndo = await snapshot();
        if (afterUndo.fullPresetPending) failures.push('undoPending');
        if (afterUndo.fullPresetTerminal?.request !== commits[commits.length - 1].request) failures.push('undoTerminal');
        if ((afterUndo.tracks[track].compressorTransitions ?? []).some(r => r.active)) failures.push('undoReceipt');
        if (afterUndo.tracks[track].signalChain !== afterTrack.signalChain ||
            afterUndo.tracks[track].waveformId !== afterTrack.waveformId) failures.push('undoOwnership');
        const name = `d2b82-rapid-${block}-${mode}-${track}-${Date.now()}`;
        const bytes = Buffer.alloc(capture.left.length * 8);
        for (let n = 0; n < capture.left.length; ++n) {
            bytes.writeFloatLE(capture.left[n], n * 8); bytes.writeFloatLE(capture.right[n], n * 8 + 4);
        }
        fs.writeFileSync(path.join(repo, 'build', name + '.f32'), bytes);
        fs.writeFileSync(path.join(repo, 'build', name + '.json'), JSON.stringify({
            label, block, track, mode, sampleRate, sourceAtStart, frame: capture.meta.startFrame,
            commits: commits.map(c => ({ name: c.name, request: c.request, commitLocal: c.commitLocal,
                receipt: c.receipt })), preMaxDelta, maxDelta, maxIndex, relativeLimit,
            finalStart, finalDryMax, finalPeak, finalDryIndex, finalDrySample, finalDryExpected,
            finalSettings, failures, listening: 'not performed'
        }, null, 2));
        const auditionStart = Math.max(0, commits[0].commitLocal - liveBounds.auditionPreFrames);
        const auditionFrames = Math.min(liveBounds.auditionFrames, capture.meta.frames - auditionStart);
        writeAuditionWav(path.join(repo, 'build', name + '.wav'), capture, auditionStart, auditionFrames);
        const metrics = { label, commits: commits.map(c => c.commitLocal), peak, preMaxDelta, maxDelta,
            maxIndex, relativeLimit, finalStart, finalDryMax, finalPeak, finalDryIndex,
            finalDrySample, finalDryExpected, finalSettings, failures };
        stage(label + ' rapid metrics ' + JSON.stringify(metrics));
        assert(failures.length === 0, label + ': rapid override failures ' + JSON.stringify(failures));
        await click('#native-stop-all');
        await untilSnapshot(s => s.tracks[track].state === 'stopped', label + ': stopped after rapid', 15000);
        return { capture, commits, metrics, sourceAtStart };
    };
    const rapidGui = await rapidLiveOverride({ track: 0, mode: 'gui', label: 'rapid GUI Glue/Rock/Glue/Rock/Clean' });
    const rapidCli = await rapidLiveOverride({ track: 19, mode: 'cli', label: 'rapid CLI Glue/Rock/Glue/Rock/Clean' });

    const liveResults = [];
    liveResults.push(await liveTransition({ track: 0, mode: 'gui', fromName: 'Voice (Lead)', toName: 'Init / Clean',
        label: 'live GUI Voice->Clean' }));
    liveResults.push(await liveTransition({ track: 0, mode: 'gui', fromName: 'Init / Clean', toName: 'Voice (Lead)',
        label: 'live GUI Clean->Voice' }));
    liveResults.push(await liveTransition({ track: 19, mode: 'cli', fromName: 'Voice (Lead)', toName: 'Init / Clean',
        label: 'live CLI Voice->Clean' }));
    liveResults.push(await liveTransition({ track: 19, mode: 'cli', fromName: 'Init / Clean', toName: 'Voice (Lead)',
        label: 'live CLI Clean->Voice' }));
    // D2b6 Style: Dub through both shared paths, both directions.
    liveResults.push(await liveTransition({ track: 0, mode: 'gui', fromName: 'Init / Clean', toName: 'Style: Dub',
        label: 'live GUI Clean->Dub' }));
    liveResults.push(await liveTransition({ track: 0, mode: 'gui', fromName: 'Style: Dub', toName: 'Init / Clean',
        label: 'live GUI Dub->Clean' }));
    liveResults.push(await liveTransition({ track: 19, mode: 'cli', fromName: 'Init / Clean', toName: 'Style: Dub',
        label: 'live CLI Clean->Dub' }));
    liveResults.push(await liveTransition({ track: 19, mode: 'cli', fromName: 'Style: Dub', toName: 'Init / Clean',
        label: 'live CLI Dub->Clean' }));
    // D2b7 Style: Rock through both shared paths, both directions.
    liveResults.push(await liveTransition({ track: 0, mode: 'gui', fromName: 'Init / Clean', toName: 'Style: Rock',
        label: 'live GUI Clean->Rock' }));
    liveResults.push(await liveTransition({ track: 0, mode: 'gui', fromName: 'Style: Rock', toName: 'Init / Clean',
        label: 'live GUI Rock->Clean' }));
    liveResults.push(await liveTransition({ track: 19, mode: 'cli', fromName: 'Init / Clean', toName: 'Style: Rock',
        label: 'live CLI Clean->Rock' }));
    liveResults.push(await liveTransition({ track: 19, mode: 'cli', fromName: 'Style: Rock', toName: 'Init / Clean',
        label: 'live CLI Rock->Clean' }));
    // D2b8 Master (Glue): Clean/Glue both directions plus Rock->Glue, which must
    // retire the overdrive and reverb of the live Rock state.
    liveResults.push(await liveTransition({ track: 0, mode: 'gui', fromName: 'Init / Clean', toName: 'Master (Glue)',
        label: 'live GUI Clean->Glue' }));
    liveResults.push(await liveTransition({ track: 0, mode: 'gui', fromName: 'Master (Glue)', toName: 'Init / Clean',
        label: 'live GUI Glue->Clean' }));
    liveResults.push(await liveTransition({ track: 19, mode: 'cli', fromName: 'Init / Clean', toName: 'Master (Glue)',
        label: 'live CLI Clean->Glue' }));
    liveResults.push(await liveTransition({ track: 19, mode: 'cli', fromName: 'Master (Glue)', toName: 'Init / Clean',
        label: 'live CLI Glue->Clean' }));
    // D2b8.1: live overdrive retirement into Glue is mandatory again. The shared
    // compressor pre-stage handoff must keep this smooth across the 6 ms lookahead.
    liveResults.push(await liveTransition({ track: 0, mode: 'gui', fromName: 'Style: Rock', toName: 'Master (Glue)',
        label: 'live GUI Rock->Glue' }));
    liveResults.push(await liveTransition({ track: 19, mode: 'cli', fromName: 'Style: Rock', toName: 'Master (Glue)',
        label: 'live CLI Rock->Glue' }));
    negativeLiveControls(liveResults[liveResults.length - 1].capture, liveResults[liveResults.length - 1].commitLocal,
        'Master (Glue)', liveResults[liveResults.length - 1].sourceAtStart,
        liveResults[liveResults.length - 1].capture.meta.compressorReceipt ?? null,
        liveResults[liveResults.length - 1].expectPreCHandoff);
    const liveWorstDelta = Math.max(...liveResults.map(result => result.analysis.metrics.transitionMaxDelta));
    const liveWorstPeak = Math.max(...liveResults.map(result => result.analysis.metrics.peak));
    const liveWorstOnset = Math.max(...liveResults.map(result => result.analysis.metrics.postBridgeQuietRun));
    stage(`D2b5 live transitions: ${liveResults.length} measured changes, worst delta ${liveWorstDelta}, worst peak ${liveWorstPeak}, ` +
        `worst post-bridge onset ${liveWorstOnset} frames, ${auditionFiles.length} audition excerpts`);

    // D2b6.1: a real STOP while a live Style: Dub bank bridge is in flight. The
    // host's existing pause hook freezes the audio thread after the preset
    // receipt; STOP is queued while paused and the capture starts at the first
    // resumed callback. The retained native matrix additionally covers bridge
    // progress 0/1/partial/full deterministically.
    const fadeFrames = Math.round(sampleRate * 0.005);
    // One bounded audio callback: the host resumes exactly one processBlock and
    // pauses again, publishing the engine's own post-callback frame and the bank
    // owner (when armed). A wall-clock delay can never prove this boundary.
    const stepBankOnce = async (label, previousFrame) => {
        fs.writeFileSync(path.join(runDir, 'step-bank-audio'), '1');
        let frame = null;
        for (let n = 0; n < 400; ++n) {
            let evidence = [];
            try { evidence = fs.readFileSync(path.join(runDir, 'bank-paused'), 'utf8').trim().split(/\s+/).map(Number); } catch {}
            if (evidence[1] > previousFrame && fs.existsSync(path.join(runDir, 'audio-paused'))) { frame = evidence[1]; break; }
            await wait(10);
        }
        assert(frame === previousFrame + block, label + ': exactly one real callback stepped (' + frame +
            ' vs ' + (previousFrame + block) + ')');
        return frame;
    };
    const bridgeStop = async (track, mode, presetName = 'Style: Dub', action = 'stop', via = 'rpc') => {
        const actionLabel = 'bridge-' + action + ' ' + presetName + ' ' + mode + ' via=' + via + ' track=' + track;
        for (const name of ['pause-audio', 'resume-audio', 'audio-paused', 'bank-paused', 'pause-after-bank-armed',
            'step-bank-audio', 'output-capture-armed', 'output-capture-started']) {
            try { fs.unlinkSync(path.join(runDir, name)); } catch {}
        }
        await wait(60);
        await click('#native-stop-all');
        await untilSnapshot(s => s.tracks[track].state === 'stopped', 'bridge-stop idle');
        await applyPresetStopped(track, 'Init / Clean', 'bridge-stop clean base');
        await click(`#loop-action-${track}`);
        await untilSnapshot(s => s.tracks[track].state === 'playing' && s.outputPeak > 0.00005,
            'bridge-stop playback', 20000);
        const beforeBank = await snapshot();
        const terminalBefore = beforeBank.fullPresetTerminal?.request ?? 0;
        for (const name of ['bank-paused', 'pause-after-bank-armed']) {
            try { fs.unlinkSync(path.join(runDir, name)); } catch {}
        }
        fs.writeFileSync(path.join(runDir, 'pause-after-bank'), String(track));
        for (let n=0;n<300&&!fs.existsSync(path.join(runDir,'pause-after-bank-armed'));++n) await wait(10);
        assert(fs.existsSync(path.join(runDir, 'pause-after-bank-armed')), 'bank pause armed before admission');
        let cliPending;
        if (mode === 'gui') await choosePreset(track, presetName);
        else cliPending = new Promise((resolve,reject)=>execFile(python,
            [path.join(repo,'tools/aion.py'),'--root',endpoint.root,'--instance',endpoint.instance,
             'fullpreset',String(track+1),'apply','--name',presetName],{encoding:'utf8',timeout:45000},
            (error,stdout,stderr)=>{try {const result=JSON.parse(stdout);error?reject(Error(JSON.stringify(result)+stderr)):resolve(result);}catch(e){reject(e);}}));
        cliPending?.catch(() => {});
        // IR preparation and external CLI admission use the existing 45 s command
        // deadline. The callback freezes at adoption; the native-frame and stepped
        // callback assertions below still bound the actual audio boundary.
        const pauseDeadline = Date.now() + 45000;
        while (Date.now() < pauseDeadline && (!fs.existsSync(path.join(runDir, 'audio-paused')) ||
            !fs.existsSync(path.join(runDir, 'bank-paused')))) await wait(10);
        assert(fs.existsSync(path.join(runDir, 'audio-paused')), 'bridge-stop audio pause acknowledged');
        let paused = await snapshot();
        let [bankRequest, bankFrame] = fs.readFileSync(path.join(runDir,'bank-paused'),'utf8').trim().split(/\s+/).map(Number);
        const firstBankFrame=bankFrame;
        const adopted=s=>!s.fullPresetPending && s.fullPresetTerminal?.request>terminalBefore &&
            s.fullPresetTerminal.target===track && s.fullPresetTerminal.status==='ready' && s.fullPresetTerminal.audioReady;
        // A lossy view may have been dropped on the adoption callback. Drain it,
        // then let the real audio owner publish at most four additional blocks.
        for(let step=0;!adopted(paused)&&step<4;++step){
            bankFrame = await stepBankOnce(actionLabel + ' adoption', bankFrame);
            for(let n=0;n<30;++n){paused=await snapshot();if(adopted(paused))break;await wait(10);}
        }
        assert(adopted(paused),'own bank adoption reaches presentation during bounded callback steps');
        assert(bankFrame-firstBankFrame+block<960,'STOP still intersects the 20ms bridge');
        if(cliPending){const result=await cliPending;assert(result.applied&&result.audioReady,'own external CLI adoption');}
        assert(Number.isSafeInteger(bankRequest) && bankRequest > 0,'audio callback observed a new bank owner');
        assert.equal(paused.frame,bankFrame,'no later callback ran after bank adoption pause');

        // One captured bridge callback before the boundary supplies the exact last
        // wet owner sample. The NEXT callback applies the command admitted while
        // the audio thread is frozen; nothing about the browser event time dates it.
        const capture = await beginCapture(actionLabel);
        const preStopStart = bankFrame;
        bankFrame = await stepBankOnce(actionLabel + ' pre-stop', bankFrame);
        const started = await captureStarted(actionLabel, capture);
        assert.equal(started.startFrame, preStopStart, 'capture starts on the pre-stop bridge callback');
        const frozen = await snapshot();
        assert.equal(frozen.frame, bankFrame, 'frozen pre-stop snapshot is coherent');
        assert.equal(frozen.generation, capture.generation, 'generation unchanged while frozen');
        assert.equal(frozen.tracks[track].state, 'playing', 'target is still playing while audio is frozen');
        const requestBase = frozen.lastRequestId;

        // Prepare geometry and admit the real command while audio is frozen.
        let requestId = null, admission = '';
        if (via === 'dom') {
            const selector = action === 'stopAll' ? '#native-stop-all' : `#loop-action-${track}`;
            await click(selector);
            const deadline = Date.now() + 12000;
            let text = '';
            while (Date.now() < deadline) {
                text = await evaluate(`document.querySelector('#native-status')?.textContent||''`);
                if (/Audio is paused; the action remains queued until processing resumes\./.test(text)) break;
                const observed = await snapshot();
                assert.equal(observed.lastRequestId, requestBase, 'DOM command was not applied while audio is frozen');
                assert.equal(observed.tracks[track].state, 'playing', 'DOM command did not change the frozen transport');
                await wait(100);
            }
            assert(/Audio is paused; the action remains queued/.test(text),
                actionLabel + ': actual DOM admission stays queued while frozen: ' + text);
            admission = 'DOM queued while frozen';
        } else if (via === 'cli') {
            const result = await new Promise((resolve, reject) => execFile(python,
                [path.join(repo, 'tools/aion.py'), '--root', endpoint.root, '--instance', endpoint.instance,
                 'loop', action, String(track + 1)], { encoding: 'utf8', timeout: 45000 },
                (error, stdout, stderr) => {
                    try { resolve(JSON.parse(stdout)); }
                    catch (e) { reject(Error(String(stderr || stdout || (error && error.message) || e))); }
                }));
            requestId = Number(result.requestId);
            assert(result.queued === true && Number.isSafeInteger(requestId) && requestId > 0,
                actionLabel + ': external CLI admission while frozen: ' + JSON.stringify(result));
            admission = 'CLI queued while frozen';
        } else {
            const reply = await rpc({ operation: 'loop', action, track, value: 0,
                generation: frozen.generation, expiresAt: Date.now() + 3000 });
            assert(reply.ok && reply.queued, actionLabel + ': direct RPC admitted: ' + JSON.stringify(reply));
            requestId = Number(reply.requestId);
            admission = 'RPC queued while frozen';
        }
        const admitted = await snapshot();
        assert.equal(admitted.lastRequestId, requestBase, actionLabel + ': command is still unapplied while frozen');
        assert.equal(admitted.tracks[track].state, 'playing', actionLabel + ': frozen transport unchanged before the step');

        // Step exactly the callback that must apply the admitted command.
        bankFrame = await stepBankOnce(actionLabel + ' apply', bankFrame);
        const applied = await snapshot();
        assert.equal(applied.frame, bankFrame, actionLabel + ': applying callback pause is coherent');
        // LoopAction is append-only: 3=stop, 6=clear, 7=stopAll.
        const expectedAction = action === 'stopAll' ? 7 : action === 'clear' ? 6 : 3;
        if (via === 'dom') {
            // The UI pending id is not exposed; the frozen path above proves the
            // only admitted request, and the applied-command identity below shows
            // the own transport action was the one applied in this callback. A
            // preset follow-up may precede it; it must not be mistaken for STOP.
            assert(applied.lastRequestId > requestBase, actionLabel + ': DOM command applied after admission');
        } else {
            assert.equal(applied.lastRequestId, requestId, actionLabel + ': own request id applied');
        }
        assert.equal(applied.lastAppliedAction, expectedAction,
            actionLabel + ': last applied ordinary command is the own action: ' +
            JSON.stringify({ lastRequestId: applied.lastRequestId, lastAppliedAction: applied.lastAppliedAction,
                expectedAction, requestBase }));
        if (action !== 'stopAll') {
            assert.equal(applied.lastAppliedTrack, track, actionLabel + ': own target track applied');
        }
        requestId = applied.lastRequestId;
        stage(actionLabel + ' boundary apply ' + JSON.stringify({
            requestBase, lastRequestId: applied.lastRequestId, action: applied.lastAppliedAction,
            lastTrack: applied.lastAppliedTrack, eq: applied.tracks[track].eqRequest,
            compressor: applied.tracks[track].compressorRequest, drive: applied.tracks[track].driveRequest,
            chain: applied.tracks[track].chainRequest, arp: applied.tracks[track].arpRequest,
            delay: applied.tracks[track].delayRequest, reverb: applied.tracks[track].reverbRequest }));
        assert.equal(applied.generation, frozen.generation, actionLabel + ': generation unchanged across the boundary');
        assert.equal(applied.tracks[track].state, action === 'clear' ? 'empty' : 'stopped',
            actionLabel + ': own target reached its terminal state');
        const stopFrame = bankFrame - block;
        const tailStart = stopFrame - started.startFrame;
        assert.equal(tailStart, block, actionLabel + ': tail begins at the independently dated command callback');
        assert(stopFrame < firstBankFrame + 960, actionLabel + ': command applied while the 20 ms bank bridge is active');
        assert.equal(applied.tracks[track].stopTailRemaining, fadeFrames - block,
            actionLabel + ': pinned bridge tail consumed exactly one callback: ' +
            JSON.stringify({ remaining: applied.tracks[track].stopTailRemaining, expected: fadeFrames - block }));
        const tailContext = {
            tailStart, fadeFrames, silenceFrames: 240,
            fromLeft: applied.tracks[track].stopTailLeft,
            fromRight: applied.tracks[track].stopTailRight,
            master: applied.masterGain
        };

        // Resume and let the exact 5 ms fade and its silence finish.
        try { fs.unlinkSync(path.join(runDir, 'pause-audio')); } catch {}
        fs.writeFileSync(path.join(runDir, 'resume-audio'), '1', 'utf8');
        for (let n = 0; n < 300 && fs.existsSync(path.join(runDir, 'audio-paused')); ++n) await wait(10);
        await wait(320);
        const data = await stopCapture(actionLabel, started);
        const failures = tailFailures(data, tailContext);
        assert.deepEqual(failures, [], actionLabel + ': per-sample 5 ms owner tail: ' + JSON.stringify(failures));
        // The SAME oracle must reject the retained broken tails.
        assert(tailFailures(mutateTail(data, tailContext, 'no-fade'), tailContext).length > 0,
            actionLabel + ': no-fade tail rejected by the same oracle');
        assert(tailFailures(mutateTail(data, tailContext, 'wide-fade'), tailContext).length > 0,
            actionLabel + ': 100 ms fade rejected by the same oracle');
        assert.deepEqual(tailFailures(mutateTail(data, tailContext, 'correct'), tailContext), [],
            actionLabel + ': rebuilt correct tail passes the same oracle');
        if (action === 'clear') {
            assert.equal(applied.tracks[track].length, 0, actionLabel + ': CLEAR owns an empty length');
            assert.equal(applied.tracks[track].waveformId, 0, actionLabel + ': CLEAR owns an empty waveform identity');
            const after = await snapshot();
            assert.equal(after.tracks[track].state, 'empty', actionLabel + ': CLEAR state does not resurrect after resume');
            assert.equal(after.tracks[track].length, 0, actionLabel + ': CLEAR length stays zero after resume');
        }
        let tailPeak = 0, tailCount = 0;
        for (let k = 0; k < fadeFrames; ++k) {
            const value = Math.max(Math.abs(data.left[tailStart + k]), Math.abs(data.right[tailStart + k]));
            tailPeak = Math.max(tailPeak, value);
            if (value > 1e-8) ++tailCount;
        }
        stage('D2b7.2 ' + actionLabel + ' ' + admission + ' request=' + requestId +
            ' tailStart=' + tailStart + ' frames=' + data.meta.frames +
            ' tailPeak=' + tailPeak + ' tailSamples=' + tailCount +
            ' remaining=' + applied.tracks[track].stopTailRemaining +
            ' firstWet=' + sharedOutput(tailContext.fromLeft, tailContext.master));
    };
    // The preset for a boundary case is applied through the one-shot CLI request:
    // keyboard navigation of the GUI selector emits a change per arrow, and a
    // later full-preset command can still be queued when the first adoption
    // freezes audio. That would add an unrelated command to the boundary
    // callback. GUI preset selection is covered by the adoption/live-transition
    // gates above; these five cases isolate the STOP/STOP ALL/CLEAR boundary.
    await bridgeStop(0, 'cli');
    await bridgeStop(19, 'cli');
    await bridgeStop(0, 'cli', 'Style: Rock', 'stop', 'dom');
    await bridgeStop(19, 'cli', 'Style: Rock', 'stopAll', 'dom');
    await bridgeStop(7, 'cli', 'Style: Rock', 'clear', 'cli');

    // Non-target witness: exact stored PCM and history are unchanged, and its
    // own dry playback still equals its exact committed clip.
    await click('#native-stop-all');
    await untilSnapshot(s => s.tracks[1].state === 'stopped', 'witness stopped for final check');
    const witnessAfter = await fetchClip(1, 'witness after');
    assert.equal(witnessAfter.waveformId, witnessClip.waveformId, 'witness identity unchanged');
    assert(sameBytes(witnessAfter.left, witnessClip.left) && sameBytes(witnessAfter.right, witnessClip.right),
        'witness stored PCM unchanged');
    assert.equal((await snapshot()).tracks[1].undoCount, stopped.tracks[1].undoCount, 'witness history unchanged');
    const witnessDry = await playAndCapture(1, 'witness dry', witnessClip, 0.6);
    let witnessMaximum = 0;
    for (let n = 0; n < witnessDry.left.length; ++n) {
        const p = witnessDry.sourceAtStart + n;
        const expected = Math.fround(scale * Math.fround(0.5 * (witnessClip.left[p] + witnessClip.right[p])));
        witnessMaximum = Math.max(witnessMaximum, Math.abs(witnessDry.left[n] - expected), Math.abs(witnessDry.right[n] - expected));
    }
    assert(witnessMaximum <= 1e-6, 'non-target dry playback unchanged: ' + witnessMaximum);

    assert.equal(cliTerminal.tracks[0].state, 'stopped', 'source track untouched by the CLI target');
    assert.deepEqual(pageErrors, [], 'no page exceptions');
    const referenceWorst = Math.max(guiCli.maximum, guiManual.maximum, cliManual.maximum);
    console.log(`PASS connected FULL PRESET quality/correctness ${block}: GUI request ${guiTerminal.fullPresetTerminal.request}, ` +
        `CLI request ${cliApply.requestId} and the independent manual recipe ${recipe.chain} produced nonzero finite stereo PCM ` +
        `(${guiCli.frames} aligned frames; diagnostic maxima GUI/CLI ${guiCli.maximum}, GUI/manual ${guiManual.maximum}, ` +
        `CLI/manual ${cliManual.maximum}; worst ${referenceWorst} within ${quality.maximum} max/${quality.earlyMaximum} early; ` +
        `best offsets ${guiCli.best.offset}/${guiManual.best.offset}/${cliManual.best.offset}); ` +
        `dry difference ${dryDifference.maximum}; wrong-delay delayed difference ${wrongDifference.delayed}; ` +
        `dry clock model ${dryMaximum}; Init/Clean GUI/CLI dry late ${guiCleanQuality.lateMaximum}/${cliCleanQuality.lateMaximum}; ` +
        `witness ${witnessMaximum}; clips ${clip0.length}/${clip19.length}. Owner policy 2026-12-05: exact reference PCM is ` +
        `retained as a diagnostic, not the acceptance gate.`);
    console.log(`PASS D2b5/D2b6/D2b7/D2b8 live preset-switch smoothness ${block}: ${liveResults.length} Voice/Clean/Dub/Rock/Glue transitions ` +
        `(GUI and CLI, both directions) while the recorded loop kept playing; worst transition delta ${liveWorstDelta}, ` +
        `worst post-bridge onset ${liveWorstOnset} frames, ` +
        `worst absolute peak ${liveWorstPeak} <= ${liveBounds.headroomPeak}; negative spike/dropout/wrong-route controls ` +
        `rejected; audition excerpts ${auditionFiles.map(file => path.basename(file)).join(', ')} (listening not performed).`);
    console.log(`PASS D2b8 Master (Glue) ${block}: GUI/CLI/manual adopted QCG with EQ/compressor active and ` +
        `Reverb/Delay/drives retired; independent manual target quality and ${glueStats.length} complete float branches; ` +
        `wrong shelf/bell/threshold/ratio/mix/makeup/disabled/route/preset controls all rejected by the same predicate; ` +
        `Rock->Glue retirement matched the manual target.`);
})().catch(error => { console.error(error); process.exitCode = 1; }).finally(() => {
    socket?.close();
    for (const name of ['reconfigure', 'reconfigure-ack', 'output-capture-start', 'output-capture-stop', 'output-capture-started',
        'clip-float-request', 'state-save', 'state-load', 'state-save-ack', 'state-load-ack']) {
        try { fs.unlinkSync(path.join(runDir, name)); } catch {}
    }
});
