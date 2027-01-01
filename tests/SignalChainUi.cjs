// SPDX-License-Identifier: AGPL-3.0-only
// Actual CDP pointers/keys into the production editor and hardware-free audio
// processor. This is not OS/driver, listening or Linux WebKit acceptance.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const wait=ms=>new Promise(r=>setTimeout(r,ms));let socket;
(async()=>{
    assert(process.env.AION_MOUSE_TEST_RUN,'Use tools/TestSignalChainUi.ps1 with its owned host');let target;
    for(let n=0;n<100;++n){try{target=(await(await fetch('http://127.0.0.1:9235/json')).json()).find(t=>t.url.includes('juce.backend'));}catch{}if(target)break;await wait(100);}
    assert(target);socket=new WebSocket(target.webSocketDebuggerUrl);await new Promise((r,j)=>{socket.addEventListener('open',r,{once:true});socket.addEventListener('error',j,{once:true});});
    let serial=0;const replies=new Map(),errors=[];
    socket.addEventListener('message',e=>{const r=JSON.parse(e.data);if(r.method==='Runtime.exceptionThrown')errors.push(r.params.exceptionDetails);replies.get(r.id)?.(r);});
    const call=(method,params={})=>new Promise((resolve,reject)=>{const id=++serial,timer=setTimeout(()=>{replies.delete(id);reject(Error(method+' timeout'));},12000);replies.set(id,r=>{clearTimeout(timer);replies.delete(id);r.error?reject(Error(JSON.stringify(r.error))):resolve(r.result);});socket.send(JSON.stringify({id,method,params}));});
    const evaluate=async expression=>{const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result.value;};
    const rpc=request=>evaluate(`AionNative.request(${JSON.stringify(request)})`),snapshot=()=>rpc({operation:'snapshot'});
    const until=async(predicate,label)=>{let s;for(let n=0;n<120;++n){s=await snapshot();if(predicate(s))return s;await wait(50);}const t={...s?.tracks[0]};delete t.wavePeaks;assert.fail(label+': '+JSON.stringify({frame:s?.frame,request:s?.lastRequestId,track:t,errors}));};
    const untilChildren=async(selector,expected,label)=>{let got=[];for(let n=0;n<80;++n){got=await evaluate(`[...document.querySelector(${JSON.stringify(selector)}).children].map(span=>span.querySelector('input').id.split('-').at(-1))`);if(JSON.stringify(got)===JSON.stringify(expected))return got;await wait(50);}assert.fail(label+' '+JSON.stringify(got));};
    const rect=async selector=>{
        await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing '+${JSON.stringify(selector)});e.scrollIntoView({block:'center',behavior:'instant'});})()`);
        await wait(150);
        return evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)}),r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,left:r.x,top:r.y,width:r.width,height:r.height,disabled:!!e.disabled,hit:e.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))};})()`);
    };
    const click=async (selector,button='left',modifiers=0)=>{const r=await rect(selector);assert(!r.disabled&&r.hit,selector+' blocked '+JSON.stringify(r));const down=call('Input.dispatchMouseEvent',{type:'mousePressed',x:r.x,y:r.y,button,modifiers,clickCount:1});await wait(20);const up=call('Input.dispatchMouseEvent',{type:'mouseReleased',x:r.x,y:r.y,button,modifiers,clickCount:1});await Promise.all([down,up]);};

    await call('Runtime.enable');await call('Page.enable');await call('Emulation.setFocusEmulationEnabled',{enabled:true});await call('Page.bringToFront');
    const field='#loop-0 [aria-label="Loop FX Chain"]',last='#loop-19 [aria-label="Loop FX Chain"]';
    for(let n=0;n<100;++n){if(await evaluate(`typeof window.AionNative?.request==='function'&&!!document.querySelector(${JSON.stringify(field)})`))break;await wait(100);}
    await until(s=>s.audioReady&&s.inputAvailable,'native ready');
    await evaluate(`document.documentElement.style.scrollBehavior='auto'`);
    const key=async(key,code,vk,modifiers=0)=>{await call('Input.dispatchKeyEvent',{type:'keyDown',key,code,windowsVirtualKeyCode:vk,modifiers});await call('Input.dispatchKeyEvent',{type:'keyUp',key,code,windowsVirtualKeyCode:vk,modifiers});};
    const enter=async(selector,text)=>{await click(selector);await key('a','KeyA',65,2);await call('Input.insertText',{text});await key('Tab','Tab',9);};
    for(const [id,value]of [['masterGain',1],['inputMonitor',0],['syncMode',0],['autoPlayAfterRecord',0],['metronomeVolume',0]])assert((await rpc({operation:'setParameter',id,value})).ok);
    await enter(last,' c q a c ! ');await until(s=>s.tracks[19].signalChain==='CQA','expanded-track original field');await wait(120);
    for(let n=0;n<40&&await evaluate(`document.querySelector(${JSON.stringify(last)}).value`)!=='CQA';++n)await wait(50);
    assert.equal(await evaluate(`document.querySelector(${JSON.stringify(last)}).value`),'CQA');
    assert.equal((await snapshot()).tracks[19].state,'empty','typing chain cannot trigger performance keys');
    await click('#loop-action-0');await until(s=>s.tracks[0].state==='recording','capture');await wait(250);await click('#loop-action-0');await until(s=>s.tracks[0].state==='stopped','finish');await click('#loop-action-0');
    let before=await until(s=>s.tracks[0].state==='playing'&&s.outputPeak>.01,'nonzero playback');
    await click('#loop-0-compressor');await until(s=>s.tracks[0].compressor.enabled,'C enabled');
    await click('#loop-0-eq');await until(s=>s.tracks[0].equalizer.enabled,'Q enabled');
    const catalog=(await snapshot()).chainPresets;assert.equal(catalog.length,27,'native catalog exposed to UI');
    for(const order of ['CQ','QC','A','CQ']){
        // A fast reply can acknowledge a new delay route before its first
        // audible block. Wait for the same nonzero PCM assertion instead of
        // relying on the old bridge's multi-second transport delay.
        await enter(field,order);const s=await until(s=>s.tracks[0].signalChain===order&&s.outputPeak>0,'live audible chain '+order);
        assert.equal(s.tracks[0].state,'playing');assert.equal(s.tracks[0].length,before.tracks[0].length);assert.equal(s.tracks[0].waveformId,before.tracks[0].waveformId);assert.equal(s.tracks[0].undoCount,before.tracks[0].undoCount);assert(s.outputPeak>0);
        await wait(120);const vis=await evaluate(`[...document.querySelector('#loop-fx-container-0').children].map(span=>span.querySelector('input').id.split('-').at(-1))`);assert.deepEqual(vis,['reverse',...order].map(c=>({Q:'eq',C:'compressor',A:'arpDelay',reverse:'reverse'})[c]),'visible original effect controls follow the chain, including omission '+JSON.stringify(vis));
    }
    await evaluate(`(()=>{const b=window.__JUCE__.backend,old=b.emitEvent;b.emitEvent=function(name,message){if(message?.params?.[0]?.operation==='signalChain'){b.emitEvent=old;throw Error('Injected chain send failure');}return old.call(b,name,message);};})()`);
    await enter(field,'Q');for(let i=0;i<80;++i){if(await evaluate(`document.querySelector('#native-status').textContent.includes('Injected chain send failure')`))break;await wait(50);}
    assert(await evaluate(`document.querySelector('#native-status').textContent.includes('Injected chain send failure')`));assert.equal((await snapshot()).tracks[0].signalChain,'CQ');
    await enter(field,'QC');await until(s=>s.tracks[0].signalChain==='QC','send failure recovery');
    await click(field);await key('a','KeyA',65,2);await call('Input.insertText',{text:'CQ'});await wait(250);assert.equal(await evaluate(`document.querySelector(${JSON.stringify(field)}).value`),'CQ','snapshots cannot erase uncommitted typing');assert.equal((await snapshot()).tracks[0].signalChain,'QC');await key('Tab','Tab',9);await until(s=>s.tracks[0].signalChain==='CQ','draft commit');
    await evaluate('window.chainOld=true');await call('Page.reload');for(let n=0;n<100;++n){if(await evaluate(`!window.chainOld&&document.querySelector(${JSON.stringify(field)})?.value==='CQ'`))break;await wait(100);}
    assert.equal(await evaluate(`document.querySelector(${JSON.stringify(field)}).value`),'CQ','reopened editor shows native chain');assert.equal((await snapshot()).tracks[19].signalChain,'CQA');
    const presetSel='#loop-0 select[aria-label="Apply FX Preset"]';
    assert.equal(await evaluate(`[...document.querySelectorAll('#loop-0 select')].filter(s=>s.options[0]?.textContent==='CHAIN PRESET').length`),1,'reuse the original chain preset control rather than adding a second disabled selector');
    assert(await evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(presetSel)});return !!s&&s.options.length===12&&s.options[1].textContent==='[CHAIN] Vocal Air'&&s.options[11].textContent==='[CHAIN] Master Glue'&&!!s.querySelector('optgroup[label="Vocal"]');})()`),'native 27-name chain preset dropdown');
    await click('#fx-tabs-container .tab-btn:nth-child(2)');await until(s=>s.midi.eqTrack===1,'select another FX tab');
    await click(presetSel);await key('Escape','Escape',27);await until(s=>s.midi.eqTrack===0,'original preset click selects its loop FX tab');
    const enabledBefore=await snapshot();assert(enabledBefore.tracks[0].compressor.enabled&&enabledBefore.tracks[0].equalizer.enabled,'Q/C enabled for order-only check');
    // Hold one real bridge send while snapshots continue. A slow command must
    // not reset keyboard navigation to the old preset before it can be sent.
    await evaluate(`(()=>{const b=window.__JUCE__.backend,old=b.emitEvent;b.emitEvent=function(name,message){if(message?.params?.[0]?.operation==='signalChain'&&message.params[0].action==='preset'){b.emitEvent=old;window.chainRelease=()=>old.call(b,name,message);return;}return old.call(b,name,message);};})()`);
    await evaluate(`document.querySelector(${JSON.stringify(presetSel)}).focus()`);await key('End','End',35);await key('Tab','Tab',9);
    // Native Windows selects commit on closing the popup. Observe capture
    // before checking snapshots, so a harness failure cannot mimic a DSP/UI bug.
    for(let n=0;n<50&&!await evaluate(`typeof window.chainRelease==='function'`);++n)await wait(20);
    assert(await evaluate(`typeof window.chainRelease==='function'`),'test held a real native preset request');await wait(350);
    assert.equal(await evaluate(`document.querySelector(${JSON.stringify(presetSel)}).value`),'Master Glue','repeated old snapshots must preserve active preset navigation during a delayed send');
    await evaluate('window.chainRelease();delete window.chainRelease');await key('Tab','Tab',9);
    const mastered=await until(s=>s.tracks[0].signalChain==='QCAGFODBKZT','Master Glue curated chain preset');assert.equal(mastered.tracks[0].state,'playing','preset selection cannot trigger transport');assert.equal(mastered.tracks[0].waveformId,before.tracks[0].waveformId);assert.equal(mastered.tracks[0].compressor.enabled,enabledBefore.tracks[0].compressor.enabled);assert.equal(mastered.tracks[0].equalizer.enabled,enabledBefore.tracks[0].equalizer.enabled);assert.equal(mastered.tracks[0].delay.enabled,enabledBefore.tracks[0].delay.enabled);await wait(120);
    // The direct test snapshot can acknowledge before the UI's independent
    // 66ms poll has delivered that same reply. Await the observable DOM value,
    // retaining its exact assertion (as with expanded-track and toggle checks).
    for(let n=0;n<80&&await evaluate(`document.querySelector(${JSON.stringify(field)}).value`)!=='QCAGFODBKZT';++n)await wait(50);
    assert.equal(await evaluate(`document.querySelector(${JSON.stringify(field)}).value`),'QCAGFODBKZT','manual field follows preset '+JSON.stringify(await evaluate(`({active:document.activeElement?.outerHTML.slice(0,200),errors:document.querySelector('#native-status')?.textContent})`)));
    await untilChildren('#loop-fx-container-0',['reverse','eq','compressor','arpDelay','griz','fuzz','overdrive','delay','reverb','dusk','zigZ','distortion'],'toggle order follows curated Master Glue');
    await enter(field,'CQATFODBKZG');await until(s=>s.tracks[0].signalChain==='CQATFODBKZG','curated order manual');await wait(150);
    for(let n=0;n<80&&await evaluate(`document.querySelector(${JSON.stringify(presetSel)}).value`)!=='Vocal Air';++n)await wait(50);
    assert.equal(await evaluate(`document.querySelector(${JSON.stringify(presetSel)}).value`),'Vocal Air','duplicate order selects first catalog name');
    console.log(`PASS chain preset UI ${process.argv[2]}: original selector/FX tab, delayed native choice and exact field/duplicate DOM synchronization`);
    await enter(field,'CQ');await until(s=>s.tracks[0].signalChain==='CQ','restore CQ before LIVE');await wait(120);
    await click('.main-tab-btn:nth-child(4)');await wait(150);
    await untilChildren('#live-loop-fx-container-0',['reverse','compressor','eq'],'LIVE card reflects persisted order');
    const livePreset='#live-loop-0 select[aria-label="Apply FX Preset"]';const liveOk=await evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(livePreset)});return !!s&&s.options.length===12&&!!s.closest('.loop-controls');})()`);assert(liveOk,'LIVE chain preset dropdown stays inside the original controls');
    await evaluate(`document.querySelector(${JSON.stringify(livePreset)}).focus()`);await key('End','End',35);await key('Tab','Tab',9);await until(s=>s.tracks[0].signalChain==='QCAGFODBKZT','LIVE Master Glue curated chain preset');await wait(120);
    await untilChildren('#live-loop-fx-container-0',['reverse','eq','compressor','arpDelay','griz','fuzz','overdrive','delay','reverb','dusk','zigZ','distortion'],'LIVE toggles follow preset order');
    let live=await snapshot();assert((await rpc({operation:'signalChain',action:'set',track:0,order:'A',generation:live.generation,expiresAt:Date.now()+3000})).ok);await until(s=>s.tracks[0].signalChain==='A','external writer updates LIVE order');await wait(350);
    await untilChildren('#live-loop-fx-container-0',['reverse','arpDelay'],'LIVE card removes omitted effects');
    live=await snapshot();assert((await rpc({operation:'signalChain',action:'set',track:0,order:'CQ',generation:live.generation,expiresAt:Date.now()+3000})).ok);await until(s=>s.tracks[0].signalChain==='CQ','LIVE reinsertion');await wait(200);await untilChildren('#live-loop-fx-container-0',['reverse','compressor','eq'],'LIVE reinserted order');
    await click('#live-loop-0-compressor');await until(s=>!s.tracks[0].compressor.enabled,'reinserted LIVE toggle retains listener');
    await click('.main-tab-btn:nth-child(1)');await wait(100);
    const loopAction=async(action,value=0)=>{const s=await snapshot();assert((await rpc({operation:'loop',action,track:0,value,generation:s.generation,expiresAt:Date.now()+3000})).ok);};
    for(const [action,expected,order] of [['overdub','overdubbing','QC'],['substitute','substituting','CQ'],['multiply','multiplying','QC']]){
        await loopAction(action,1);await until(s=>s.tracks[0].state===expected,'enter '+expected);
        assert(!await evaluate(`document.querySelector(${JSON.stringify(field)}).disabled`),'chain field remains editable in '+expected);
        await enter(field,order);const s=await until(s=>s.tracks[0].signalChain===order,'chain edit during '+expected);assert.equal(s.tracks[0].state,expected);
        await loopAction('finish');await until(s=>s.tracks[0].state==='playing','finish '+expected);
    }
    for(const [id,value]of [['syncBars',16],['syncBpm',120],['syncMode',1]])assert((await rpc({operation:'setParameter',id,value})).ok);
    // Start the gesture with enough of the unchanged 32s grid remaining.
    // Otherwise a healthy scheduled STOP can finish while CDP types the order.
    let stopWindow;
    for(let n=0;n<180;++n){stopWindow=await snapshot();if(stopWindow.syncMode===1&&(1-stopWindow.gridPosition)*stopWindow.gridLength>8)break;await wait(100);}
    assert((1-stopWindow.gridPosition)*stopWindow.gridLength>8,'fixture has time for real pointer/key edits before the original STOP deadline');
    await loopAction('stop');const stopping=await until(s=>s.tracks[0].state==='stopping','scheduled STOP');
    await enter(field,'CQ');const reordered=await until(s=>s.tracks[0].signalChain==='CQ','chain edit during scheduled STOP');assert.equal(reordered.tracks[0].state,'stopping');assert.equal(reordered.tracks[0].scheduledFrame,stopping.tracks[0].scheduledFrame);
    await loopAction('stopImmediate');await until(s=>s.tracks[0].state==='stopped','cut scheduled STOP');assert((await rpc({operation:'setParameter',id:'syncMode',value:0})).ok);
    await click('#loop-action-0');await until(s=>s.tracks[0].state==='playing','replay for all factory PCM');const catalogPcm=(await snapshot()).chainPresets;const wave=catalogPcm&&(await snapshot()).tracks[0].waveformId;
    for(const preset of catalogPcm){const s0=await snapshot();assert((await rpc({operation:'signalChain',action:'preset',track:0,preset:preset.name,generation:s0.generation,expiresAt:Date.now()+3000})).ok,'factory PCM preset '+preset.name);const s=await until(x=>x.tracks[0].signalChain===preset.order,'factory PCM order '+preset.name);assert.equal(s.tracks[0].state,'playing');assert(s.outputPeak>0,'factory PCM '+preset.name);assert.equal(s.tracks[0].waveformId,wave);}
    await loopAction('stopImmediate');await until(s=>s.tracks[0].state==='stopped','stop after factory PCM');

    await click('#loop-0 .loop-track-delete');await until(s=>s.tracks[0].state==='empty'&&s.tracks[0].signalChain==='QCATFODBVKZG','DEL resets chain');await wait(150);
    assert.equal(await evaluate(`document.querySelector(${JSON.stringify(field)}).value`),'QCATFODBVKZG');assert.equal(errors.length,0,JSON.stringify(errors));
    console.log(`PASS actual chain UI ${process.argv[2]}: original field, order/omission, typing/reload/DEL, LIVE reinsertion, approved OD/SUB/MULT/scheduled-STOP edits and nonzero PCM`);socket.close();
})().catch(error=>{console.error(error);socket?.close();process.exitCode=1;});
