// SPDX-License-Identifier: AGPL-3.0-only
// Actual CDP pointers/keys into the production editor and hardware-free audio
// processor, driving the ORIGINAL loop FULL PRESET selector. This is not
// OS/driver, physical MIDI or Linux WebKit acceptance.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const wait=ms=>new Promise(r=>setTimeout(r,ms));let socket;
const block=Number(process.argv[2]||64);
const repo=path.resolve(__dirname,'..');
const pcmDirectory=path.join(repo,'build','windows','Release',`wav-export-${block}`);
const pauseFile=path.join(pcmDirectory,'pause-audio'),pauseAck=path.join(pcmDirectory,'audio-paused');
const pauseAudio=async()=>{fs.writeFileSync(pauseFile,'1');for(let n=0;n<200;++n){if(fs.existsSync(pauseAck))return;await wait(5);}assert.fail('test host did not pause audio');};
const resumeAudio=async()=>{fs.unlinkSync(pauseFile);for(let n=0;n<200;++n){if(!fs.existsSync(pauseAck))return;await wait(5);}assert.fail('test host did not resume audio');};
(async()=>{
    assert(process.env.AION_MOUSE_TEST_RUN,'Use tools/TestFullPresetUi.ps1 with its owned host');
    // Never inherit a pause marker left by a killed previous fixture.
    fs.rmSync(pauseFile,{force:true});fs.rmSync(pauseAck,{force:true});
    let target;
    for(let n=0;n<100;++n){try{target=(await(await fetch('http://127.0.0.1:9235/json')).json()).find(t=>t.url.includes('juce.backend'));}catch{}if(target)break;await wait(100);}
    assert(target);socket=new WebSocket(target.webSocketDebuggerUrl);await new Promise((r,j)=>{socket.addEventListener('open',r,{once:true});socket.addEventListener('error',j,{once:true});});
    let serial=0;const replies=new Map(),errors=[];
    socket.addEventListener('message',e=>{const r=JSON.parse(e.data);if(r.method==='Runtime.exceptionThrown')errors.push(r.params.exceptionDetails);replies.get(r.id)?.(r);});
    const call=(method,params={})=>new Promise((resolve,reject)=>{const id=++serial,timer=setTimeout(()=>{replies.delete(id);reject(Error(method+' timeout'));},12000);replies.set(id,r=>{clearTimeout(timer);replies.delete(id);r.error?reject(Error(JSON.stringify(r.error))):resolve(r.result);});socket.send(JSON.stringify({id,method,params}));});
    const evaluate=async expression=>{const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result.value;};
    const rpc=request=>evaluate(`AionNative.request(${JSON.stringify(request)})`),snapshot=()=>rpc({operation:'snapshot'});
    const until=async(predicate,label)=>{let s;for(let n=0;n<160;++n){s=await snapshot();if(predicate(s))return s;await wait(50);}assert.fail(label+': '+JSON.stringify({pending:s?.fullPresetPending,request:s?.fullPresetRequest,terminal:s?.fullPresetTerminal,errors}));};
    const rect=async selector=>{
        await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing '+${JSON.stringify(selector)});e.scrollIntoView({block:'center',behavior:'instant'});})()`);
        await wait(120);
        return evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)}),r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,left:r.x,top:r.y,width:r.width,height:r.height,disabled:!!e.disabled,hit:e.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))};})()`);
    };
    const click=async (selector,button='left',modifiers=0)=>{const r=await rect(selector);assert(!r.disabled&&r.hit,selector+' blocked '+JSON.stringify(r));const down=call('Input.dispatchMouseEvent',{type:'mousePressed',x:r.x,y:r.y,button,modifiers,clickCount:1});await wait(20);const up=call('Input.dispatchMouseEvent',{type:'mouseReleased',x:r.x,y:r.y,button,modifiers,clickCount:1});await Promise.all([down,up]);};

    await call('Runtime.enable');await call('Page.enable');await call('Emulation.setFocusEmulationEnabled',{enabled:true});await call('Page.bringToFront');
    const key=async(key,code,vk,modifiers=0)=>{await call('Input.dispatchKeyEvent',{type:'keyDown',key,code,windowsVirtualKeyCode:vk,modifiers});await call('Input.dispatchKeyEvent',{type:'keyUp',key,code,windowsVirtualKeyCode:vk,modifiers});};
    const enter=async(selector,text)=>{await click(selector);await key('a','KeyA',65,2);await call('Input.insertText',{text});await key('Tab','Tab',9);};
    const selector0='#loop-0 select[aria-label="Load Complete Loop FX Preset"]',selector19='#loop-19 select[aria-label="Load Complete Loop FX Preset"]';
    // Native Windows combo boxes commit only when their popup closes. The popup
    // skips disabled entries, so press exactly one ArrowDown per enabled option
    // between the placeholder and the target, then commit with Tab.
    const choosePreset=async(selector,name)=>{
        const presses=await evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(selector)});const index=[...s.options].findIndex(o=>o.value===${JSON.stringify(name)});if(index<0||s.options[index].disabled)return -1;let count=0;for(let i=1;i<=index;++i)if(!s.options[i].disabled)++count;return count;})()`);
        assert(presses>=0,'native catalog offers '+name);
        await click(selector);await key('Home','Home',36);
        for(let n=0;n<presses;++n)await key('ArrowDown','ArrowDown',40);
        await key('Tab','Tab',9);
    };
    const label=async selector=>evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(selector)});return s?s.value:null;})()`);
    const statusText=async selector=>evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(selector)});return s?s.textContent:null;})()`);
    const untilDom=async(predicate,label)=>{for(let n=0;n<200;++n){if(await predicate())return;await wait(50);}assert.fail(label);};
    const instrument=async()=>evaluate(`(()=>{const b=window.__JUCE__.backend;if(window.__fullPresetOld)return;window.__fullPresetOld=b.emitEvent;window.__fullPresetCalls=[];b.emitEvent=function(name,message){const r=message?.params?.[0];if(name==='__juce__invoke'&&r?.operation==='fullPreset'&&r.action==='apply')window.__fullPresetCalls.push({track:r.track,name:r.name,generation:r.generation});return window.__fullPresetOld.call(b,name,message);};})()`);

    for(let n=0;n<100;++n){if(await evaluate(`typeof window.AionNative?.request==='function'&&!!document.querySelector(${JSON.stringify(selector0)})`))break;await wait(100);}
    await until(s=>s.audioReady&&s.inputAvailable,'native ready');
    await evaluate(`document.documentElement.style.scrollBehavior='auto'`);
    for(const [id,value]of [['masterGain',0],['inputMonitor',0],['syncMode',0],['autoPlayAfterRecord',0],['metronomeVolume',0]])assert((await rpc({operation:'setParameter',id,value})).ok);

    // The ORIGINAL FULL PRESET control keeps its placeholder and receives the
    // native 21-entry catalog in order, with the three Machine decisions disabled.
    for(let n=0;n<80&&await evaluate(`document.querySelector(${JSON.stringify(selector0)}).options.length`)!==22;++n)await wait(50);
    const catalog=await evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(selector0)});return {count:s.options.length,placeholder:s.options[0].textContent,first:s.options[1].textContent,last:s.options[21].textContent,disabled:[...s.options].filter(o=>o.disabled).map(o=>({text:o.textContent,title:o.title}))};})()`);
    assert.equal(catalog.count,22);assert.equal(catalog.placeholder,'FULL PRESET');assert.equal(catalog.first,'[FULL] Init / Clean');assert.equal(catalog.last,'[FULL] Voice (Radio)');
    assert.equal(catalog.disabled.length,3,JSON.stringify(catalog.disabled));
    assert.deepEqual(catalog.disabled.map(o=>o.text.replace(' — unavailable','')),['[FULL] Guitar (Noise)','[FULL] Ambient Wash','[FULL] Drone (Deep Space)']);
    assert(catalog.disabled.every(o=>o.title.includes('Machine')),JSON.stringify(catalog.disabled));
    assert.equal((await snapshot()).fullPresets.length,21,'native catalog exposed to the original selector');
    assert.equal((await evaluate(`[...document.querySelectorAll('#loop-0 select')].filter(s=>s.options[0]?.textContent==='FULL PRESET').length`)),1,'reuse the original FULL PRESET control');

    await instrument();
    // Hold the admitted request pending so the second gesture is a deterministic
    // bounded busy refusal. Only one native request may ever be sent.
    await pauseAudio();
    await choosePreset(selector0,'Voice (Lead)');
    const admitted=await until(s=>s.fullPresetPending,'admission');
    const firstRequest=admitted.fullPresetRequest;
    assert.equal(admitted.fullPresetTarget,0);assert.equal(admitted.fullPresetAudioReady,false);
    // Immediately exercise the second gesture inside the same paused window.
    await choosePreset(selector0,'Ambient Pad');
    assert.equal(await evaluate('window.__fullPresetCalls.length'),1,'a rapid second selection sends no second native request');
    await untilDom(async()=>(await label(selector0))==='Voice (Lead)','refused gesture returns to the admitted identity');
    await untilDom(async()=>(await statusText('#loop-0 .native-full-preset-status')).includes('preparing'),'pending status is shown separately from ready');
    assert.equal(await label(selector0),'Voice (Lead)','pending selector shows its own request');
    const busyStatus=await evaluate(`document.getElementById('native-status').textContent`);
    assert(busyStatus.includes('already being applied')||busyStatus.includes('Audio is not running'),busyStatus);
    const still=await snapshot();
    assert(still.fullPresetPending&&still.fullPresetRequest===firstRequest,'the first admission is untouched by the refused gesture');
    await resumeAudio();
    const ready=await until(s=>!s.fullPresetPending&&s.fullPresetTerminal?.request===firstRequest,'first exact terminal');
    assert.equal(ready.fullPresetTerminal.status,'ready');assert(ready.fullPresetTerminal.accepted&&ready.fullPresetTerminal.audioReady);
    assert.equal(ready.fullPresetTerminal.target,0);assert.equal(ready.fullPresetTerminal.generation,admitted.fullPresetGeneration);
    await untilDom(async()=>(await statusText('#loop-0 .native-full-preset-status')).includes('ready'),'ready status reaches the selector');
    assert.equal(await label(selector0),'Voice (Lead)','ready adopts the factory label');
    assert.equal((await snapshot()).tracks[0].name,'Voice (Lead)','the empty target received the factory auto name');
    assert.equal(await evaluate(`document.querySelector('#loop-0 [aria-label="Loop FX Chain"]').value`),'CQBATFODVKZG','native chain control refreshed');
    const settings=await snapshot();
    assert.equal(settings.tracks[0].signalChain,'CQBATFODVKZG');
    assert(settings.tracks[0].equalizer.enabled&&Math.abs(settings.tracks[0].equalizer.values.p1Freq-1200)<1e-9);
    assert(settings.tracks[0].compressor.enabled&&Math.abs(settings.tracks[0].compressor.values.threshold+18)<1e-9);
    assert(settings.tracks[0].reverb.enabled&&Math.abs(settings.tracks[0].reverb.values.mix-0.22)<1e-9);
    for(const id of ['#loop-0-eq','#loop-0-compressor','#loop-0-reverb'])assert(await evaluate(`document.querySelector(${JSON.stringify(id)}).checked`),'effect toggle refreshed after preset: '+id);

    // A newer accepted manual edit must clear the factory label and its ready
    // status, while the native settings themselves stay authoritative.
    await enter('#loop-0 [aria-label="Loop FX Chain"]','Q');
    await until(s=>s.tracks[0].signalChain==='Q','manual chain after preset');
    await untilDom(async()=>(await label(selector0))==='','manual edit clears the factory label');
    await untilDom(async()=>(await statusText('#loop-0 .native-full-preset-status'))==='','the old ready status is cleared beside changed settings');
    const manual=await snapshot();assert.equal(manual.tracks[0].signalChain,'Q');assert(Math.abs(manual.tracks[0].equalizer.values.p1Freq-1200)<1e-9);

    await evaluate('window.presetOld=true');await call('Page.reload');
    for(let n=0;n<120;++n){if(await evaluate(`!window.presetOld&&typeof window.AionNative?.request==='function'&&!!document.querySelector(${JSON.stringify(selector0)})`))break;await wait(100);}
    await until(s=>s.audioReady,'ready after reload');
    for(let n=0;n<80&&await evaluate(`document.querySelector(${JSON.stringify(selector0)}).options.length`)!==22;++n)await wait(50);
    await instrument();
    assert.equal(await label(selector0),'','reopened editor shows the unselected FULL PRESET entry, not a stale name');
    const reopened=await snapshot();assert.equal(reopened.tracks[0].signalChain,'Q');assert(Math.abs(reopened.tracks[0].equalizer.values.p1Freq-1200)<1e-9,'settings survive reload');

    // Custom UTF-8 session name + a second-target preset: the factory commit must
    // not rename it, and the selector refreshes after its own completion.
    await enter('#loop-19 .track-name','Mine Ñandú');
    await until(s=>s.tracks[19].name==='Mine Ñandú','custom UTF-8 name');
    await wait(300);
    await choosePreset(selector19,'Ambient Pad');
    await wait(400);
    const secondDiag={calls:await evaluate('window.__fullPresetCalls'),value:await label(selector19),status:await statusText('#loop-19 .native-full-preset-status'),native:await evaluate(`document.getElementById('native-status').textContent`),state:await snapshot()};
    const second=await until(s=>s.fullPresetTerminal?.target===19&&!s.fullPresetPending&&s.tracks[19].signalChain==='KQBVDG','second target ready: '+JSON.stringify({...secondDiag,state:{pending:secondDiag.state.fullPresetPending,request:secondDiag.state.fullPresetRequest,target:secondDiag.state.fullPresetTarget,terminal:secondDiag.state.fullPresetTerminal}}));
    assert.equal(second.fullPresetTerminal.status,'ready');
    await untilDom(async()=>(await label(selector19))==='Ambient Pad','second target adopts its label');
    assert.equal((await snapshot()).tracks[19].name,'Mine Ñandú','custom UTF-8 name preserved');
    assert.equal((await snapshot()).midi.eqTrack,19,'the original selector click routes FX selection to its own target');

    // DEL of a still-pending admitted preset: the target clears, the request gets
    // a bounded non-adopted terminal, nothing is renamed and no stale label stays.
    await wait(400);
    await pauseAudio();
    await choosePreset(selector0,'Voice (Lead)');
    const delAdmission=await until(s=>s.fullPresetPending,'DEL admission');
    const delRequest=delAdmission.fullPresetRequest,delEpoch=delAdmission.tracks[0].clearEpoch;
    await click('#loop-0 .loop-track-delete');
    await resumeAudio();
    await until(s=>s.tracks[0].clearEpoch!==delEpoch,'DEL was processed by the audio owner');
    await until(s=>!s.fullPresetPending,'DEL terminal');
    const delState=await snapshot();const delTerminal=delState.fullPresetTerminal;
    assert.equal(delTerminal.request,delRequest,'DEL terminal keeps the admitted identity');
    // The clear either invalidates the pending work or follows a real pre-clear
    // audio commit; both are truthful, but neither may report a cleared target adopted.
    if(delTerminal.status==='ready')assert(delTerminal.accepted&&delTerminal.audioReady);
    else assert(!delTerminal.accepted,'a non-ready terminal is never reported adopted');
    assert.equal(delState.tracks[0].state,'empty','DEL cleared the target');
    await untilDom(async()=>(await snapshot()).tracks[0].name==='','DEL cleared the target name');
    await untilDom(async()=>(await label(selector0))==='','no factory label survives a cleared target');

    // STOP ALL of a still-pending preset: bounded non-adopted terminal, the
    // custom name survives, and the selector does not display the cancelled name.
    await pauseAudio();
    await choosePreset(selector19,'Voice (Lead)');
    const stopAdmission=await until(s=>s.fullPresetPending,'STOP ALL admission');
    const stopRequest=stopAdmission.fullPresetRequest;
    await click('#native-stop-all');
    await resumeAudio();
    await until(s=>!s.fullPresetPending,'STOP ALL terminal');
    const stopState=await snapshot();const stopTerminal=stopState.fullPresetTerminal;
    assert.equal(stopTerminal.request,stopRequest,'STOP ALL terminal keeps the admitted identity');
    if(stopTerminal.status==='ready'){
        assert(stopTerminal.accepted&&stopTerminal.audioReady,'a proven pre-stop commit keeps its audio fact');
        await untilDom(async()=>(await label(selector19))==='Voice (Lead)','a proven commit adopts its label');
    }else{
        assert(!stopTerminal.accepted,'a stopped uncommitted preset is never reported adopted');
        await untilDom(async()=>(await label(selector19))==='','the cancelled request name is not displayed as current');
    }
    assert.equal(stopState.tracks[19].name,'Mine Ñandú','STOP ALL preserves the custom UTF-8 name');

    assert.equal(errors.length,0,JSON.stringify(errors));
    console.log(`PASS actual FULL PRESET UI ${block}: original selector/catalog, paused busy refusal, exact ready label/settings, manual-edit label invalidation, reload unselected, custom UTF-8 name, DEL/STOP ALL bounded terminals and zero exceptions`);
    socket.close();
})().catch(error=>{console.error(error);try{fs.rmSync(pauseFile,{force:true});}catch{}socket?.close();process.exitCode=1;});
