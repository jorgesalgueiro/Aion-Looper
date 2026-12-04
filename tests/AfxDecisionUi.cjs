// SPDX-License-Identifier: AGPL-3.0-only
// D2.4 real UI decision flow: the production AionProcessor + AionWebEditor in the
// hardware-free mouse test host. A test-host-only file hook seeds a completed
// picker selection (the OS dialog itself is not automated); the real WebView then
// renders the native chain-letter decision and all confirm/cancel/refresh input is
// driven through CDP pointer/keyboard events. No production RPC or bypass is added.
const assert = require('node:assert/strict'), fs = require('node:fs'), os = require('node:os'), path = require('node:path');
const { execFileSync } = require('node:child_process');
const wait = ms => new Promise(r => setTimeout(r, ms));
const block = Number(process.argv[2] || 64);
const repo = path.resolve(__dirname, '..');
const runDir = path.join(repo, 'build/windows/Release', `wav-export-${block}`);
let socket;
const fixtures = [];
const writeFixture = (name, body) => {
    const file = path.join(os.tmpdir(), `aion-afx-d24-ui-${process.pid}-${name}-${Date.now()}.afx`);
    fs.writeFileSync(file, typeof body === 'string' ? body : JSON.stringify(body), 'utf8');
    fixtures.push(file);
    return file;
};
const effectDoc = (name, code, gain) => ({
    name, code, nativeBackend: 'aion.afx.stereo-gain.v1', processorName: 'AfxStereoGainProcessor',
    parameters: [{ name: 'gain', defaultValue: gain, min: 0, max: 2 },
                 { name: 'pan', defaultValue: 0, min: -1, max: 1 }]
});
(async () => {
    assert(process.env.AION_MOUSE_TEST_RUN, 'Use tools/TestAfxDecisionUi.ps1 with its owned host');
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
        const id = ++serial, timer = setTimeout(() => { replies.delete(id); reject(Error(method + ' timeout')); }, 15000);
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
    const untilSnapshot = async (predicate, label) => {
        let state;
        for (let n = 0; n < 400; ++n) { state = await snapshot(); if (state && predicate(state)) return state; await wait(50); }
        assert.fail(label + ': ' + JSON.stringify({ decision: state?.afxDecisionActive, stage: state?.afxImportStage, afx: state?.afx?.map(e => e.id) }));
    };
    const untilDom = async (predicate, label) => {
        for (let n = 0; n < 300; ++n) { try { if (await predicate()) return; } catch {} await wait(50); }
        assert.fail(label);
    };
    const rect = async selector => {
        await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing '+${JSON.stringify(selector)});e.scrollIntoView({block:'center',behavior:'instant'});})()`);
        await wait(100);
        return evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)}),r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,disabled:!!e.disabled,hit:e.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))};})()`);
    };
    const click = async selector => {
        const r = await rect(selector);
        assert(!r.disabled && r.hit, selector + ' blocked ' + JSON.stringify(r));
        await call('Input.dispatchMouseEvent', { type: 'mousePressed', x: r.x, y: r.y, button: 'left', clickCount: 1 });
        await wait(20);
        await call('Input.dispatchMouseEvent', { type: 'mouseReleased', x: r.x, y: r.y, button: 'left', clickCount: 1 });
    };
    const key = async (keyName, code, vk) => {
        await call('Input.dispatchKeyEvent', { type: 'keyDown', key: keyName, code, windowsVirtualKeyCode: vk });
        await call('Input.dispatchKeyEvent', { type: 'keyUp', key: keyName, code, windowsVirtualKeyCode: vk });
    };
    await call('Runtime.enable'); await call('Page.enable'); await call('Emulation.setFocusEmulationEnabled', { enabled: true }); await call('Page.bringToFront');
    // Owned CLI mailbox on the same processor, used to seed the occupied letter
    // and to create the "letter taken while waiting" case.
    let endpoint;
    const cliFile = path.join(runDir, 'cli-endpoint.json');
    for (let n = 0; n < 100 && !endpoint; ++n) { try { endpoint = JSON.parse(fs.readFileSync(cliFile, 'utf8')); } catch {} if (!endpoint) await wait(100); }
    assert(endpoint && endpoint.root && endpoint.instance, 'test host published its CLI endpoint');
    const python = process.env.AION_CLI_PYTHON;
    assert(python, 'AION_CLI_PYTHON is required');
    const cli = (...args) => JSON.parse(execFileSync(python,
        [path.join(repo, 'tools/aion.py'), '--root', endpoint.root, '--instance', endpoint.instance, ...args],
        { encoding: 'utf8', timeout: 30000 }));
    for (let n = 0; n < 100; ++n) {
        try { if (await evaluate(`typeof window.AionNative?.request==='function'`)) break; } catch {}
        await wait(100);
    }
    // The host's initial hide/show navigation can unload the first document; let
    // the production page settle before the first request (the bridge rejects
    // in-flight work on pagehide, so earlier attempts may see "Editor closed").
    await wait(2500);
    await untilSnapshot(s => s.audioReady, 'host audio ready');
    assert((await rpc({ operation: 'setParameter', id: 'masterGain', value: 0 })).ok, 'muted output');
    await untilDom(async () => await evaluate(`!!document.getElementById('native-afx-import')`), 'import outcome line');
    assert.equal(await evaluate(`document.getElementById('native-afx-decision').getClientRects().length`), 0,
        'inactive decision controls occupy no rendered space');
    const caption = async () => evaluate(`document.getElementById('native-afx-import').textContent`);
    const decisionVisible = async effect => await evaluate(`(()=>{const b=document.getElementById('native-afx-decision');return !!b&&!b.hidden&&b.textContent.includes(${JSON.stringify(effect)});})()`);
    const seedDecision = async file => {
        fs.writeFileSync(path.join(runDir, 'afx-decision-command.json'), JSON.stringify({ path: file }), 'utf8');
    };
    const options = async () => evaluate(`[...document.getElementById('native-afx-letter').options].map(o=>o.value)`);

    // 1. Occupy E through the production CLI, then seed a conflicting file.
    const seedFile = writeFixture('seed', effectDoc('SeedEffect', 'E', 0.4));
    const seedImport = cli('afx', 'import', seedFile);
    assert(seedImport.ok && seedImport.applied && seedImport.status === 'ready', JSON.stringify(seedImport));
    await untilSnapshot(s => s.afx.some(e => e.id === 'SeedEffect' && e.letter === 'E'), 'occupied letter E committed');
    const before = await snapshot();
    const conflictFile = writeFixture('conflict', effectDoc('DecisionEffect', 'E', 0.55));
    await seedDecision(conflictFile);
    await untilDom(async () => await decisionVisible('DecisionEffect'), 'native letter decision rendered');
    assert((await caption()).includes('LETTER IN USE: E'), 'the decision names the occupied letter');
    const offered = await options();
    assert(offered.length > 0 && !offered.includes('E'), 'only free custom letters are offered');
    assert.equal(await evaluate(`document.getElementById('native-afx-decision').hidden`), false, 'decision controls visible');
    assert.equal(await evaluate(`!!document.getElementById('native-afx-module')`), true,
        'the accepted seed panel remains while the decision is pending');
    const pending = await snapshot();
    assert.equal(pending.afxDecisionActive, true);
    assert(!pending.afx.some(e => e.id === 'DecisionEffect'), 'the decision imported nothing');

    // 2. Choose a non-suggested free letter with a real key and confirm with a
    // real pointer. The effect commits disabled with exactly that letter.
    const suggested = await evaluate(`document.getElementById('native-afx-letter').value`);
    await evaluate(`document.getElementById('native-afx-letter').focus()`);
    await key('ArrowDown', 'ArrowDown', 40);
    let chosen = await evaluate(`document.getElementById('native-afx-letter').value`);
    if (chosen === suggested) { await key('ArrowUp', 'ArrowUp', 38); chosen = await evaluate(`document.getElementById('native-afx-letter').value`); }
    assert(chosen !== suggested && /^[A-Z]$/.test(chosen), 'a different free letter was selected');
    await click('#native-afx-confirm-letter');
    const confirmed = await untilSnapshot(s => s.afx.some(e => e.id === 'DecisionEffect' && e.letter === chosen), 'confirmed decision committed');
    const decisionEffect = confirmed.afx.find(e => e.id === 'DecisionEffect');
    assert.equal(decisionEffect.tracks[0].enabled, false, 'the original disabled/off default is kept');
    assert.equal(confirmed.afx.filter(e => e.id === 'DecisionEffect').length, 1, 'exactly one confirmed import');
    assert.equal(confirmed.afxDecisionActive, false, 'confirmation retires the decision');
    await untilDom(async () => (await caption()).startsWith('IMPORTED'), 'ready caption after confirmation');
    await untilDom(async () => await evaluate(`!!document.getElementById('native-afx-module')`), 'generated panel after confirmation');
    assert.equal(await evaluate(`document.getElementById('native-afx-decision').hidden`), true, 'decision controls retired');
    assert.equal(await evaluate(`document.getElementById('native-afx-decision').getClientRects().length`), 0,
        'confirmed controls are actually hidden from layout');
    const chain = cli('chain', '20', 'set', `Q${chosen}`);
    assert(chain.applied, JSON.stringify(chain));
    assert.equal(cli('chain', '20', 'get').signalChain, `Q${chosen}`, 'the chosen letter is routable');

    // 3. Cancel retires a second decision without importing.
    const cancelFile = writeFixture('cancel', effectDoc('CancelEffect', 'E', 0.5));
    await seedDecision(cancelFile);
    await untilDom(async () => await decisionVisible('CancelEffect'), 'cancel decision rendered');
    await click('#native-afx-cancel-letter');
    await untilDom(async () => (await caption()).includes('IMPORT CANCELLED'), 'cancel caption');
    await untilDom(async () => await evaluate(`document.getElementById('native-afx-decision').hidden`), 'decision controls hidden after cancel');
    assert(!(await snapshot()).afx.some(e => e.id === 'CancelEffect'), 'cancel imported nothing');

    // 4. Another import takes a free letter while the decision waits: the UI
    // refreshes its options and the refreshed letter confirms.
    const raceFile = writeFixture('race', effectDoc('RaceEffect', 'E', 0.52));
    await seedDecision(raceFile);
    await untilDom(async () => await decisionVisible('RaceEffect'), 'race decision rendered');
    const raceOffered = await options();
    const taken = raceOffered[0];
    const takerFile = writeFixture('taker', effectDoc('TakerEffect', taken, 0.5));
    const taker = cli('afx', 'import', takerFile);
    assert(taker.ok && taker.applied, JSON.stringify(taker));
    await untilDom(async () => {
        const list = await options();
        return list.length > 0 && !list.includes(taken);
    }, 'decision refreshed after another import took a letter');
    assert((await caption()).includes('LETTER IN USE'), 'the refreshed decision remains explicit');
    const refreshedChoice = await evaluate(`document.getElementById('native-afx-letter').value`);
    assert(refreshedChoice && refreshedChoice !== taken, 'a remaining free letter is selected');
    await click('#native-afx-confirm-letter');
    const raced = await untilSnapshot(s => s.afx.some(e => e.id === 'RaceEffect' && e.letter === refreshedChoice), 'refreshed decision committed');
    assert.equal(raced.afx.find(e => e.id === 'RaceEffect').letter, refreshedChoice, 'race imported exactly once with the new letter');

    // 5. Same-identity replacement keeps its stable letter and opens no decision.
    const replaceFile = writeFixture('replace', effectDoc('SeedEffect', 'E', 0.66));
    await seedDecision(replaceFile);
    await untilSnapshot(s => s.afx.some(e => e.id === 'SeedEffect' && Math.abs(e.tracks[0].values.gain - 0.66) < 1e-6), 'same-identity replacement committed');
    assert.equal((await snapshot()).afx.filter(e => e.id === 'SeedEffect').length, 1, 'replacement added no effect');
    assert.equal((await snapshot()).afx.find(e => e.id === 'SeedEffect').letter, 'E', 'replacement keeps its stable letter');
    await untilDom(async () => await evaluate(`document.getElementById('native-afx-decision').hidden`), 'no decision for a replacement');

    // 6. An unsupported payload stays refused and never opens a decision.
    const unsupportedFile = writeFixture('unsupported', {
        name: 'UnsupportedEffect', code: 'J', processorName: 'LegacyProcessor',
        parameters: [{ name: 'gain', defaultValue: 0.5, min: 0, max: 2 }]
    });
    await seedDecision(unsupportedFile);
    await untilDom(async () => (await caption()).startsWith('IMPORT REFUSED'), 'unsupported refusal caption');
    assert.equal((await snapshot()).afxDecisionActive, false, 'unsupported files open no decision');
    assert(!(await snapshot()).afx.some(e => e.id === 'UnsupportedEffect'), 'unsupported file imported nothing');

    // 7. Editor reload retires a pending decision for the next document.
    const reloadFile = writeFixture('reload', effectDoc('ReloadEffect', 'E', 0.54));
    await seedDecision(reloadFile);
    await untilDom(async () => await decisionVisible('ReloadEffect'), 'reload decision rendered');
    await call('Page.reload');
    await wait(300);
    for (let n = 0; n < 120; ++n) { if (await evaluate(`typeof window.AionNative?.request==='function' && !!document.getElementById('native-afx-import')`)) break; await wait(100); }
    const reloaded = await untilSnapshot(s => s.audioReady, 'reloaded editor ready');
    assert.equal(reloaded.afxDecisionActive, false, 'editor reload retires the pending decision');
    assert(!reloaded.afx.some(e => e.id === 'ReloadEffect'), 'a reloaded decision never imports');
    assert.equal(await evaluate(`document.getElementById('native-afx-import').textContent`), '', 'no caption survives reload');
    assert.equal(await evaluate(`document.getElementById('native-afx-decision').hidden`), true, 'no decision UI survives reload');
    assert.deepEqual(pageErrors, [], 'no page exceptions during the decision flow');
    console.log('PASS real WebView2 D2.4 letter decision: occupied-letter choice, explicit confirm/cancel, refresh, replacement, unsupported refusal and reload retirement at ' + block + ' samples');
})().catch(error => { console.error(error); process.exitCode = 1; }).finally(() => {
    for (const file of fixtures) { try { fs.unlinkSync(file); } catch {} }
    try { fs.unlinkSync(path.join(runDir, 'afx-decision-command.json')); } catch {}
    try { fs.unlinkSync(path.join(runDir, 'afx-decision-ack')); } catch {}
    socket?.close();
});
