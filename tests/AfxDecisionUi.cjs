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
    // Hold one decision-specific invoke without dispatching it. This is a
    // test-only view-layer queue: the real RPC/bridge/native path is unchanged.
    const holdDecisionInvoke = async action => {
        await evaluate(`(()=>{const b=__JUCE__.backend,send=b.emitEvent;window.__heldDecision=null;
            b.emitEvent=function(type,value){
                if(type==='__juce__invoke'&&value.params&&value.params[0]&&
                   value.params[0].operation==='afx'&&value.params[0].action===${JSON.stringify(action)}){
                    window.__heldDecision=value;b.emitEvent=send;return;
                }
                return send.call(this,type,value);
            };
            return true;})()`);
    };
    const releaseHeldDecision = async () => {
        const held = await evaluate(`(()=>{const h=window.__heldDecision;window.__heldDecision=null;return h||null;})()`);
        assert(held, 'a decision invoke was held');
        await evaluate(`__JUCE__.backend.emitEvent('__juce__invoke',${JSON.stringify(held)})`);
        return held;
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

    // 7. A delayed confirm for decision A cannot confirm decision B. The A
    // invoke is held at the view layer; B replaces A natively before release.
    const delayAFile = writeFixture('delay-a', effectDoc('DelayA', 'E', 0.61));
    const delayBFile = writeFixture('delay-b', effectDoc('DelayB', 'E', 0.62));
    await seedDecision(delayAFile);
    await untilDom(async () => await decisionVisible('DelayA'), 'delayed confirm A rendered');
    await holdDecisionInvoke('confirmLetter');
    await click('#native-afx-confirm-letter');
    let heldA = false;
    for (let n = 0; n < 80 && !heldA; ++n) { heldA = await evaluate(`!!window.__heldDecision`); if (!heldA) await wait(50); }
    assert(heldA, 'A confirm held');
    await seedDecision(delayBFile);
    await untilDom(async () => await decisionVisible('DelayB'), 'decision B after held A confirm');
    await releaseHeldDecision();
    await wait(300);
    const afterHeldConfirm = await snapshot();
    assert(afterHeldConfirm.afxDecisionActive && afterHeldConfirm.afxDecisionEffect === 'DelayB',
        'a delayed A confirm leaves B active');
    assert(!afterHeldConfirm.afx.some(e => e.id === 'DelayA'), 'a delayed A confirm imports nothing');
    await click('#native-afx-confirm-letter');
    const confirmedB = await untilSnapshot(s => s.afx.some(e => e.id === 'DelayB'), 'B fresh confirm after delayed A');
    assert.equal(confirmedB.afx.find(e => e.id === 'DelayB').tracks[0].enabled, false,
        'B keeps its disabled default after the delayed A gesture');
    await untilDom(async () => (await caption()).startsWith('IMPORTED'), 'B ready caption');

    // 8. A delayed cancel for decision A cannot cancel decision B.
    const cancelDelayA = writeFixture('cancel-delay-a', effectDoc('CancelDelayA', 'E', 0.63));
    const cancelDelayB = writeFixture('cancel-delay-b', effectDoc('CancelDelayB', 'E', 0.64));
    await seedDecision(cancelDelayA);
    await untilDom(async () => await decisionVisible('CancelDelayA'), 'delayed cancel A rendered');
    await holdDecisionInvoke('cancel');
    await click('#native-afx-cancel-letter');
    await untilDom(async () => await evaluate(`!!window.__heldDecision`), 'A cancel held');
    await seedDecision(cancelDelayB);
    await untilDom(async () => await decisionVisible('CancelDelayB'), 'decision B after held A cancel');
    await releaseHeldDecision();
    await wait(300);
    const afterHeldCancel = await snapshot();
    assert(afterHeldCancel.afxDecisionActive && afterHeldCancel.afxDecisionEffect === 'CancelDelayB',
        'a delayed A cancel leaves B active');
    assert(!afterHeldCancel.afx.some(e => e.id === 'CancelDelayA'), 'a delayed A cancel imports nothing');
    await click('#native-afx-cancel-letter');
    await untilDom(async () => (await caption()).includes('IMPORT CANCELLED'), 'B fresh cancel after delayed A');
    assert(!(await snapshot()).afx.some(e => e.id === 'CancelDelayB'), 'B cancel imports nothing');

    // 9. Editor reload retires a pending decision for the next document.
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
    // 10. A host state load retires A; a held A confirm cannot import.
    const saveId = String(Date.now() % 900000 + 1000);
    const saveAck = path.join(runDir, 'state-save-ack');
    try { fs.unlinkSync(saveAck); } catch {}
    fs.writeFileSync(path.join(runDir, 'state-save'), saveId, 'utf8');
    await untilDom(async () => { try { return fs.readFileSync(saveAck, 'utf8').trim() === saveId; } catch { return false; } }, 'host state saved');
    const hostDelayFile = writeFixture('host-delay', effectDoc('HostDelay', 'E', 0.67));
    await seedDecision(hostDelayFile);
    await untilDom(async () => await decisionVisible('HostDelay'), 'host-load decision rendered');
    await holdDecisionInvoke('confirmLetter');
    await click('#native-afx-confirm-letter');
    await untilDom(async () => await evaluate(`!!window.__heldDecision`), 'A confirm held before host load');
    const loadAck = path.join(runDir, 'state-load-ack');
    try { fs.unlinkSync(loadAck); } catch {}
    fs.writeFileSync(path.join(runDir, 'state-load'), saveId, 'utf8');
    await untilDom(async () => { try { return fs.readFileSync(loadAck, 'utf8').trim() === saveId; } catch { return false; } }, 'host state loaded');
    await untilDom(async () => await evaluate(`document.getElementById('native-afx-decision').hidden`), 'host load retires the decision UI');
    await releaseHeldDecision();
    await wait(300);
    const afterHostLoad = await snapshot();
    assert.equal(afterHostLoad.afxDecisionActive, false, 'host load retires the decision');
    assert(!afterHostLoad.afx.some(e => e.id === 'HostDelay'), 'a delayed A confirm cannot import after a host load');

    // 11. A reconfigure retires A; a held A confirm cannot import.
    const reconfFile = writeFixture('reconfig-delay', effectDoc('ReconfDelay', 'E', 0.68));
    await seedDecision(reconfFile);
    await untilDom(async () => await decisionVisible('ReconfDelay'), 'reconfigure decision rendered');
    await holdDecisionInvoke('confirmLetter');
    await click('#native-afx-confirm-letter');
    await untilDom(async () => await evaluate(`!!window.__heldDecision`), 'A confirm held before reconfigure');
    const reconfAck = path.join(runDir, 'reconfigure-ack');
    try { fs.unlinkSync(reconfAck); } catch {}
    fs.writeFileSync(path.join(runDir, 'reconfigure'), '1', 'utf8');
    await untilDom(async () => { try { return fs.readFileSync(reconfAck, 'utf8').trim() === '1'; } catch { return false; } }, 'host reconfigure ack');
    await untilDom(async () => await evaluate(`document.getElementById('native-afx-decision').hidden`), 'reconfigure retires the decision UI');
    await releaseHeldDecision();
    await wait(300);
    const afterReconfigure = await snapshot();
    assert.equal(afterReconfigure.afxDecisionActive, false, 'reconfigure retires the decision');
    assert(!afterReconfigure.afx.some(e => e.id === 'ReconfDelay'), 'a delayed A confirm cannot import after a reconfigure');

    // 12. An editor reload retires A; a held A confirm captured before reload and
    // released afterwards cannot import into the new document.
    const reloadHoldFile = writeFixture('reload-hold', effectDoc('ReloadHold', 'E', 0.69));
    await seedDecision(reloadHoldFile);
    await untilDom(async () => await decisionVisible('ReloadHold'), 'reload-held decision rendered');
    await holdDecisionInvoke('confirmLetter');
    await click('#native-afx-confirm-letter');
    await untilDom(async () => await evaluate(`!!window.__heldDecision`), 'A confirm held before reload');
    const heldAcrossReload = await evaluate(`(()=>{const h=window.__heldDecision;window.__heldDecision=null;return h||null;})()`);
    assert(heldAcrossReload, 'reload-held confirm captured');
    await call('Page.reload');
    await wait(300);
    for (let n = 0; n < 120; ++n) { if (await evaluate(`typeof window.AionNative?.request==='function' && !!document.getElementById('native-afx-import')`)) break; await wait(100); }
    await untilSnapshot(s => s.audioReady, 'reloaded editor ready after held confirm');
    await evaluate(`__JUCE__.backend.emitEvent('__juce__invoke',${JSON.stringify(heldAcrossReload)})`);
    await wait(300);
    const afterReloadHeld = await snapshot();
    assert(!afterReloadHeld.afx.some(e => e.id === 'ReloadHold'), 'a held confirm released after reload imports nothing');
    assert.equal(afterReloadHeld.afxDecisionActive, false, 'a reloaded document owns no delayed decision');

    assert.deepEqual(pageErrors, [], 'no page exceptions during the decision flow');
    console.log('PASS real WebView2 D2.5 decision ownership: held confirm/cancel cannot act on a newer decision, B fresh actions, host load and reconfigure retirement at ' + block + ' samples');
})().catch(error => { console.error(error); process.exitCode = 1; }).finally(() => {
    for (const file of fixtures) { try { fs.unlinkSync(file); } catch {} }
    try { fs.unlinkSync(path.join(runDir, 'afx-decision-command.json')); } catch {}
    try { fs.unlinkSync(path.join(runDir, 'afx-decision-ack')); } catch {}
    socket?.close();
});
