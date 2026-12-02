// SPDX-License-Identifier: AGPL-3.0-only
// Narrow real-Standalone smoke for the external FULL PRESET apply/get contract.
// A disposable Standalone is launched by tools/TestFullPresetStandalone.ps1 with
// an isolated CLI root; this script spawns the real tools/aion.py, then proves the
// Python command and the actual rendered WebView use the SAME processor instance,
// generation and stored settings. No device, listening, DAW or physical MIDI claim.
const assert=require('node:assert/strict'),path=require('node:path');
const {execFileSync}=require('node:child_process');
const repo=path.resolve(__dirname,'..');
const delay=ms=>new Promise(r=>setTimeout(r,ms));
let socket;
(async()=>{
    let target;
    for(let n=0;n<120;++n){try{const list=await(await fetch('http://127.0.0.1:9236/json')).json();target=list.find(t=>t.type==='page'&&t.url.includes('juce.backend'));if(target)break;}catch{}await delay(250);}
    assert(target,'Native Standalone WebView2 page not found');
    socket=new WebSocket(target.webSocketDebuggerUrl);
    await new Promise((r,j)=>{socket.addEventListener('open',r,{once:true});socket.addEventListener('error',j,{once:true});});
    let seq=0;const requests=new Map();
    socket.addEventListener('message',e=>{const r=JSON.parse(e.data);if(r.id&&requests.has(r.id))requests.get(r.id)(r);});
    const call=(method,params={})=>new Promise((resolve,reject)=>{const id=++seq;const timer=setTimeout(()=>{requests.delete(id);reject(Error('CDP timeout '+method));},15000);requests.set(id,r=>{clearTimeout(timer);requests.delete(id);r.error?reject(Error(JSON.stringify(r.error))):resolve(r.result);});socket.send(JSON.stringify({id,method,params}));});
    const evaluate=async expression=>{const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result.value;};
    await call('Runtime.enable');await call('Page.bringToFront');
    let ready=false;
    for(let n=0;n<160;++n){ready=await evaluate(`typeof window.AionNative?.request==='function'&&document.querySelectorAll('#loopContainer > div').length===20`);if(ready)break;await delay(100);}
    assert(ready,'the real editor rendered its 20 loop cards');
    // Quiet monitor states; no loop is recorded, and this instance is disposable.
    for(const [id,value] of [['masterGain',0],['inputMonitor',0],['autoPlayAfterRecord',0],['metronomeVolume',0]])
        assert((await evaluate(`AionNative.request({operation:'setParameter',id:${JSON.stringify(id)},value:${value}})`)).ok);
    const root=process.env.AION_CLI_DIR,python=process.env.AION_CLI_PYTHON;
    assert(root,'AION_CLI_DIR is required');
    assert(python,'AION_CLI_PYTHON is required');
    const cli=(...args)=>JSON.parse(execFileSync(python,[path.join(repo,'tools/aion.py'),'--root',root,...args],{encoding:'utf8',timeout:30000}));
    const instances=cli('instances');
    assert.equal(instances.length,1,'the owned Standalone registered exactly one CLI endpoint');
    const native=await evaluate(`AionNative.request({operation:'snapshot'})`);
    assert(native.ok&&native.tracks.length===20);
    const external=cli('status');
    assert(external.ok&&external.generation===native.generation,'external CLI and the real WebView share one processor generation');
    const initial=cli('fullpreset','1','get');
    assert(initial.ok&&initial.generation===native.generation);
    assert.equal(initial.track,0);
    const applied=cli('fullpreset','1','apply','--name','Voice (Lead)');
    assert(applied.applied&&applied.status==='ready',JSON.stringify(applied));
    assert(applied.target===0);
    const got=cli('fullpreset','1','get');
    assert.equal(got.generation,external.generation);
    assert.equal(got.fullPreset.outcome.request,applied.requestId);
    assert.equal(got.fullPreset.outcome.target,0);
    assert.equal(got.fullPreset.outcome.status,'ready');
    assert.equal(got.fullPreset.outcome.accepted,true);
    assert.equal(got.fullPreset.outcome.audioReady,true);
    assert.equal(got.fullPreset.outcome.settingsMatch,true);
    assert.equal(got.fullPreset.outcome.lifecycle,'current');
    assert.equal(got.settings.signalChain,'CQBATFODVKZG');
    // The actual rendered editor converges on the same command and settings.
    for(let n=0;n<160;++n){if(await evaluate(`document.querySelector('#loop-0 [aria-label="Loop FX Chain"]').value`)==='CQBATFODVKZG')break;await delay(100);}
    assert.equal(await evaluate(`document.querySelector('#loop-0 [aria-label="Loop FX Chain"]').value`),'CQBATFODVKZG',
        'the CLI-applied chain was rendered by the actual editor');
    assert(await evaluate(`document.querySelector('#loop-0-eq').checked`));
    assert.equal(await evaluate(`document.getElementById('loop-0').querySelector('.track-name').value`),got.name,
        'the CLI-applied/native name matches the rendered card');
    const after=await evaluate(`AionNative.request({operation:'snapshot'})`);
    assert.equal(after.generation,got.generation);
    assert.equal(after.tracks[0].signalChain,'CQBATFODVKZG');
    assert.equal(after.fullPresetTerminal.request,applied.requestId);
    assert.equal(after.fullPresetTerminal.status,'ready');
    const closeEnough=(a,b)=>{
        if(typeof a==='number'&&typeof b==='number')return Math.abs(a-b)<=1e-9*Math.max(1,Math.abs(a),Math.abs(b));
        if(Array.isArray(a)&&Array.isArray(b))return a.length===b.length&&a.every((v,i)=>closeEnough(v,b[i]));
        if(a&&b&&typeof a==='object'&&typeof b==='object'){
            const ka=Object.keys(a),kb=Object.keys(b);
            return ka.length===kb.length&&ka.every(k=>closeEnough(a[k],b[k]));}
        return a===b;};
    for(const key of ['equalizer','compressor','reverb'])assert(closeEnough(got.settings[key],after.tracks[0][key]),
        'CLI get '+key+' is the same stored state the WebView sees');
    console.log('PASS actual Standalone external FULL PRESET get/apply: one owned CLI endpoint, shared processor generation, exact ready request/target, CLI-applied chain rendered in the real editor, and CLI get equal to the WebView snapshot. Device sample rate: '+native.sampleRate);
    socket.close();
})().catch(e=>{console.error(e);socket?.close();process.exitCode=1;});
